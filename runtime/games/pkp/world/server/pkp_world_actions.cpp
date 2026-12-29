// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the players' actions (pkp_world_actions.h).
#include "world/server/pkp_world_actions.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_items.h"
#include "core/pkp_layout.h"
#include "core/pkp_port.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/shared/pkp_world_trace.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_daily_finds.h"
#include "world/server/pkp_world_menu_ops.h"
#include "world/server/pkp_world_player_data.h"
#include "world/server/pkp_world_shared_bags.h"
#include "world/server/pkp_world_story_notices.h"
#include "world/server/pkp_world_talks.h"
#include "world/server/pkp_world_tree_hits.h"
#include "world/server/pkp_world_tunnel.h"
#include "world/shared/pkp_world_cells.h"
#include "world/shared/pkp_world_container.h"
#include "world/shared/pkp_world_drops.h"
#include "world/shared/pkp_world_placing.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::server::actions {
namespace {

using proto::kTag;
namespace L = layout;

struct Queued {
    unsigned slot = 0;
    proto::Intent in;
};
struct CellEdit {
    int x, y, z;
    uint16_t block;
};
struct Placement {
    uint32_t chara;
    unsigned slot;
    float heading;
    unsigned frames = 0;   // game frames it was held so far
};
std::vector<Placement> g_held;   // game thread: placements held for kPlaceHoldFrames
struct Gift {
    unsigned slot;
    uint32_t item;
    uint8_t count;
    bool aside = false;   // into the Get Items list `slot`, not into a bag
};
struct Seat {
    std::string uuid, who;
    bool pending = false;     // set by seat(), taken by the game thread
    bool has_bag = false;
    bag::Contents bag;
};

uint64_t g_base = 0;
// shared (g_mu)
std::mutex g_mu;
std::deque<Queued> g_in;
std::vector<CellEdit> g_edits_in;
std::vector<Placement> g_places_in;
std::vector<Gift> g_gifts_in;
std::array<Seat, players::kSlots> g_seat_in{};
std::array<bool, players::kSlots> g_unseat_in{};
Out g_out;
bool g_out_any = false;
struct {
    uint64_t revision = 0;
    std::map<uint16_t, drops::Ground> items;
} g_items_alive;
// game thread
std::array<std::optional<bag::Contents>, players::kSlots> g_bags;
std::array<std::string, players::kSlots> g_uuid, g_who;
constexpr uint64_t kStarterWaitNs = 30'000'000'000ull;   // warn every 30 s while waiting for stage + loaded save
std::array<uint64_t, players::kSlots> g_starter_wait_ns{};
std::array<bool, players::kSlots> g_normalized{}, g_told_full{};   // stacks above the limit were looked at; the log has said that there is no room
uint64_t g_frames = 0, g_intents = 0, g_refused = 0;
bool g_items_ready = false;
struct Rest {
    float told[3] = {}, at[3] = {};   // the place the clients know; the place at the last look
    uint64_t since = 0;               // the frame it was first seen there
};
std::map<uint16_t, Rest> g_item_rest;
bool g_acting = false;   // inside act()'s scope
std::array<std::atomic<uint32_t>, players::kSlots> g_version{};   // per slot: the record version (bumped by emit_bag; read by the join)

std::string who(unsigned slot) { return g_who[slot].empty() ? "slot " + std::to_string(slot) : g_who[slot] + " (slot " + std::to_string(slot) + ")"; }

// Every change of a player's record bumps its version (P6c: an Outcome names the version it started from). A stack above the limit is
// looked at again: the change may have freed a slot for what is too much.
void emit_bag(unsigned slot, const bag::Contents& b, const std::string& why, const std::string& carried = {}) {
    const uint32_t v = g_version[slot].fetch_add(1, std::memory_order_relaxed) + 1;
    if (std::any_of(b.slots.begin(), b.slots.end(), [](const proto::BagSlot& s) { return s.count > bag::kDefaultMaxStack; })) g_normalized[slot] = false;
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.bags.push_back({slot, g_uuid[slot], b, why, v, carried});
    g_out_any = true;
}

// The intent not run: logged, a Refusal to the player and its record again (the client's bag shows the server's).
void refuse(unsigned slot, const proto::Intent& in, const std::string& why) {
    trace::command(slot, "refused", in);
    ++g_refused;
    NXLOG_I(kTag, "actions: intent %u %s from %s refused: %s", in.seq, proto::intent_name(in.type), who(slot).c_str(), why.c_str());
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.refusals.push_back({slot, proto::Refusal{in.seq, in.type, why}});
    if (g_bags[slot])
        g_out.bags.push_back({slot, g_uuid[slot], *g_bags[slot], "refused " + std::string(proto::intent_name(in.type)), g_version[slot].load(std::memory_order_relaxed)});
    g_out_any = true;
}

proto::EntitySpawn item_spawn(const drops::Ground& g, bool live) {
    proto::EntitySpawn s;
    s.kind = proto::EntityKind::Item;
    s.key = g.net;
    proto::ItemLook l;
    l.item = g.item;
    l.live = live;
    if (live) std::memcpy(l.fling, g.fling, sizeof l.fling);
    l.count = g.count;
    l.serial = g.serial;
    std::memcpy(l.pos, g.pos, sizeof l.pos);
    s.look = proto::encode_look(l);
    return s;
}

bool apart(const float a[3], const float b[3]) {
    return std::fabs(a[0] - b[0]) > 1.0f || std::fabs(a[1] - b[1]) > 1.0f || std::fabs(a[2] - b[2]) > 1.0f;
}

// An item falls again when the block under it goes. Every game drops its own copy; true once when the server's has come to rest elsewhere.
bool came_to_rest(uint16_t net, const drops::Ground& g, bool fresh) {
    Rest& r = g_item_rest[net];
    if (fresh) std::memcpy(r.told, g.pos, sizeof r.told);
    if (fresh || apart(r.at, g.pos)) {
        std::memcpy(r.at, g.pos, sizeof r.at);
        r.since = g_frames;
        return false;
    }
    if (g_frames - r.since < kItemRestFrames) return false;
    if (std::hypot(r.told[0] - g.pos[0], r.told[1] - g.pos[1], r.told[2] - g.pos[2]) <= drops::kRestUnits) return false;   // the clients keep theirs
    NXLOG_I(kTag, "actions: ground item %u (item 0x%x serial=%u) came to rest at %.0f %.0f %.0f, the clients knew %.0f %.0f %.0f: sent to every client", net,
            g.item, g.serial, g.pos[0], g.pos[1], g.pos[2], r.told[0], r.told[1], r.told[2]);
    std::memcpy(r.told, g.pos, sizeof r.told);
    return true;
}

void poll_items() {
    std::map<uint16_t, drops::Ground> now;
    for (const drops::Ground& g : drops::list(g_base)) now[g.net] = g;
    std::vector<proto::EntitySpawn> sp;
    std::vector<proto::EntityDespawn> de;
    // The game thread is the only writer. Join snapshots read under g_mu.
    const auto& previous = g_items_alive.items;
    for (const auto& [net, g] : previous) {
        auto it = now.find(net);
        if (it != now.end() && it->second.item == g.item && it->second.count == g.count && it->second.serial == g.serial) continue;
        const uint8_t taker = it == now.end() ? drops::taker(g_base, net) : drops::kNobody;   // a new item in the slot has cleared it
        de.push_back({proto::EntityKind::Item, net, taker});
        if (g_items_ready)
            NXLOG_I(kTag, "actions: ground item %u (item 0x%x x%u serial=%u at %.0f %.0f %.0f) gone, taker %u: despawn to every client", net, g.item, g.count,
                    g.serial, g.pos[0], g.pos[1], g.pos[2], taker);
    }
    for (const auto& [net, g] : now) {
        auto it = previous.find(net);
        const bool known = it != previous.end() && it->second.item == g.item && it->second.count == g.count && it->second.serial == g.serial;
        if (came_to_rest(net, g, !known)) sp.push_back(item_spawn(g, false));
        if (known) continue;
        sp.push_back(item_spawn(g, g_items_ready && it == previous.end()));
        if (g_items_ready)
            NXLOG_I(kTag, "actions: ground item %u appeared (item 0x%x x%u serial=%u at %.0f %.0f %.0f): spawn to every client", net, g.item, g.count, g.serial, g.pos[0],
                    g.pos[1], g.pos[2]);
    }
    if (!g_items_ready) NXLOG_I(kTag, "actions: %zu ground items on the server's stage at the first read", now.size());
    g_items_ready = true;
    std::lock_guard<std::mutex> lk(g_mu);
    g_items_alive.items = std::move(now);  // include settling motion in late joins
    if (sp.empty() && de.empty()) return;
    g_out.items.push_back({++g_items_alive.revision, std::move(de), std::move(sp)});
    g_out_any = true;
}

std::string bag_line(const bag::Contents& b) {
    return std::to_string(bag::used(b.slots)) + " stacks, money " + std::to_string(b.money);
}

// The slots (and money) that differ between two bags: "slot 3 0x40a x10 -> 0x40a x9" ...
std::string bag_diff(const bag::Contents& a, const bag::Contents& b) {
    std::string s;
    char t[96];
    if (a.money != b.money) {
        std::snprintf(t, sizeof t, "money %u -> %u", a.money, b.money);
        s = t;
    }
    for (size_t i = 0; i < a.slots.size() && i < b.slots.size(); ++i) {
        if (a.slots[i] == b.slots[i]) continue;
        std::snprintf(t, sizeof t, "%sslot %zu 0x%x x%u -> 0x%x x%u", s.empty() ? "" : ", ", i, a.slots[i].item, a.slots[i].count, b.slots[i].item,
                      b.slots[i].count);
        s += t;
    }
    return s.empty() ? "no slot differs" : s;
}

// Every stack of a bag with what it places (the run scripts pick a block item and a part item from this line).
void log_bag_kinds(::Ctx* c, unsigned slot, const bag::Contents& b) {
    std::string s;
    char t[96];
    for (size_t i = 0; i < b.slots.size(); ++i) {
        const proto::BagSlot& st = b.slots[i];
        if (!(st.item & items::kIdMask) || !st.count) continue;
        const uint64_t rec = items::record(c, g_base, st.item & items::kIdMask);
        const uint8_t kind = rec && guest::ok(rec + L::kItemKindByte, 1) ? guest::rd<uint8_t>(rec + L::kItemKindByte) : 0;
        const uint16_t id = rec && guest::ok(rec + L::kItemBlockId, 2) ? guest::rd<uint16_t>(rec + L::kItemBlockId) : 0;
        if (kind == L::kItemKindPart)
            std::snprintf(t, sizeof t, " [%zu] 0x%x x%u kind 2 part 0x%x (its item 0x%x)", i, st.item, st.count, id,
                          placing::part_item(c, g_base, id));
        else std::snprintf(t, sizeof t, " [%zu] 0x%x x%u kind %u id 0x%x", i, st.item, st.count, kind, id);
        s += t;
    }
    NXLOG_I(kTag, "actions: %s bag stacks:%s", who(slot).c_str(), s.empty() ? " none" : s.c_str());
}

void write_cell_plain(::Ctx* c, uint64_t w, int x, int y, int z, uint16_t block) {
    const uint64_t sp = guest::scratch(c, 0x400);
    const uint64_t rec = sp + 0x100;
    std::memset(reinterpret_cast<void*>(rec), 0, 0x20);
    guest::wr<float>(rec, -1.0f);
    guest::wr<uint16_t>(rec + 0xe, 9);
    guest::wr<uint32_t>(rec + V300(0x12, 0x10), 0xff);
    guest::wr<uint16_t>(rec + V300(0x16, 0x14), 0xff);
    guest::call_n<8>(c, g_base + L::kCellWriter,
                     {w, static_cast<uint64_t>(x), static_cast<uint64_t>(y), static_cast<uint64_t>(z), block, 0, rec, 0}, sp);
}

Part intent_part(proto::IntentType t) {
    switch (t) {
        case proto::IntentType::Buy:
        case proto::IntentType::Claim:
        case proto::IntentType::Stamp:
        case proto::IntentType::Mark:
        case proto::IntentType::TakeOut:
        case proto::IntentType::TreeHit: return Part::Items;
        case proto::IntentType::DailyFind: return Part::Quests;
        case proto::IntentType::RotomCd:
        case proto::IntentType::StoryNotice: return Part::Talks;
        default: return Part::Base;
    }
}

void run(::Ctx* c, const Queued& q) {
    const unsigned slot = q.slot;
    const proto::Intent& in = q.in;
    ++g_intents;
    if (!ported(intent_part(in.type))) return refuse(slot, in, "this part is not ported to this game version yet");
    if (menu_ops::handles(in.type)) return menu_ops::run(c, g_base, slot, in);
    if (in.type == proto::IntentType::TreeHit) return tree_hits::run(c, g_base, slot, in);
    if (in.type == proto::IntentType::DailyFind) return daily_finds::run(c, g_base, slot, in);
    if (in.type == proto::IntentType::StoryNotice) return story_notices::add(slot, in);
    if (!g_bags[slot]) return refuse(slot, in, "the player has no bag here yet (not seated or its record not loaded)");
    const uint64_t w = cells::world(g_base);
    if (!w) return refuse(slot, in, "no stage on the server");
    if (in.type == proto::IntentType::Break || in.type == proto::IntentType::BreakPart)
        return refuse(slot, in, "break outcomes are server-owned");
    return refuse(slot, in, "legacy gameplay intent disabled");
}

void run_edit(::Ctx* c, const CellEdit& e) {
    const uint64_t w = cells::world(g_base);
    uint16_t before = 0, after = 0;
    uint8_t b2 = 0;
    if (!cells::read(w, e.x, e.y, e.z, &before, &b2)) {
        NXLOG_I(kTag, "actions: operator cell edit at (%d,%d,%d): the cell is not loaded on the server", e.x, e.y, e.z);
        return;
    }
    write_cell_plain(c, w, e.x, e.y, e.z, e.block);
    cells::read(w, e.x, e.y, e.z, &after, &b2);
    NXLOG_I(kTag, "actions: operator cell edit at (%d,%d,%d) block 0x%x through the cell writer: cell 0x%04x -> 0x%04x", e.x, e.y, e.z, e.block,
            before, after);
}

// The resident in front of the body (heading = atan2(x, z): ahead is (sin h, cos h)), turned to face it.
bool run_place(::Ctx* c, const Placement& p) {
    const uint64_t a = residents::actor_of(g_base, p.chara);
    const uint64_t body = players::in_slot(g_base, p.slot);
    float at[4] = {};
    if (!a || !players::position(body, at)) {
        NXLOG_I(kTag, "actions: operator places resident %u in front of slot %u: %s", p.chara, p.slot, !a ? "no such resident alive" : "no body there");
        return false;
    }
    const float h = p.heading;
    const uint64_t sp = guest::scratch(c);
    const float to[4] = {at[0] + kPlaceAhead * std::sin(h), at[1], at[2] + kPlaceAhead * std::cos(h), 1.f};
    std::memcpy(reinterpret_cast<void*>(sp + 0x10), to, sizeof to);
    guest::call(c, guest::rd<uint64_t>(guest::rd<uint64_t>(a) + L::kActorSetPosition), a, sp + 0x10, 1, 0, 0, sp);
    const float face = h + 3.14159265f;
    guest::call_nf<1, 1>(c, guest::rd<uint64_t>(guest::rd<uint64_t>(a) + L::kActorSetHeading), {a}, {face}, nullptr, sp);
    if (p.frames) return true;   // held: placed again quietly
    float now[4] = {};
    std::memcpy(now, reinterpret_cast<const void*>(a + L::kPosition), sizeof now);
    NXLOG_I(kTag, "actions: operator placed resident %u (actor 0x%llx, id 0x%x) %.0f units ahead of slot %u's body at %.0f %.0f %.0f heading %.2f: "
                  "now at %.0f %.0f %.0f; held there %u frames",
            p.chara, static_cast<unsigned long long>(a), guest::rd<uint16_t>(a + L::kPlayerActorId), kPlaceAhead, p.slot, at[0], at[1], at[2], h,
            now[0], now[1], now[2], kPlaceHoldFrames);
    return true;
}

void run_put_aside(::Ctx* c, const Gift& g) {
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    container::Slice box;
    std::vector<proto::BagSlot> slots;
    if (root && container::world_slice(c, g_base, L::kGetItemsBox[g.slot], 0, false, &box)) slots = container::read(box);
    const auto free = std::find_if(slots.begin(), slots.end(), [](const proto::BagSlot& s) { return !(s.item & 0x1fffu); });
    if (free == slots.end()) {
        NXLOG_I(kTag, "actions: put aside: item 0x%x x%u has no free place in list %u (%zu places)", g.item, g.count, g.slot, slots.size());
        return;
    }
    free->item = g.item;
    free->count = g.count;
    container::write(box, slots);
    guest::wr<uint32_t>(root + L::kGetItemsFlags, guest::rd<uint32_t>(root + L::kGetItemsFlags) | 0x10u | 0x40u << g.slot);
    NXLOG_I(kTag, "actions: put aside: item 0x%x x%u is in list %u, place %td", g.item, g.count, g.slot, free - slots.begin());
}

uint8_t bag_cap(::Ctx* c) {
    const uint32_t m = L::kMaxStack ? static_cast<uint32_t>(guest::call(c, g_base + L::kMaxStack, 0) & 0xffffu) : 0u;
    return m && m <= 255u ? static_cast<uint8_t>(m) : bag::kDefaultMaxStack;
}

size_t bag_usable(::Ctx* c) {
    const uint32_t u = L::kBagCapacity ? static_cast<uint32_t>(guest::call(c, g_base + L::kBagCapacity, 0) & 0xffu) : 0u;
    return u ? std::min<size_t>(u, L::kBagSlots) : L::kBagSlots;
}

void run_gift(::Ctx* c, const Gift& g) {
    if (g.aside) return run_put_aside(c, g);
    if (!g_bags[g.slot]) {
        NXLOG_I(kTag, "actions: operator gift of item 0x%x x%u to slot %u: no player with a bag there", g.item, g.count, g.slot);
        return;
    }
    bag::Contents b = *g_bags[g.slot];
    const uint8_t cap = bag_cap(c);
    const size_t limit = std::min(bag_usable(c), b.slots.size());
    uint32_t rem = g.count;
    int first_at = -1;
    for (size_t i = 0; rem && i < limit; ++i) {
        if ((b.slots[i].item & 0x7fffffffu) != (g.item & 0x7fffffffu) || !b.slots[i].count || b.slots[i].count >= cap) continue;
        const uint32_t add = std::min<uint32_t>(rem, cap - b.slots[i].count);
        b.slots[i].count = static_cast<uint8_t>(b.slots[i].count + add);
        rem -= add;
        if (first_at < 0) first_at = static_cast<int>(i);
    }
    for (size_t i = 0; rem && i < limit; ++i) {
        if (b.slots[i].count) continue;
        const uint32_t add = std::min<uint32_t>(rem, cap);
        b.slots[i].item = (b.slots[i].item & 0x80000000u) | g.item;
        b.slots[i].count = static_cast<uint8_t>(add);
        rem -= add;
        if (first_at < 0) first_at = static_cast<int>(i);
    }
    if (first_at < 0) {
        NXLOG_I(kTag, "actions: operator gift of item 0x%x x%u to %s: its bag is full (%zu unlocked slots)", g.item, g.count, who(g.slot).c_str(), limit);
        return;
    }
    const uint32_t given = g.count - rem;
    NXLOG_I(kTag, "actions: operator gift: item 0x%x x%u of %u into %s's bag starting at slot %d (cap %u, %zu unlocked)", g.item, given, g.count,
            who(g.slot).c_str(), first_at, unsigned(cap), limit);
    g_bags[g.slot] = b;
    emit_bag(g.slot, b, "operator gift");
    log_bag_kinds(c, g.slot, b);   // what the gift places (a part's id for the rig's placepart)
}

// The seat's player is gone: its bag goes to the players who are away.
void park(unsigned slot) {
    if (g_bags[slot]) shared_bags::park(g_uuid[slot], *g_bags[slot]);
    g_bags[slot].reset();
    g_uuid[slot].clear();
    g_starter_wait_ns[slot] = 0;
    g_normalized[slot] = false;
}

}  // namespace

