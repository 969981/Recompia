// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the area move on the server's own game (pkp_world_travel.h), and saves made on a Dream Island.
#include "world/server/pkp_world_travel.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <deque>
#include <mutex>

#include "core/pkp_game_version.h"
#include "core/pkp_guest.h"
#include "core/pkp_hook_set.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_follower_carry.h"
#include "world/server/pkp_world_regions.h"
#include "world/server/pkp_world_strength.h"
#include "world/server/pkp_world_talks.h"
#include "world/server/pkp_world_tunnel.h"
#include "world/shared/pkp_world_dream.h"
#include "world/shared/pkp_world_dream_vote.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::travel {
namespace {

using proto::kTag;
namespace L = layout;

uint64_t g_base = 0;

constexpr double kSpotSeconds = 5.0;           // after an arrival: the look at the spot the game remembers for it
constexpr double kIslandSeconds = 60.0;        // the area is up -> the island's own steps are over
constexpr double kSameRequestSeconds = 10.0;   // an event that files the same move every frame asks once

std::mutex g_mu;
// shared (g_mu)
bool g_begin_new = false, g_begin_map = false, g_begin_has_dream = false;
uint32_t g_begin_id = 0;
trip::Move g_begin_move;
dream::State g_begin_dream;
std::deque<Report> g_reports;
std::vector<trip::Move> g_requests;
std::vector<DreamRequest> g_dream_requests;
// game thread
enum class Phase : uint8_t { Idle, Waiting, Filed, Moving } g_phase = Phase::Idle;
uint32_t g_id = 0, g_loads = 0;
trip::Move g_move;
bool g_has_dream = false, g_dream_applied = false, g_have_prev_dream = false;
dream::State g_dream, g_prev_dream;
std::string g_last_request;
bool g_map = false, g_packed = false;   // the followers were noted for this move
double g_since = 0, g_filed_s = 0, g_log_s = 0, g_last_request_s = -1e9;
// The trip to a Dream Island. The game's own steps say how it ended: 22 and later the player stands on the island, 17 to 20 there was no place to
// land and it wants to go home.
bool g_to_island = false, g_island_up = false, g_island_failed = false;
double g_settled_s = 0;                    // the area is up, the island's steps are not over
std::atomic<uint8_t> g_dream_home{0};      // the area the group left for the island it is on, 0: it is on none
double g_arrived_s = 0;   // the arrival whose spot is still to be looked at, 0: none
uint32_t g_arrived_id = 0;
std::string g_wait;

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

void report(Report::Kind kind, const std::string& why = {}) {
    Report r;
    r.kind = kind;
    r.id = g_id;
    r.move = g_move;
    r.stage = trip::stage(g_base);
    r.why = why;
    r.seconds = now_s() - g_since;
    r.island_failed = kind == Report::Arrived && g_island_failed;
    std::lock_guard<std::mutex> lk(g_mu);
    g_reports.push_back(std::move(r));
}

void on_own_move(const trip::Move& m, bool) {
    const double t = now_s();
    if (g_phase == Phase::Moving && g_to_island) {   // the game's own way home when nobody could land: the server takes everyone
        g_island_failed = true;
        NXLOG_W(kTag, "server travel %u: the game wants to leave the island at once (%s): the trip counts as failed", g_id, trip::describe(m).c_str());
        return;
    }
    if (g_phase != Phase::Idle || (t - g_last_request_s < kSameRequestSeconds && trip::describe(m) == g_last_request)) return;
    g_last_request = trip::describe(m);
    g_last_request_s = t;
    std::lock_guard<std::mutex> lk(g_mu);
    g_requests.push_back(m);
}

// Online, a departure out of a talk (a search that goes on in another area) starts the event in which the game's session votes. This session has
// no members to vote, so that event never ends in a trip. The move behind it is asked for everybody instead, as the client's map does it.
// The game's leaving scene, which follows a vote, is not played: it ends in a black picture, and this trip can still be refused.
// The game's other departures file their move themselves and come to on_own_move.
int on_depart_event(::Ctx* c, uint64_t, void*) {
    if (!g_base || (static_cast<uint32_t>(c->x[1]) & 0xffff) != L::kDepartOnline) return 0;
    const auto slot = static_cast<uint32_t>(c->x[0]);
    const auto to = static_cast<uint8_t>(c->x[3]);
    const int here = trip::stage(g_base);
    // The free-build town and the Dream Island share one number: from the island the town is another area.
    if (!to || to > trip::kMaxStage || (to == here && !(to == L::kStageDreamOffline && dream::active(g_base)))) {
        NXLOG_W(kTag, "server travel: a talk of slot %u wants to leave area %d for area %u: left to the game", slot, here, to);
        return 0;
    }
    trip::Move m;
    m.stage = to;
    m.w[0] = trip::map_flag(c, g_base, to);
    m.w[1] = 1;   // as the departure's own filing
    NXLOG_I(kTag, "server travel: a talk of slot %u leaves area %d for area %u: asked for everybody, without the game's vote", slot, here, to);
    on_own_move(m, false);
    return 1;
}

void dream_request(DreamRequest r) {
    for (unsigned i = 0; i < players::kSlots; ++i)
        if (talks::running(i)) r.slot = static_cast<uint8_t>(i);
    std::lock_guard<std::mutex> lk(g_mu);
    g_dream_requests.push_back(r);
}
void on_dream_enter(uint32_t seed, uint16_t theme, uint8_t themed, uint16_t param, float scale) {
    DreamRequest r;
    r.enter = true;
    r.dream.seed = seed;
    r.dream.theme = theme;
    r.dream.themed = themed;
    r.dream.param = param;
    r.dream.scale = scale;
    dream_request(r);
}
void on_dream_leave() { dream_request({}); }

// 3.0.0 remembers where a player arrives and measures the creatures' distance from there until the own player is warped or an event ends.
// Whether either happens for the server's own body is not known: this line says so for every arrival. Reads only.
void log_arrival_spot(double t) {
    if constexpr (kGameBuild >= 300) {
        const uint64_t gm = trip::game_state(g_base);
        if (!gm || !guest::ok(gm + L::kStateArrivalSet, 1) || !guest::ok(gm + L::kStateArrivalSpot, 16)) {
            NXLOG_W(kTag, "server travel %u: arrival spot: the game state cannot be read", g_arrived_id);
            return;
        }
        const unsigned set = guest::rd<uint8_t>(gm + L::kStateArrivalSet);
        float spot[3] = {}, own[4] = {};
        for (int i = 0; i < 3; ++i) spot[i] = guest::rd<float>(gm + L::kStateArrivalSpot + 4 * i);
        if (!players::position(players::in_slot(g_base, 0), own)) {
            NXLOG_W(kTag, "server travel %u: arrival spot, %.1f s after the arrival in stage %d: remembered %s (%.1f, %.1f, %.1f), the server has no body",
                    g_arrived_id, t - g_arrived_s, trip::stage(g_base), set ? "yes" : "no", spot[0], spot[1], spot[2]);
            return;
        }
        const float dx = own[0] - spot[0], dy = own[1] - spot[1], dz = own[2] - spot[2];
        NXLOG_I(kTag, "server travel %u: arrival spot, %.1f s after the arrival in stage %d: still remembered %s (%u), spot (%.1f, %.1f, %.1f), "
                "the server's body (%.1f, %.1f, %.1f), %.1f apart; creatures are measured from %s",
                g_arrived_id, t - g_arrived_s, trip::stage(g_base), set ? "yes" : "no", set, spot[0], spot[1], spot[2], own[0], own[1], own[2],
                std::sqrt(dx * dx + dy * dy + dz * dz), set ? "the spot" : "the body");
    }
}

// The game writes the present area as the return area when an arrival fails, and the island is no place to return to. The area the group left stays.
void keep_dream_home() {
    const uint8_t home = g_dream_home.load(std::memory_order_relaxed);
    if (!home || !dream::active(g_base)) return;
    const int now = dream::raw_return_stage(g_base);
    if (now < 0 || now == home) return;
    dream::write_return_stage(g_base, home);
    NXLOG_W(kTag, "server dream: the return area became %d (island step %d): set back to %u, the area the group left", now,
            static_cast<int>(dream::phase(g_base)), home);
}

void watch_island() {
    const uint32_t p = dream::phase(g_base);
    static uint32_t last = UINT32_MAX;
    if (p != last) NXLOG_I(kTag, "server dream: the island's step is %d (was %d)", static_cast<int>(p), static_cast<int>(last));
    last = p;
    if (g_phase != Phase::Moving || !g_to_island) return;
    if (p >= L::kDreamLandFailFirst && p <= L::kDreamLandFailLast) g_island_failed = true;
    if (p >= L::kDreamLanded && p <= L::kDreamEnterLast) g_island_up = true;
}

// True once it is known whether the group can stand on the island.
bool island_settled(double t) {
    if (!g_to_island) return true;
    if (!g_settled_s) g_settled_s = t;
    const uint32_t p = dream::phase(g_base);
    const bool busy = p >= 1 && p <= L::kDreamEnterLast && !g_island_up;
    if (busy && t - g_settled_s <= kIslandSeconds) return false;
    if (busy) g_island_failed = true;
    if (g_island_failed)
        NXLOG_W(kTag, "server travel %u: nobody can land on this island (step %d, %.1f s after the area came up): everyone goes back to area %u", g_id,
                static_cast<int>(p), t - g_settled_s, g_dream_home.load());
    else if (!g_island_up)
        NXLOG_W(kTag, "server travel %u: the island's steps were not seen (step %d now): taken as a normal arrival", g_id, static_cast<int>(p));
    return true;
}

// What of the old area still stands in the way; empty: the move can be filed.
std::string in_the_way(bool up) {
    std::string why;
    if (!up) return "the area is not up";
    if (!trip::idle(g_base, &why)) return why;
    if (trip::scene_running(g_base)) return "a talk or event is running on the server";
    for (unsigned slot = 0; slot < players::kSlots; ++slot)
        if (strength::fenced(slot) && !strength::quarantined(slot)) return "the player in slot " + std::to_string(slot) + " carries an object";
    return {};
}

void refuse(const std::string& why) {
    NXLOG_W(kTag, "server travel %u: not filed: %s", g_id, why.c_str());
    if (g_dream_applied && g_have_prev_dream) dream::apply_memory(g_base, g_prev_dream, "server travel undo");
    g_dream_applied = g_have_prev_dream = false;
    tunnel::set_travel(false);
    follower_carry::stayed();
    g_phase = Phase::Idle;
    report(Report::Refused, why);
}

void wait_to_file(::Ctx* c, bool up, double t) {
    std::string why = in_the_way(up);
    if (why.empty() && tunnel::active()) {   // a native host cannot make the plain move: its session ends first and comes back over there
        if (!g_packed) follower_carry::pack(c);
        g_packed = true;
        tunnel::set_travel(true);
        why = "the host session is closing";
    }
    if (!why.empty()) {
        if (why != g_wait) NXLOG_I(kTag, "server travel %u: waits to file (%.2f s in): %s", g_id, t - g_since, why.c_str());
        g_wait = why;
        if (t - g_since > kFileWaitSeconds) refuse(why);
        return;
    }
    if (g_map && g_move.filer == trip::Filer::ByStage) g_move.w[0] = trip::map_flag(c, g_base, g_move.stage);
    g_dream_applied = g_have_prev_dream = false;
    if (g_has_dream && trip::dream_mark(g_move)) {
        if (!g_dream.seed) return refuse("Dream Island seed cannot be 0");
        if (g_dream.theme != 0) {
            const uint8_t idx = dream::resolve_theme(c, g_base, g_dream.theme);
            NXLOG_I(kTag, "server travel %u: dream theme %u resolved to index %u", g_id, g_dream.theme, idx);
            if (idx == 0) return refuse("that Dream Island theme is not unlocked on this server yet");
        } else {
            g_dream.themed = 0;
        }
        g_have_prev_dream = dream::read_memory(g_base, &g_prev_dream);
        g_dream_applied = dream::apply_memory(g_base, g_dream, "server travel");
    }
    g_loads = trip::area_loads();
    // A return home ends with an event about that home. Nobody is here to close its window, and the story and every talk would wait for it:
    // the server's own body takes the area's entrance. The players' games still get the move as it was asked.
    trip::Move own = g_move;
    if (own.filer == trip::Filer::ByStage) own.w[1] = 0;
    if (!trip::file(c, g_base, &own, &why)) return refuse(why);
    g_move.stage = own.stage;
    g_filed_s = g_log_s = t;
    g_phase = Phase::Filed;
}

void follow_move(bool up, double t) {
    const bool loading = trip::area_loads() != g_loads;
    if (g_phase == Phase::Filed && (trip::phase(g_base) == L::kTripRecordLeft || loading || !up)) {
        g_phase = Phase::Moving;
        g_to_island = g_has_dream && trip::dream_mark(g_move);
        g_island_up = g_island_failed = false;
        g_settled_s = 0;
        g_dream_home = g_to_island ? g_dream.return_stage : 0;
        g_dream_applied = g_have_prev_dream = false;
        regions::leave();
        if (g_arrived_s) NXLOG_I(kTag, "server travel %u: left again before the look at the last arrival spot", g_arrived_id);
        g_arrived_s = 0;
        report(Report::Left);
    }
    if (g_phase == Phase::Moving && loading && up && trip::idle(g_base)) {
        if (!island_settled(t)) return;
        keep_dream_home();
        NXLOG_I(kTag, "server travel %u: arrived in stage %d, %.1f s after the filing", g_id, trip::stage(g_base), t - g_filed_s);
        g_dream_applied = g_have_prev_dream = false;
        g_phase = Phase::Idle;
        tunnel::set_travel(false);
        g_arrived_s = t;
        g_arrived_id = g_id;
        return report(Report::Arrived);
    }
    if (t - g_filed_s > kMoveSeconds) {
        const std::string why = "no new area after " + std::to_string(static_cast<int>(kMoveSeconds)) + " s (record phase " +
                                std::to_string(trip::phase(g_base)) + ", loader state " + std::to_string(trip::loader_state()) + ")";
        NXLOG_E(kTag, "server travel %u: %s", g_id, why.c_str());
        if (g_dream_applied && g_have_prev_dream) dream::apply_memory(g_base, g_prev_dream, "server travel failed undo");
        g_dream_applied = g_have_prev_dream = false;
        regions::stay();
        g_phase = Phase::Idle;
        tunnel::set_travel(false);
        follower_carry::stayed();
        return report(Report::Failed, why);
    }
    if (t - g_log_s < 5.0) return;
    g_log_s = t;
    NXLOG_I(kTag, "server travel %u: under way for %.0f s: record phase 0x%x, stage %d (%s), loader state %u, scene %s", g_id, t - g_filed_s,
            trip::phase(g_base), trip::stage(g_base), up ? "up" : "down", trip::loader_state(), trip::scene_running(g_base) ? "running" : "free");
}

// The town and the Dream Island lie on one map and share one area file, which the game reads and writes for both: the island of the day comes
// back from it on a second trip. Only the area the world starts in is changed here: a restarted server starts where the group came from,
// because the mark that makes the area an island is not saved and the game alone would start in the town.
int on_save_request(::Ctx* c, uint64_t, void*) {
    if (!g_base || !dream::active(g_base)) return 0;
    const uint64_t req = c->x[1];
    if (!guest::ok(req, 12)) return 0;
    const uint8_t area = guest::rd<uint8_t>(req + 4), start = guest::rd<uint8_t>(req + 5);
    const uint8_t home = dream_home();
    if (start == area && start != home) guest::wr<uint8_t>(req + 5, home);
    NXLOG_I(kTag, "server dream: a save on the island (mode %u, kind %d, area file %u): the world starts in area %u, the game's own request said %u",
            static_cast<uint32_t>(c->x[2]), guest::rd<int32_t>(req + 8), area, guest::rd<uint8_t>(req + 5), start);
    return 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    trip::install(hooks, base, "server");
    trip::set_on_move(&on_own_move);
    hooks.add_entry(base + L::kDepartEvent, &on_depart_event);
    trip::set_on_dream(&on_dream_enter, &on_dream_leave);
    dream_vote::install(hooks, base, &talks::busy, dream_vote::Role::Server);
    hooks.add_entry(base + L::kSaveRequest, &on_save_request);
}

void stop() {
    g_base = 0;
    trip::reset();
    g_phase = Phase::Idle;
    g_dream_home = 0;
    g_to_island = false;
    g_arrived_s = 0;
    std::lock_guard<std::mutex> lk(g_mu);
    g_begin_new = false;
    g_reports.clear();
    g_requests.clear();
    g_dream_requests.clear();
}

bool building_island() { return g_phase == Phase::Moving && g_to_island && trip::area_loads() != g_loads; }

uint8_t dream_home() {
    const uint8_t home = g_dream_home;
    return home ? home : dream::read_return_stage(g_base);
}

void begin(uint32_t id, const trip::Move& m, bool map, const dream::State* dream) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_begin_new = true;
    g_begin_id = id;
    g_begin_move = m;
    g_begin_map = map;
    g_begin_has_dream = dream != nullptr;
    g_begin_dream = dream ? *dream : dream::State{};
}

