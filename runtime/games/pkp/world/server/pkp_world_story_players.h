// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the players as the world's story sees them. The game's story engine runs on the server only. Its conditions about "the
// player" (stands in an area or near a creature, leads a creature, surfs, holds a liquid) read the one player of this process, which here is the server's own hidden body.
// Each of them now asks the same question for every player who is here, by the game's own code, and holds when it holds for any of them.
// A scene the story then starts is about one player: the one who did what it waited for, else the one who stood where it waited, else the last one the story had to do with.
// While nobody is here, and while the server stops, the story waits before a scene, a hint or an item it gives: its record stays where it is, as the game itself lets it
// wait while the player is busy. The save keeps that place, so it goes on when a player is here, also after a restart.
// Game thread only, but for seat.
#pragma once
#include <functional>
#include <string>

#include "core/pkp_hook_set.h"

namespace nxrt::games::pkp::world::server::story_players {

void install(HookSet& hooks, uint64_t base);
void stop();
// This player had to do with the story just now (a talk of theirs ended).
void involved(unsigned slot, const char* how);
// Whom the story's next scene or item is for, -1 when nobody is here. *how: why this player, for the log.
int owner(std::string* how);
// The player the story had to do with last, -1 when there is none or they are not here.
int starter(std::string* how);
// Runs f once for every player here, each time with that player as the one the game takes for "the player", standing where they stand.
void for_everyone(const std::function<void(unsigned slot)>& f);
// How often the story asked for players so far, for the log.
std::string asked();
// This seat's player is in the world and gets what the server sends.
bool here(unsigned slot);
// Main thread, every frame. `seated`: somebody plays in this seat. `in_world`: it stands in the world and gets what the server sends; it is
// here kSettleSeconds later. `choosing`: it is new and has still to confirm its look: not here until then.
// Its body is there from the join on. The story's questions find it from its first moment in the world that counts until it leaves the seat,
// also on the way to another place.
void seat(unsigned slot, bool seated, bool in_world, bool choosing, double now_s);
// Main thread: the same position report carries the camera ray, when available.
void camera(unsigned slot, const float eye[3], const float dir[3], bool present);
// Main thread: the liquid this seat's player holds, by their own game, 0 none.
void holds(unsigned slot, uint16_t item);
inline constexpr double kSettleSeconds = 3.0;

}  // namespace nxrt::games::pkp::world::server::story_players