void give(unsigned slot, uint32_t item, uint8_t count) {
    if (slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_gifts_in.push_back({slot, item, count});
}

void put_aside(unsigned list, uint32_t item, uint8_t count) {
    if (list >= std::size(L::kGetItemsBox)) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_gifts_in.push_back({list, item, count, true});
}

void edit_cell(int x, int y, int z, uint16_t block) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_edits_in.push_back({x, y, z, block});
}

void place_resident(uint32_t chara, unsigned slot, float heading) {
    if (slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_places_in.push_back({chara, slot, heading});
}

uint32_t record_version(unsigned slot) { return slot < players::kSlots ? g_version[slot].load(std::memory_order_relaxed) : 0; }

bool act(::Ctx* c, unsigned slot, unsigned into, const char* what, const std::function<void()>& fn, std::string* why) {
    (void)c;
    if (g_acting) {
        fn();
        return true;
    }
    if (slot >= players::kSlots || !g_bags[slot]) {
        *why = "the player has no bag here (not seated or its record not loaded)";
        return false;
    }
    acting::Scope s;
    if (!acting::enter(g_base, slot, *g_bags[slot], &s, why, into)) return false;
    g_acting = true;
    fn();
    g_acting = false;
    bag::Contents after;
    acting::leave(g_base, s, &after);
    if (after.money == g_bags[slot]->money && after.slots == g_bags[slot]->slots) return true;
    NXLOG_I(kTag, "actions: %s in %s's scope (body 0x%llx in PM slot %u) changed its bag: %s", what, who(slot).c_str(),
            static_cast<unsigned long long>(s.body), into, bag_diff(*g_bags[slot], after).c_str());
    g_bags[slot] = after;
    emit_bag(slot, after, what);
    return true;
}

void start(uint64_t base) {
    g_base = base;
    NXLOG_I(kTag, "actions: up (intents run in the acting scope; ground items read every %d frames)", kItemFrames);
}

void stop() {
    std::lock_guard<std::mutex> lk(g_mu);
    NXLOG_I(kTag, "actions: stop: %llu intents run, %llu refused", static_cast<unsigned long long>(g_intents),
            static_cast<unsigned long long>(g_refused));
    for (const auto& q : g_in)
        if (q.in.type == proto::IntentType::StoryNotice)
            NXLOG_W(kTag, "story trace slot=%u seq=%u drop queue reset", q.slot, q.in.seq);
    g_in.clear();
    g_out = Out{};
    g_out_any = false;
    g_items_alive = {};
    g_item_rest.clear();
    g_items_ready = false;
    g_starter_wait_ns = {};
    g_normalized = {};
    g_base = 0;
}

void seat(unsigned pm_slot, const std::string& uuid, const std::string& who_, bool has_bag, const bag::Contents& b) {
    if (pm_slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_seat_in[pm_slot] = {uuid, who_, true, has_bag, b};
    g_unseat_in[pm_slot] = false;
}

void unseat(unsigned pm_slot) {
    if (pm_slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_unseat_in[pm_slot] = true;
    std::erase_if(g_in, [&](const Queued& q) {
        if (q.slot == pm_slot && q.in.type == proto::IntentType::StoryNotice)
            NXLOG_W(kTag, "story trace slot=%u seq=%u drop unseated", q.slot, q.in.seq);
        return q.slot == pm_slot;
    });   // never run for the next player in this slot
    g_seat_in[pm_slot].pending = false;
}

void push(unsigned pm_slot, const proto::Intent& in) {
    if (pm_slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_in.push_back({pm_slot, in});
}

bool take(Out* out) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_out_any) return false;
    *out = std::move(g_out);
    g_out = Out{};
    g_out_any = false;
    return true;
}

std::vector<proto::EntitySpawn> current_items(uint64_t& revision) {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<proto::EntitySpawn> v;
    revision = g_items_alive.revision;
    for (const auto& [k, g] : g_items_alive.items) v.push_back(item_spawn(g, false));
    return v;
}

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base) return;
    std::deque<Queued> work;
    std::vector<CellEdit> edits;
    std::vector<Placement> places;
    std::vector<Gift> gifts;
    std::array<Seat, players::kSlots> seats{};
    std::array<bool, players::kSlots> unseats{};
    {
        std::lock_guard<std::mutex> lk(g_mu);
        seats = g_seat_in;
        unseats = g_unseat_in;
        for (Seat& s : g_seat_in) s.pending = false;
        g_unseat_in = {};
        if (stage_up) {
            work.swap(g_in);
            edits.swap(g_edits_in);
            places.swap(g_places_in);
            gifts.swap(g_gifts_in);
        } else {   // a menu request is answered at once: its screen is closing, and it must not run in the next area
            for (const Queued& q : g_in)
                if (menu_ops::handles(q.in.type) || q.in.type == proto::IntentType::StoryNotice) work.push_back(q);
            // A hit on a tree or a find of the area just left is over: the next area can have one at the same cell or row.
            std::erase_if(g_in, [](const Queued& q) {
                return menu_ops::handles(q.in.type) || q.in.type == proto::IntentType::TreeHit || q.in.type == proto::IntentType::DailyFind ||
                       q.in.type == proto::IntentType::StoryNotice;
            });
        }
    }
    for (unsigned i = 0; i < players::kSlots; ++i) {
        if (unseats[i]) {
            NXLOG_I(kTag, "actions: %s unseated: its bag stays counted with the players who are away (%s)", who(i).c_str(),
                    g_bags[i] ? bag_line(*g_bags[i]).c_str() : "none");
            park(i);
        }
        if (!seats[i].pending) continue;
        if (g_uuid[i] != seats[i].uuid) park(i);   // the slot went to another player between two game frames
        g_uuid[i] = seats[i].uuid;
        g_who[i] = seats[i].who;
        g_normalized[i] = g_told_full[i] = false;
        if (!g_bags[i]) g_bags[i] = shared_bags::claim(seats[i].uuid);
        if (g_bags[i]) {
            g_starter_wait_ns[i] = 0;
            const bool same = seats[i].has_bag && g_bags[i]->money == seats[i].bag.money && g_bags[i]->slots == seats[i].bag.slots;
            NXLOG_I(kTag, "actions: %s seated with the bag kept here (%s)%s", who(i).c_str(), bag_line(*g_bags[i]).c_str(),
                    same ? "" : ": newer than its record");
            if (!same) emit_bag(i, *g_bags[i], "the bag kept while away");
        } else if (seats[i].has_bag) {
            g_starter_wait_ns[i] = 0;
            g_bags[i] = seats[i].bag;
            NXLOG_I(kTag, "actions: %s seated with the bag of its record (%s)", who(i).c_str(), bag_line(seats[i].bag).c_str());
        } else {
            bag::Contents starter;
            if (stage_up && bag::read(g_base, &starter)) {
                g_starter_wait_ns[i] = 0;
                g_bags[i] = starter;
                NXLOG_I(kTag, "actions: %s has no bag record yet: it starts with a copy of the world's own bag (%s)", who(i).c_str(),
                        bag_line(starter).c_str());
                emit_bag(i, starter, "starter bag (a copy of the world's own)");
            } else {   // stage or save root is not up yet: keep waiting, warn every 30 s
                const uint64_t now = qpc::now_ns();
                if (!g_starter_wait_ns[i]) {
                    g_starter_wait_ns[i] = now;
                    NXLOG_I(kTag, "actions: %s waits for the stage and save before reading its starter bag", who(i).c_str());
                } else if (now - g_starter_wait_ns[i] >= kStarterWaitNs) {
                    g_starter_wait_ns[i] = now;
                    NXLOG_W(kTag, "actions: %s still waits for its starter bag (%s)", who(i).c_str(),
                            stage_up ? "save root unreadable" : "stage not up");
                }
                std::lock_guard<std::mutex> lk(g_mu);
                if (!g_seat_in[i].pending && !g_unseat_in[i]) g_seat_in[i] = seats[i];
                continue;
            }
        }
        log_bag_kinds(c, i, *g_bags[i]);
    }
    if (!stage_up) {
        for (const Queued& q : work) menu_ops::refuse(c, g_base, q.slot, q.in, "no area is loaded");
        if (g_items_ready) {
            std::lock_guard<std::mutex> lk(g_mu);
            g_items_ready = false;
            g_items_alive.items.clear();
            g_item_rest.clear();
            g_out.items.clear();
        }
        return;
    }
    if (!g_items_ready) poll_items();
    for (unsigned i = 0; i < players::kSlots; ++i) {
        if (!g_bags[i] || g_normalized[i] || talks::running(i)) continue;   // a talk's bag is in use, as at the seat
        g_normalized[i] = true;
        const uint8_t cap = bag_cap(c);
        const size_t usable = bag_usable(c);
        const bag::NormalizeStats st = bag::normalize_stacks(&g_bags[i]->slots, cap, usable);
        const bool told = std::exchange(g_told_full[i], st.still_over != 0);
        if (!st.split || (told && !st.spilled)) continue;
        NXLOG_W(kTag, "actions: %s: %zu bag stack(s) above %u: moved %zu item(s) within %zu unlocked slots%s", who(i).c_str(), st.split,
                unsigned(cap), st.spilled, usable,
                st.still_over ? (" (" + std::to_string(st.still_over) + " stack(s) / " + std::to_string(st.kept_over) +
                                 " item(s) kept over cap: no unlocked slot is free. Each slot the player frees takes a stack of them at once)").c_str()
                              : "");
        if (st.spilled) emit_bag(i, *g_bags[i], "normalized oversized stacks");
    }
    ++g_frames;
    for (const Queued& q : work) {
        trace::command(q.slot, "execute", q.in);
        run(c, q);
        trace::command(q.slot, "returned", q.in);
    }
    for (const CellEdit& e : edits) run_edit(c, e);
    for (const Gift& g : gifts) run_gift(c, g);
    for (const Placement& p : places) {
        for (auto it = g_held.begin(); it != g_held.end();) it = it->chara == p.chara ? g_held.erase(it) : it + 1;
        if (run_place(c, p)) g_held.push_back(p);
    }
    for (auto it = g_held.begin(); it != g_held.end();) {
        // A talk's resident walks off while the player turns and presses (P5a: A ~4.5 s after the placement): it stays put a while.
        if (++it->frames >= kPlaceHoldFrames || !run_place(c, *it)) {
            if (it->frames >= kPlaceHoldFrames) NXLOG_I(kTag, "actions: resident %u is no longer held in front of slot %u", it->chara, it->slot);
            it = g_held.erase(it);
        } else ++it;
    }
    if (g_frames % kItemFrames == 0) poll_items();
}

void poll_items_now() {
    if (g_base) poll_items();
}

bool bag_of(unsigned slot, bag::Contents* out) {
    if (slot >= players::kSlots || !g_bags[slot]) return false;
    *out = *g_bags[slot];
    return true;
}

int seat_of(const std::string& uuid) {
    for (unsigned i = 0; i < players::kSlots; ++i)
        if (g_bags[i] && g_uuid[i] == uuid) return static_cast<int>(i);
    return -1;
}

bool commit_bag(unsigned slot, const bag::Contents& b, const char* why, const std::string& carried) {
    if (slot >= players::kSlots || !g_bags[slot]) return false;
    *g_bags[slot] = b;
    emit_bag(slot, b, why ? why : "server commit", carried);
    return true;
}

void commit_away(const std::string& uuid, const bag::Contents& b, const char* why) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.away.push_back({uuid, b, why});
    g_out_any = true;
}

void mark_save(uint32_t save) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.saves.push_back({save, g_out.bags.size(), g_out.away.size()});
    g_out_any = true;
}

std::string who_in(unsigned slot) { return who(slot); }

}  // namespace nxrt::games::pkp::world::server::actions
