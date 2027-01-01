// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the operator's ability unlocks (console `abilities all | set <id> | clear <id> | show`). Test saves carry every
// ability, and this is how one is made. The ability bits are the world's (the save root's m_functionFlag,
// layout::kSaveAbilities; a shared region, so a change streams to every client like any other world write, and the next save keeps
// it). The game thread sets each bit with the game's own script command layout::kAbilityScriptSet ({_, id, 1 set / 2 clear}), which
// also runs the game's side effects and play report for that id.
// The console calls on any thread; game_frame() runs on the game thread.
#pragma once
#include <cstdint>
#include <string>

struct Ctx;

namespace nxrt::games::pkp::world::server::abilities {

void start(uint64_t base);
void stop();
// A line for the console.
std::string command(const std::string& arg);
void game_frame(::Ctx* c, bool stage_up);
// Game thread, with a stage up: the game's own move learn, for the whole world. It sets the learned bit and fills the wheel. `event`: it also
// queues its "learned a move" event, for the player the story has to do with (story_players).
enum class Learn { Learned, Known, Failed };
Learn learn(::Ctx* c, unsigned move, bool event);

}  // namespace nxrt::games::pkp::world::server::abilities
