// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the game's area move (pkp_world_trip.h).
#include "world/shared/pkp_world_trip.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_hook_set.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_dream.h"

namespace nxrt::games::pkp::world::trip {
namespace {

using proto::kTag;
namespace L = layout;

uint64_t g_base = 0;
const char* g_who = "";
bool (*g_stage_ready)(uint64_t) = nullptr;
OnMove g_on_move = nullptr;
OnDreamEnter g_on_dream_enter = nullptr;
OnDreamLeave g_on_dream_leave = nullptr;
bool (*g_may_unload)() = nullptr;
bool g_filing = false;          // inside file()'s call of the filer
bool g_unload_waits = false;
bool g_dream_clear_visited = false;   // Palette Town (stage 12) was unvisited before this Dream Island load
uint32_t g_area_loads = 0;
// The progress hooks' last states (game thread): a line per change only, they run every frame of a move.
uint32_t g_leave_state = 0xffffffffu, g_loader_state = 0xffffffffu;
uint64_t g_leave_seq = 0, g_loader = 0;
void (*g_before_arrival)() = nullptr;
double g_leave_since = 0, g_loader_since = 0;
std::atomic<bool> g_gates_cached{false};
std::array<std::atomic<uint8_t>, kMaxStage + 1> g_first_gate{};   // stage -> first native gate destination index (0xff = none)

uint8_t index_stage(::Ctx* c, uint32_t index);

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

uint64_t save_root(uint64_t base) {
    const uint64_t r = guest::rd<uint64_t>(base + L::kSaveRoot);
    return guest::ok(r + L::kVisitedBits, 4) ? r : 0;
}

uint32_t visited_word(uint64_t base) {
    const uint64_t r = save_root(base);
    return r ? guest::rd<uint32_t>(r + L::kVisitedBits) : 0;
}

int on_leave_step(::Ctx* c, uint64_t, void*) {
    const uint64_t seq = c->x[0];
    if (!g_base || !guest::ok(seq + L::kStepState, 4)) return 0;
    const uint32_t s = guest::rd<uint32_t>(seq + L::kStepState);
    if (s == L::kLeaveUnload && g_may_unload && !g_may_unload()) {
        if (!g_unload_waits) NXLOG_I(kTag, "%s trip: the screen is black; the unload waits for the other area's save", g_who);
        g_unload_waits = true;
        return 1;   // the same step comes again next frame
    }
    if (g_unload_waits) NXLOG_I(kTag, "%s trip: the unload goes on", g_who);
    g_unload_waits = false;
    if (s == g_leave_state && seq == g_leave_seq) return 0;
    const double t = now_s();
    NXLOG_I(kTag, "%s trip: leave sequence 0x%llx state %u -> %u (%.2f s in the last; stage %d, record phase 0x%x, load kind %u)", g_who,
            static_cast<unsigned long long>(seq), g_leave_state, s, g_leave_since ? t - g_leave_since : 0.0, stage(g_base), phase(g_base),
            game_state(g_base) ? guest::rd<uint32_t>(game_state(g_base) + L::kStateLoadKind) : 0);
    g_leave_state = s;
    g_leave_seq = seq;
    g_leave_since = t;
    return 0;
}

int on_loader_step(::Ctx* c, uint64_t, void*) {
    const uint64_t ld = c->x[0];
    if (!g_base || !guest::ok(ld + L::kStepState, 4)) return 0;
    const uint32_t s = guest::rd<uint32_t>(ld + L::kStepState);
    const double t = now_s();
    if (s == g_loader_state && ld == g_loader) {
        static double g_stall_log_s = 0;
        if ((s == 22 || s == 27) && g_loader_since && t - g_loader_since >= 4.0 && t - g_stall_log_s >= 5.0) {
            g_stall_log_s = t;
            const uint64_t gm = game_state(g_base);
            const uint64_t world = guest::deref(g_base + L::kWorld);
            const float prog =
                (world && guest::ok(world + L::kWorldMeshProgress, 4)) ? guest::rd<float>(world + L::kWorldMeshProgress) : -1.0f;
            const uint32_t gen_done =
                (world && guest::ok(world + L::kWorldGenDone, 4)) ? guest::rd<uint32_t>(world + L::kWorldGenDone) : 0xffffffffu;
            const float gen_prog =
                (world && guest::ok(world + L::kWorldGenProgress, 4)) ? guest::rd<float>(world + L::kWorldGenProgress) : -1.0f;
            const uint8_t mesh_gate =
                (world && guest::ok(world + L::kWorldMeshGate, 1)) ? guest::rd<uint8_t>(world + L::kWorldMeshGate) : 0xff;
            const uint64_t st = dream::island_state_ptr(g_base);
            const uint32_t d_ph = st ? guest::rd<uint32_t>(st + L::kDreamStatePhase) : 0xffffffffu;
            const uint32_t d_lv = st ? guest::rd<uint32_t>(st + L::kDreamStateLeavePhase) : 0xffffffffu;
            const uint8_t d_fl = st ? guest::rd<uint8_t>(st + L::kDreamStateThemed) : 0xff;
            const uint8_t gm10 = (gm && guest::ok(gm + L::kGmDreamFlags, 1)) ? guest::rd<uint8_t>(gm + L::kGmDreamFlags) : 0xff;
            const uint8_t gm41 = (gm && guest::ok(gm + L::kGmDreamOffline, 1)) ? guest::rd<uint8_t>(gm + L::kGmDreamOffline) : 0xff;
            const uint64_t gobj = (gm && guest::ok(gm + L::kDreamGenObj, 8)) ? guest::rd<uint64_t>(gm + L::kDreamGenObj) : 0;
            const uint32_t g_seed = (gobj && guest::ok(gobj + L::kDreamGenSeed, 4)) ? guest::rd<uint32_t>(gobj + L::kDreamGenSeed) : 0;
            const uint16_t g_theme = (gobj && guest::ok(gobj + L::kDreamGenTheme, 2)) ? guest::rd<uint16_t>(gobj + L::kDreamGenTheme) : 0;
            const uint8_t g_themed = (gobj && guest::ok(gobj + L::kDreamGenThemed, 1)) ? guest::rd<uint8_t>(gobj + L::kDreamGenThemed) : 0xff;
            const uint64_t g_fh = (gobj && guest::ok(gobj + L::kDreamGenFileHandle, 8)) ? guest::rd<uint64_t>(gobj + L::kDreamGenFileHandle) : 0;
            const uint8_t g_fok = (g_fh && guest::ok(g_fh + L::kDreamGenFileLoaded, 1)) ? guest::rd<uint8_t>(g_fh + L::kDreamGenFileLoaded) : 0xff;
            const uint32_t g_rdy = (gobj && guest::ok(gobj + L::kDreamGenReady, 4)) ? guest::rd<uint32_t>(gobj + L::kDreamGenReady) : 0xffffffffu;
            auto loader_ok = [&](uint64_t slot) -> uint32_t {
                if (!slot) return 0xffffffffu;
                const uint64_t p = guest::deref(g_base + slot);
                const uint64_t o = p ? guest::deref(p) : 0;
                return (o && guest::ok(o + L::kStageAssetLoaderReady, 4)) ? guest::rd<uint32_t>(o + L::kStageAssetLoaderReady) : 0xffffffffu;
            };
            NXLOG_I(kTag,
                    "%s trip: loader state %u stall %.1fs (stage %d, mesh_prog %.3f, mesh_gate %u, gen_done %u, gen_prog %.2f, "
                    "GM+0x10 0x%x, GM_dream %u, dream phase %u leave %u flag %u, seed 0x%08x theme %u themed %u, "
                    "ldr1 %u ldr2 %u gen_file %u gen_ready %u)",
                    g_who, s, t - g_loader_since, stage(g_base), prog, mesh_gate, gen_done, gen_prog, gm10, gm41, d_ph, d_lv, d_fl,
                    g_seed, g_theme, g_themed, loader_ok(L::kStageAssetLoader1), loader_ok(L::kStageAssetLoader2), g_fok, g_rdy);
        }
        return 0;
    }
    if (ld != g_loader || g_loader_state == 0xffffffffu || s < g_loader_state) ++g_area_loads;
    // #1270: offline Dream Island shares stage 12 with Palette Town. If Palette Town was visited (kVisitedBits bit 12),
    // f_71000c7320 sets GM + kStateLoadKind = 1, which makes loader state 1 (f_710025e040 -> f_7100610d48) read STGDAT12.BIN.
    // Force kStateLoadKind = 0 before state 1 runs so neither server nor client reads STGDAT12.BIN for a Dream Island.
    if (s == 1 && dream::active(g_base)) {
        const uint64_t gm = game_state(g_base);
        g_dream_clear_visited = (stage(g_base) == L::kStageDreamOffline) && !visited(L::kStageDreamOffline);
        if (gm && guest::ok(gm + L::kStateLoadKind, 4) && guest::rd<uint32_t>(gm + L::kStateLoadKind) == 1) {
            guest::wr<uint32_t>(gm + L::kStateLoadKind, 0);
            NXLOG_I(kTag, "%s trip: Dream Island load (stage %d, dream mark 1): kStateLoadKind 1 -> 0 so STGDAT%02d.BIN is not read", g_who,
                    stage(g_base), stage(g_base));
        }
    }
    // f_71000baa80 (loader state 4) sets kVisitedBits bit 12 when kStateLoadKind == 0; restore it on the server if Palette Town was unvisited.
    if (s == 7 && g_dream_clear_visited) {
        g_dream_clear_visited = false;
        if (std::strcmp(g_who, "server") == 0) {
            const uint64_t r = save_root(g_base);
            if (r) {
                guest::wr<uint32_t>(r + L::kVisitedBits, guest::rd<uint32_t>(r + L::kVisitedBits) & ~(1u << L::kStageDreamOffline));
                NXLOG_I(kTag, "%s trip: Dream Island load cleared transient kVisitedBits bit %u (Palette Town was unvisited)", g_who,
                        L::kStageDreamOffline);
            }
        }
    }
    NXLOG_I(kTag, "%s trip: stage loader 0x%llx state %u -> %u (%.2f s in the last; stage %d, load kind %u, visited bits 0x%08x)", g_who,
            static_cast<unsigned long long>(ld), g_loader_state, s, g_loader_since ? t - g_loader_since : 0.0, stage(g_base),
            game_state(g_base) ? guest::rd<uint32_t>(game_state(g_base) + L::kStateLoadKind) : 0, visited_word(g_base));
    if (s == L::kLoaderSettled) {
        if (!g_gates_cached.load(std::memory_order_relaxed)) {
            for (auto& g : g_first_gate) g.store(0xff, std::memory_order_relaxed);
            for (uint32_t i = 0; i <= kMaxStage; ++i) {
                const uint8_t st = index_stage(c, i);
                if (st && st <= kMaxStage && g_first_gate[st].load(std::memory_order_relaxed) == 0xff)
                    g_first_gate[st].store(static_cast<uint8_t>(i), std::memory_order_relaxed);
            }
            g_gates_cached.store(true, std::memory_order_release);
        }
        const uint64_t gm = game_state(g_base);
        const uint8_t arrive_home = gm && guest::ok(gm + L::kStateArriveHome, 1) ? guest::rd<uint8_t>(gm + L::kStateArriveHome) : 0;
        const uint64_t r = save_root(g_base);
        const uint16_t home_room = r && guest::ok(r + L::kHomeRecord, 8) ? guest::rd<uint16_t>(r + L::kHomeRecord) : 0;
        const uint32_t home_flag = r && guest::ok(r + L::kHomeRecord, 8) ? guest::rd<uint32_t>(r + L::kHomeRecord + 4) : 0;
        NXLOG_I(kTag, "%s trip: arrival settled (stage %d, arrive_home %u [%s], home_record room=%u flag=%u)", g_who, stage(g_base),
                arrive_home, arrive_home ? "home-return/0xeb2" : "area-entrance", home_room, home_flag);
    }
    if (s == L::kLoaderArrival && g_before_arrival) g_before_arrival();
    g_loader_state = s;
    g_loader = ld;
    g_loader_since = t;
    return 0;
}

int refuse_travel(::Ctx* c, uint64_t, void*) {
    c->x[0] = 0;
    return 1;
}

int on_dream_enter(::Ctx* c, uint64_t pc, void* opaque) {
    if (g_on_dream_enter) {
        const auto seed = static_cast<uint32_t>(c->x[2]);
        const auto theme = static_cast<uint16_t>(c->x[3]);
        const auto themed = static_cast<uint8_t>(c->x[4] & 1u);
        const auto param = static_cast<uint16_t>(c->x[5]);
        const float scale = c->v[0].f[0];
        NXLOG_I(kTag, "%s trip: kDreamIslandEnter held back (seed 0x%08x theme %u themed %u param %u scale %.2f)", g_who, seed, theme, themed,
                param, scale);
        g_on_dream_enter(seed, theme, themed, param, scale);
    }
    return refuse_travel(c, pc, opaque);
}

int on_dream_leave(::Ctx* c, uint64_t pc, void* opaque) {
    if (g_on_dream_leave) {
        NXLOG_I(kTag, "%s trip: kDreamIslandLeave held back (stage %d)", g_who, stage(g_base));
        g_on_dream_leave();
    }
    return refuse_travel(c, pc, opaque);
}

uint8_t index_stage(::Ctx* c, uint32_t index) {
    if (index > kMaxStage) return 0;
    const uint64_t s = guest::call(c, g_base + L::kIndexStage, index, 0, 0, 0, 0, guest::scratch(c)) & 0xff;
    return s <= kMaxStage ? static_cast<uint8_t>(s) : 0;
}

void report(const Move& m, bool gate) {
    NXLOG_I(kTag, "%s trip: the game's own %s to %s is held back (now at stage %d)", g_who, gate ? "walk through an area gate" : "move",
            describe(m).c_str(), stage(g_base));
    if (g_on_move) g_on_move(m, gate);
}

// Only an area gate starts a cross-stage passage. Ordinary doors stay native.
int on_gate_entry(::Ctx* c, uint64_t pc, void* opaque) {
    const uint64_t base = g_base, trigger = c->x[0];
    const uint64_t rm = guest::rd<uint64_t>(base + L::kRoomManager);
    if (!guest::ok(rm, 8) || !guest::ok(trigger + L::kTriggerKey, 6)) return 0;
    const uint64_t sp = guest::scratch(c);
    guest::wr<uint32_t>(sp + 0x10, guest::rd<uint32_t>(trigger + L::kTriggerKey));
    guest::wr<uint16_t>(sp + 0x14, guest::rd<uint16_t>(trigger + L::kTriggerKey + 4));
    const uint64_t door = guest::call(c, base + L::kRoomFind, rm, sp + 0x10, 0, 0, 0, sp);
    if (!guest::ok(door, 8)) return 0;
    const uint64_t vt = guest::rd<uint64_t>(door);
    if (!vt || !guest::ok(vt + L::kDoorVtIsAreaGate, 8)) return 0;
    const uint64_t is_gate_fn = guest::rd<uint64_t>(vt + L::kDoorVtIsAreaGate);
    if (!is_gate_fn || !(guest::call(c, is_gate_fn, door, 0, 0, 0, 0, sp) & 1u)) return 0;
    const int8_t gate = guest::ok(door + L::kDoorGate, 1) ? guest::rd<int8_t>(door + L::kDoorGate) : int8_t{-1};
    if (gate >= 0) {
        gate_move(c, static_cast<uint32_t>(guest::call(c, base + L::kGateIndex, static_cast<uint8_t>(gate), 0, 0, 0, 0, sp) & 0xff));
    }
    return refuse_travel(c, pc, opaque);
}

int on_filer(::Ctx* c, uint64_t pc, void* opaque) {
    if (g_filing) return 0;
    // The visitor's initial snapshot load still uses the native stage filers.
    if (g_stage_ready && !g_stage_ready(g_base)) return 0;
    Move m;
    if (pc == g_base + L::kMoveByIndex) {
        m.filer = Filer::ByIndex;
        m.index = static_cast<uint32_t>(c->x[1]);
        m.w[0] = static_cast<uint32_t>(c->x[2]);
        m.stage = index_stage(c, m.index);
    } else {
        m.stage = static_cast<uint8_t>(c->x[1]);
        for (int i = 0; i < 4; ++i) m.w[i] = static_cast<uint32_t>(c->x[2 + i]);
        if constexpr (kGameBuild >= 300)
            if ((c->x[6] | c->x[7]) & 0xff)
                NXLOG_W(kTag, "%s trip: the game's own move has the new flags %u %u, which are not passed on", g_who, unsigned(c->x[6] & 0xff),
                        unsigned(c->x[7] & 0xff));
    }
    report(m, false);
    return refuse_travel(c, pc, opaque);
}

int on_visited_writer(::Ctx*, uint64_t, void*) {
    if (!g_base) return 0;
    NXLOG_I(kTag, "%s trip: the loader's visited-bit writer runs (stage %d, visited bits 0x%08x before)", g_who, stage(g_base),
            visited_word(g_base));
    return 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base, const char* who, bool (*stage_ready)(uint64_t)) {
    g_base = base;
    g_who = who;
    g_stage_ready = stage_ready;
    hooks.add_entry(base + L::kGateEntry, &on_gate_entry);
    hooks.add_entry(base + L::kDreamIslandEnter, &on_dream_enter);
    hooks.add_entry(base + L::kDreamIslandLeave, &on_dream_leave);
    hooks.add_entry(base + L::kMoveByStage, &on_filer);
    hooks.add_entry(base + L::kMoveByIndex, &on_filer);
    hooks.add_entry(base + L::kLeaveStep, &on_leave_step);
    hooks.add_entry(base + L::kLoaderStep, &on_loader_step);
    hooks.add_entry(base + L::kVisitedWriter, &on_visited_writer);
}

// A fade or blocked input later in the session must never reopen the join exception.
void finish_join() { g_stage_ready = nullptr; }

void gate_move(::Ctx* c, uint32_t index) {
    Move m;
    m.filer = Filer::ByIndex;
    m.index = index;
    m.stage = index_stage(c, index);
    report(m, true);
}

void set_on_move(OnMove f) { g_on_move = f; }
void set_on_dream(OnDreamEnter enter, OnDreamLeave leave) {
    g_on_dream_enter = enter;
    g_on_dream_leave = leave;
}
void set_may_unload(bool (*may)()) { g_may_unload = may; }
void set_before_arrival(void (*f)()) { g_before_arrival = f; }

void reset() {
    finish_join();
    g_base = 0;
    g_on_move = nullptr;
    g_on_dream_enter = nullptr;
    g_on_dream_leave = nullptr;
    g_may_unload = nullptr;
    g_before_arrival = nullptr;
    g_filing = g_unload_waits = g_dream_clear_visited = false;
    g_area_loads = 0;
    g_leave_state = g_loader_state = 0xffffffffu;
    g_leave_seq = g_loader = 0;
    g_leave_since = g_loader_since = 0;
    g_gates_cached.store(false, std::memory_order_release);
    for (auto& g : g_first_gate) g.store(0xff, std::memory_order_relaxed);
}

uint64_t game_state(uint64_t base) {
    const uint64_t gm = guest::rd<uint64_t>(base + L::kGameState);
    return guest::ok(gm, L::kTripRecord + 4) ? gm : 0;
}

int stage(uint64_t base) {
    const uint64_t gm = game_state(base);
    return gm ? guest::rd<uint8_t>(gm + L::kStateStage) : -1;
}

uint32_t phase(uint64_t base) {
    const uint64_t gm = game_state(base);
    return gm ? guest::rd<uint32_t>(gm + L::kTripRecord) : 0;
}

uint32_t loader_state() { return g_loader_state; }

bool visited(uint8_t target) {
    if (!g_base || target > kMaxStage) return false;
    return (visited_word(g_base) & (1u << target)) != 0;
}

uint8_t first_gate_index(uint8_t target) {
    if (!g_gates_cached.load(std::memory_order_acquire) || target > kMaxStage) return 0xff;
    return g_first_gate[target].load(std::memory_order_relaxed);
}

uint32_t area_loads() { return g_area_loads; }

std::string describe(const Move& m) {
    char b[96];
    if (m.filer == Filer::ByIndex) std::snprintf(b, sizeof b, "stage %u (destination %u, flag %u)", m.stage, m.index, m.w[0]);
    else std::snprintf(b, sizeof b, "stage %u (flags %u %u %u %u)", m.stage, m.w[0], m.w[1], m.w[2], m.w[3]);
    return b;
}

bool scene_running(uint64_t base) {
    const uint64_t gm = game_state(base);
    const uint64_t scene = gm ? guest::rd<uint64_t>(gm + L::kStateSceneObj) : 0;
    if (!scene || !guest::ok(scene + L::kSceneState, L::kSceneHold - L::kSceneState + 8)) return false;
    const uint32_t s = guest::rd<uint32_t>(scene + L::kSceneState);
    return (s >= L::kSceneRunningFirst && s <= L::kSceneRunningLast) || guest::rd<uint64_t>(scene + L::kSceneHold) != 0;
}

bool idle(uint64_t base, std::string* why) {
    std::string w;
    if (!game_state(base)) w = "no game state";
    else if (phase(base) < L::kTripRecordReady) w = "a move is under way (record phase " + std::to_string(phase(base)) + ")";
    else if (g_loader_state == 0xffffffffu || g_loader_state < L::kLoaderSettled) w = "the area is still loading";
    if (why) *why = w;
    return w.empty();
}

bool map_flag(::Ctx* c, uint64_t base, uint8_t stage) {
    if (stage != L::kPaletteTown || !(guest::call(c, base + L::kPaletteAsk, 0, 0, 0, 0, 0, guest::scratch(c)) & 1)) return false;
    const uint64_t p = guest::rd<uint64_t>(base + L::kFlagRoot);
    const uint64_t root = guest::ok(p, 8) ? guest::rd<uint64_t>(p) : 0;
    return root && guest::ok(root + L::kPaletteFlag, 1) && ((guest::rd<uint8_t>(root + L::kPaletteFlag) >> 1) & 1);
}

void set_visited(uint64_t base, uint8_t stage) {
    const uint64_t r = save_root(base);
    if (!r || stage > kMaxStage) return;
    guest::wr<uint32_t>(r + L::kVisitedBits, guest::rd<uint32_t>(r + L::kVisitedBits) | (1u << stage));
}

bool file(::Ctx* c, uint64_t base, Move* m, std::string* why) {
    if (!idle(base, why)) return false;
    if (m->filer == Filer::ByIndex) m->stage = index_stage(c, m->index);
    if (!m->stage) {
        *why = "the destination names no area";
        return false;
    }
    // The map files a return home. Check the destination stage's home bit in m_stageHistoryVer2 (not the old area's STGDAT):
    // without a home there the game would stop arrival with its "home could not be found" event.
    const uint64_t r = save_root(base);
    if (m->filer == Filer::ByStage && m->w[1] && r && m->stage < L::kStageHistoryStages &&
        guest::ok(r + L::kSaveStageHistory + m->stage * L::kStageHistoryStride, 1) &&
        !(guest::rd<uint8_t>(r + L::kSaveStageHistory + m->stage * L::kStageHistoryStride) & L::kStageHistoryHome))
        m->w[1] = 0;
    const uint64_t rec = game_state(base) + L::kTripRecord;
    g_filing = true;
    if (m->filer == Filer::ByIndex) guest::call(c, base + L::kMoveByIndex, rec, m->index, m->w[0], 0, 0, guest::scratch(c));
    else guest::call_n<8>(c, base + L::kMoveByStage, {rec, m->stage, m->w[0], m->w[1], m->w[2], m->w[3], 0, 0}, guest::scratch(c));   // the last two: 3.0.0
    g_filing = false;
    NXLOG_I(kTag, "%s trip: filed %s from stage %d: record phase 0x%x, scene %s", g_who, describe(*m).c_str(), stage(base), phase(base),
            scene_running(base) ? "running" : "free");
    if (phase(base) < L::kTripRecordReady) return true;
    *why = "the game did not take the move";
    return false;
}

}  // namespace nxrt::games::pkp::world::trip
