// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the creatures that follow players (pkp_world_followers.h).
#include "world/server/pkp_world_followers.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_save_files.h"
#include "nxrt/log.h"
#include "nxrt/text.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_follower_carry.h"
#include "world/server/pkp_world_story_followers.h"
#include "world/server/pkp_world_tunnel.h"
#include "world/shared/pkp_world_party.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::server::followers {
namespace {

using proto::kTag;
namespace L = layout;
constexpr unsigned kSlots = players::kSlots;
constexpr double kFollowLogSeconds = 5.0;   // a follower's distance line, per follower
constexpr double kWorkLogSeconds = 120.0;   // how long after it found work a follower's walk there is logged
constexpr float kNearBody = 400.f;          // the bodies named in that line stand this near to it

struct Seat {
    std::string uuid, who;
    bool held = false;   // dropped, the slot waits for a rejoin: its followers are let go and not restored
};
struct Live {             // one resident that follows someone, as the last watch saw it
    uint16_t npc = 0;     // its actor id (this process's)
    uint16_t leader = 0;  // its party block's leader id
    uint16_t data = 0;    // its data id (what the spawn and the carry key by)
    uint32_t chara = 0;
    uint8_t row = 0;      // its follow row byte kFollowRowOn
};
struct Order {            // a seat that emptied: its followers are to be let go
    unsigned slot = 0;
    std::string why;
    unsigned tries = 0;
    bool done = false;
};
constexpr unsigned kReleaseTries = 60;   // frames; the seat's body waits for this

uint64_t g_base = 0;
std::mutex g_mu;
// shared (g_mu)
std::array<Seat, kSlots> g_seats;
std::vector<Order> g_orders;
std::map<std::string, std::set<uint16_t>> g_record;   // UUID -> data ids that follow that player
std::vector<std::string> g_status;
// game thread
unsigned g_frames = 0;
bool g_up = false;
std::map<uint16_t, Live> g_live;                       // data id -> what the last watch saw
std::map<uint16_t, double> g_logged_s;                 // data id -> its last distance line
int g_ours = 0;                                        // > 0 inside our own leave calls
struct Search {           // a follower's last search for work next to its leader, for the log
    bool found = false;
    uint8_t work = 0;
    double logged_s = 0;
    double found_s = 0;       // when it last found work
    double walk_logged_s = 0;
    std::array<uint32_t, 6> walk{};   // what the last line about its walk said
    uint32_t n = 0;
};
std::map<uint16_t, Search> g_searches;                 // creature actor id -> its last search
std::map<std::pair<uint16_t, uint64_t>, uint32_t> g_leaves;   // (creature, caller) -> how often the game asked

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

uint64_t pm() { return guest::deref(g_base + L::kPlayerManager); }

bool valid_actor_id(uint16_t id, unsigned kind) { return !(id & 0x800) && (id >> 12) == kind; }
// A player's actor id names its member index (0x1000 | member + 1); on the server the member index is the PM slot.
int slot_of_leader(uint16_t id) { return valid_actor_id(id, 1) && (id & 0xff) >= 1 && (id & 0xff) <= kSlots ? (id & 0xff) - 1 : -1; }

uint64_t row_of(uint64_t part) {
    const uint64_t r = guest::deref(g_base + L::kSaveRoot);
    uint32_t idx = guest::rd<uint32_t>(part + L::kFollowBlock + L::kFollowSaveIndex);
    if (idx >= L::kFollowRowCount) idx = 0;
    return r ? r + L::kFollowRows + idx * L::kFollowRowSize : 0;
}

std::string record_path() { return save_files::u8(save_files::save_dir() / "world-server" / "followers.txt"); }

void load_record() {
    const std::string p = record_path();
    std::ifstream f(p);
    if (!f) {
        NXLOG_I(kTag, "followers: no record at %s yet: nobody has a follower", p.c_str());
        return;
    }
    std::string line;
    size_t n = 0;
    std::lock_guard<std::mutex> lk(g_mu);
    while (std::getline(f, line)) {
        line = text::trim(line);
        if (line.empty() || line[0] == '#') continue;
        std::istringstream is(line);
        std::string uuid, ids;
        is >> uuid >> ids;
        for (char& ch : ids)
            if (ch == ',') ch = ' ';
        std::istringstream list(ids);
        for (std::string s; list >> s;) {
            const unsigned v = static_cast<unsigned>(std::strtoul(s.c_str(), nullptr, 10));
            if (v && v < 0x400) {
                g_record[uuid].insert(static_cast<uint16_t>(v));
                ++n;
            }
        }
    }
    NXLOG_I(kTag, "followers: record loaded from %s: %zu followers of %zu players", p.c_str(), n, g_record.size());
}

std::string uuid_short(const std::string& u) { return u.size() > 8 ? u.substr(0, 8) : u; }

}  // namespace

