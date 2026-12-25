// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: what this player did, told to the server's story (world/server/pkp_world_story_notices.h). This game runs no story, so the
// wall cuts every notice to it. Those only this game knows of are sent on: the server's game never sees the act itself.
// Game thread.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::terminal::story_notices {

// The notice the wall is about to cut: x0 the story, x1 the list of those who wait for it.
void forward(::Ctx* c, uint64_t base);
// This player's last use of an object that was sent on: when, 0 for never, and the number of the last message window at that moment.
struct Use {
    uint64_t ns = 0;
    int32_t window = 0;
};
Use last_use();
// An ability is about to hit a cell: x1 the hit. The notices that follow do not say who hit, so it is kept for them.
void cell_hit(const ::Ctx* c);
// The game's "object placed" notice the wall is about to cut at its entry: x1 the object, x2..x4 the cell, x5 its direction.
void placed(const ::Ctx* c);
// The scene the wall is about to drop: this game runs none. One that belongs to what this player did is played by the server, for them.
void scene(::Ctx* c, uint64_t base);
// The hit of an ability on the creature `chara` the wall is about to cut: x1 who hit, w4 the move, w6 the kind of hit, w7 a flag.
void hit(::Ctx* c, uint64_t base, uint32_t chara);
// The player pressed a computer. In a free-build town without its introduction the server is asked to play it.
void computer_pressed(uint64_t base);
// The player pressed the machine behind the card reader's door, and this game is about to queue its talk. True: the server plays it instead.
bool machine_pressed();

}  // namespace nxrt::games::pkp::world::terminal::story_notices
