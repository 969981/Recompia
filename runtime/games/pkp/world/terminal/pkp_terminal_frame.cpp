// SPDX-License-Identifier: GPL-3.0-or-later
// Zero-up client frame for recompia-world (pkp_terminal_frame.h).
#include "world/terminal/pkp_terminal_frame.h"

#include <atomic>
#include <cstdint>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::terminal::frame {
namespace {

namespace L = layout;
using proto::kTag;

// Verified main-relative addresses for zero-up frame replacement and outside-frame cut-roots:
constexpr uint64_t kFrameInWorld = 0xb8400;     // primary in-world frame (~60 calls -> replaced with A1/A2/A6 minimum)
constexpr uint64_t kFrameAltArm = 0xb8180;      // alternate frame arm (cutscene/paused -> replaced with same minimum)

// Verified A1/A2/A6 minimum calls invoked inside the zero-up frame:
constexpr uint64_t kStageBringUp = 0xb93fc;     // A1: 23-state stage/HUD/lighting bring-up FSM (x0 = *(*(main+0x3483fd8)))
constexpr uint64_t kWindAndShader = 0xb99c0;    // A6: cosmetic wind & shader time (x0 = *(*(main+0x3484040)))
constexpr uint64_t kMovementMgr = 0x69f160;     // A2: slot-0 movement components (x0 = *(*(main+0x3484008)))
constexpr uint64_t kPlayerCtrl = 0x300080;      // A2: slot-0 locomotion/stick controller (x0 = *(GM + 0xa0); non-jump buttons masked)
constexpr uint64_t kEnvRender = 0x1e31c0;       // A6: env/sky/lighting render uniforms (x0 = *(*(main+0x3484058)), 0, 1)
constexpr uint64_t kActorModelSync = 0x26b0f0;  // A1/A2: actor model/anim sync (with vt+0x108 AI/logic cut)
constexpr uint64_t kActorPostSync = 0x26da4c;   // A1/A2: actor post-update
constexpr uint64_t kChunkMeshStep = 0xbada0;    // A1: focus pos + chunk/terrain mesh updater 0x2015a0 (x0 = *(*(main+0x3483b10)))
constexpr uint64_t kStageChangeFsm = 0xbaf54;   // A1: stage-change FSM (x0 = GM + 0x3bb600)
constexpr uint64_t kGlowDraw1 = 0x97d280;       // A1: dig-spot glow draw pass 1 (skips 0x97d920 host logic)
constexpr uint64_t kGlowDraw2 = 0x97d3e0;       // A1: dig-spot glow draw pass 2
constexpr uint64_t kGlowDraw3 = 0x97d660;       // A1: dig-spot glow draw pass 3

// GOT pointers for the managers above (main-relative):
constexpr uint64_t kGotStageBringUp = 0x3483fd8;
constexpr uint64_t kGotWind = 0x3484040;
constexpr uint64_t kGotMovement = 0x3484008;
constexpr uint64_t kGotCameraMgr = 0x3483df8;
constexpr uint64_t kGotChunkMesh = 0x3483b10;
constexpr uint64_t kGotEnvRender = 0x3484058;
constexpr uint64_t kGotReadyA = 0x3484030;
constexpr uint64_t kGotReadyB = 0x3484038;
constexpr uint64_t kGmPlayerCtrlOff = 0xa0;
constexpr uint64_t kGmStageChangeOff = 0x3bb600;
constexpr uint64_t kPadBytesOff = 1704;         // [main + L::kInputMgr] + 1704..1719: 16 button bytes (code 7 = B/jump)

// Outside-0xb8400 cut-roots (0x3128a0 is already uncalled once 0x300080 is omitted from 0xb8400, and own_player logs it):
constexpr uint64_t kGmPostFrame = 0xbb244;      // placed-object vt+0xb8 (0x76df60), drops, weather, world frame, followers
constexpr uint64_t kTargetScan = 0x2de8d4;      // client target/placement preview scan (inside 0x288b3c)
constexpr uint64_t kAutoPickup = 0x3fb9e0;      // walk-over auto-pickup (only non-button caller of 0x9cdba0)
constexpr uint64_t kResidentAi = 0x298b20;      // resident vt+0x108 AI
constexpr uint64_t kPlayerLogic = 0x2d9b20;     // player vt+0x108 tool/HUD/ray logic

uint64_t g_base = 0;
std::atomic<uint64_t> g_zero_frames{0};

uint64_t got_obj(uint64_t got_rel) {
    const uint64_t slot = guest::deref(g_base + got_rel);
    return slot ? guest::deref(slot) : 0;
}

void call_f(::Ctx* c, uint64_t fn_rel, uint64_t x0, float dt) {
    if (!x0) return;
    c->v[0].d[0] = 0;
    c->v[0].d[1] = 0;
    c->v[0].f[0] = dt;
    guest::call(c, g_base + fn_rel, x0);
}

void tick_camera(::Ctx* c, uint64_t gm, float dt) {
    if (!gm || !guest::ok(gm + 0x10, 1) || !(guest::rd<uint8_t>(gm + 0x10) & 0x20)) return;
    const uint64_t cm = got_obj(kGotCameraMgr);
    if (!cm || !guest::ok(cm + 0xcca, 1) || guest::rd<uint8_t>(cm + 0xcca) == 0) return;
    const int8_t idx = static_cast<int8_t>(guest::rd<uint8_t>(cm + 0xcc8));
    if (idx < 0 || idx >= 16) return;
    const uint64_t cam = guest::rd<uint64_t>(cm + 0xc58 + static_cast<uint64_t>(idx) * 8);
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

void mark_ready_table(uint64_t got_rel) {
    const uint64_t obj = got_obj(got_rel);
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

// Explicit model/animation sync for slot 0 + active puppets only (never runs 0x288574 AI/logic over all actors).
void sync_puppets(::Ctx* c, float dt) {
    const uint64_t pm = guest::deref(g_base + L::kPlayerManager);
    if (!pm || !guest::ok(pm + L::kManagerKind2 + L::kManagerKind2Count * 8, 8)) return;

    auto sync_one = [&](uint64_t actor, bool is_own) {
        if (!actor || !guest::ok(actor, 8)) return;
        const uint64_t vt = guest::rd<uint64_t>(actor);
        if (is_own && vt && guest::ok(vt + 0x58, 8)) {
            if (const uint64_t pre_fn = guest::rd<uint64_t>(vt + 0x58)) {
                c->v[0].d[0] = 0;
                c->v[0].d[1] = 0;
                c->v[0].f[0] = dt;
                guest::call(c, pre_fn, actor);
            }
        }
        c->v[0].d[0] = 0;
        c->v[0].d[1] = 0;
        c->v[0].f[0] = dt;
        guest::call(c, g_base + kActorModelSync, actor);
        c->v[0].d[0] = 0;
        c->v[0].d[1] = 0;
        c->v[0].f[0] = dt;
        guest::call(c, g_base + kActorPostSync, actor, 0);
        // Commit skeleton & world render transform (vt+0x60 = 0x273a44, normally called by 0x288c80 inside 0xbb244)
        if (vt && guest::ok(vt + 0x60, 8)) {
            if (const uint64_t post_fn = guest::rd<uint64_t>(vt + 0x60)) {
                c->v[0].d[0] = 0;
                c->v[0].d[1] = 0;
                c->v[0].f[0] = dt;
                guest::call(c, post_fn, actor);
            }
        }
    };

    for (unsigned i = 0; i < L::kManagerPlayers; ++i)
        sync_one(guest::rd<uint64_t>(pm + L::kManagerPlayer + uint64_t{i} * 8), i == 0);
    for (unsigned i = 0; i < L::kManagerKind2Count; ++i)
        sync_one(guest::rd<uint64_t>(pm + L::kManagerKind2 + uint64_t{i} * 8), false);
}

int on_zero_up_frame(::Ctx* c, uint64_t, void*) {
    if (!g_base || !world::players::world_up(g_base)) return 0;
    const uint64_t gm = c->x[0];
    const float dt = c->v[0].f[0];
    const uint64_t n = g_zero_frames.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n == 1)
        NXLOG_I(kTag, "zero-up frame: active (0xb8400/0xb8180 replaced with A1/A2/A6 minimum + pure puppet sync)");

    // 1. A1: Stage bring-up / sky-sun lighting FSM
    call_f(c, kStageBringUp, got_obj(kGotStageBringUp), dt);
    // 2. A6: Cosmetic wind & shader time
    call_f(c, kWindAndShader, got_obj(kGotWind), dt);
    // 2b. A2: Slot-0 locomotion/stick controller (0x300080) with non-jump action buttons masked off so native gameplay/menus never fire
    if (gm && guest::ok(gm + kGmPlayerCtrlOff, 8)) {
        if (const uint64_t pctrl = guest::rd<uint64_t>(gm + kGmPlayerCtrlOff)) {
            const uint64_t imgr = guest::deref(g_base + L::kInputMgr);
            uint8_t saved[16] = {};
            const bool have_pad = imgr && guest::ok(imgr + kPadBytesOff, 16);
            if (have_pad) {
                for (int i = 0; i < 16; ++i) {
                    saved[i] = guest::rd<uint8_t>(imgr + kPadBytesOff + static_cast<uint64_t>(i));
                    if (i != 7) guest::wr<uint8_t>(imgr + kPadBytesOff + static_cast<uint64_t>(i), 0);   // keep only B (jump)
                }
            }
            call_f(c, kPlayerCtrl, pctrl, dt);
            if (have_pad) {
                for (int i = 0; i < 16; ++i) guest::wr<uint8_t>(imgr + kPadBytesOff + static_cast<uint64_t>(i), saved[i]);
            }
        }
    }
    // 3. A2: Slot-0 movement components
    call_f(c, kMovementMgr, got_obj(kGotMovement), dt);
    // 4. A2: Active camera update
    tick_camera(c, gm, dt);
    // 5. A1/A2: Explicit slot-0 + puppet model/anim sync (vt+0x108 AI/logic cut)
    sync_puppets(c, dt);
    // 6. A1: Local resource-ready flags
    mark_ready_table(kGotReadyA);
    mark_ready_table(kGotReadyB);
    // 7. A1: Focus pos + chunk/terrain mesh updater (0x2015a0)
    call_f(c, kChunkMeshStep, got_obj(kGotChunkMesh), dt);
    // 7b. A6: Env/sky/lighting render uniforms (0x1e31c0)
    if (const uint64_t env = got_obj(kGotEnvRender)) {
        c->v[0].d[0] = 0;
        c->v[0].d[1] = 0;
        c->v[0].f[0] = dt;
        guest::call(c, g_base + kEnvRender, env, 0, 1);
    }
    // 8. A1: Dig-spot glow visual draw passes (skips 0x97d920 generation/table logic)
    if (const uint64_t fm = guest::deref(g_base + L::kDigSpotRoot)) {
        const uint64_t rm = fm + L::kDigSpotManager;
        if (guest::ok(rm, 0x20)) {
            guest::call(c, g_base + kGlowDraw1, rm);
            guest::call(c, g_base + kGlowDraw2, rm);
            guest::call(c, g_base + kGlowDraw3, rm);
        }
    }
    // 9. A1: Stage-change FSM (for server-commanded travel)
    if (gm) call_f(c, kStageChangeFsm, gm + kGmStageChangeOff, dt);
    // 10. A1: Lift any black fade curtain / script hold left by the cut stage-entry event (3737)
    if (n == 1 || (n % 30) == 0) {
        const bool out = guest::call(c, g_base + L::kFadeIsOut, 0) != 0;
        const bool busy = guest::call(c, g_base + L::kFadeBusy, 0) != 0;
        if (out && !busy) {
            guest::call_nf<5, 1>(c, g_base + L::kFadeIn, {0, 0, 0, 0, 0}, {0.3f});
            guest::call_nf<1, 1>(c, g_base + L::kSlotHoldRelease, {0}, {-1.0f});
            NXLOG_I(kTag, "zero-up frame: lifted black fade curtain (0xa9fa34 0.3 s) and released script hold on slot 0");
        }
        if (const uint64_t own = world::players::in_slot(g_base, 0)) {
            if (guest::ok(own + L::kInputLock, 1)) {
                const uint8_t f = guest::rd<uint8_t>(own + L::kInputLock);
                if (f & L::kInputLockBit) guest::wr<uint8_t>(own + L::kInputLock, static_cast<uint8_t>(f & ~L::kInputLockBit));
            }
        }
    }

    return 1;
}

int cut_void(::Ctx*, uint64_t, void*) { return (g_base && world::players::world_up(g_base)) ? 1 : 0; }

// Player vt+0x108 (0x2d9b20): allow ONLY on own player (PM slot 0) for A2 locomotion state machine;
// cut on all remote player puppets (PM slots 1..3).
int cut_remote_player_logic(::Ctx* c, uint64_t, void*) {
    if (!g_base || !world::players::world_up(g_base)) return 0;
    const uint64_t own = world::players::in_slot(g_base, 0);
    return (own && c->x[0] == own) ? 0 : 1;
}

// Entry hook on 0x3128a0 (L::kInputUpdate): clear all 13 native gameplay action button bytes in
// comp + L::kInputHeld + id so native Bag/A/ZR/ZL/D-Pad/menus never fire while left-stick locomotion
// and jump stay 100% live for A2. Returns 0 so own_player's logger and stick update continue.
int mask_native_actions(::Ctx* c, uint64_t, void*) {
    if (!g_base || !world::players::world_up(g_base)) return 0;
    const uint64_t comp = c->x[0];
    const uint64_t ids = guest::deref(g_base + L::kInputActionIds);
    if (comp && ids && guest::ok(ids, L::kInputActions * 2)) {
        for (unsigned i = 0; i < L::kInputActions; ++i) {
            const uint16_t id = guest::rd<uint16_t>(ids + 2 * i);
            if (guest::ok(comp + L::kInputHeld + id, 1)) guest::wr<uint8_t>(comp + L::kInputHeld + id, 0);
        }
    }
    return 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    g_zero_frames.store(0, std::memory_order_relaxed);
    hooks.add_entry(base + kFrameInWorld, &on_zero_up_frame);
    hooks.add_entry(base + kFrameAltArm, &on_zero_up_frame);
    hooks.add_entry(base + kGmPostFrame, &cut_void);
    hooks.add_entry(base + kTargetScan, &cut_void);
    hooks.add_entry(base + kAutoPickup, &cut_void);
    hooks.add_entry(base + kResidentAi, &cut_void);
    hooks.add_entry(base + kPlayerLogic, &cut_remote_player_logic);
    hooks.add_entry(base + L::kInputUpdate, &mask_native_actions);
    NXLOG_I(kTag, "zero-up frame: installed (0xb8400/0xb8180 + outside-frame cuts 0xbb244, 0x2de8d4, 0x3fb9e0, 0x298b20, remote 0x2d9b20, 0x3128a0 action mask)");
}

void remove() {
    if (g_base)
        NXLOG_I(kTag, "zero-up frame: removed (%llu frames run)",
                static_cast<unsigned long long>(g_zero_frames.load(std::memory_order_relaxed)));
    g_base = 0;
}

}  // namespace nxrt::games::pkp::world::terminal::frame