void leave(::Ctx* c, uint16_t leader, uint16_t creature) {
    const uint64_t pg = guest::deref(g_base + L::kPartyManager);
    if (!pg) return;
    const uint64_t sp = guest::scratch(c);
    guest::wr<uint16_t>(sp + 0x10, leader);
    guest::wr<uint16_t>(sp + 0x20, creature);
    ++g_ours;
    guest::call_n<6>(c, g_base + L::kFollowLeave, {pg, 0, sp + 0x10, sp + 0x20, 0, 1}, sp);   // the last 1: also when it may not leave just now
    --g_ours;
}

namespace {

// Every player and creature near `a`, for the log: actor id and distance to `a`, then its place.
std::string bodies_near(uint64_t m, uint64_t a, const float* at) {
    std::string out;
    auto add = [&](uint64_t b) {
        if (!b || b == a || !guest::ok(b + L::kPosition, 16)) return;
        float q[4] = {};
        std::memcpy(q, reinterpret_cast<const void*>(b + L::kPosition), sizeof q);
        const float d = std::sqrt((at[0] - q[0]) * (at[0] - q[0]) + (at[2] - q[2]) * (at[2] - q[2]));
        if (!(d < kNearBody)) return;
        char s[96];
        std::snprintf(s, sizeof s, "%s0x%x %.0f away (%.0f %.0f %.0f)", out.empty() ? "" : ", ", guest::rd<uint16_t>(b + L::kPlayerActorId), d, q[0], q[1], q[2]);
        out += s;
    };
    for (unsigned i = 0; i < kSlots; ++i) add(players::in_slot(g_base, i));
    for (uint64_t i = 0; i < L::kManagerKind2Count; ++i) add(guest::rd<uint64_t>(m + L::kManagerKind2 + 8 * i));
    return out.empty() ? "nobody" : out;
}

// A follower that found work, on its way there: which step holds it, and who stands around it. On a change and every few seconds.
void log_walk(uint64_t m, uint64_t a, uint64_t part, const Live& l, const float* at) {
    const auto it = g_searches.find(l.npc);
    const double t = now_s();
    if (it == g_searches.end() || !it->second.found || t - it->second.found_s > kWorkLogSeconds) return;
    Search& s = it->second;
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    const uint64_t rec = root ? root + L::kAiState + l.chara * L::kAiStateSize : 0, st = guest::deref(part + L::kFollowerAi);
    const uint64_t ctl = st + L::kActivityControl, w = st + L::kWalker;
    if (!rec || !guest::ok(rec, L::kAiStateSize) || !guest::ok(st, L::kActivityStep + 2) || guest::rd<uint64_t>(ctl + L::kControlOwner) != st) {
        if (s.walk_logged_s < s.found_s) NXLOG_W(kTag, "followers: creature 0x%x found work, but its walk cannot be read (state 0x%llx)", l.npc, static_cast<unsigned long long>(st));
        s.walk_logged_s = t;
        return;
    }
    const uint32_t activity = guest::rd<uint16_t>(rec + L::kAiStateKind), step = guest::rd<uint16_t>(st + L::kActivityStep);
    const uint32_t retries = guest::rd<uint32_t>(ctl + L::kControlRetries), walker = guest::rd<uint32_t>(w + L::kWalkerState);
    const uint32_t path = guest::rd<uint32_t>(w + L::kWalkerPathStep);
    const uint64_t search = guest::rd<uint64_t>(w + L::kWalkerPath);
    const bool searches = guest::ok(search, L::kPathAttempts + 1);
    const uint32_t attempts = searches ? guest::rd<uint8_t>(search + L::kPathAttempts) : 0;
    const std::array<uint32_t, 6> now{activity, step, retries, walker, path, attempts};
    if (s.walk_logged_s >= s.found_s && now == s.walk && t - s.walk_logged_s < kFollowLogSeconds) return;
    s.walk = now;
    s.walk_logged_s = t;
    auto cell = [&](uint64_t o, int i) { return guest::rd<int16_t>(ctl + o + 2 * i); };
    auto to = [&](int i) { return guest::rd<float>(rec + L::kAiStateWalkTo + 4 * i); };
    const uint16_t flags = guest::rd<uint16_t>(ctl + L::kControlFlags);
    NXLOG_I(kTag, "followers: creature 0x%x, %.1f s after it found work: activity 0x%x step %u, work %u at cell (%d,%d,%d), spot %s (%d,%d,%d) after %u looked at "
                  "(flags 0x%x), walk begun again %u times; walks to %.0f %.0f %.0f, walker state %u, %.1f s without getting closer, path search step %u result %u, "
                  "%u attempts failed, paused %.1f s, flags 0x%x; at %.0f %.0f %.0f, near it: %s",
            l.npc, t - s.found_s, activity, step, guest::rd<uint16_t>(ctl + L::kControlWork), cell(L::kControlCell, 0), cell(L::kControlCell, 1),
            cell(L::kControlCell, 2), flags & 1 ? "found" : "not found", cell(L::kControlSpot, 0), cell(L::kControlSpot, 1), cell(L::kControlSpot, 2),
            guest::rd<uint8_t>(ctl + L::kControlTries), flags, retries, to(0), to(1), to(2), walker, guest::rd<float>(w + L::kWalkerStuck), path,
            guest::rd<uint32_t>(w + L::kWalkerPathResult), attempts, searches ? guest::rd<float>(search + L::kPathPause) : -1.f,
            guest::rd<uint32_t>(w + L::kWalkerFlags), at[0], at[1], at[2], bodies_near(m, a, at).c_str());
}

// Observe live changes without updating the saved record.
void watch(::Ctx* c, const std::array<Seat, kSlots>& seats) {
    std::map<uint16_t, Live> now;
    const uint64_t m = pm();
    if (!m) return;
    for (uint64_t i = 0; i < L::kManagerKind2Count; ++i) {
        const uint64_t a = guest::rd<uint64_t>(m + L::kManagerKind2 + 8 * i);
        const uint64_t p = a ? party::part_of(c, a) : 0;
        if (!p) continue;
        Live l;
        l.leader = guest::rd<uint16_t>(p + L::kFollowBlock + L::kFollowLeader);
        if (slot_of_leader(l.leader) < 0) continue;
        l.npc = guest::rd<uint16_t>(a + L::kPlayerActorId);
        l.data = guest::rd<uint16_t>(p + L::kFollowDataId);
        l.chara = residents::chara_of(g_base, a);
        const uint64_t row = row_of(p);
        l.row = row ? guest::rd<uint8_t>(row + L::kFollowRowOn) : 0;
        now[l.data] = l;
        const int s = slot_of_leader(l.leader);
        const uint64_t lb = players::in_slot(g_base, static_cast<unsigned>(s));
        const uint64_t own = players::in_slot(g_base, 0);
        float pa[4] = {}, pl[4] = {}, po[4] = {};
        std::memcpy(pa, reinterpret_cast<const void*>(a + L::kPosition), sizeof pa);
        const bool hl = lb && players::position(lb, pl), ho = own && players::position(own, po);
        auto dist = [&](const float* q) { return std::sqrt((pa[0] - q[0]) * (pa[0] - q[0]) + (pa[2] - q[2]) * (pa[2] - q[2])); };
        log_walk(m, a, p, l, pa);
        const double t = now_s();
        const auto it = g_live.find(l.data);
        const bool changed = it == g_live.end() || it->second.leader != l.leader || it->second.npc != l.npc;
        if (changed || t - g_logged_s[l.data] >= kFollowLogSeconds) {
            g_logged_s[l.data] = t;
            NXLOG_I(kTag, "followers: %s data %u (chara %u, actor 0x%x) follows slot %d (leader id 0x%x, %s): at %.0f %.0f %.0f, %.0f units from "
                          "its leader (heading %.2f, %s), %.0f from the server's own player; follow row byte %u",
                    changed ? "NEW" : "still", l.data, l.chara, l.npc, s, l.leader, seats[s].uuid.empty() ? "nobody seated" : seats[s].who.c_str(),
                    pa[0], pa[1], pa[2], hl ? dist(pl) : -1.f, hl ? guest::rd<float>(lb + L::kHeading) : 0.f,
                    hl && players::standing_idle(lb) ? "standing idle" : "not idle", ho ? dist(po) : -1.f, l.row);
            const uint64_t ai = guest::ok(p + L::kFollowerAi, 8) ? guest::rd<uint64_t>(p + L::kFollowerAi) : 0;
            const uint64_t root = guest::deref(g_base + L::kSaveRoot), state = root ? root + L::kAiState : 0;
            const bool waits = ai && guest::ok(ai, L::kFollowerWait2 + 4);
            NXLOG_I(kTag, "followers: data %u looks for work when its mode is 3 (%u), it did not just join (%u), its waits are over (%.1f s, %.1f s) and "
                          "its leader stands idle (%u) and is free (busy marks %u %u)",
                    l.data, state ? guest::rd<uint8_t>(state + l.chara * L::kAiStateSize + L::kAiStateMode) : 0u, guest::rd<uint8_t>(p + L::kFollowBlock + L::kFollowJustJoined),
                    waits ? guest::rd<float>(ai + L::kFollowerWait1) : -1.f, waits ? guest::rd<float>(ai + L::kFollowerWait2) : -1.f,
                    hl && players::standing_idle(lb) ? 1u : 0u, hl ? guest::rd<uint8_t>(lb + L::kPlayerBusyOwn) : 0u,
                    hl ? guest::rd<uint8_t>(lb + L::kPlayerBusyRemote) : 0u);
        }
    }
    for (const auto& [d, l] : g_live)
        if (!now.count(d)) NXLOG_I(kTag, "followers: data %u (chara %u, actor 0x%x) no longer follows anyone here (was slot %d)", d, l.chara, l.npc,
                                   slot_of_leader(l.leader));
    g_live.swap(now);
}

// True when nobody is left on the seat's list, or nothing can be done about it here.
bool release_slot(::Ctx* c, const Order& o) {
    if (!tunnel::active() || o.slot >= L::kPartySlotLists) return true;
    const std::vector<uint16_t> before = party::members(g_base, L::kPartyHostLists + o.slot);
    for (const uint16_t id : before) leave(c, party::actor_of_member(o.slot), id);
    const size_t left = party::members(g_base, L::kPartyHostLists + o.slot).size();
    if (!left) {
        NXLOG_I(kTag, "followers: slot %u %s: %zu let go", o.slot, o.why.c_str(), before.size());
        return true;
    }
    if (o.tries < kReleaseTries) return false;
    NXLOG_W(kTag, "followers: slot %u %s: %zu of %zu creatures stay on its list after %u frames (body there: %d)", o.slot, o.why.c_str(), left,
            before.size(), o.tries, players::in_slot(g_base, o.slot) ? 1 : 0);
    return true;
}

void run_orders(::Ctx* c) {
    std::vector<Order> v;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        v = g_orders;   // they stay in the queue until done: waiting() keeps the seat's body for them
    }
    for (Order& o : v) o.done = release_slot(c, o);
    std::lock_guard<std::mutex> lk(g_mu);
    for (size_t i = 0; i < v.size(); ++i) {
        g_orders[i].done = v[i].done;
        ++g_orders[i].tries;
    }
    std::erase_if(g_orders, [](const Order& o) { return o.done; });
}

