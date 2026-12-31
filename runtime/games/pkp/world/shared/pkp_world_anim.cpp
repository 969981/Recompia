// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: an actor's animation state (pkp_world_anim.h).
#include "world/shared/pkp_world_anim.h"

#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"

namespace nxrt::games::pkp::world::anim {
namespace {

namespace L = layout;

uint64_t vfn(uint64_t obj, uint64_t slot) { return guest::rd<uint64_t>(guest::rd<uint64_t>(obj) + slot); }

uint64_t component(::Ctx* c, uint64_t base, uint64_t actor) {
    const uint16_t idx = movement_index(c, base, actor);
    if (idx >= L::kMovementCount) return 0;
    const uint64_t m = guest::deref(base + L::kMovementManager);
    if (!guest::ok(m, L::kMovementComponents + 8 * L::kMovementCount)) return 0;
    const uint64_t comp = guest::rd<uint64_t>(m + L::kMovementComponents + 8ull * idx);
    return guest::ok(comp, L::kMoveMotionSet + 8) ? comp : 0;
}

}  // namespace

uint16_t movement_index(::Ctx* c, uint64_t base, uint64_t actor) {
    return guest::ok(actor, L::kPlayerActorId + 2) ? static_cast<uint16_t>(guest::call(c, base + L::kMovementIndex, actor) & 0xffff) : 0xffff;
}

uint16_t motion_index(::Ctx* c, uint64_t base, uint64_t actor, bool* loaded) {
    const uint64_t comp = component(c, base, actor);
    if (loaded) *loaded = comp != 0;
    const uint64_t m = comp ? guest::rd<uint64_t>(comp + L::kMoveMotion) : 0;
    if (!guest::ok(m, 4)) return 0;
    const uint32_t i = guest::rd<uint32_t>(m);
    return i < 0xffff ? static_cast<uint16_t>(i) : 0;
}

uint16_t action(uint64_t actor) {
    const uint64_t ac = guest::ok(actor + L::kAction, 8) ? guest::rd<uint64_t>(actor + L::kAction) : 0;
    return guest::ok(ac, L::kActionId + 2) ? guest::rd<uint16_t>(ac + L::kActionId) : 0;
}

proto::Anim read(::Ctx* c, uint64_t base, uint64_t actor, bool player) {
    proto::Anim a;
    if (!guest::ok(actor, L::kPlayerForm + 4)) return a;
    if (player) a.form = guest::rd<uint16_t>(actor + L::kPlayerForm);
    if constexpr (L::kPlayerWater != 0) {
        if (player && guest::ok(actor + L::kPlayerWater, L::kWaterIn + 1))
            a.water = guest::rd<uint8_t>(actor + L::kPlayerWater + L::kWaterIn) != 0;
    }
    if constexpr (L::kActorFace != 0) {
        a.face = guest::rd<uint8_t>(actor + L::kActorFace);
        a.face_holds = guest::rd<uint8_t>(actor + L::kActorFace + L::kFaceHolds) & 1;
    }
    if constexpr (L::kActorEyeClosure != 0) {
        if (guest::ok(actor + L::kActorEyeClosure, 4) && guest::ok(actor + L::kActorBlinkTimer, 4)) {
            const float timer = guest::rd<float>(actor + L::kActorBlinkTimer);
            const float closure = guest::rd<float>(actor + L::kActorEyeClosure);
            a.eye_mode = timer < 0.0f ? (closure > 0.5f ? 2 : 1) : 0;
        }
    }
    if constexpr (L::kActorExprId != 0) {
        if (guest::ok(actor + L::kActorExprId, 2)) {
            a.expr_id = guest::rd<uint8_t>(actor + L::kActorExprId);
            a.expr_default = guest::rd<uint8_t>(actor + L::kActorExprDefault);
        }
    }
    if constexpr (L::kActorEmoteEff != 0) {
        const uint64_t part = actor + L::kActorEmoteEff;
        if (guest::ok(part + L::kEmoteEffLoop, 3)) {
            a.effect = guest::rd<uint8_t>(part + L::kEmoteEffId);
            a.effect_loop = guest::rd<uint8_t>(part + L::kEmoteEffLoop);
            a.effect_seq = guest::rd<uint8_t>(part + L::kEmoteEffSeq);
        }
    }
    a.carried = carried(actor);
    a.held = held(actor);
    a.motion = motion_index(c, base, actor);
    a.action = action(actor);
    return a;
}

bool is_base(uint16_t id) { return id == L::kActionGround || id == L::kActionBase101 || id == L::kActionBase103 || id == L::kActionTurn; }

bool start_base(::Ctx* c, uint64_t base, uint64_t actor) {
    guest::call(c, base + L::kStartBaseLocomotion, actor);
    return is_base(action(actor));
}

bool start_action(::Ctx* c, uint64_t base, uint64_t actor, uint16_t id) {
    const uint64_t sp = guest::scratch(c, 0x200), blk = sp + 0x40;   // kStartBaseLocomotion's parameter block, the rest zero
    for (uint64_t o = 0; o < 0x40; o += 8) guest::wr<uint64_t>(blk + o, 0);
    guest::wr<uint32_t>(blk + 0x10, 4);
    guest::wr<uint32_t>(blk + 0x24, 4);
    guest::wr<uint64_t>(blk + 0x38, 4);
    guest::call_n<8>(c, vfn(actor, L::kActorStartAction), {actor, id, blk, 0, 1, 0, 0, 0}, sp);
    return action(actor) == id;
}

bool want_form(::Ctx* c, uint64_t player, uint16_t form) {
    if (form == 0 || form > L::kFormMax || !guest::ok(player, L::kPlayerForm + 8)) return false;
    guest::call(c, vfn(player, L::kPlayerVtSetWantedForm), player, form);
    guest::call(c, vfn(player, L::kPlayerVtSetFormAtOnce), player, 1);
    return true;
}

proto::Carried carried(uint64_t player) {
    proto::Carried v;
    if constexpr (L::kPlayerCarried == 0) return v;
    const uint64_t at = player + L::kPlayerCarried;
    if (!guest::ok(at, L::kCarriedView + v.view.size())) return v;
    v.block = guest::rd<uint16_t>(at + L::kCarriedBlock);
    v.part = guest::rd<uint16_t>(at + L::kCarriedPart);
    v.item = guest::rd<uint16_t>(at + L::kCarriedItem);
    if (!v.any()) return {};
    v.item_extra = guest::rd<uint8_t>(at + L::kCarriedItemExtra);
    for (size_t i = 0; i < v.view.size(); ++i) v.view[i] = guest::rd<uint8_t>(at + L::kCarriedView + i);
    return v;
}

bool show_carried(uint64_t player, const proto::Carried& want) {
    if constexpr (L::kPlayerCarried == 0) return false;
    const uint64_t at = player + L::kPlayerCarried;
    if (!guest::ok(at, L::kCarriedView + want.view.size()) || carried(player) == want) return false;
    const auto valid = [](uint16_t number, uint16_t end) { return number && number < end; };
    const uint8_t kind = valid(want.block, L::kCarriedBlocks) ? 1 : valid(want.part, L::kCarriedParts) ? 2 : valid(want.item, L::kCarriedItems) ? 3 : 0;
    guest::wr<uint16_t>(at + L::kCarriedBlock, want.block);
    guest::wr<uint16_t>(at + L::kCarriedPart, want.part);
    guest::wr<uint16_t>(at + L::kCarriedItem, want.item);
    guest::wr<uint8_t>(at + L::kCarriedItemExtra, want.item_extra);
    for (size_t i = 0; i < want.view.size(); ++i) guest::wr<uint8_t>(at + L::kCarriedView + i, want.view[i]);
    guest::wr<uint8_t>(at + L::kCarriedKind, kind);
    return true;
}

proto::Held held(uint64_t player) {
    proto::Held v;
    if constexpr (L::kHeldClear == 0) return v;
    const uint64_t comp = player + L::kActorOffModelPostB;
    if (!guest::ok(comp, L::kHeldReady + 1)) return v;
    for (uint32_t i = 0; i < L::kHeldSlotCount; ++i) {
        const uint64_t slot = comp + L::kHeldSlots + i * L::kHeldSlotSize;
        if (!guest::rd<uint64_t>(slot)) continue;
        const uint8_t kind = guest::rd<uint8_t>(slot + L::kHeldSlotKind);
        const uint32_t id = guest::rd<uint32_t>(slot + L::kHeldSlotItem);
        if (kind > 2 || !id || id >= 0xffff) continue;
        v.kind = kind;
        v.slot = guest::rd<uint16_t>(slot + L::kHeldSlotId);
        v.id = static_cast<uint16_t>(id);
        if (kind == 1) {
            const uint64_t p = guest::rd<uint64_t>(comp + L::kHeldPartObj);
            if (p && guest::ok(p + L::kHeldPartExtra, v.extra.size()))
                for (size_t k = 0; k < v.extra.size(); ++k) v.extra[k] = guest::rd<uint8_t>(p + L::kHeldPartExtra + k);
        }
        return v;
    }
    return v;
}

bool show_held(::Ctx* c, uint64_t base, uint64_t player, const proto::Held& want) {
    if constexpr (L::kHeldClear == 0) return false;
    const uint64_t comp = player + L::kActorOffModelPostB;
    if (!guest::ok(comp, L::kHeldReady + 1) || !guest::rd<uint8_t>(comp + L::kHeldReady)) return false;
    const proto::Held have = held(player);
    if (have == want) return false;
    if (have.any() && (!want.any() || have.slot != want.slot || have.kind != want.kind)) {
        guest::call(c, base + L::kHeldClear, comp, have.slot, 0);
        if (!want.any()) guest::call(c, base + L::kHeldItemClear, comp + L::kHeldItemObj, 0);
    }
    if (want.any()) {
        if (want.kind == 0) guest::call(c, base + L::kHeldShowBlock, comp, want.id, 0, want.slot);
        else if (want.kind == 1)
            guest::call_n<7>(c, base + L::kHeldShowPart, {comp, want.id, want.extra[0], want.extra[1], want.extra[2], want.slot, 0});
        else if (want.kind == 2) guest::call(c, base + L::kHeldShowItem, comp, want.id, want.slot, 0);
        const proto::Held after = held(player);
        static uint32_t miss_logs = 0;
        if (!(after == want) && (++miss_logs <= 40 || miss_logs % 50 == 0))
            NXLOG_W("world", "anim: show_held did not stick on actor 0x%x (want kind %u slot %u id %u, after kind %u slot %u id %u, ready %u, #%u)",
                    guest::rd<uint16_t>(player + L::kPlayerActorId), want.kind, want.slot, want.id, after.kind, after.slot, after.id,
                    guest::rd<uint8_t>(comp + L::kHeldReady), miss_logs);
    }
    return true;
}

bool show_face(::Ctx* c, uint64_t base, uint64_t actor, const proto::Anim& want) {
    if constexpr (L::kActorFace == 0) return false;
    if (!guest::ok(actor + L::kActorFace, L::kFaceHolds + 1)) return false;
    const uint8_t have = guest::rd<uint8_t>(actor + L::kActorFace);
    const uint8_t have_holds = guest::rd<uint8_t>(actor + L::kActorFace + L::kFaceHolds) & 1;
    if (have == want.face && have_holds == (want.face_holds & 1)) return false;
    guest::call(c, base + L::kFaceSet, actor, want.face, want.face_holds);
    return true;
}

bool show_eye_mode(::Ctx* c, uint64_t base, uint64_t actor, uint8_t want_mode) {
    if constexpr (L::kActorEyeSet == 0) return false;
    if (want_mode > 2 || !guest::ok(actor + L::kActorEyeClosure, 4) || !guest::ok(actor + L::kActorBlinkTimer, 4)) return false;
    const float timer = guest::rd<float>(actor + L::kActorBlinkTimer);
    const float closure = guest::rd<float>(actor + L::kActorEyeClosure);
    const uint8_t have_mode = timer < 0.0f ? (closure > 0.5f ? 2 : 1) : 0;
    if (have_mode == want_mode) return false;
    guest::call(c, base + L::kActorEyeSet, actor + L::kActorOffAnimPlay, actor, want_mode);
    return true;
}

bool show_expr(uint64_t actor, uint8_t expr_id, uint8_t expr_default) {
    if constexpr (L::kActorExprId == 0) return false;
    if (!guest::ok(actor + L::kActorExprId, 2)) return false;
    const uint8_t have_id = guest::rd<uint8_t>(actor + L::kActorExprId);
    const uint8_t have_def = guest::rd<uint8_t>(actor + L::kActorExprDefault);
    if (have_id == expr_id && have_def == expr_default) return false;
    guest::wr<uint8_t>(actor + L::kActorExprId, expr_id);
    guest::wr<uint8_t>(actor + L::kActorExprDefault, expr_default);
    return true;
}

bool show_effect(::Ctx* c, uint64_t base, uint64_t actor, const proto::Anim& want, EffectSeen& seen, double t) {
    if constexpr (L::kActorEmoteEff == 0) return false;
    constexpr double kOwnSeconds = 5.0;
    const uint64_t part = actor + L::kActorEmoteEff;
    if (!guest::ok(part + L::kEmoteEffLoop, 3) || !guest::ok(actor + L::kPlayerCharaRef, 8)) return false;
    const uint8_t own = guest::rd<uint8_t>(part + L::kEmoteEffSeq);
    if (!seen.known) {   // what it did before it came into view is over
        seen = {want.effect_seq, own, -kOwnSeconds, true};
        return false;
    }
    if (own != seen.own) {
        seen.own = own;
        seen.own_s = t;
    }
    if (want.effect_seq == seen.server) return false;
    seen.server = want.effect_seq;
    if (t - seen.own_s < kOwnSeconds && guest::rd<uint8_t>(part + L::kEmoteEffId) == want.effect) return false;
    const uint64_t holder = guest::rd<uint64_t>(actor + L::kPlayerCharaRef);
    const uint64_t model = holder ? guest::call(c, base + L::kModelHolderGetObj, holder) : 0;
    if (!model) return false;
    guest::call(c, base + L::kEmoteEffStop, model, 0);
    if (want.effect >= 1 && want.effect <= 100) guest::call(c, base + L::kEmoteEffPlay, model, want.effect, want.effect_loop == 0 ? 1u : 0u);
    return true;
}

bool show_water(uint64_t player, bool in) {
    if constexpr (L::kPlayerWater == 0) return false;
    const uint64_t at = player + L::kPlayerWater + L::kWaterIn;
    if (!guest::ok(at, 1) || (guest::rd<uint8_t>(at) != 0) == in) return false;
    guest::wr<uint8_t>(at, in);
    return true;
}

uint8_t bubble_state(uint64_t player) {
    if constexpr (L::kPlayerWater == 0) return 0;
    const uint64_t at = player + L::kPlayerWater + L::kWaterBubble;
    return guest::ok(at, 1) ? guest::rd<uint8_t>(at) : 0;
}

int form_pack_loaded(::Ctx* c, uint64_t base, uint16_t form) {
    const uint64_t p = guest::deref(base + L::kMotionPackMgr);
    if (form > L::kFormMax || !guest::ok(p, L::kMotionPacks + L::kPackOfChara + 2 * (L::kFormMax + 1))) return -1;
    const uint16_t id = guest::rd<uint16_t>(p + L::kMotionPacks + L::kPackOfChara + 2ull * form);
    return id ? static_cast<int>(guest::call(c, base + L::kPackLoaded, p + L::kMotionPacks, id) & 1) : -1;
}

bool play_motion(::Ctx* c, uint64_t base, uint64_t actor, uint16_t form, uint16_t index) {
    if (!index || !component(c, base, actor)) return false;
    if ((guest::call(c, vfn(actor, L::kActorCharaNumber), actor) & 0xffff) != form) return false;   // kPlayMotionById would refuse
    guest::call_nf<5, 1>(c, base + L::kPlayMotionById, {actor + L::kPlayerActorId, form, index, 0xffffffffull, 0}, {0.f}, nullptr,
                         guest::scratch(c));
    return true;
}

}  // namespace nxrt::games::pkp::world::anim
