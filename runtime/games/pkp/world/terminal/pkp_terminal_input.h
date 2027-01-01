// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client raw input & camera ray reader (Phase F5, Allowlist A3 & A4).
#pragma once
#include <cstdint>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::terminal::input {

void install(HookSet& hooks, uint64_t base);
void start(uint64_t base);
void stop();

// Game thread: reads raw button edges, routes to open UI/talk or queues RawInput, and refreshes the camera ray.
void game_frame(::Ctx* c, bool stage_up);

// Game thread: notifies the server of the active ability (from native 0x2f85f0 intercept).
void notify_ability(uint8_t ability);
bool confirm_ability(uint64_t body, const proto::Cue& cue);

// Game thread: queues a server-authoritative menu intent (native Shop Buy, Challenge Claim, etc.). Returns the seq its answer carries.
uint32_t queue_intent(const proto::Intent& in);

// Main thread: latest camera look ray for 20 Hz Position messages (returns false if unavailable).
bool camera_ray(float origin[3], float dir[3]);

// Transport only. The native producer supplies one cast boundary and its observed targets.
// Zero means no open cast. A newer cast or any travel invalidates the previous handle.
uint32_t begin_ability_cast(uint8_t ability);
uint32_t registered_break(uint16_t owner);
uint32_t registered_cut(uint16_t owner);
bool live_terrain_ready();
uint32_t leaf_cast(uint64_t actor);
uint32_t water_cast(uint64_t actor);
// Water the own body throws outside the Water Gun action: a request number for this one step, 0 when none can go out. water_cast gives it
// until end_spray.
uint32_t begin_spray(uint64_t actor);
void end_spray();
uint32_t rototiller_cast(uint64_t actor);
bool route_terrain(const ::Ctx* c, uint64_t message, uint32_t cast, uint8_t move, bool activation = false, bool replace = false,
                   bool remove = false);   // false: not sent
// Game thread, the visitor's native break impact entry (once per impact). Like registered_break, and also counts the impact for the cast's
// summary and logs, rate limited, which condition refused it. Diagnostics only: the decision is registered_break's.
uint32_t begin_break_impact(uint64_t record);
void note_impact_refused(const char* why);

// Bind only a served snapshot. Cancel resumes the current binding with its counters intact.
void on_ability_stream(const proto::AbilityStream& stream);
void bind_abilities(uint32_t session, uint32_t snapshot);
void pause_abilities();
void resume_abilities(uint32_t snapshot);
void close_abilities();
void leave_stream();

std::vector<proto::RawInput> take_inputs();
std::vector<proto::Intent> take_intents();

}  // namespace nxrt::games::pkp::world::terminal::input