// The first three of a kind, then one in a thousand.
bool loud(uint16_t creature, uint64_t caller, uint32_t* n) {
    *n = ++g_leaves[{creature, caller}];
    return *n <= 3 || *n % 1000 == 0;
}

// Both leaves run as the game wrote them, for whoever the game asks them for. A creature that was not let go would be asked again every tick.
int on_leave_all(::Ctx* c, uint64_t, void*) {
    const uint64_t caller = c->x[30] - g_base;
    uint32_t n = 0;
    if (loud(0, caller, &n))
        NXLOG_I(kTag, "followers: the game lets every creature of its own player go, from main+0x%llx (scope=%d, lane=%d, #%u)",
                static_cast<unsigned long long>(caller), acting::current_slot(), acting::current_into(), n);
    return 0;
}

// Observe native invites without overriding the selected leader.
int on_invite(::Ctx* c, uint64_t, void*) {
    const uint16_t lead = guest::ok(c->x[1], 2) ? guest::rd<uint16_t>(c->x[1]) : 0, npc = guest::ok(c->x[2], 2) ? guest::rd<uint16_t>(c->x[2]) : 0;
    const int scope = acting::current_slot(), lane = acting::current_into();
    const uint64_t caller = c->x[30] - g_base;
    NXLOG_I(kTag, "followers: the game's invite 0x657a20(leader 0x%x, creature 0x%x, %llu, %llu) from main+0x%llx (scope=%d, lane=%d)%s", lead, npc,
            static_cast<unsigned long long>(c->x[3] & 0xff), static_cast<unsigned long long>(c->x[4] & 0xff),
            static_cast<unsigned long long>(caller), scope, lane, g_ours ? " (ours)" : "");
    return 0;
}
int on_leave(::Ctx* c, uint64_t, void*) {
    if (g_ours) return 0;
    const uint16_t lead = guest::ok(c->x[2], 2) ? guest::rd<uint16_t>(c->x[2]) : 0, npc = guest::ok(c->x[3], 2) ? guest::rd<uint16_t>(c->x[3]) : 0;
    const uint64_t caller = c->x[30] - g_base;
    uint32_t n = 0;
    if (loud(npc, caller, &n))
        NXLOG_I(kTag, "followers: the game lets creature 0x%x go from leader 0x%x (w4=%llu, w5=%llu), from main+0x%llx (scope=%d, lane=%d, #%u)", npc,
                lead, static_cast<unsigned long long>(c->x[4] & 0xff), static_cast<unsigned long long>(c->x[5] & 0xff),
                static_cast<unsigned long long>(caller), acting::current_slot(), acting::current_into(), n);
    return 0;
}
// The game looks for work only when the leader stands idle and the creature's own waits are over, so a line here means all of that held.
int on_work_found(::Ctx* c, uint64_t, void*) {
    const uint64_t sp = c->x[31];
    if (!guest::ok(sp, L::kWorkCell + 6)) return 0;
    const uint16_t npc = static_cast<uint16_t>(c->x[19]), lead = guest::rd<uint16_t>(sp + L::kWorkLeader);
    const bool found = (c->x[0] & 1) != 0;
    const uint8_t work = found ? guest::rd<uint8_t>(sp + L::kWorkKind) : 0;
    const int busy = guest::rd<int8_t>(sp + L::kWorkBusy);
    Search& s = g_searches[npc];
    ++s.n;
    const double t = now_s();
    if (found) s.found_s = t;
    if (s.n > 1 && s.found == found && s.work == work && t - s.logged_s < kFollowLogSeconds) return 0;
    s.found = found;
    s.work = work;
    s.logged_s = t;
    const int slot = slot_of_leader(lead);
    const uint64_t lb = slot >= 0 ? players::in_slot(g_base, static_cast<unsigned>(slot)) : 0;
    float at[4] = {};
    if (lb) players::position(lb, at);
    const uint64_t cell = sp + L::kWorkCell;
    NXLOG_I(kTag, "followers: creature 0x%x looks for work by its leader 0x%x (at %.0f %.0f %.0f, heading %.2f): %s, work %u at cell (%d,%d,%d), "
                  "for later %d (search #%u)", npc, lead, at[0], at[1], at[2], lb ? guest::rd<float>(lb + L::kHeading) : 0.f, found ? "FOUND" : "nothing",
            work, found ? guest::rd<int16_t>(cell) : 0, found ? guest::rd<int16_t>(cell + 2) : 0, found ? guest::rd<int16_t>(cell + 4) : 0, busy, s.n);
    return 0;
}
int on_work_object(::Ctx* c, uint64_t, void*) {
    if (c->x[30] - g_base == L::kFollowWorkCheckRet)
        NXLOG_I(kTag, "followers: a creature's work or an ability reached an object of kind 0x%x (asked with %u)", static_cast<unsigned>(c->x[0] & 0xff),
                static_cast<unsigned>(c->x[1] & 1));
    return 0;
}
int on_campfire(::Ctx* c, uint64_t, void*) {
    const uint16_t who = guest::ok(c->x[1], 2) ? guest::rd<uint16_t>(c->x[1]) : 0;
    if (valid_actor_id(who, 2)) NXLOG_I(kTag, "followers: creature 0x%x lights the campfire 0x%llx", who, static_cast<unsigned long long>(c->x[0]));
    return 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    g_frames = 0;
    g_up = false;
    g_live.clear();
    g_leaves.clear();
    g_searches.clear();
    load_record();
    follower_carry::reset(base);
    hooks.add_entry(base + L::kFollowInvite, &on_invite);
    hooks.add_entry(base + L::kFollowLeave, &on_leave);
    hooks.add_entry(base + L::kFollowLeaveAll, &on_leave_all);
    story_followers::install(hooks, base);
    hooks.add_mid(base + L::kFollowWorkFound, &on_work_found);
    hooks.add_entry(base + L::kWaterCheckObject, &on_work_object);
    hooks.add_entry(base + L::kWaterCampfireCallback, &on_campfire);
    NXLOG_I(kTag, "followers: native invites and record watch active, manual restore disabled");
}

