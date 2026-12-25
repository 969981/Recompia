// SPDX-License-Identifier: GPL-3.0-or-later
// Zero-up client frame for recompia-world (pkp_terminal_frame.h).
#include "world/terminal/pkp_terminal_frame.h"

#include <atomic>
#include <cstdint>

#include "core/pkp_guest.h"
#include "core/pkp_items.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/terminal/pkp_terminal_activity.h"
#include "world/terminal/pkp_terminal_follow.h"
#include "world/terminal/pkp_terminal_frame_steps.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_drops.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_trip.h"
#include "world/terminal/pkp_terminal_puppets.h"
#include "world/terminal/pkp_terminal_wall.h"

namespace nxrt::games::pkp::world::terminal::frame {
namespace {

namespace L = layout;
using proto::kTag;

constexpr uint64_t kFadeFallbackFrames = 600;   // 10 s safety fallback if StageBringUp bit 0 never sets

uint64_t g_base = 0;
std::atomic<uint64_t> g_zero_frames{0};
constexpr uint64_t kResidentParts[] = {L::kResidentUpdate, L::kResidentUpdateMid, L::kResidentUpdateEnd};
std::atomic<uint64_t> g_resident_cut[3]{};   // a creature's update left out, by part (3.0.0 has three)
std::atomic<uint64_t> g_ai_skipped{0};   // turns of the creatures' AI skipped since the last load
uint32_t g_frame_loads = 0;   // trip::area_loads() of the area being counted
bool g_fade_lifted = false;
bool g_fade_wait_logged = false;
bool g_drops_logged = false;

// The game's own arrival event of a return home, kept when the area came up: only its script moves the player to the home.
using client::own_player::HomeArrival;
constexpr double kHomeStartSeconds = 15.0;     // from the ready body until the event runs
constexpr double kHomeArrivalSeconds = 60.0;   // in all: its window may wait for the player's press
HomeArrival g_home = HomeArrival::None;
bool g_home_ran = false;
double g_home_since_s = 0, g_home_ready_s = 0;   // g_home_ready_s 0: the body is not ready yet

void call_f(::Ctx* c, uint64_t fn_rel, uint64_t x0, float dt) {
    if (!x0) return;
    c->v[0].d[0] = 0;
    c->v[0].d[1] = 0;
    c->v[0].f[0] = dt;
    guest::call(c, g_base + fn_rel, x0);
}

void tick_camera(::Ctx* c, uint64_t gm, float dt) {
    if (!gm || !guest::ok(gm + L::kGmFlagsOff, 1) || !(guest::rd<uint8_t>(gm + L::kGmFlagsOff) & L::kGmActiveBit)) return;
    const uint64_t cm = guest::deref(guest::deref(g_base + L::kGotCameraMgr));
    if (!cm || !guest::ok(cm + V300(0xd0a, 0xcca), 1) || guest::rd<uint8_t>(cm + V300(0xd0a, 0xcca)) == 0) return;
    const int8_t idx = static_cast<int8_t>(guest::rd<uint8_t>(cm + V300(0xd08, 0xcc8)));
    if (idx < 0 || idx >= 16) return;
    const uint64_t cam = guest::rd<uint64_t>(cm + V300(0xc98, 0xc58) + static_cast<uint64_t>(idx) * 8);
    if (!cam || !guest::ok(cam, 8)) return;
    const uint64_t vt = guest::rd<uint64_t>(cam);
    if (!vt || !guest::ok(vt + 0x30, 8)) return;
    const uint64_t fn = guest::rd<uint64_t>(vt + 0x30);
    if (!fn) return;
    c->v[0].d[0] = 0;
    c->v[0].d[1] = 0;
    c->v[0].f[0] = dt;
    guest::call(c, fn, cam);
}

// The game's own condition for its frame parts that need the island loaded.
bool island_settled() {
    const uint64_t island = guest::deref(guest::deref(g_base + L::kIslandRoot));
    uint32_t phase = 0;
    return island && guest::read(island + L::kIslandPhase, phase) && (phase < 3 || phase > 14);
}

void mark_ready_table(uint64_t got_rel) {
    const uint64_t obj = guest::deref(guest::deref(g_base + got_rel));
    if (!obj || !guest::ok(obj + 0x1808, 8)) return;
    if (guest::rd<uint32_t>(obj + 0x14) != 0) return;
    const uint32_t count = guest::rd<uint32_t>(obj + 0x1800);
    for (uint32_t i = 0; i < count; ++i) {
        const uint64_t e = guest::rd<uint64_t>(obj + 0x1808 + uint64_t{i} * 8);
        if (!e || !guest::ok(e + 0x18, 8)) continue;
        if (guest::rd<uint32_t>(e + 8) == 0) continue;
        const uint64_t p = guest::rd<uint64_t>(e + 0x10);
        if (!p || !guest::ok(p + 0x28, 1) || guest::rd<uint8_t>(p + 0x28) == 0) return;
    }
    guest::wr<uint32_t>(obj + 0x14, 1);
}

void tick_env_render(::Ctx* c, float dt) {
    const uint64_t env = guest::deref(guest::deref(g_base + L::kGotEnvRender));
    if (!env) return;
    c->v[0].d[0] = 0;
    c->v[0].d[1] = 0;
    c->v[0].f[0] = dt;
    guest::call(c, g_base + L::kEnvRender, env, 0, 1);

    const uint64_t sw = guest::deref(guest::deref(g_base + L::kGotTwoPlayerSwitch));
    const bool two_p = sw && guest::ok(sw + L::kTwoPlayerFlagOff, 1) && guest::rd<uint8_t>(sw + L::kTwoPlayerFlagOff) != 0;
    if (two_p) {
        c->v[0].d[0] = 0;
        c->v[0].d[1] = 0;
        c->v[0].f[0] = dt;
        guest::call(c, g_base + L::kEnvRender, env, 1, 1);
    } else if (guest::ok(env + L::kEnvRender2pFlag + 1, 1) && guest::rd<uint8_t>(env + L::kEnvRender2pFlag) != 0) {
        guest::wr<uint8_t>(env + L::kEnvRender2pFlag, 0);
        guest::wr<uint32_t>(env + L::kEnvRender2pClearA, 0);
        guest::wr<uint32_t>(env + L::kEnvRender2pClearB, 0);
        guest::wr<uint32_t>(env + L::kEnvRender2pClearC, 0);
    }
}

// The in-world frame updates the script archive after the lanes, even when no lane is running.
// Only the game can finish the outstanding loads that hold dispatch.
static void tick_script_archive(::Ctx* c, uint64_t gm, uint64_t n) {
    if (!L::kScriptArchiveTick || !gm) return;
    const uint64_t archive = guest::deref(g_base + L::kScriptArchive);
    uint64_t before = 0;
    if (archive != gm + L::kFrameArchive || !guest::read(archive + L::kArchivePendingCount, before)) {
        if (n == 1 || n % 300 == 0) NXLOG_I(kTag, "zero-up frame: script archive unavailable or owner mismatch");
        return;
    }
    bool allowed = (guest::rd<uint8_t>(gm + L::kFrameModeFlags) & 0xa0) == 0xa0;
    if (!allowed && guest::rd<uint8_t>(gm + L::kFrameStageActive)) allowed = island_settled();
    if (!allowed) {
        if (before && n % 300 == 0) NXLOG_I(kTag, "zero-up frame: script archive held by frame mode");
        return;
    }
    guest::call(c, g_base + L::kScriptArchiveTick, archive);
    uint64_t after = 0;
    if (guest::deref(g_base + L::kScriptArchive) != archive || !guest::read(archive + L::kArchivePendingCount, after)) {
        NXLOG_I(kTag, "zero-up frame: script archive changed during update");
        return;
    }
    if (before != after || (before && n % 300 == 0))
        NXLOG_I(kTag, "zero-up frame: script archive pending %llu -> %llu", (unsigned long long)before, (unsigned long long)after);
}

// The game's world step holds the host's parts too: population scans, digging spots and the daily changes. Each of them asks the session whether
// this game is a visitor. While joining and between two areas no session is set and the game takes itself for a solo game, so the step waits.
bool is_visitor() {
    const uint64_t gm = guest::deref(g_base + L::kGameState);
    return gm && guest::ok(gm + L::kStateSession, 1) && (guest::rd<uint8_t>(gm + L::kStateSession) & L::kSessionVisitor) != 0;
}

// The game steps its handcars before the input parts. Without this step a player who got on stays in the seat: the car never gets past "getting on",
// so it neither drives nor lets go. As a visitor only: the parts of the step that change the world are the host's.
void handcar_step(::Ctx* c, uint64_t pctrl, float dt) {
    if constexpr (L::kTramStep != 0) {
        if (!is_visitor()) return;
        const uint64_t cars = pctrl + L::kTramMgrOff;
        if (!guest::ok(cars, L::kTramRows * L::kTramRowSize)) return;
        call_f(c, L::kTramStep, cars, dt);
        static uint32_t seen[L::kTramRows + 1]{};
        static double since[L::kTramRows + 1]{};
        const double t = qpc::seconds();
        for (uint32_t i = 0; i < L::kTramRows; ++i) {
            const uint64_t row = cars + i * L::kTramRowSize;
            const uint32_t slot = guest::rd<uint8_t>(row + L::kTramRowSlotOff), driver = guest::rd<uint8_t>(row + L::kTramRowDriverOff);
            const uint32_t state = guest::rd<uint8_t>(row + L::kTramRowStateOff);
            const uint32_t now = slot == L::kTramRows ? 0 : 0x1000000u | slot << 16 | driver << 8 | state;
            if (now == seen[i]) {
                if (now && state < 4 && since[i] && t - since[i] > 5.0) {
                    since[i] = 0;   // told once per state
                    const uint64_t own = world::players::in_slot(g_base, 0);
                    NXLOG_W(kTag, "tram: row %u: car %u still at state %u after 5 s, driver's seat %u; own player's mode %d", i, slot, state, driver,
                            own ? int(guest::rd<uint8_t>(own + L::kPlayerPickupStateOff)) : -1);
                }
                continue;
            }
            seen[i] = now;
            since[i] = t;
            if (now) NXLOG_I(kTag, "tram: row %u: car %u, state %u (4 = riding), driver's seat %u", i, slot, state, driver);
            else NXLOG_I(kTag, "tram: row %u: the ride is over", i);
        }
    }
}

void world_step(::Ctx* c, float dt) {
    if constexpr (L::kWorldStep != 0) {
        static uint64_t waited = 0;
        static bool running = false;
        const bool run = is_visitor();
        waited += !run;
        if (run != running) {
            running = run;
            if (run) NXLOG_I(kTag, "zero-up frame: the game's world step runs, after %llu frames without a session", static_cast<unsigned long long>(waited));
            else NXLOG_I(kTag, "zero-up frame: the game's world step waits, no session");
            waited = run ? 0 : 1;
        }
        if (run) call_f(c, L::kWorldStep, guest::deref(g_base + L::kFieldMgr), dt);
    }
}

// The log says how many effects of placed parts were asked for and how many the world step shows.
void part_effects(uint64_t frame) {
    if constexpr (L::kPartEffectsTick != 0) {
        const uint64_t table = guest::deref(guest::deref(g_base + L::kGotPartEffects));
        if (!table || frame % 60 != 1 || !guest::ok(table, uint64_t{L::kPartEffectCount} * L::kPartEffectSize)) return;
        static uint32_t last_asked = UINT32_MAX, last_shown = UINT32_MAX;
        uint32_t asked = 0, shown = 0;
        for (uint32_t i = 0; i < L::kPartEffectCount; ++i) {
            const uint64_t e = table + uint64_t{i} * L::kPartEffectSize;
            if (guest::rd<uint16_t>(e + L::kPartEffectOwner) >= L::kPartEffectOwners) continue;
            ++asked;
            const uint16_t live = guest::rd<uint16_t>(e + L::kPartEffectShown);
            shown += live != 0 && live <= 0x7ff;
        }
        if (asked == last_asked && shown == last_shown) return;
        NXLOG_I(kTag, "zero-up frame: effects of placed parts: %u asked for, %u shown (table holds %u)", asked, shown, L::kPartEffectCount);
        last_asked = asked;
        last_shown = shown;
    }
}

// Which home the player stands in and whose it is: the game's name window and the button that lights up a home ask both. The host's part
// of the habitat step asks the session, as the world step does.
void home_steps(::Ctx* c, float dt) {
    if constexpr (L::kHabitatStep != 0) {
        const uint64_t root = guest::deref(guest::deref(g_base + L::kCharaManagerRoot)), habitats = guest::deref(g_base + L::kHabitatManager);
        uint32_t count = 0;
        if (!root || !habitats || !is_visitor() || !guest::read(habitats, count) || count > L::kHabitatRows ||
            !guest::ok(habitats + 8, uint64_t{count} * 8))
            return;
        const auto habitat = [&](uint32_t i) {
            const uint64_t h = guest::rd<uint64_t>(habitats + 8 + uint64_t{i} * 8);
            return h && guest::ok(h, L::kHabitatAverageAt + 4) ? h : 0;
        };
        // The average of a habitat's surroundings goes into its saved record, so it is the server's: here it counts as done.
        static uint32_t left = 0;
        for (uint32_t i = 0; i < count; ++i) {
            const uint64_t h = habitat(i);
            if (!h || guest::rd<int32_t>(h + L::kHabitatAverageAt) < 0) continue;
            guest::wr<int32_t>(h + L::kHabitatAverageAt, -1);
            if (++left <= 5 || left % 100 == 0)
                NXLOG_I(kTag, "homes: the average of habitat %u's surroundings is left to the server (%u so far)",
                        guest::rd<uint32_t>(h + L::kHabitatNumber), left);
        }
        const uint64_t cm = root + L::kCharaManagerOffset;
        guest::call(c, g_base + L::kHabitatDwellers, cm);
        call_f(c, L::kHabitatStep, habitats, dt);

        static uint64_t last = 0;
        uint32_t at = 0;
        for (uint32_t i = 0; i < count && !at; ++i)
            if (const uint64_t h = habitat(i); h && guest::rd<uint8_t>(h + L::kHabitatInside)) at = guest::rd<uint32_t>(h + L::kHabitatNumber);
        const uint32_t who = at ? static_cast<uint32_t>(guest::call(c, g_base + L::kHabitatDweller, cm, at) & 0xffff) : 0;
        const uint64_t now = uint64_t{at} << 16 | who;
        if (now == last) return;
        last = now;
        if (at) NXLOG_I(kTag, "homes: the player stands in habitat %u of %u here; creature %u lives in it (0: nobody)", at, count, who);
        else NXLOG_I(kTag, "homes: the player stands in no habitat");
    }
}

bool is_home_event(uint32_t id) {
    for (const uint16_t e : L::kHomeArrivalEvents)
        if (e == id) return true;
    return false;
}

uint32_t queued_event(uint64_t evq, uint32_t i) {   // 0: none
    const uint64_t node = guest::rd<uint64_t>(evq + L::kQueuePendingList + uint64_t{i} * 8);
    const uint64_t rec = node && guest::ok(node + L::kQueueNodeRec, 8) ? guest::rd<uint64_t>(node + L::kQueueNodeRec) : 0;
    return rec && guest::ok(rec + L::kQueueRecId, 2) ? guest::rd<uint16_t>(rec + L::kQueueRecId) : 0;
}

uint32_t queued(uint64_t evq) {
    if (!evq || !guest::ok(evq + L::kQueuePending, 8 + 8 * L::kQueuePendingMax)) return 0;
    const uint32_t n = guest::rd<uint32_t>(evq + L::kQueuePending);
    return n <= L::kQueuePendingMax ? n : 0;
}

void log_home(const char* what) {
    float at[4] = {}, to[3] = {};
    if (const uint64_t own = world::players::in_slot(g_base, 0)) world::players::position(own, at);
    const uint64_t home = guest::deref(g_base + L::kHomeManager);
    const bool there = home && guest::ok(home, L::kHomeWays + 2);
    if (there) guest::read(home + L::kHomePlace, to, sizeof to);
    const int way = there ? guest::rd<uint16_t>(home + L::kHomeWays) : -1;
    NXLOG_I(kTag, "return home: %s (%.1f s): player at %.1f %.1f %.1f; the game's place %.1f %.1f %.1f (ways 0x%x)", what,
            qpc::seconds() - g_home_since_s, at[0], at[1], at[2], to[0], to[1], to[2], unsigned(way));
}

// First frame of an area: of the events queued while it loaded, only the return home's own stays.
void keep_home_event() {
    g_home = HomeArrival::None;
    g_home_ran = false;
    g_home_ready_s = 0;
    const uint64_t gm = guest::deref(g_base + L::kGameState);
    if (!gm || !guest::ok(gm + L::kStateArriveHome, 1) || !guest::rd<uint8_t>(gm + L::kStateArriveHome)) return;
    g_home_since_s = qpc::seconds();
    const uint64_t evq = guest::deref(g_base + L::kEventQueue);
    const uint32_t n = queued(evq);
    uint32_t kept = 0;
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t id = queued_event(evq, i);
        const bool keep = is_home_event(id);
        NXLOG_I(kTag, "return home: event %u queued with the arrival: %s", id,
                !keep ? "dropped" : id == L::kHomeArrivalEvents[0] ? "kept (no home here: the game's safe place)" : "kept (this area's home)");
        if (keep) guest::wr<uint64_t>(evq + L::kQueuePendingList + uint64_t{kept++} * 8, guest::rd<uint64_t>(evq + L::kQueuePendingList + uint64_t{i} * 8));
    }
    if (!kept) {
        NXLOG_W(kTag, "return home: the game queued no arrival event (%u queued): the player is placed as for any other arrival", n);
        return;
    }
    guest::wr<uint32_t>(evq + L::kQueuePending, kept);
    g_home = HomeArrival::Running;
    log_home("the game's arrival event waits for the own body");
}

// It starts once the own body is made again, since that must not happen under a running event. True: the queue is left alone this frame.
bool hold_home_event(::Ctx* c, uint64_t evq, uint64_t runner) {
    if (g_home != HomeArrival::Running) return false;
    const double t = qpc::seconds();
    const bool late = t - g_home_since_s > kHomeArrivalSeconds;
    if (!g_home_ready_s && !late) {
        if (!client::own_player::body_ready()) return true;
        g_home_ready_s = t;
        log_home("the arrival event may start");
        return false;
    }
    const uint32_t now = guest::rd<uint32_t>(runner + L::kRunnerNow), next = guest::rd<uint32_t>(runner + L::kRunnerNext);
    const bool runs = (now < L::kRunnerIdleFrom || next < L::kRunnerIdleFrom) && is_home_event(guest::rd<uint16_t>(runner + L::kRunnerEvent));
    if (runs && !g_home_ran) log_home("the arrival event runs");
    g_home_ran = g_home_ran || runs;
    bool waits = false;
    for (uint32_t i = 0, n = queued(evq); i < n; ++i) waits = waits || is_home_event(queued_event(evq, i));
    const bool no_start = !g_home_ran && (late || !waits || t - g_home_ready_s > kHomeStartSeconds);
    if ((runs || waits) && !late && !no_start) return false;
    if (no_start || runs || waits)
        NXLOG_W(kTag, "return home: THE ARRIVAL EVENT DID NOT %s in time: runner state %u asked %u event %u, %u queued, own body %s", no_start ? "START" : "END",
                now, next, guest::rd<uint16_t>(runner + L::kRunnerEvent), queued(evq), client::own_player::body_ready() ? "ready" : "NOT ready");
    if (no_start) guest::wr<uint32_t>(evq + L::kQueuePending, 0);   // it must not start after the player is placed as for any other arrival
    g_home = no_start ? HomeArrival::None : HomeArrival::Over;
    // An event dropped with the arrival may have held the player as well: the queue step of this frame lets go.
    if constexpr (L::kQueueAskLook != 0) guest::call(c, g_base + L::kQueueAskLook, evq, 0);
    log_home(no_start ? "given up, the player is placed as for any other arrival" : "the arrival event is over");
    return false;
}

int on_zero_up_frame(::Ctx* c, uint64_t addr, void*) {
    if (!g_base || !stage_ready(g_base)) {
        g_fade_lifted = false;
        g_fade_wait_logged = false;
        return 0;
    }
    const uint64_t gm = c->x[0];
    const float dt = c->v[0].f[0];
    if (const uint32_t loads = world::trip::area_loads(); loads != g_frame_loads) {   // each area starts its own count
        g_frame_loads = loads;
        g_zero_frames.store(0, std::memory_order_relaxed);
    }
    const uint64_t n = g_zero_frames.fetch_add(1, std::memory_order_relaxed) + 1;
    const uint64_t sbu = guest::deref(guest::deref(g_base + L::kGotStageBringUp));
    const uint64_t world = guest::deref(guest::deref(g_base + L::kGotChunkMesh));
    if (n == 1) {
        keep_home_event();
        const uint32_t sbu_st = (sbu && guest::ok(sbu + L::kSbuStateOff + 4, 4)) ? guest::rd<uint32_t>(sbu + L::kSbuStateOff) : 0xffffffffu;
        const uint32_t sbu_fl = (sbu && guest::ok(sbu + L::kSbuFlagsOff + 4, 4)) ? guest::rd<uint32_t>(sbu + L::kSbuFlagsOff) : 0u;
        const int sbu_step = (sbu && guest::ok(sbu + L::kSbuStepOff + 1, 1)) ? static_cast<int>(guest::rd<int8_t>(sbu + L::kSbuStepOff)) : -1;
        float pos[4] = {};
        if (const uint64_t own = world::players::in_slot(g_base, 0)) world::players::position(own, pos);
        NXLOG_I(kTag, "zero-up frame: active (0xb8400/0xb8180 replaced; sbu state=%u flags=0x%x step=%d pos=%.1f,%.1f,%.1f)",
                sbu_st, sbu_fl, sbu_step, pos[0], pos[1], pos[2]);
        NXLOG_I(kTag, "zero-up frame: %llu turns of the creatures' AI left to the server while the world loaded",
                static_cast<unsigned long long>(g_ai_skipped.exchange(0, std::memory_order_relaxed)));
        if constexpr (kGameBuild >= 300) {
            const auto cut = [](unsigned i) { return static_cast<unsigned long long>(g_resident_cut[i].exchange(0, std::memory_order_relaxed)); };
            const unsigned long long first = cut(0), mid = cut(1), end = cut(2);
            if ((first || mid || end) && !(first && mid && end))
                NXLOG_W(kTag, "zero-up frame: a part of the creature updates RAN HERE while the world loaded, left out: %llu, %llu, %llu", first, mid, end);
            else
                NXLOG_I(kTag, "zero-up frame: creature updates left to the server while the world loaded, three parts: %llu, %llu, %llu", first, mid, end);
        }
    }

    // 1. A1: Stage bring-up / sky-sun lighting FSM (0xb93fc)
    call_f(c, L::kStageBringUp, sbu, dt);
    // 2. A6: Cosmetic wind & shader time (0xb99c0)
    call_f(c, L::kWindAndShader, guest::deref(guest::deref(g_base + L::kGotWind)), dt);
    // 2a. A1: World render dirty-flag reset & 3 s temp list decay (0xb9e80; zero R writes)
    call_f(c, L::kWorldDirtyReset, world, dt);
    // 2b. A2: Handcars, slot-0 own-player input component + locomotion controller ONLY
    // (replaces 0x300080: omits 0x300360 AI manager and resident CreatureAI 0x31bc10 loop at slots 4..67)
    if (gm && guest::ok(gm + L::kGmPlayerCtrlOff, 8)) {
        const uint64_t pctrl = guest::rd<uint64_t>(gm + L::kGmPlayerCtrlOff);
        const uint64_t gate_obj = guest::deref(guest::deref(g_base + L::kGotPauseGate));
        const bool paused = gate_obj && ((guest::call(c, g_base + L::kPauseGateQuery, gate_obj) & 1u) != 0);
        if (pctrl && !paused) {
            handcar_step(c, pctrl, dt);
            if (guest::ok(pctrl + L::kPlayerCtrlOwnInputOff, 8)) {
                const uint64_t in0 = guest::rd<uint64_t>(pctrl + L::kPlayerCtrlOwnInputOff);
                if (in0 && guest::ok(in0, 8)) {
                    const uint64_t vt = guest::rd<uint64_t>(in0);
                    const uint64_t tick_fn = (vt && guest::ok(vt + L::kPlayerCtrlVtTick, 8)) ? guest::rd<uint64_t>(vt + L::kPlayerCtrlVtTick) : 0;
                    if (tick_fn) call_f(c, tick_fn - g_base, in0, dt);
                }
            }
            if (guest::ok(pctrl + L::kPlayerCtrlSlot0Off + 8, 8)) {
                const uint64_t ctrl0 = guest::rd<uint64_t>(pctrl + L::kPlayerCtrlSlot0Off);
                if (ctrl0 && guest::ok(ctrl0 + L::kPlayerCtrlActiveOff + 1, 1) && guest::rd<uint8_t>(ctrl0 + L::kPlayerCtrlActiveOff) != 0) {
                    const uint64_t vt = guest::rd<uint64_t>(ctrl0);
                    const uint64_t tick_fn = (vt && guest::ok(vt + L::kPlayerCtrlVtTick, 8)) ? guest::rd<uint64_t>(vt + L::kPlayerCtrlVtTick) : 0;
                    if (tick_fn) {
                        c->v[0].d[0] = 0;
                        c->v[0].d[1] = 0;
                        c->v[0].f[0] = dt;
                        guest::call(c, tick_fn, ctrl0);
                    }
                }
            }
        }
    }
    // 3. A2: Slot-0 movement components (0x69f160)
    call_f(c, L::kMovementMgr, guest::deref(guest::deref(g_base + L::kGotMovement)), dt);
    activity::action(g_base);
    // 3b. A2: Own-player action timeline & terrain-ability effect manager (*(GM + 0xa8) -> 0x584760 on own slot + 0x590320/0x5906a0),
    // placed-object/gimmick manager (0x76ccc0), ability hitboxes/interact sensor (*(GM + 0xb0) -> 0x426420),
    // and action-lock clearer (GM + 0xe0 -> 0x4305a0) so Water Gun/Leafage/Rock Smash/Cut execute and finish cleanly,
    // PC/Chest/Workbench/Door/Bed open on A, and casts never lock out.
    if (gm && guest::ok(gm + L::kGmActionTimelineOff, 8)) {
        const uint64_t atm = guest::rd<uint64_t>(gm + L::kGmActionTimelineOff);
        const uint64_t gate_obj = guest::deref(guest::deref(g_base + L::kGotPauseGate));
        const bool paused = gate_obj && ((guest::call(c, g_base + L::kPauseGateQuery, gate_obj) & 1u) != 0);
        if (atm && !paused) {
            if (const uint64_t own = world::players::in_slot(g_base, 0)) {
                for (uint32_t i = 0; i < L::kActionTimelineSlotCount; ++i) {
                    const uint64_t slot = atm + L::kActionTimelineSlotBase + uint64_t{i} * L::kActionTimelineSlotStride;
                    if (!guest::ok(slot + L::kActionTimelineActorOff + 8, 8)) break;
                    if (guest::rd<uint64_t>(slot + L::kActionTimelineActorOff) == own) {
                        call_f(c, L::kActionTimelineSlotTick, slot, dt);
                        break;
                    }
                }
            }
            call_f(c, L::kActionEffectTickA, atm + 0x10, dt);
            call_f(c, L::kActionEffectTickB, atm + 0x10, dt);
        }
    }
    // The client does not run kCharacterManagerFrame's comfort tally pass (the server owns it), so clear kComfortPassBusy
    // before ObjectMgrTick so PC open (0x7d41f4 -> 0xa88490) does not wait forever on it.
    if (const uint64_t cm = guest::deref(guest::deref(g_base + L::kCharaManagerRoot))) {
        const uint64_t busy = cm + L::kCharaManagerOffset + L::kComfortPassBusy;
        if (guest::ok(busy, 1) && guest::rd<uint8_t>(busy) != 0) guest::wr<uint8_t>(busy, 0);
    }
    call_f(c, L::kObjectMgrTick, guest::deref(guest::deref(g_base + L::kGotObjectMgr)), dt);
    if (gm && guest::ok(gm + L::kGmAbilityHitboxOff, 8))
        call_f(c, L::kAbilityHitboxTick, guest::rd<uint64_t>(gm + L::kGmAbilityHitboxOff), dt);
    if (gm) {
        call_f(c, L::kActionLockTick, gm + L::kGmActionLockOff, dt);
        // 3c. A2: Hazard-respawn FSM & companion recovery tick (runs right after kActionLockTick in the main frame loop,
        // before camera/puppet update) so deep-water / void falls wipe, warp to shore, unhide, and pop mode 6.
        if constexpr (L::kHazardRespawnTick != 0)
            call_f(c, L::kHazardRespawnTick, gm + L::kGmHazardRespawnOff, dt);
        if constexpr (L::kHazardRespawn2Tick != 0)
            call_f(c, L::kHazardRespawn2Tick, gm + L::kGmHazardRespawn2Off, dt);
    }
    // 4. A2: Active camera update
    tick_camera(c, gm, dt);
    // 5. A1/A2: Pure puppet & slot-0 render/anim/skeleton/visibility pipeline (replaces 0x288574/0x26b0f0 + 0x288c80)
    puppets::tick(c, g_base, gm, dt);
    frame_steps::observe(c, g_base);
    // 6. A1: Local resource-ready flags
    mark_ready_table(L::kGotReadyA);
    mark_ready_table(L::kGotReadyB);
    // 6d. Ground items: the game gives a loaded item its body here, so that it can fall, and plays its landing.
    if constexpr (L::kDropStep != 0) call_f(c, L::kDropStep, world::drops::manager(g_base), dt);
    // 6e. The game's world step: light cast by objects, fruit and hand-picked plants, effects of placed parts, glow of dig spots,
    // sky, markers.
    world_step(c, dt);
    part_effects(n);
    // 7. A6: Env/sky/lighting render uniforms (0x1e31c0 eye 0 + conditional eye 1 / clear)
    tick_env_render(c, dt);
    // 7b. The figure or thing a screen shows (look editor, item shown in a talk): the game loads it, makes it and takes it away here.
    if constexpr (L::kFigureStageStep != 0) call_f(c, L::kFigureStageStep, guest::deref(g_base + L::kPreviewModelMgr), dt);
    // 8. A1: Focus pos + chunk/terrain mesh updater (0xbada0 -> 0x2015a0)
    call_f(c, L::kChunkMeshStep, world, dt);
    // 10. A1: Stage-change FSM (for server-commanded travel) + RoomManager enter/exit transition FSM (0x960260; zero R writes)
    if (gm) call_f(c, L::kStageChangeFsm, gm + L::kGmStageChangeOff, dt);
    home_steps(c, dt);   // before the rooms, as in the game's frame
    call_f(c, L::kRoomManagerTick, guest::deref(g_base + L::kRoomManager), dt);
    // 11. A1: Lift black fade curtain ONCE after StageBringUp (0xb93fc) finishes sky/env init (flags bit 0), avoiding white-void exposure.
    // Never re-lift after g_fade_lifted is true so intentional cutscene / gate / home / travel fade-outs are not aborted.
    // A waiting return home keeps the picture black and the player held, as in the game's own loader: its event or the end of it lets go of both.
    if (!g_fade_lifted && g_home != HomeArrival::Running && world::trip::phase(g_base) >= L::kTripRecordReady) {
        const bool sbu_ready = !sbu || !guest::ok(sbu + L::kSbuFlagsOff + 4, 4) ||
                               ((guest::rd<uint32_t>(sbu + L::kSbuFlagsOff) & 1u) != 0);
        const bool out = guest::call(c, g_base + L::kFadeIsOut, 0) != 0;
        const bool busy = guest::call(c, g_base + L::kFadeBusy, 0) != 0;
        if (out && !busy) {
            if (sbu_ready || n >= kFadeFallbackFrames) {
                const uint32_t sbu_st = (sbu && guest::ok(sbu + L::kSbuStateOff + 4, 4)) ? guest::rd<uint32_t>(sbu + L::kSbuStateOff) : 0xffffffffu;
                const uint32_t sbu_fl = (sbu && guest::ok(sbu + L::kSbuFlagsOff + 4, 4)) ? guest::rd<uint32_t>(sbu + L::kSbuFlagsOff) : 0u;
                guest::call_nf<5, 1>(c, g_base + L::kFadeIn, {0, 0, 0, 0, 0}, {0.3f});
                guest::call_nf<1, 1>(c, g_base + L::kSlotHoldRelease, {0}, {-1.0f});
                g_fade_lifted = true;
                NXLOG_I(kTag, "zero-up frame: lifted black fade curtain at frame %llu (sbu_ready=%d state=%u flags=0x%x)",
                        static_cast<unsigned long long>(n), sbu_ready ? 1 : 0, sbu_st, sbu_fl);
            } else if (!g_fade_wait_logged) {
                const uint32_t sbu_st = guest::rd<uint32_t>(sbu + L::kSbuStateOff);
                const uint32_t sbu_fl = guest::rd<uint32_t>(sbu + L::kSbuFlagsOff);
                g_fade_wait_logged = true;
                NXLOG_I(kTag, "zero-up frame: holding black fade curtain until StageBringUp ready (state=%u flags=0x%x)", sbu_st, sbu_fl);
            }
        } else if (!out) {
            g_fade_lifted = true;
        }
        if (const uint64_t own = world::players::in_slot(g_base, 0)) {
            if (guest::ok(own + L::kInputLock, 1)) {
                const uint8_t f = guest::rd<uint8_t>(own + L::kInputLock);
                if (f & L::kInputLockBit) guest::wr<uint8_t>(own + L::kInputLock, static_cast<uint8_t>(f & ~L::kInputLockBit));
            }
        }
        // Clear any stale local stage-entry event queued on slot 0 ONCE on frame 1 (stage entry);
        // server-forwarded presentation moments (RecipeLearned, DexRegistered) run via the slot-0 runner below.
        if (n == 1) {
            if (const uint64_t evq = guest::deref(guest::deref(g_base + L::kGotEventQueueMgr))) {
                if (guest::ok(evq + L::kEventQueueSlot0Count, 4) && guest::rd<uint32_t>(evq + L::kEventQueueSlot0Count) != 0) {
                    const uint32_t dropped = guest::rd<uint32_t>(evq + L::kEventQueueSlot0Count);
                    guest::wr<uint32_t>(evq + L::kEventQueueSlot0Count, 0);
                    // The dropped event held the player and would have let go at its end; the queue step below does it now.
                    if constexpr (L::kQueueAskLook != 0) guest::call(c, g_base + L::kQueueAskLook, evq, 0);
                    NXLOG_I(kTag, "zero-up frame: cleared %u stale stage-entry event-queue entries on slot 0", dropped);
                }
            }
        }
    }
    // 12. A1: The game's event queue step, every frame as in the game: it starts a waiting moment (e.g. RecipeLearned, DexRegistered) and
    // lets go the player whom leaving a room holds until the queue has been looked at, also when nothing waits. The slot-0 runner is
    // ticked only while a moment is pending or active, so its native animation + UI popup plays and releases the player cleanly.
    {
        const uint64_t evq = guest::deref(g_base + L::kEventQueue);
        const uint64_t r0 = guest::deref(g_base + L::kEventRunners);
        if (evq && r0 && guest::ok(evq + L::kEventQueueSlot0Count, 4) && guest::ok(r0 + L::kRunnerEvent, 2) && !hold_home_event(c, evq, r0)) {
            const uint32_t pending = guest::rd<uint32_t>(evq + L::kEventQueueSlot0Count);
            const uint32_t rnow = guest::rd<uint32_t>(r0 + L::kRunnerNow);
            const uint32_t rnext = guest::rd<uint32_t>(r0 + L::kRunnerNext);
            const bool playing = pending != 0 || rnow < L::kRunnerIdleFrom || rnext < L::kRunnerIdleFrom;
            if constexpr (L::kQueueStep != 0) guest::call(c, g_base + L::kQueueStep, evq);
            if (playing) guest::call(c, g_base + L::kRunnerTick, r0);
        }
    }

    if (addr == g_base + L::kFrameInWorld) tick_script_archive(c, gm, n);
    return 1;
}


// The game's post-frame is the server's, except the ground items, whose models follow the items here, and the end of the world step.
int on_post_frame(::Ctx* c, uint64_t, void*) {
    if (!g_base || !stage_ready(g_base)) return 0;
    if constexpr (L::kDropPostStep != 0) {
        const uint64_t gm = c->x[0];
        const float dt = c->v[0].f[0];
        if (guest::ok(gm + L::kGmFlagsOff, 8) && !(guest::rd<uint8_t>(gm + L::kGmFlagsOff) & L::kGmPostSkipBit) &&
            guest::rd<uint8_t>(gm + L::kFrameStageActive) && island_settled()) {
            const uint64_t manager = world::drops::manager(g_base);
            call_f(c, L::kDropPostStep, manager, dt);
            if (manager && !g_drops_logged) {
                g_drops_logged = true;
                NXLOG_I(kTag, "ground items: they fall and land in this game too, %zu lying here now", world::drops::list(g_base).size());
            }
            if (is_visitor()) call_f(c, L::kWorldStepEnd, guest::deref(g_base + L::kFieldMgr), dt);
        }
    }
    return 1;
}

// Three functions on 3.0.0, each with this guard: one missed would let this game run creatures by itself.
// Logic-wall tripwire on resident AI (0x298b20): cut during stage bring-up too, and count any invocation once stage_ready is active.
int on_resident_ai(::Ctx*, uint64_t, void* part) {
    if (!g_base || !world::players::world_up(g_base)) return 0;
    const uint64_t* const which = part ? static_cast<const uint64_t*>(part) : &kResidentParts[0];
    g_resident_cut[which - kResidentParts].fetch_add(1, std::memory_order_relaxed);
    if (stage_ready(g_base)) wall::record_logic_violation("resident_ai (0x298b20) invoked on client", *which);
    return 1;
}

// The creatures' AI turn. The game skips it on a visitor, but while the world loads no session is set, so it ran here with the
// orders only the server has. It put phrases without words over creatures, and the turn that ends them never came.
int on_creature_ai(::Ctx*, uint64_t, void*) {
    if (!g_base) return 0;
    g_ai_skipped.fetch_add(1, std::memory_order_relaxed);
    return 1;
}

// Player vt+0x108 (0x2d9b20): allow ONLY on own player (PM slot 0) for A2 locomotion state machine;
// cut remote player puppets during bring-up and count any invocation once stage_ready is active.
int cut_remote_player_logic(::Ctx* c, uint64_t, void*) {
    if (!g_base || !world::players::world_up(g_base)) return 0;
    const uint64_t own = world::players::in_slot(g_base, 0);
    if (own && c->x[0] == own) return 0;
    if (stage_ready(g_base)) wall::record_logic_violation("remote_player_logic (0x2d9b20) invoked on client", L::kPlayerLogic);
    return 1;
}

}  // namespace

