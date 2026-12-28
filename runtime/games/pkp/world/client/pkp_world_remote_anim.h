// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the server's animation state on this client's bodies (world/shared/pkp_world_anim.h; #1275: other players'
// transformations never showed, and every remote body slid in an idle pose because walk / run / jump come from input and a logic-off
// client cuts the creature AI that starts a resident's locomotion).
//   resident  show the server's carried object and motion when the model is loaded. Starting gameplay actions
//             here would run their item and world changes a second time.
//   resident_fade  in a talk, whether a motion's own fade hides the creature follows the server (#1270).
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

inline constexpr double kMotionReplaySeconds = 0.25, kFormLateSeconds = 2.0, kHeldRetrySeconds = 1.0, kFaceRetrySeconds = 1.0;
// How long a creature in a talk may be hidden or shown otherwise than on the server: its motion runs a moment later here, and its own fades
// (it flies in, it flies off) come first.
inline constexpr double kFadeSettleSeconds = 0.25;

void start(uint64_t base);
void resident(::Ctx* c, uint16_t chara, uint64_t actor, const proto::Anim& want, bool talks, double now_s);
void resident_fade(::Ctx* c, uint16_t chara, uint64_t actor, bool hidden, bool talks, double now_s);
void player(::Ctx* c, unsigned pm_slot, uint16_t member, uint64_t body, const proto::Anim& want, double now_s);
void removed(::Ctx* c, unsigned pm_slot);   // the body in pm_slot went
void resident_gone(uint16_t chara);         // the creature's actor is about to be deleted: one that comes back starts fresh
void area_load();                           // every body and resident went with the stage (nothing to give back: the load freed it)
// For the replica's 10 s line: the slot's form / motion state and counters.
std::string line(::Ctx* c, unsigned pm_slot, uint64_t body);
std::string totals();

}  // namespace nxrt::games::pkp::world::client::remote_anim