void stop() {
    story_followers::stop();
    std::lock_guard<std::mutex> lk(g_mu);
    g_base = 0;
}

void seat(unsigned slot, const std::string& uuid, const std::string& who) {
    if (slot >= kSlots) return;
    follower_carry::player_here(slot);
    std::lock_guard<std::mutex> lk(g_mu);
    g_seats[slot] = {uuid, who, false};
    const auto it = g_record.find(uuid);
    NXLOG_I(kTag, "followers: %s seated in slot %u: %zu recorded followers", who.c_str(), slot, it == g_record.end() ? 0 : it->second.size());
}

void unseat(unsigned slot, const std::string& why) {
    if (slot >= kSlots) return;
    follower_carry::player_gone(slot);
    story_followers::unseat(slot);
    std::lock_guard<std::mutex> lk(g_mu);
    g_orders.push_back({slot, why, 0, false});
    g_seats[slot] = Seat{};
}

void release(unsigned slot, const std::string& why) {
    if (slot >= kSlots) return;
    follower_carry::player_gone(slot);
    std::lock_guard<std::mutex> lk(g_mu);
    g_orders.push_back({slot, why, 0, false});
    g_seats[slot].held = true;
}

bool waiting(unsigned slot) {
    if (!tunnel::active()) return false;
    std::lock_guard<std::mutex> lk(g_mu);
    return std::any_of(g_orders.begin(), g_orders.end(), [slot](const Order& o) { return o.slot == slot; });
}

