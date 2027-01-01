// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: what the creatures offer at their stands, to the players (pkp_world_stand_sync.h).
#include "world/server/pkp_world_stand_sync.h"

#include <array>
#include <iterator>
#include <map>
#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/server/pkp_world_tunnel.h"
#include "world/shared/pkp_world_residents.h"
#include "world/shared/pkp_world_stands.h"

namespace nxrt::games::pkp::world::server::stand_sync {
namespace {

namespace L = layout;
using proto::kTag;
using Open = std::map<uint16_t, stands::Record>;   // creature number -> its record, creatures at a stand only

uint64_t g_base = 0;
// Game thread.
bool g_was_active = false;
Open g_sent;

// What decides whether a creature with the trade specialty opens its stand, as the game has it now (#1531). Only for the log.
struct Trader {
    uint16_t id = 0, activity = 0;
    uint8_t mode = 0;
    int step = -1;   // of the shop activity and of the way into the building; others change it all the time
    bool read = false, may_sell = false, waits = false, open = false, event_skip = false;
    uint16_t job = 0;
    uint8_t job_mode = 0, hold = 0, skip_search = 0;
    std::array<bool, std::size(L::kMaySellInside)> may_sell_inside{};   // without the game's questions about the room
    std::array<uint8_t, 2> rooms{};                                     // found by its search
    uint8_t sold_out = 0, count = 0, stopped = 0;
    uint32_t room = 0;
    uint8_t room_kind = 0, want = 0, want2 = 0;
    bool operator==(const Trader&) const = default;
};
std::map<uint32_t, Trader> g_traders;   // game thread; chara -> how it was at the last look
double g_next_look = 0;
uint32_t g_trader_lines = 0, g_trader_left_out = 0;
constexpr uint32_t kTraderLines = 300;   // changes per area; after them every 50th. The 30 s report always writes every trader

std::mutex g_mu;
std::array<bool, L::kPartySlotLists> g_snapshot{};
std::vector<Outgoing> g_out;

proto::GameEvent event_of(uint16_t id, const stands::Record& r) { return {L::kGameEventStand, id, 1, stands::bytes(r)}; }

// Creature 0 is none: everything the players were told so far is over.
proto::GameEvent forget() { return event_of(0, {}); }

void log(::Ctx* c, uint16_t id, const stands::Record& r) {
    uint16_t owner = 0;
    const int n = stands::laid_out(c, g_base, r, &owner);
    NXLOG_I(kTag, "stand: creature 0x%x, %s; here %d goods laid out for creature 0x%x; %s", id, stands::text(r).c_str(), n, owner,
            residents::worn_text(g_base, residents::actor_by_id(g_base, id)).c_str());
}

// The event's answer that keeps traders from looking for the Pokemon Center: 0 also when the game has no event manager yet.
bool event_skips_search(::Ctx* c) {
    const uint64_t manager = L::kCampaignSkipCenterSearch ? guest::deref(g_base + L::kCampaignManager) : 0;
    return manager && (guest::call_n<1>(c, g_base + L::kCampaignSkipCenterSearch, {manager}, guest::scratch(c, 0x400)) & 1);
}

Trader trader_of(::Ctx* c, uint64_t root, uint32_t chara, uint16_t id, uint64_t actor) {
    Trader t;
    t.id = id;
    const uint64_t ai = root + L::kAiState + chara * L::kAiStateSize;
    if (guest::ok(ai, L::kAiStateSize)) {
        t.activity = guest::rd<uint16_t>(ai + L::kAiStateKind);
        t.mode = guest::rd<uint8_t>(ai + L::kAiStateMode);
    }
    const uint64_t who = actor + L::kPlayerActorId;
    const uint64_t sp = guest::scratch(c, 0x400);
    t.may_sell = guest::call_n<4>(c, g_base + L::kMaySell, {who, 0, 1, 0}, sp) & 1;
    for (size_t i = 0; i < t.may_sell_inside.size(); ++i)
        t.may_sell_inside[i] = guest::call_n<4>(c, g_base + L::kMaySell, {who, 0, 0, L::kMaySellInside[i]}, sp) & 1;
    float wait = 0;
    t.waits = guest::read(actor + L::kStandPart + L::kStandWait, wait) && wait > 0;
    const uint64_t trade = root + L::kTrades + chara * L::kTradeSize;
    if (guest::ok(trade, L::kTradeSize)) {
        t.sold_out = guest::rd<uint8_t>(trade + L::kTradeSoldOut);
        t.count = guest::rd<uint8_t>(trade + L::kTradeCount2);
        t.stopped = guest::rd<uint8_t>(trade + L::kTradeStopped);
    }
    const uint64_t plan = root + L::kRoomPlan + chara * L::kRoomPlanSize;
    if (guest::ok(plan, L::kRoomPlanSize)) {
        t.room = guest::rd<uint32_t>(plan + L::kRoomPlanRoom);
        t.room_kind = guest::rd<uint8_t>(plan + L::kRoomPlanKind);
        t.want = guest::rd<uint8_t>(plan + L::kRoomPlanWant);
        t.want2 = guest::rd<uint8_t>(plan + L::kRoomPlanWant2);
    }
    const uint64_t state = guest::deref(actor + L::kFollowerAi), control = state + L::kActivityControl;
    if (!guest::ok(state, L::kActivityStep + 2) || guest::rd<uint64_t>(control + L::kControlOwner) != state) return t;
    t.read = true;
    const bool shop = t.activity == L::kActivityShop || t.activity == L::kActivityEnter;
    if (shop) t.step = guest::rd<uint16_t>(state + L::kActivityStep);
    t.hold = guest::rd<uint8_t>(state + L::kActivityHold);
    t.job = guest::rd<uint16_t>(control + L::kControlJob);
    t.job_mode = guest::rd<uint8_t>(control + L::kControlJobMode);
    if (shop) {   // other activities keep other things there
        t.skip_search = guest::rd<uint8_t>(control + L::kControlSkipSearch);
        for (size_t i = 0; i < t.rooms.size(); ++i) t.rooms[i] = guest::rd<uint8_t>(control + L::kControlRooms + i);
    }
    return t;
}

// One line per trader and change, and always with the 30 s report. The stamp may run on its own, so it alone is no change.
void log_trader(uint32_t chara, const Trader& t, uint32_t stamp, bool report) {
    const auto it = g_traders.find(chara);
    const bool fresh = it == g_traders.end();
    if (!fresh && !report && it->second == t) return;
    g_traders[chara] = t;
    if (!fresh && !report && ++g_trader_lines > kTraderLines && g_trader_lines % 50) {
        ++g_trader_left_out;
        return;
    }
    NXLOG_I(kTag, "stand: trader %u actor 0x%x: activity 0x%x step %d mode %u, open %d, state read %d, job %u (%u), may sell %d, inside %d/%d, "
                  "waits %d, hold %u, trade sold out %u count %u stamp 0x%x stopped %u, room %u kind %u wants %u/%u, search skipped %u found %u/%u, "
                  "event skips Center search %d (%u changes not logged)",
            chara, unsigned(t.id), unsigned(t.activity), t.step, unsigned(t.mode), int(t.open), int(t.read), unsigned(t.job), unsigned(t.job_mode),
            int(t.may_sell), int(t.may_sell_inside[0]), int(t.may_sell_inside[1]), int(t.waits), unsigned(t.hold), unsigned(t.sold_out),
            unsigned(t.count), stamp, unsigned(t.stopped), t.room, unsigned(t.room_kind), unsigned(t.want), unsigned(t.want2),
            unsigned(t.skip_search), unsigned(t.rooms[0]), unsigned(t.rooms[1]), int(t.event_skip), g_trader_left_out);
}

}  // namespace

void start(uint64_t base) { g_base = base; }

void stop() {
    g_base = 0;
    g_was_active = false;
    g_sent.clear();
    g_traders.clear();
    g_next_look = 0;
    g_trader_lines = g_trader_left_out = 0;
    std::lock_guard<std::mutex> lk(g_mu);
    g_snapshot.fill(false);
    g_out.clear();
}

void request_snapshot(unsigned slot) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (slot < g_snapshot.size()) g_snapshot[slot] = true;
}

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base) return;
    if (!stage_up || !tunnel::active()) {
        g_was_active = false;
        return;
    }
    std::map<uint32_t, uint16_t> creatures;
    if (!residents::present(g_base, &creatures)) return;
    const bool first = !g_was_active;   // the area's first frame that has its creatures
    g_was_active = true;
    // A specialty does not mean the creature is free. Observe the game's answer alongside the stands it actually opened.
    static double next_report = 0;
    const double now_s = qpc::seconds();
    const bool report = L::kActorHasSpecialty && (first || now_s >= next_report);
    if (first) {   // another area, other creatures
        g_traders.clear();
        g_trader_lines = g_trader_left_out = 0;
    }
    const bool look = L::kActorHasSpecialty && (report || now_s >= g_next_look);   // once a second: which step a trader is stuck at
    if (look) g_next_look = now_s + 1.0;
    const uint64_t root = look ? guest::deref(g_base + L::kSaveRoot) : 0;
    const bool event_skip = look && event_skips_search(c);
    unsigned traders = 0;
    Open now;
    for (const auto& [chara, id] : creatures) {
        const uint64_t actor = residents::actor_by_id(g_base, id);
        const stands::Record r = stands::read(g_base, actor);
        if (r.open) now[id] = r;
        if (!look || !actor || chara >= L::kCharaCount) continue;
        if (!(guest::call_n<2>(c, g_base + L::kActorHasSpecialty, {actor + L::kPlayerActorId, L::kTradeSpecialty}, guest::scratch(c, 0x400)) & 1)) continue;
        ++traders;
        if (!root) continue;
        Trader t = trader_of(c, root, chara, id, actor);
        t.open = r.open;
        t.event_skip = event_skip;
        uint32_t stamp = 0;
        guest::read(root + L::kTrades + chara * L::kTradeSize + L::kTradeStamp, stamp);
        log_trader(chara, t, stamp, report);
    }
    if (report) {
        next_report = now_s + 30.0;
        NXLOG_I(kTag, "stand: %u of %zu residents have the trade specialty, %zu stands open", traders, creatures.size(), now.size());
    }
    std::lock_guard<std::mutex> lk(g_mu);
    if (first) {   // another area, other creatures
        g_out.clear();
        g_out.push_back({-1, forget()});
        g_sent.clear();
    }
    for (const auto& [id, was] : g_sent) {
        if (now.count(id)) continue;
        stands::Record r = was;
        r.open = false;
        log(c, id, r);
        g_out.push_back({-1, event_of(id, r)});
    }
    for (const auto& [id, r] : now) {
        const auto it = g_sent.find(id);
        if (it != g_sent.end() && it->second == r) continue;
        log(c, id, r);
        g_out.push_back({-1, event_of(id, r)});
    }
    for (unsigned to = 0; to < g_snapshot.size(); ++to) {
        if (!g_snapshot[to]) continue;
        g_out.push_back({static_cast<int>(to), forget()});
        for (const auto& [id, r] : now) g_out.push_back({static_cast<int>(to), event_of(id, r)});
        NXLOG_I(kTag, "stand: %zu open stands to slot %u", now.size(), to);
    }
    g_snapshot.fill(false);
    g_sent = std::move(now);
}

std::vector<Outgoing> take() {
    std::vector<Outgoing> r;
    std::lock_guard<std::mutex> lk(g_mu);
    r.swap(g_out);
    return r;
}

}  // namespace nxrt::games::pkp::world::server::stand_sync
