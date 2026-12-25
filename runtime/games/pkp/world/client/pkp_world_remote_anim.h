// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the server's animation state on this client's bodies (world/shared/pkp_world_anim.h; #1275: other players'
// transformations never showed, and every remote body slid in an idle pose because walk / run / jump come from input and a logic-off
// client cuts the creature AI that starts a resident's locomotion).
//   resident  the server's action: base locomotion (100/101/103, or none on both sides) through the game's kStartBaseLocomotion, any
//             other id through StartAction. Each server value is tried kActionTries times, kActionRetrySeconds apart (an actor that
//             refuses, or a turn the actor update starts on its own, never loops a call per frame).
//   player    The other player's form (Magnet Rise, Surf, Glide, Rollout, ...) is given to the body as the game's own online record gives it;
//             the body's per-frame step changes it. A form not taken after kFormLateSeconds is logged once.
//             Matching-form motions via Link Play, replayed at most every kMotionReplaySeconds when the game put another one on.
// Every step is logged (rate-limited where per frame). Game thread only.
#pragma once
#include <cstdint>
#include <string>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::client::remote_anim {

inline constexpr double kActionRetrySeconds = 0.5, kMotionReplaySeconds = 0.25, kFormLateSeconds = 2.0;
inline constexpr int kActionTries = 3;

void start(uint64_t base);
void resident(::Ctx* c, uint16_t chara, uint64_t actor, const proto::Anim& want, double now_s);
void player(::Ctx* c, unsigned pm_slot, uint16_t member, uint64_t body, const proto::Anim& want, double now_s);
void removed(::Ctx* c, unsigned pm_slot);   // the body in pm_slot went
void resident_gone(uint16_t chara);         // the creature's actor is about to be deleted: one that comes back starts fresh
void area_load();                           // every body and resident went with the stage (nothing to give back: the load freed it)
// For the replica's 10 s line: the slot's form / motion state and counters.
std::string line(::Ctx* c, unsigned pm_slot, uint64_t body);
std::string totals();

}  // namespace nxrt::games::pkp::world::client::remote_anim
