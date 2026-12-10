// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client pure puppet & slot-0 render/animation pipeline (pkp_terminal_puppets.h).
#include "world/terminal/pkp_terminal_puppets.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"

namespace nxrt::games::pkp::world::terminal::puppets {
namespace {

namespace L = layout;

void set_s0(::Ctx* c, float dt) {
    c->v[0].d[0] = 0;
    c->v[0].d[1] = 0;
    c->v[0].f[0] = dt;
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

// Pure puppet pre-step: wholesale replacement of actor vt+0x58 (0x265780) for non-local actors.
// Runs model/motion-pack loader FSM (0x268a80), render-handle alpha submit (0x109ca4), and all visual
// sub-components; omits OOB respawn warp (0x265844), online-session fade (0x26590c), and deferred warp
// FSM (0x268490 -> 0x275760) which read/write R.
void puppet_pre_step(::Ctx* c, uint64_t base, uint64_t pm, uint64_t gm, uint64_t actor, float dt) {
    if (!actor || !guest::ok(actor + L::kActorOffExtraTimer + 4, 4)) return;

    // 1. Fade-out timer countdown (actor + 0x2438)
    float fade_t = guest::rd<float>(actor + L::kActorOffFadeTimer);
    if (fade_t > 0.0f) {
        fade_t -= dt;
        guest::wr<float>(actor + L::kActorOffFadeTimer, fade_t);
        if (fade_t <= 0.0f) {
            set_s0(c, 0.25f);
            guest::call(c, base + L::kActorFadeSet, actor, 0xd, 0);
            guest::wr<float>(actor + L::kActorOffFadeTimer, 0.0f);
        }
    }

    // 2. Visual / attachment / transform sub-components
    guest::call(c, base + L::kActorPreStepA, actor + L::kActorOffPreA);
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

    // 4. Countdown extra timer (actor + 0x246c); intentionally OMIT deferred warp 0x268490.
    const float extra_t = guest::rd<float>(actor + L::kActorOffExtraTimer);
    if (extra_t > 0.0f) guest::wr<float>(actor + L::kActorOffExtraTimer, extra_t - dt);

    // 5. Edge-detected visibility flag bits 4/5 on actor + 0x245e, then 4-state model loader FSM (0x268a80)
    uint32_t fl = guest::rd<uint32_t>(actor + L::kActorOffEdgeFlags);
    const uint32_t b4 = (fl >> 4) & 1u;
    const uint32_t b5 = (fl >> 5) & 1u;
    if (b4 != b5) {
        set_s0(c, 0.25f);
        guest::call(c, base + L::kActorFadeSet, actor, 0xe, b4);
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
    // Visual model visibility channel 2 from tail of 0x26944c (L_7100269720..L_7100269784);
    // omits 0x26944c's carry/emote/Link Play logic (-> 0x6cb830 -> 0x276950 -> R writes).
    {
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
    if (guest::rd<uint32_t>(actor + L::kActorOffModelPostDGate) == 0 && model_flag != 0) {
        guest::call(c, base + L::kActorModelPostD, actor + L::kActorOffAnimPlay, actor);
    }
    // Intentionally OMIT 0x26a81c (actor + 0x1eb0 gameplay action/behavior component -> 0x276950/0x275760/0x3ee8fc/0x2b7a7c)
    // and 0x26ae58 (action transition/Link Play callback) on puppets.
}

// Wholesale replacement of 0x26b0f0 (actor animation/visual step):
// Runs all visual/animation sub-steps; runs vt+0x108 ONLY on own player (slot 0 locomotion);
// omits 0x26d944 (unstuck warp -> 0x275760 -> writes R) for ALL actors on the client.
void actor_anim_step(::Ctx* c, uint64_t base, uint64_t actor, float dt, bool is_own) {
    if (!actor || !guest::ok(actor + L::kActorOffAnimFlagByte + 1, 1)) return;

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

    // Slot 0 own player keeps vt+0x108 (0x2d9b20) for A2 locomotion; puppets NEVER call vt+0x108 (0x298b20 / remote 0x2d9b20).
    if (is_own) call_vt(c, actor, L::kActorVtLogic, dt, true);

    guest::call(c, base + L::kActorAnimPostA, actor);

    // Local move-target sync + kActorAnimPostB (0x26cc3c -> kStartBaseLocomotion) run ONLY on the own player;
    // on puppets they restart base locomotion when local velocity == 0 and override remote_anim::play_motion back to idle (53).
    if (is_own) {
        const uint64_t vt = guest::rd<uint64_t>(actor);
        bool gate = false;
        if (vt && guest::ok(vt + L::kActorVtMoveGate, 8)) {
            if (const uint64_t fn = guest::rd<uint64_t>(vt + L::kActorVtMoveGate))
                gate = (guest::call(c, fn, actor) & 1u) != 0;
        }
        if (!gate) gate = static_cast<uint32_t>(guest::call(c, base + L::kActorMoveGateCheck, 0xffff)) != 0;
        if (gate) {
            const uint64_t ref_ptr = guest::deref(base + L::kGotMoveRef);
            const float ref = (ref_ptr && guest::ok(ref_ptr, 4)) ? guest::rd<float>(ref_ptr) : 0.0f;
            const float v0 = guest::rd<float>(actor + L::kActorOffMoveSrcA);
            constexpr float kEps = 1.1920929e-5f;
            const uint64_t src = (std::fabs(v0 - ref) > kEps) ? (actor + L::kActorOffMoveSrcA) : (actor + L::kActorOffMoveSrcB);
            guest::wr<uint32_t>(actor + L::kActorOffMoveDst, guest::rd<uint32_t>(src));
            guest::wr<uint16_t>(actor + L::kActorOffMoveDst + 4, guest::rd<uint16_t>(src + 4));
        }
        set_s0(c, dt);
        guest::call(c, base + L::kActorAnimPostB, actor);
    }
    // Intentionally OMIT 0x26d020 and 0x26d1b8 (IsOnline Link Play net replication -> 0x3c0200 -> 0x275760).
    guest::call(c, base + L::kActorAnimPostE, actor);
    // Intentionally OMIT tail-call 0x26d944 (unstuck warp -> 0x275760 -> R+0x7aa9b4 / 0x373380 -> R+0x23c6d8).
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
};

void collect_actors(uint64_t pm, std::vector<ActorEntry>& out) {
    out.clear();
    if (!pm || !guest::ok(pm + L::kManagerKind4 + L::kManagerKind4Count * 8, 8)) return;
    for (unsigned i = 0; i < L::kManagerPlayers; ++i) {
        const uint64_t a = guest::rd<uint64_t>(pm + L::kManagerPlayer + uint64_t{i} * 8);
        if (a && guest::ok(a, 8)) out.push_back({a, i == 0, true});
    }
    for (unsigned i = 0; i < L::kManagerKind2Count; ++i) {
        const uint64_t a = guest::rd<uint64_t>(pm + L::kManagerKind2 + uint64_t{i} * 8);
        if (!a || !guest::ok(a + L::kActorRemovedStateOff + 1, 1)) continue;
        if (guest::rd<uint8_t>(a + L::kActorRemovedStateOff) == 8) continue;
        out.push_back({a, false, false});
    }
    for (unsigned i = 0; i < L::kManagerKind3Count; ++i) {
        const uint64_t a = guest::rd<uint64_t>(pm + L::kManagerKind3 + uint64_t{i} * 8);
        if (a && guest::ok(a, 8)) out.push_back({a, false, false});
    }
    for (unsigned i = 0; i < L::kManagerKind4Count; ++i) {
        const uint64_t a = guest::rd<uint64_t>(pm + L::kManagerKind4 + uint64_t{i} * 8);
        if (a && guest::ok(a, 8)) out.push_back({a, false, false});
    }
}

}  // namespace

void tick(::Ctx* c, uint64_t base, uint64_t gm, float dt) {
    const uint64_t pm = guest::deref(base + L::kPlayerManager);
    if (!pm) return;
    std::vector<ActorEntry> actors;
    actors.reserve(80);
    collect_actors(pm, actors);

    // Phase 1 (replaces 0x288640): own player runs vt+0x58 (0x2faca0); puppets run pure puppet_pre_step (includes 0x268a80 model loader FSM).
    // Remote player puppets also tick kLookApply (0x2d81f4) so their async outfit/hair/skin build finishes once the model is ready.
    for (const ActorEntry& e : actors) {
        if (e.is_own) {
            call_vt(c, e.actor, L::kActorVtPreStep, dt, true);
        } else {
            puppet_pre_step(c, base, pm, gm, e.actor, dt);
            if (e.is_player && guest::ok(e.actor + L::kPlayerLook, 0x110))
                guest::call(c, base + L::kLookApply, e.actor + L::kPlayerLook);
        }
    }

    // Phase 2 (replaces 0x2887e0 / 0x26b0f0): anim/visual step (vt+0x108 only on own player; 0x26d020/0x26d1b8/0x26d944 omitted on all).
    for (const ActorEntry& e : actors) {
        actor_anim_step(c, base, e.actor, dt, e.is_own);
    }

    // Phase 3 (replaces 0x2889c0): post-update 0x26da4c(actor, 0, dt).
    for (const ActorEntry& e : actors) {
        set_s0(c, dt);
        guest::call(c, base + L::kActorPostSync, e.actor, 0);
    }

    // Phase 4 (replaces 0x288c80): visual skeleton/transform commit (omitting 0x276950/0x258b78/vt+0x68 on puppets) + 0x288e80 visibility/LOD budget owner.
    for (const ActorEntry& e : actors) {
        if (e.is_own) call_vt(c, e.actor, L::kActorVtPostStep, dt, true);
        else puppet_post_step(c, base, e.actor, dt, e.is_player);
    }
    guest::call(c, base + L::kActorVisBudget, pm);
}

}  // namespace nxrt::games::pkp::world::terminal::puppets