bool take_report(Report* out) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_reports.empty()) return false;
    *out = std::move(g_reports.front());
    g_reports.pop_front();
    return true;
}

std::vector<trip::Move> take_requests() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<trip::Move> v;
    v.swap(g_requests);
    return v;
}

std::vector<DreamRequest> take_dream_requests() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<DreamRequest> v;
    v.swap(g_dream_requests);
    return v;
}

void game_frame(::Ctx* c, bool up) {
    if (!g_base) return;
    const double t = now_s();
    watch_island();
    if (up) keep_dream_home();
    if (g_arrived_s && up && t - g_arrived_s >= kSpotSeconds) {
        log_arrival_spot(t);
        g_arrived_s = 0;
    }
    if (g_phase == Phase::Idle) {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_begin_new) {
            g_begin_new = false;
            g_id = g_begin_id;
            g_move = g_begin_move;
            g_map = g_begin_map;
            g_has_dream = g_begin_has_dream;
            g_dream = g_begin_dream;
            g_since = t;
            g_wait.clear();
            g_packed = false;
            g_phase = Phase::Waiting;
        }
    }
    if (g_phase == Phase::Waiting) wait_to_file(c, up, t);
    else if (g_phase != Phase::Idle) follow_move(up, t);
}

}  // namespace nxrt::games::pkp::world::server::travel