void before_session(::Ctx* c) {
    if (!g_base) return;
    // The save's own player is nobody here, so what follows it would follow nobody and could not be asked by anyone.
    const std::vector<uint16_t> own = party::members(g_base, L::kPartyOfflineList);
    for (const uint16_t id : own)
        if (!follower_carry::holds(c, id)) leave(c, party::actor_of_member(0), id);
    // What a seat's list still holds is from the area before: nobody can have asked a creature yet.
    size_t old = 0;
    for (unsigned member = 0; member < L::kPartySlotLists; ++member) {
        const party::List l = party::list(g_base, L::kPartyHostLists + member);
        for (unsigned i = 0; i < l.size; ++i) {
            if (!party::names_actor(party::get(l, i))) continue;
            party::set(l, i, party::empty_id(g_base));
            ++old;
        }
    }
    NXLOG_I(kTag, "followers: a session begins: %zu creatures of the save's own player let go (%zu stay), %zu old entries removed", own.size(),
            party::members(g_base, L::kPartyOfflineList).size(), old);
}

void session_ends(::Ctx* c, const char* why) {
    if (!g_base) return;
    for (unsigned slot = 1; slot < L::kPartySlotLists; ++slot) {
        const std::vector<uint16_t> there = party::members(g_base, L::kPartyHostLists + slot);
        for (const uint16_t id : there) leave(c, party::actor_of_member(slot), id);
        if (!there.empty())
            NXLOG_I(kTag, "followers: slot %u, the session ends (%s): %zu let go, %zu stay", slot, why, there.size(),
                    party::members(g_base, L::kPartyHostLists + slot).size());
    }
}

