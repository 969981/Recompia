// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: which creatures follow which player, to the players. The game's own host code decides it and keeps one list per seat;
// this sends a seat's list as the game's own event whenever it changes, and every list to a player who joins. A visitor's own game does the
// rest from it: who a creature walks with, the prompt to stop, the end.
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::party_sync {

struct Outgoing {
    int slot = -1;   // -1: every player whose stream is open
    proto::GameEvent msg;
};

void start(uint64_t base);
void stop();
void request_snapshot(unsigned slot);   // main thread
void game_frame(::Ctx* c, bool stage_up);
std::vector<Outgoing> take();           // main thread

// Game thread, before the game's receiver runs a player's ask or stop. False with *why when the creature follows another player by now: the
// receiver would end that, whoever asks.
bool admit(::Ctx* c, unsigned slot, uint64_t msg, std::string* why);

}  // namespace nxrt::games::pkp::world::server::party_sync
