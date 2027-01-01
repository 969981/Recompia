// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: talks. The server's game runs a creature's talk with this player acting (world/server/pkp_world_talks.h). This side sends the
// player's press as an ask, shows the game's own message and choice windows with the texts the server sent, and answers each wait. Only the
// talking player gets those; everyone hears whether the server's one talk line is free. While it is not, a press gets the
// game's own "too busy to talk" line.
// Never writes saved state and never runs a script. Every wait has a limit, an outcome and a log line.
#pragma once
#include <cstdint>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::terminal::talk {

void install(HookSet& hooks, uint64_t base);
// The connection is gone or the client stops: the next game frame closes the server's window and lets the player go. Any thread.
void clear(const char* why);
// Main thread: what the server sent, in order.
void on_present(const proto::Present& p);
// Game thread: the player pressed at the creature with this number in the game's online messages. The answer is a Start or an End.
void ask(uint64_t base, uint16_t actor);
// The same for a swap of items at that creature's stand: its number, and the item wanted, how many, the item given, how many.
void ask_swap(uint64_t base, uint16_t actor, uint8_t swap, const uint32_t (&items)[4]);
// The same for Inspect on a Drifloon doll (trip to Dream Island): its doll/item parameter.
void ask_craft_inspect(uint64_t base, uint16_t actor, uint16_t param);
// The same for taking back worn accessories from a creature (3.0.0).
void ask_worn_take(uint64_t base, uint16_t actor);
// The same for the talk about food the player put on a plate (3.0.0). Nobody pressed for it, so it waits until the talk line is free.
void ask_plate_food(uint16_t actor, uint32_t item);
// Game thread, outside OwnerScope: this module may not write what the server owns.
void game_frame(::Ctx* c, uint64_t base, bool stage_up);
// Game thread: this player asks for a talk or is in one.
bool talking();
// Main thread: the answers to send.
std::vector<proto::Answer> take_answers();
// Game thread: this player pressed a button in the running talk since the last call, in a screen of the talk too.
bool pressed();

}  // namespace nxrt::games::pkp::world::terminal::talk