std::string command() {
    const std::vector<std::string> v = status_lines();
    std::string out;
    for (const std::string& l : v) out += (out.empty() ? "" : "\n") + l;
    return out.empty() ? "followers: none" : out;
}

std::vector<std::string> status_lines() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_status;
}

void game_frame(::Ctx* c, bool up) {
    if (!g_base) return;
    follower_carry::game_frame(c, up);
    if (up != g_up) {
        g_up = up;
        if (!up) {
            g_live.clear();
            g_leaves.clear();
            g_searches.clear();
            story_followers::area_down();
        }
    }
    if (!up) return;
    run_orders(c);
    story_followers::game_frame(c);
    if (++g_frames % kScanFrames) return;
    std::array<Seat, kSlots> seats;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        seats = g_seats;
    }
    watch(c, seats);
    std::vector<std::string> st;
    for (const auto& [d, l] : g_live)
        st.push_back("follower data " + std::to_string(d) + " chara " + std::to_string(l.chara) + " -> slot " + std::to_string(slot_of_leader(l.leader)));
    std::lock_guard<std::mutex> lk(g_mu);
    for (const auto& [u, ids] : g_record)
        if (!ids.empty()) st.push_back("record " + uuid_short(u) + ": " + std::to_string(ids.size()) + " followers");
    g_status.swap(st);
}

}  // namespace nxrt::games::pkp::world::server::followers
