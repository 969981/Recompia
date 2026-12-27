// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the items the story gives by itself, outside a talk. The game gives them to its one player, which here is the server's own
// hidden body, so they ended in a bag nobody has. The game's own two giving actions now run with the player the story is for as the game's
// own (pkp_world_story_players.h): the bag, what falls down when it is full, and the pickup message, which goes to that player's screen.
// A scene that runs without a player gives through the game's one way into the bag instead: the same is done there. When no player can take
// the gift (nobody is here, or one is just joining), it goes into the bag of a player who is here or of the one who left last.
// Game thread only.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::story_items {

void install(HookSet& hooks, uint64_t base);
void stop();
// Run one scripted gift without a window, requesting the bag's own pickup message.
unsigned give_with_pickup(::Ctx* c, unsigned slot, uint64_t body, uint64_t action, uint64_t sp, unsigned find_row);
// The pickup messages the game put up on the player's body go to that player's screen; nobody sees this one. How many.
unsigned pass_on_messages(unsigned slot, uint64_t body, unsigned find_tag = 0);

}  // namespace nxrt::games::pkp::world::server::story_items