HomeArrival home_arrival() { return g_home; }

bool stage_ready(uint64_t base) {
    if (!base || !world::players::world_up(base)) return false;
    const uint64_t gs = guest::deref(base + L::kGameState);
    if (!gs || !guest::ok(gs, L::kStateSaveReady + 1)) return false;
    const bool save_ready = guest::rd<uint8_t>(gs + L::kStateSaveReady) != 0;
    const bool loading = (guest::rd<uint8_t>(gs + L::kPadGateFlags) & L::kPadGateBit) != 0;
    return save_ready && !loading;
}

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    g_home = HomeArrival::None;
    g_zero_frames.store(0, std::memory_order_relaxed);
    g_fade_lifted = false;
    g_fade_wait_logged = false;
    g_drops_logged = false;
    hooks.add_entry(base + L::kFrameInWorld, &on_zero_up_frame);
    hooks.add_entry(base + L::kFrameAltArm, &on_zero_up_frame);
    hooks.add_entry(base + L::kGmPostFrame, &on_post_frame);
    activity::install(hooks, base);
    hooks.add_entry(base + L::kResidentUpdate, &on_resident_ai);
    if constexpr (kGameBuild >= 300) {
        hooks.add_entry(base + L::kResidentUpdateMid, &on_resident_ai, const_cast<uint64_t*>(&kResidentParts[1]));
        hooks.add_entry(base + L::kResidentUpdateEnd, &on_resident_ai, const_cast<uint64_t*>(&kResidentParts[2]));
    }
    hooks.add_entry(base + L::kCreatureAiTick, &on_creature_ai);
    hooks.add_entry(base + L::kPlayerLogic, &cut_remote_player_logic);
    NXLOG_I(kTag, "zero-up frame: installed (0xb8400/0xb8180 + pure puppet pipeline + native target shapes + logic-wall tripwires)");
}

void remove() {
    if (g_base)
        NXLOG_I(kTag, "zero-up frame: removed (%llu frames run)",
                static_cast<unsigned long long>(g_zero_frames.load(std::memory_order_relaxed)));
    g_base = 0;
    g_fade_lifted = false;
    g_fade_wait_logged = false;
    g_drops_logged = false;
}

}  // namespace nxrt::games::pkp::world::terminal::frame
