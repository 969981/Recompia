// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: area travel together. The server's game leaves first (Begin); this client then files the same move on its own game, so
// the game itself closes the menus, fades out, leaves the area and fades in again. Its leave sequence waits at black for the new area's
// save files (Go). A move this player's game wants (the map, an area gate) is held back and goes to the server as a request. While holding() no server state is applied and the rest of the client treats the area as gone.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_dream.h"

struct Ctx;

namespace nxrt::games::pkp {
class HookSet;
}

namespace nxrt::games::pkp::world::terminal::travel {

inline constexpr double kAnswerSeconds = 75.0;   // an unanswered request: longer than the server's own waits before it leaves
inline constexpr double kTripSeconds = 480.0;   // Begin -> standing in the new area; past it the session ends

void install(HookSet& hooks, uint64_t base);   // after trip::install
void stop();
void on_message(proto::Travel t);        // main thread
void set_join_dream(const dream::State& s);   // main/loader thread: Dream Island state from initial join snapshot
std::vector<proto::Travel> take_outgoing();
void landing_failed();                  // native island step, even before the area move finishes
bool holding();                          // any thread
void game_frame(::Ctx* c, bool ready);   // game thread, after the tunnel's session was synced; ready: the game's own area is up
bool take_session_end(std::string* why);

}  // namespace nxrt::games::pkp::world::terminal::travel
