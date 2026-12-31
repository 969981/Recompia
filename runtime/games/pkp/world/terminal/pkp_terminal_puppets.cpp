// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client pure puppet & slot-0 render/animation pipeline (pkp_terminal_puppets.h).
#include "world/terminal/pkp_terminal_puppets.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/mods.h"
#include "world/client/pkp_world_replica.h"
#include "world/shared/pkp_world_anim.h"
#include "world/shared/pkp_world_bubbles.h"
#include "world/shared/pkp_world_players.h"
#include "world/terminal/pkp_terminal_wall.h"

namespace nxrt::games::pkp::world::terminal::puppets {
namespace {

namespace L = layout;
constexpr const char* kTag = "world";
constexpr float kFreedRise = 50.0f;   // half a block: more than a step or a jump gains in one frame

void set_s0(::Ctx* c, float dt) {
    c->v[0].d[0] = 0;
    c->v[0].d[1] = 0;
    c->v[0].f[0] = dt;
}

void call_dt(::Ctx* c, uint64_t fn, uint64_t actor, float dt) {
    set_s0(c, dt);
    guest::call(c, fn, actor);
}

void call_vt(::Ctx* c, uint64_t actor, uint64_t vt_off, float dt, bool with_dt) {
    if (!actor || !guest::ok(actor, 8)) return;
    const uint64_t vt = guest::rd<uint64_t>(actor);
    if (!vt || !guest::ok(vt + vt_off, 8)) return;
    const uint64_t fn = guest::rd<uint64_t>(vt + vt_off);
    if (!fn) return;
    if (with_dt) set_s0(c, dt);
    guest::call(c, fn, actor);
}

uint16_t call_u16(::Ctx* c, uint64_t actor, uint64_t vt_off) {
    return static_cast<uint16_t>(guest::call(c, guest::rd<uint64_t>(guest::rd<uint64_t>(actor) + vt_off), actor) & 0xffff);
}

// The form part of the player's own per-frame step (kActorVtPreStep), which puppet_pre_step replaces for other players' bodies: the game
// compares the form the online record wants with the body's, asks for it, and rebuilds the body. Returns the requested form for
// form_settle after the step. The rebuild makes the body again as a spawn does, and like a spawn it reads and writes back records of that
// player (its ability points, unchanged), so it runs in the owner scope.
// It waits while the game counts this body as its own, which it does for everyone until the own player is placed: the rebuild would then
// also do what it does for the own player.
uint16_t form_step(::Ctx* c, uint64_t base, uint64_t actor) {
    if constexpr (L::kFormRebuild == 0) return 0;
    const uint64_t request = actor + L::kFormRequest;
    if (!guest::ok(actor + L::kPlayerForm, 8) || !guest::ok(request, 0x20)) return 0;
    if (call_u16(c, actor, L::kActorVtMoveGate) & 1) return 0;
    const uint16_t wanted = call_u16(c, actor, L::kPlayerVtWantedForm), now = call_u16(c, actor, L::kActorCharaNumber);
    if (wanted != now && (call_u16(c, actor, L::kPlayerVtFormAtOnce) & 1)) {
        const uint64_t sp = guest::scratch(c);
        std::memset(reinterpret_cast<void*>(sp), 0, 0x18);   // 3.0.0 reads three more arguments (u8 0) from the stack
        guest::call_n<8>(c, base + L::kFormRequestWrite, {request, wanted, 0, 0, 0, L::kRemoteFormMotion, 0, 0}, sp);
    }
    const uint16_t asked = guest::rd<uint16_t>(request + L::kFormRequestForm);
    if (asked == 0 || asked > L::kFormMax) return 0;
    if (asked != now) {   // the rebuild's own first test
        wall::OwnerScope scope;
        guest::call(c, base + L::kFormRebuild, actor);
    }
    guest::wr<uint16_t>(actor + L::kPlayerFormMotion, guest::rd<uint16_t>(request + L::kFormRequestMotion));
    return asked;
}

void form_settle(::Ctx* c, uint64_t base, uint64_t actor, uint16_t asked) {
    if constexpr (L::kFormSettle == 0) return;
    if (asked && guest::rd<uint64_t>(actor + L::kPlayerCharaRef)) guest::call(c, base + L::kFormSettle, actor, asked);
}

// The air bubble under water. The game runs it in the player's own per-frame step, which another player's body does not run here. Its
// owner's game says whether it is in water (anim::show_water), and only the bubble's own step runs: the rest of the water part works that
// out from this game's input and replication. A small bridge.
void bubble_step(::Ctx* c, uint64_t base, uint64_t actor, float dt) {
    if constexpr (L::kPlayerBubbleStep == 0) return;
    const uint64_t water = actor + L::kPlayerWater;
    if (!guest::ok(water, L::kWaterIn + 1)) return;
    const uint8_t was = anim::bubble_state(actor);
    call_dt(c, base + L::kPlayerBubbleStep, water, dt);
    const uint8_t now = anim::bubble_state(actor);
    static unsigned changes = 0;   // game thread
    if (now != was && (++changes <= 200 || changes % 50 == 0))
        NXLOG_I(kTag, "puppets: air bubble of member %u: state %u -> %u (in water %u, change %u)",
                (guest::rd<uint16_t>(actor + L::kPlayerActorId) & 0xfff) - 1u, was, now,
                guest::rd<uint8_t>(water + L::kWaterIn), changes);
}

// A creature's bubble timers (friendship heart +0x20, timed speech bubble +0x28). The game ticks them in the creature's logic step,
// which does not run on client puppets; without this, a heart or timed bubble stays on screen forever (#1662).
void creature_bubble_timers(::Ctx* c, uint64_t base, uint64_t actor, float dt) {
    if constexpr (L::kBubbleTimerStep == 0) return;
    if (const uint64_t view = world::bubbles::view_of(c, actor)) {
        call_dt(c, base + L::kBubbleTimerStep, view, dt);
        // Persistent bubbles (flags & 0x1, e.g. first-meeting icon=69) never expire on a host, but f_710042c580 applies a 20 s
        // safety cap when kIsVisitor() is true. Keep the timer alive until the server's bubble_sync clears the layer (#1710).
        if (guest::rd<uint8_t>(view + L::kBubblePersistent) && guest::rd<float>(view + L::kBubbleSpeechTimer) < 10.0f)
            guest::wr<float>(view + L::kBubbleSpeechTimer, 20.0f);
    }
}

// Smooth turns requested on a puppet (script cmd 0x19/0x1c/0x5f or inline talk tags <turn>/<$lookat> via f_71004a2e00)
// write the target yaw to +kActorTurnTarget (idle 2*PI). On a host, the resident/player logic step rotates the actor and
// resets +kActorTurnTarget to 2*PI and +kActorTurnBusy to 0. Because client puppets skip that step, f_71002a6720 (and its
// 4 inlined copies in cmd 0x0b/0x0d/0x48/0x6a) would otherwise report busy until a 500-frame command timeout (#1742) or
// forever in the text writer's wait callback f_7100baa28c (#1740). Finish any pending puppet turn via f_710029fb30.
void puppet_finish_turn(::Ctx* c, uint64_t base, uint64_t actor) {
    if constexpr (L::kActorTurnInstant != 0) {
        if (!actor || !guest::ok(actor + L::kActorTurnTarget, L::kActorTurnBusy - L::kActorTurnTarget + 1)) return;
        static uint32_t logs = 0;
        const float target = guest::rd<float>(actor + L::kActorTurnTarget);
        const bool turning = std::isfinite(target) && std::fabs(target - L::kTurnIdleYaw) > L::kTurnIdleEps;
        const uint8_t busy = guest::rd<uint8_t>(actor + L::kActorTurnBusy);
        if (!turning && !busy) return;
        if (turning) call_dt(c, base + L::kActorTurnInstant, actor, target);
        if (busy) guest::wr<uint8_t>(actor + L::kActorTurnBusy, 0);
        if (++logs <= 40 || logs % 50 == 0) {
            const uint16_t id = guest::ok(actor + L::kPlayerActorId, 2) ? guest::rd<uint16_t>(actor + L::kPlayerActorId) : 0;
            NXLOG_I(kTag, "puppets: finished pending turn on actor 0x%x (target %.3f, busy %u; %u so far)",
                    id, target, busy, logs);
        }
    }
}

// Pure puppet pre-step: wholesale replacement of actor vt+0x58 (0x265780) for non-local actors.
// Runs model/motion-pack loader FSM (0x268a80), render-handle alpha submit (0x109ca4), and all visual
// sub-components; omits OOB respawn warp (0x265844), online-session fade (0x26590c), and deferred warp
// FSM (0x268490 -> 0x275760) which read/write R.
// Another player's form change, which the native step does around this one, is form_step and form_settle (tick).
void puppet_pre_step(::Ctx* c, uint64_t base, uint64_t pm, uint64_t gm, uint64_t actor, float dt, bool creature) {
    if (!actor || !guest::ok(actor + L::kActorOffExtraTimer + 4, 4)) return;

    // 1. The timer clears the arrival fade. A warp owns its own fade on 3.0.0.
    float fade_t = guest::rd<float>(actor + L::kActorOffFadeTimer);
    if (fade_t > 0.0f) {
        fade_t -= dt;
        guest::wr<float>(actor + L::kActorOffFadeTimer, fade_t);
        if (fade_t <= 0.0f) {
            set_s0(c, 0.25f);
            guest::call(c, base + L::kActorFadeSet, actor, L::kActorTimerFade, 0);
            guest::wr<float>(actor + L::kActorOffFadeTimer, 0.0f);
        }
    }

    // 2. Visual / attachment / transform sub-components
    guest::call(c, base + L::kActorPreStepA, actor + L::kActorOffPreA);
    // kActorPreStepA returns early when actor + 0x3a4 (in_talk) is 0 on puppets, leaking <$voicel>'s FLT_MAX eyelid hold (#1712).
    if constexpr (L::kActorVoiceEyePending != 0 && L::kGotSoundMgr != 0 && L::kVoiceIsPlaying != 0 && L::kFacialVoiceEyeOpen != 0) {
        if (guest::ok(actor + L::kActorVoiceEyePending, 1) && guest::rd<uint8_t>(actor + L::kActorVoiceEyePending) != 0) {
            const uint64_t smgr = guest::deref(guest::deref(base + L::kGotSoundMgr));
            if (!smgr || (guest::call(c, base + L::kVoiceIsPlaying, smgr) & 1) == 0) {
                const uint16_t mov = anim::movement_index(c, base, actor);
                guest::call(c, base + L::kFacialVoiceEyeOpen, mov);
                guest::wr<uint8_t>(actor + L::kActorVoiceEyePending, 0);
                static uint32_t reopened = 0;
                if (++reopened <= 100 || reopened % 50 == 0)
                    NXLOG_I(kTag, "puppets: reopened voice-closed eyes on actor 0x%x (mov %u, #%u)",
                            guest::rd<uint16_t>(actor + L::kPlayerActorId), mov, reopened);
            }
        }
    }
    guest::call(c, base + L::kActorPreStepB, actor + L::kActorOffPreB);

    set_s0(c, dt);
    guest::call(c, base + L::kActorSubAnimA, actor + L::kActorOffSubAnim);
    guest::call(c, base + L::kActorSubAnimB, actor + L::kActorOffSubAnim);
    set_s0(c, dt);
    guest::call(c, base + L::kActorSubAnimC, actor + L::kActorOffSubAnim);
    guest::call(c, base + L::kActorSubVisA, actor + L::kActorOffSubVisA);
    guest::call(c, base + L::kActorSubVisB, actor + L::kActorOffSubVisB);
    set_s0(c, dt);
    guest::call(c, base + L::kActorXformStep, actor + L::kActorOffXformStep);
    guest::call(c, base + L::kActorVisStep, actor + L::kActorOffVisStep);

    // 3. Occlusion dither fade + render-manager handle submit (0x109ca4)
    const uint16_t dither_id = guest::rd<uint16_t>(actor + L::kActorOffDitherTarget);
    guest::wr<uint32_t>(actor + L::kActorOffRenderClearA, 0);
    guest::wr<uint16_t>(actor + L::kActorOffRenderClearB, 0);
    if (pm) {
        const uint64_t sp = guest::scratch(c, 0x40);
        guest::wr<uint16_t>(sp, dither_id);
        const uint64_t target = guest::call(c, base + L::kActorFind, pm, sp, 0, 0, 0, sp + 0x20);
        if (target) {
            const bool occ = (guest::call(c, base + L::kActorDitherQuery, target) & 1u) != 0;
            const float want = occ ? 1.0f : 0.0f;
            float alpha = guest::rd<float>(actor + L::kActorDrawAlpha);
            if (std::fabs(alpha - want) > 1e-5f) {
                alpha += occ ? (dt * 10.0f) : (-dt * 10.0f);
                alpha = std::clamp(alpha, 0.0f, 1.0f);
                guest::wr<float>(actor + L::kActorDrawAlpha, alpha);
            }
        }
    }
    if (const uint64_t world = guest::deref(guest::deref(base + L::kGotRenderRoot))) {
        const uint64_t rmgr = world + L::kRenderMgrFromWorld;
        const uint32_t handle = guest::rd<uint32_t>(actor + L::kActorRenderHandle);
        const float alpha = guest::rd<float>(actor + L::kActorDrawAlpha);
        set_s0(c, alpha);
        guest::call(c, base + L::kActorRenderSubmit, rmgr, handle);
    }
    if constexpr (kGameBuild >= 300) guest::call(c, base + L::kActorWornStep, actor + L::kActorOffWornStep);

    // 4. Countdown extra timer (actor + 0x246c); intentionally OMIT deferred warp 0x268490.
    const float extra_t = guest::rd<float>(actor + L::kActorOffExtraTimer);
    if (extra_t > 0.0f) guest::wr<float>(actor + L::kActorOffExtraTimer, extra_t - dt);

    // 5. Edge-detected visibility flag bits 4/5 on actor + 0x245e, then 4-state model loader FSM (0x268a80)
    uint32_t fl = guest::rd<uint32_t>(actor + L::kActorOffEdgeFlags);
    const uint32_t b4 = (fl >> 4) & 1u;
    const uint32_t b5 = (fl >> 5) & 1u;
    if (b4 != b5) {
        set_s0(c, 0.25f);
        guest::call(c, base + L::kActorFadeSet, actor, L::kActorEdgeFade, b4);
        fl = guest::rd<uint32_t>(actor + L::kActorOffEdgeFlags);
        const uint32_t b4_now = (fl >> 4) & 1u;
        const uint8_t vb = guest::rd<uint8_t>(actor + L::kActorOffVisBit);
        guest::wr<uint8_t>(actor + L::kActorOffVisBit, static_cast<uint8_t>((vb & ~2u) | (b4_now << 1)));
        guest::call(c, base + L::kActorFlagSync, actor, 2, b4_now);
        fl = guest::rd<uint32_t>(actor + L::kActorOffEdgeFlags);
    }
    const uint32_t b4_final = (fl >> 4) & 1u;
    guest::wr<uint32_t>(actor + L::kActorOffEdgeFlags, (fl & ~0x30u) | (b4_final << 5));

    guest::call(c, base + L::kActorModelFsm, actor);

    // 6. Post-model attachment & visual updates
    const uint8_t draw_flag = guest::rd<uint8_t>(actor + L::kActorDrawFlag);
    const uint8_t model_flag = guest::rd<uint8_t>(actor + L::kActorModelFlag);
    if (model_flag != 0) {
        call_vt(c, actor, L::kActorVtGetPos, 0.0f, false);
        set_s0(c, dt);
        guest::call(c, base + L::kActorAttachStep, actor + L::kActorOffAttach0);
        if (const uint64_t amgr = guest::deref(guest::deref(base + L::kGotAttachMgr))) {
            const uint8_t ab = guest::rd<uint8_t>(actor + L::kActorOffAttachByte);
            guest::call(c, base + L::kActorAttachNotify, amgr, ab);
        }
    }
    const uint32_t extra_slots = static_cast<uint32_t>(guest::call(c, base + L::kActorAttachSlotCount, 0));
    for (uint32_t i = 0; i < extra_slots && i < 16; ++i) {
        const uint64_t slot = actor + L::kActorOffAttachN + uint64_t{i} * L::kActorAttachSlotStride;
        if (!guest::ok(slot + L::kActorAttachSlotActiveOff, 1) || guest::rd<uint8_t>(slot + L::kActorAttachSlotActiveOff) == 0) continue;
        call_vt(c, actor, L::kActorVtGetPos, 0.0f, false);
        set_s0(c, dt);
        guest::call(c, base + L::kActorAttachStep, slot);
    }
    // #1529: the native step consumes the budget's pending requests before fading. Without its givebacks a crowded area
    // keeps its first models forever. The client lift leaves creature actions to the server.
    if (L::kActorModelDataStep != 0 && creature) {
        guest::call(c, base + L::kActorModelDataStep, actor);
    } else {
        // Only the channel 2 fade for other puppets. The full step can start actions.
        float fade_sec = 0.25f;
        if (const uint64_t cfg_root = guest::deref(guest::deref(base + L::kGotVisCfg))) {
            if (guest::ok(cfg_root + L::kVisCfgPtrOff, 8)) {
                const uint64_t cfg = guest::rd<uint64_t>(cfg_root + L::kVisCfgPtrOff);
                if (cfg && guest::ok(cfg + L::kActorVisFadeMsOff, 4))
                    fade_sec = static_cast<float>(guest::rd<int32_t>(cfg + L::kActorVisFadeMsOff)) / 1000.0f;
            }
        }
        const uint32_t vis_val = ((guest::rd<uint32_t>(actor + L::kActorOffEdgeFlags) >> 7) & 1u) ? 0u : 1u;
        set_s0(c, fade_sec);
        guest::call(c, base + L::kActorFadeSet, actor, 2, vis_val);
    }
    if (draw_flag != 0 && guest::rd<uint8_t>(actor + L::kActorOffModelReadyFlag) != 0) {
        call_vt(c, actor, L::kActorVtModelReady, 0.0f, false);
        guest::wr<uint8_t>(actor + L::kActorOffModelReadyFlag, 0);
    }
    if (draw_flag != 0 && (!gm || !guest::ok(gm + L::kGmFlagsOff, 1) || (guest::rd<uint8_t>(gm + L::kGmFlagsOff) & L::kGmActiveBit))) {
        set_s0(c, dt);
        guest::call(c, base + L::kActorModelPostB, actor + L::kActorOffModelPostB, actor);
        set_s0(c, dt);
        guest::call(c, base + L::kActorModelPostC, actor + L::kActorOffModelPostC, actor);
    }
    if (guest::rd<uint32_t>(actor + L::kActorOffModelPostDGate) == 0 && guest::rd<uint8_t>(actor + L::kActorModelFlag) != 0) {
        guest::call(c, base + L::kActorModelPostD, actor + L::kActorOffAnimPlay, actor);
    }
    // Intentionally OMIT 0x26a81c (actor + 0x1eb0 gameplay action/behavior component -> 0x276950/0x275760/0x3ee8fc/0x2b7a7c)
    // and 0x26ae58 (action transition/Link Play callback) on puppets.
}

// The game's whole motion step for one body. On 3.0.0 the game has no function that takes one body: its body manager writes these three calls out
// for each slot. So they are made here in its order. A small bridge.
void motion_step(::Ctx* c, uint64_t base, uint64_t actor, float dt) {
    call_dt(c, base + L::kActorMotionStep, actor, dt);
    if constexpr (kGameBuild >= 300) {
        call_vt(c, actor, L::kActorVtLogic, dt, true);
        call_dt(c, base + L::kActorMotionStepEnd, actor, dt);
    }
}

// The own player's motion step is the game's. Its last part frees a body from a building that went up around it, for the one body whose turn
// it is. The game's body manager passes the turn along its slots; tick stands in for it, and no other body here is this game's to move.
void own_motion_step(::Ctx* c, uint64_t base, uint64_t pm, uint64_t own, float dt) {
    static bool logged = false;
    if (!logged) {
        logged = true;
        NXLOG_I(kTag, "own body: the game's own motion step runs%s", kGameBuild >= 300 ? " (first part, the body's logic, last part)" : "");
    }
    const uint32_t slot = (guest::rd<uint32_t>(pm + L::kManagerTurnSlot) + 1) % L::kManagerTurnSlots;
    const bool turn = slot == 0;
    guest::wr<uint32_t>(pm + L::kManagerTurnSlot, slot);
    guest::wr<uint16_t>(pm + L::kManagerTurnActor, turn ? guest::rd<uint16_t>(own + L::kPlayerActorId) : L::kManagerNoTurn);
    float before[4] = {}, after[4] = {};
    if (turn) players::position(own, before);
    motion_step(c, base, own, dt);
    if (turn && players::position(own, after) && after[1] - before[1] > kFreedRise)
        NXLOG_I(kTag, "own body: moved up out of a building, %.0f,%.0f,%.0f -> %.0f,%.0f,%.0f", before[0], before[1], before[2], after[0], after[1], after[2]);
}

// The motion step (0x26b0f0) of every other body, without what belongs to the game that owns it: its logic (vt+0x108), the choice of walk,
// run or idle, the place another game told and the way out of a building.
void actor_anim_step(::Ctx* c, uint64_t base, uint64_t actor, float dt) {
    if (!actor || !guest::ok(actor + L::kActorOffAnimFlagByte + 1, 1)) return;

    set_s0(c, dt);
    guest::call(c, base + L::kActorAnimPre, actor + L::kActorOffAnimPre);
    set_s0(c, dt);
    guest::call(c, base + L::kActorAnimPlay, actor + L::kActorOffAnimPlay, actor);
    set_s0(c, dt);
    guest::call(c, base + L::kActorAnimFace, actor + L::kActorOffAnimFace, actor);

    // Scale interpolation timer (actor + 0x1f70..0x1f7c -> actor + 0x1f80 + 0xe4)
    float scale_t = guest::rd<float>(actor + L::kActorOffScaleTimer);
    if (scale_t > 0.0f) {
        scale_t = std::max(0.0f, scale_t - dt);
        guest::wr<float>(actor + L::kActorOffScaleTimer, scale_t);
        const float dur = guest::rd<float>(actor + L::kActorOffScaleTimer + 4);
        const float v0 = guest::rd<float>(actor + L::kActorOffScaleTimer + 8);
        const float v1 = guest::rd<float>(actor + L::kActorOffScaleTimer + 12);
        if (dur > 0.0f) {
            const float f = (dur - scale_t) / dur;
            guest::wr<float>(actor + L::kActorOffAnimScale + L::kActorAnimScaleValOff, v0 + f * (v1 - v0));
        }
    }
    guest::call(c, base + L::kActorAnimScale, actor + L::kActorOffAnimScale, actor);

    guest::call(c, base + L::kActorAnimGroundA, actor);
    if (guest::rd<uint32_t>(actor + L::kActorOffAnimFlagSrc) != 0) {
        const uint8_t b = guest::rd<uint8_t>(actor + L::kActorOffAnimFlagByte);
        guest::wr<uint8_t>(actor + L::kActorOffAnimFlagByte, static_cast<uint8_t>(b & 0xfe));
    }
    guest::call(c, base + L::kActorAnimGroundB, actor);

    guest::call(c, base + L::kActorAnimPostA, actor);
    guest::call(c, base + L::kActorAnimPostE, actor);
}

// Wholesale visual-only replacement of 0x273abc + vt+0x60 (0x273a44) for puppets:
// Runs draw-flag pos sync (sets kActorXformFlag), 0x27451c(6,1)/(9,0), vt+0x438, visual post-bone
// (0x3fab00 directly for remote player puppets; vt+0x110 0x29d0b8 for residents), clears +0x515,
// and commits skeleton 0x3e731c; omits 0x276950 (carry/detach R writes), Player 0x258b78, and vt+0x68.
void puppet_post_step(::Ctx* c, uint64_t base, uint64_t actor, float dt, bool is_player) {
    if (!actor || !guest::ok(actor + L::kActorOffXformSkip + 1, 1)) return;
    if (guest::rd<uint8_t>(actor + L::kActorDrawFlag) != 0) {
        const uint64_t vt = guest::rd<uint64_t>(actor);
        if (vt && guest::ok(vt + L::kActorVtGetPos, 8)) {
            if (const uint64_t get_pos = guest::rd<uint64_t>(vt + L::kActorVtGetPos)) {
                const uint64_t pos_ptr = guest::call(c, get_pos, actor);
                if (pos_ptr && guest::ok(pos_ptr, 16) && guest::ok(base + L::kActorXformBias, 16)) {
                    float p[4] = {}, b[4] = {};
                    guest::read(pos_ptr, p, sizeof p);
                    guest::read(base + L::kActorXformBias, b, sizeof b);
                    for (unsigned i = 0; i < 4; ++i) p[i] += b[i];
                    guest::wr<uint8_t>(actor + L::kActorXformFlag, 1);
                    for (unsigned i = 0; i < 4; ++i) guest::wr<float>(actor + L::kActorOffXformPos + uint64_t{i} * 4, p[i]);
                }
            }
        }
    }
    if (guest::rd<uint8_t>(actor + L::kActorOffXformSkip) != 0) {
        guest::wr<uint8_t>(actor + L::kActorOffXformSkip, 0);
    } else {
        guest::call(c, base + L::kActorAttachSnap, actor, actor + L::kActorOffXformVecA, 6, 1);
    }
    guest::call(c, base + L::kActorAttachSnap, actor, actor + L::kActorOffXformVecB, 9, 0);
    call_vt(c, actor, L::kActorVtXformPost, dt, true);

    if (is_player) {
        if (guest::ok(actor + L::kActorOffPlayerPostBone, 8))
            guest::call(c, base + L::kActorPlayerPostBone, actor + L::kActorOffPlayerPostBone, actor);
    } else {
        call_vt(c, actor, L::kActorVtPostBone, 0.0f, false);
    }
    guest::wr<uint8_t>(actor + L::kActorOffPostDirty, 0);
    set_s0(c, dt);
    guest::call(c, base + L::kActorSkelCommit, actor + L::kActorOffSkel);
}

struct ActorEntry {
    uint64_t actor;
    bool is_own;
    bool is_player;
    bool is_figure = false;   // the figure a screen shows: only in this game, with no logic of its own, so it runs the game's own steps
    uint64_t drone_slot = 0;
    bool local_drone = false;

