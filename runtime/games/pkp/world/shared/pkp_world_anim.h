// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::anim {

proto::Anim read(::Ctx* c, uint64_t base, uint64_t actor, bool player);   // form and water only for players (0 otherwise)
uint16_t motion_index(::Ctx* c, uint64_t base, uint64_t actor, bool* loaded = nullptr);   // loaded: the movement component exists
uint16_t action(uint64_t actor);                                         // 0: none
uint16_t movement_index(::Ctx* c, uint64_t base, uint64_t actor);        // kMovementIndex; 0xffff none
// The native gatherer requests these actions on pickup and deposit. Observe them only, never run the job on visitors.
inline bool gathering(uint16_t action) { return action == 907 || action == 908; }
bool is_base(uint16_t action);   // 100 / 101 / 103 (kStartBaseLocomotion's picks) and the actor update's own turn 884
bool start_base(::Ctx* c, uint64_t base, uint64_t actor);                 // true: its action is a base one afterwards
bool start_action(::Ctx* c, uint64_t base, uint64_t actor, uint16_t id);  // true: its action is `id` afterwards
// Another player's form, as the game's own online record gives it: the wanted form and "change at once". The body's per-frame step does the
// change (terminal puppets). False: not a form.
bool want_form(::Ctx* c, uint64_t player, uint16_t form);
// What an actor holds up or is disguised as, as the game's own online record gives it. The body's
// per-frame step draws it. show_carried: true when the body showed something else before.
proto::Carried carried(uint64_t player);
bool show_carried(uint64_t player, const proto::Carried& want);
// What a player holds in its hand (actor + kActorOffModelPostB), applied with the game's own attachment setters.
proto::Held held(uint64_t player);
bool show_held(::Ctx* c, uint64_t base, uint64_t player, const proto::Held& want);
// The face of the actor's motion, set with the game's own function. True when it had another one.
bool show_face(::Ctx* c, uint64_t base, uint64_t actor, const proto::Anim& want);
// Eyelid mode (0 normal blink, 1 forced open, 2 forced closed), set with kActorEyeSet. True when changed.
bool show_eye_mode(::Ctx* c, uint64_t base, uint64_t actor, uint8_t want_mode);
// Creature authoritative facial expression (actor + 0x18/+0x19), applied on puppets by kActorPreStepB. True when changed.
bool show_expr(uint64_t actor, uint8_t expr_id, uint8_t expr_default);
// The effect of an emotion or a talk's tag, with its sound. Not played again when this game has just played the same one itself (a talk's
// tags run here too). True when one was played or ended.
struct EffectSeen {
    uint8_t server = 0, own = 0;   // the counters at the last look
    double own_s = 0;              // when this game last played one itself
    bool known = false;
};
bool show_effect(::Ctx* c, uint64_t base, uint64_t actor, const proto::Anim& want, EffectSeen& seen, double t);
// Whether another player is in water, as its own client's game has it. The body's bubble step reads it (terminal puppets). True when the
// body had something else before.
bool show_water(uint64_t player, bool in);
uint8_t bubble_state(uint64_t player);   // kWaterBubble, for the log
int form_pack_loaded(::Ctx* c, uint64_t base, uint16_t form);   // the form's motion pack: 1 loaded, 0 not, -1 it has none (for the log)
bool play_motion(::Ctx* c, uint64_t base, uint64_t actor, uint16_t form, uint16_t index);   // false: form differs or no component

}  // namespace nxrt::games::pkp::world::anim