    // Leaving photo mode can remove the drone during its player's step.
    bool present() const {
        return !drone_slot || (guest::deref(drone_slot) == actor &&
               guest::rd<uint8_t>(actor + L::kActorRemovedStateOff) != L::kActorRemoving);
    }
};

void log_drone(::Ctx* c, uint64_t base, const ActorEntry& e) {
    struct Seen { uint64_t actor = 0; unsigned buttons = 0; bool local = false; };
    static std::array<Seen, L::kManagerKind5Count> seen{};
    const uint16_t id = guest::rd<uint16_t>(e.actor + L::kPlayerActorId);
    if ((id & 0xfff) >= seen.size()) return;
    auto& last = seen[id & 0xfff];
    const uint64_t input = guest::deref(base + L::kInputMgr);
    if (!input || !guest::ok(input + L::kPadBytesOff, 12)) return;
    const unsigned buttons = (guest::rd<uint8_t>(input + L::kPadBytesOff + 10) ? 1u : 0u) |
                             (guest::rd<uint8_t>(input + L::kPadBytesOff + 11) ? 2u : 0u);
    if (last.actor == e.actor && last.local == e.local_drone && (!e.local_drone || buttons == last.buttons)) return;
    last = {e.actor, buttons, e.local_drone};
    float at[4] = {};
    if (players::position(e.actor, at))
        NXLOG_I(kTag, "photo drone: actor 0x%04x, owner slot %u, native steps %u, movement %u, L %u R %u, height %.2f",
                id, guest::rd<uint32_t>(e.actor + L::kDroneOwnerSlot),
                unsigned(e.local_drone), anim::movement_index(c, base, e.actor), buttons & 1, buttons >> 1, at[1]);
}

// The look editor takes its choices from what the figure wears: a figure without clothes would make it save an empty look.
void log_figure(uint64_t actor) {
    static std::array<uint8_t, L::kLookStyleCount> last{};
    static uint64_t last_actor = 0;
    std::array<uint8_t, L::kLookStyleCount> now{};
    if (!guest::read(actor + L::kFigureLook + L::kLookWorn, now) || (actor == last_actor && now == last)) return;
    last = now;
    last_actor = actor;
    NXLOG_I(kTag, "puppets: a screen's figure (actor 0x%04x) wears hair %u, hat %u, bag %u, upper %u, lower %u, shoes %u",
            guest::rd<uint16_t>(actor + L::kPlayerActorId), now[0], now[1], now[2], now[3], now[4], now[5]);
}

void collect_actors(uint64_t pm, std::vector<ActorEntry>& out) {
    out.clear();
    if (!pm || !guest::ok(pm + L::kManagerKind4 + (L::kManagerKind4Count + L::kManagerKind5Count) * 8, 8)) return;
    for (unsigned i = 0; i < L::kManagerPlayers; ++i) {
        const uint64_t a = guest::rd<uint64_t>(pm + L::kManagerPlayer + uint64_t{i} * 8);
        if (a && guest::ok(a, 8)) out.push_back({a, i == 0, true});
    }
    for (unsigned i = 0; i < L::kManagerKind2Count; ++i) {
        const uint64_t a = guest::rd<uint64_t>(pm + L::kManagerKind2 + uint64_t{i} * 8);
        if (!a || !guest::ok(a + L::kActorRemovedStateOff + 1, 1)) continue;
        if (guest::rd<uint8_t>(a + L::kActorRemovedStateOff) == L::kActorRemoving) continue;
        out.push_back({a, false, false});
    }
    for (unsigned i = 0; i < L::kManagerKind3Count; ++i) {
        const uint64_t a = guest::rd<uint64_t>(pm + L::kManagerKind3 + uint64_t{i} * 8);
        if (a && guest::ok(a, 8)) out.push_back({a, false, false, true});
    }
    for (unsigned i = 0; i < L::kManagerKind4Count; ++i) {
        const uint64_t a = guest::rd<uint64_t>(pm + L::kManagerKind4 + uint64_t{i} * 8);
        if (a && guest::ok(a, 8)) out.push_back({a, false, false});
    }
    if constexpr (kGameBuild >= 300) {
        const auto drone = local_drone(pm);
        for (unsigned i = 0; i < L::kManagerKind5Count; ++i) {
            const auto slot = pm + L::kManagerKind5 + uint64_t{i} * 8;
            const auto a = guest::deref(slot);
            if (!a || !guest::ok(a + L::kDroneOwnerSlot, 4)) continue;
            // The local camera follows this body. Its own input and motion steps handle Adjust Height.
            out.push_back({a, false, false, false, slot, a == drone});
        }
    }
}

// The game's creature update deletes every creature its removal has marked; tick replaces that update, so it does the same first.
void delete_leaving(::Ctx* c, uint64_t base, uint64_t pm) {
    if constexpr (L::kDeleteActor == 0) return;
    if (!guest::ok(pm + L::kManagerKind2, 8 * L::kManagerKind2Count)) return;
    for (unsigned i = 0; i < L::kManagerKind2Count; ++i) {
        const uint64_t slot = pm + L::kManagerKind2 + uint64_t{i} * 8;
        const uint64_t a = guest::rd<uint64_t>(slot);
        if (!a || !guest::ok(a + L::kActorRemovedStateOff, 1) || guest::rd<uint8_t>(a + L::kActorRemovedStateOff) != L::kActorRemoving) continue;
        const uint32_t chara = guest::rd<uint32_t>(a + L::kResidentChara);
        const uint16_t id = guest::rd<uint16_t>(a + L::kPlayerActorId);
        client::replica::resident_gone(static_cast<uint16_t>(chara), a);
        guest::call(c, base + L::kDeleteActor, pm, a);
        NXLOG_I(kTag, "puppets: creature %u (actor 0x%04x) deleted by the game's own delete, slot %u empty=%d", chara, id, i,
                guest::rd<uint64_t>(slot) == 0 ? 1 : 0);
    }
}

bool is_creature(const ActorEntry& e) { return !e.is_player && !e.is_figure && !e.drone_slot && (guest::rd<uint16_t>(e.actor + L::kPlayerActorId) >> 12) == 2; }

// A creature more than 10 blocks from every player waits a moment before it may ask for its data; another time says how long it is chosen
// first. The game counts both down at the end of the creature's own step, which does not run here; without this the wait would last until a
// player came close. A small bridge.
void count_down_waits(const std::vector<ActorEntry>& actors, float dt) {
    if constexpr (L::kResidentVisWait == 0) return;
    for (const ActorEntry& e : actors) {
        if (!is_creature(e) || !guest::ok(e.actor + L::kResidentVisWait, 4)) continue;
        for (const uint64_t at : {e.actor + L::kResidentVisFirst, e.actor + L::kResidentVisWait}) {
            const float left = guest::rd<float>(at);
            if (left > 0.0f) guest::wr<float>(at, left - dt);
        }
    }
}

// A creature without its data is not drawn and offers no prompt. The log names each one that gets or gives back its data, and each one
// that stands near the own player without it.
void log_creature_data(const std::vector<ActorEntry>& actors, float dt) {
    if constexpr (L::kActorVisChoice == 0) return;
    struct Seen { bool has = false; float missing = 0.0f; };
    constexpr float kNear = 1500.0f, kMissingSeconds = 5.0f;   // 15 blocks
    static std::unordered_map<uint32_t, Seen> seen;
    static uint32_t changes = 0, missing = 0;
    float own[4] = {};
    const auto me = std::find_if(actors.begin(), actors.end(), [](const ActorEntry& e) { return e.is_own; });
    if (me == actors.end() || !players::position(me->actor, own)) return;
    for (const ActorEntry& e : actors) {
        float at[4] = {};
        if (!is_creature(e) || !guest::ok(e.actor + L::kResidentVisWait, 4) || !players::position(e.actor, at)) continue;
        const uint32_t chara = guest::rd<uint32_t>(e.actor + L::kResidentChara);
        const bool has = (guest::rd<uint32_t>(e.actor + L::kActorOffEdgeFlags) & L::kActorVisHasData) != 0;
        const float away = std::hypot(at[0] - own[0], at[1] - own[1], at[2] - own[2]);
        Seen& s = seen[chara];
        if (has != s.has && (++changes <= 200 || changes % 50 == 0))
            NXLOG_I(kTag, "puppets: creature %u %s its model and movement data, %.0f blocks from the own player (change %u)", chara,
                    has ? "has" : "gave back", away / 100.0f, changes);
        s.has = has;
        s.missing = has || away > kNear ? 0.0f : s.missing + dt;
        if (s.missing < kMissingSeconds) continue;
        s.missing = 0.0f;
        if (++missing <= 100 || missing % 50 == 0)
            NXLOG_W(kTag, "puppets: creature %u is %.0f blocks from the own player and NOT DRAWN for %.0f s: choice %u, wait %.2f s, model %u, "
                          "flags 0x%x, pending 0x%x, cooldown %.2f s (%u so far)", chara, away / 100.0f, kMissingSeconds,
                    guest::rd<uint8_t>(e.actor + L::kActorVisChoice), guest::rd<float>(e.actor + L::kResidentVisWait),
                    guest::rd<uint8_t>(e.actor + L::kActorModelFlag),
                    guest::rd<uint32_t>(e.actor + L::kActorOffEdgeFlags), guest::rd<uint8_t>(e.actor + L::kActorVisPending),
                    guest::rd<float>(e.actor + L::kActorOffExtraTimer), missing);
    }
}

// Why a creature beside the own player is not seen: every reason the game has to hide a body is one bit of kBodyFades (bit n = kind n of
// kActorFadeSet), next to the flags its model needs to be drawn. One line for each change.
void log_creature_hidden(const std::vector<ActorEntry>& actors) {
    if constexpr (L::kBodyFades == 0) return;
    struct Seen { uint32_t state = 0; uint16_t action = 0; };
    constexpr float kBeside = 400.0f;   // 4 blocks
    constexpr uint32_t kFadeKinds = (1u << 19) - 1;
    static std::unordered_map<uint32_t, Seen> seen;
    static uint32_t lines = 0;
    float own[4] = {};
    const auto me = std::find_if(actors.begin(), actors.end(), [](const ActorEntry& e) { return e.is_own; });
    if (me == actors.end() || !players::position(me->actor, own)) return;
    for (const ActorEntry& e : actors) {
        float at[4] = {};
        if (!is_creature(e) || !guest::ok(e.actor + L::kResidentChara, 4) || !players::position(e.actor, at)) continue;
        const uint32_t chara = guest::rd<uint32_t>(e.actor + L::kResidentChara);
        const float away = std::hypot(at[0] - own[0], at[1] - own[1], at[2] - own[2]);
        if (away > kBeside) {
            seen.erase(chara);   // its next visit is logged again
            continue;
        }
        const uint32_t fades = guest::rd<uint32_t>(e.actor + L::kBodyFades) & kFadeKinds;
        const uint8_t draw = guest::rd<uint8_t>(e.actor + L::kActorDrawFlag), model = guest::rd<uint8_t>(e.actor + L::kActorModelFlag);
        const Seen now{fades | (draw != 0 ? 1u << 30 : 0u) | (model != 0 ? 1u << 31 : 0u), anim::action(e.actor)};
        const auto [it, first] = seen.try_emplace(chara, now);
        if (!first && it->second.state == now.state && it->second.action == now.action) continue;
        it->second = now;
        if (++lines > 300 && lines % 50 != 0) continue;
        NXLOG_I(kTag, "puppets: creature %u beside the own player (%.1f blocks): hidden by 0x%05x (bit = kind of fade, 0 = by nothing), draw %u, "
                      "model %u, choice %u, see-through %.2f, size %.2f, action %u, at %.0f %.0f %.0f, drawn at %.0f %.0f %.0f (line %u)",
                chara, away / 100.0f, fades, draw, model, guest::rd<uint8_t>(e.actor + L::kActorVisChoice),
                guest::rd<float>(e.actor + L::kActorDrawAlpha),
                guest::rd<float>(e.actor + L::kActorOffAnimScale + L::kActorAnimScaleValOff), now.action, at[0], at[1], at[2],
                guest::rd<float>(e.actor + L::kActorOffXformPos), guest::rd<float>(e.actor + L::kActorOffXformPos + 4),
                guest::rd<float>(e.actor + L::kActorOffXformPos + 8), lines);
    }
}

// The game decides which bodies may ask for their movement data next. Where a creature stands still or stays away, the log shows whether
// it is in that list.
void ask_for_movements(::Ctx* c, uint64_t base, uint64_t pm, const std::vector<ActorEntry>& actors, float dt) {
    count_down_waits(actors, dt);
    log_creature_data(actors, dt);
    log_creature_hidden(actors);
    set_s0(c, dt);
    guest::call(c, base + L::kActorVisBudget, pm);
    if constexpr (kGameBuild >= 300) {
        static uint32_t frames = 0;
        static int32_t last = -1;
        const int32_t listed = guest::rd<int32_t>(pm + L::kActorVisListCount);
        if (frames++ % 1800 != 0 && !(last <= 0 && listed > 0)) return;
        last = listed;
        NXLOG_I(kTag, "puppets: %d bodies in the game's list for movement data, %d listed since creation", listed,
                guest::rd<int32_t>(pm + L::kActorVisCreated));
    }
}

}  // namespace

uint64_t local_drone(uint64_t pm) {
    if constexpr (kGameBuild < 300) return 0;
    if (!pm) return 0;
    const auto own = guest::deref(pm + L::kManagerPlayer);
    uint16_t linked = 0;
    if (!own || !guest::read(own + L::kPlayerDroneId, linked) || (linked >> 12) != 5) return 0;
    for (unsigned i = 0; i < L::kManagerKind5Count; ++i) {
        const auto a = guest::deref(pm + L::kManagerKind5 + uint64_t{i} * 8);
        if (a && guest::ok(a + L::kDroneOwnerSlot, 4) && guest::rd<uint16_t>(a + L::kPlayerActorId) == linked &&
            guest::rd<uint32_t>(a + L::kDroneOwnerSlot) == 0 && guest::rd<uint8_t>(a + L::kActorRemovedStateOff) != L::kActorRemoving)
            return a;
    }
    return 0;
}

void tick(::Ctx* c, uint64_t base, uint64_t gm, float dt) {
    const uint64_t pm = guest::deref(base + L::kPlayerManager);
    if (!pm) return;
    delete_leaving(c, base, pm);
    std::vector<ActorEntry> actors;
    actors.reserve(80);
    collect_actors(pm, actors);

    // Phase 1 (replaces 0x288640): own player runs vt+0x58 (0x2faca0); puppets run pure puppet_pre_step (includes 0x268a80 model loader FSM).
    // Remote player puppets also tick kLookApply (0x2d81f4) so their async outfit/hair/skin build finishes once the model is ready.
    for (const ActorEntry& e : actors) {
        if (!e.present()) continue;
        if (e.is_own || e.local_drone) {
            call_vt(c, e.actor, L::kActorVtPreStep, dt, true);
        } else if (e.is_figure) {
            call_vt(c, e.actor, L::kActorVtPreStep, dt, true);
            log_figure(e.actor);
        } else {
            // Remote bodies skip the player update. Deliver its mod callback before the native form change so
            // the mod can register the remote body and load its animations. Never feed it a second local tick.
            if (e.is_player && e.actor != guest::rd<uint64_t>(pm + L::kManagerPlayer))
                mods::visitor_hook("play_as_pokemon", c, e.actor);
            const uint16_t asked = e.is_player ? form_step(c, base, e.actor) : uint16_t{0};
            const bool creature = is_creature(e);
            puppet_pre_step(c, base, pm, gm, e.actor, dt, creature);
            form_settle(c, base, e.actor, asked);
            if (creature) creature_bubble_timers(c, base, e.actor, dt);
            if (creature || e.is_player) puppet_finish_turn(c, base, e.actor);
            if (e.is_player) bubble_step(c, base, e.actor, dt);
            if (e.is_player && guest::ok(e.actor + L::kPlayerLook, 0x110))
                guest::call(c, base + L::kLookApply, e.actor + L::kPlayerLook);
        }
    }

    // Phase 2 (replaces 0x2887e0): the motion step, the game's for the own player and ours for the others.
    for (const ActorEntry& e : actors) {
        if (!e.present()) continue;
        if (e.is_own) own_motion_step(c, base, pm, e.actor, dt);
        else if (e.is_figure || e.local_drone) motion_step(c, base, e.actor, dt);
        else actor_anim_step(c, base, e.actor, dt);
    }

    // Phase 3 (replaces 0x2889c0): post-update 0x26da4c(actor, 0, dt).
    for (const ActorEntry& e : actors) {
        if (!e.present()) continue;
        set_s0(c, dt);
        guest::call(c, base + L::kActorPostSync, e.actor, 0);
    }

    // Phase 4 (replaces 0x288c80): visual skeleton/transform commit (omitting 0x276950/0x258b78/vt+0x68 on puppets) + 0x288e80 visibility/LOD budget owner.
    for (const ActorEntry& e : actors) {
        if (!e.present()) continue;
        if (e.drone_slot) log_drone(c, base, e);
        if (e.is_own || e.is_figure || e.local_drone) call_vt(c, e.actor, L::kActorVtPostStep, dt, true);
        else puppet_post_step(c, base, e.actor, dt, e.is_player);
    }
    ask_for_movements(c, base, pm, actors, dt);
}

}  // namespace nxrt::games::pkp::world::terminal::puppets
