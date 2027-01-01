// SPDX-License-Identifier: GPL-3.0-or-later
// World server: what the players do, told to the world's story. Many steps of the story wait for a notice the game posts where the player
// acts ("this object was used"). A player acts in their own game, but the story runs here only. So that notice comes here, and is posted
// with the game's own function as the player who acted. The story decides alone what it does with it.
// A notice is lost when the story is not listening. In a game for one that is right: nobody can act then. Here one player's scene stops the
// story while another player goes on playing, so a notice waits until the story listens again, and each is posted once.
// A thing a player placed counts once it stands in this world. The server can refuse a placement, and a refused one never happened.
// Game thread only.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::story_notices {

void install(HookSet& hooks, uint64_t base);
void stop();
// A player's game says that it cut a notice of its own (IntentType::StoryNotice).
void add(unsigned slot, const proto::Intent& in);
// The server gave a player an item their game asked for. The game's host leaves this notice to the visitor's own game.
void got(unsigned slot, uint32_t item);
// The server broke an object at a player's hit, or it became another one. The game posts this where the hit is made, so not here.
void broke(unsigned slot, uint8_t move, uint16_t object);
// An event of the town's introduction (layout::kTownFirstStart, kTownWelcome) is over. `whole`: the player saw it to its end.
void town_event_over(unsigned slot, uint32_t event, bool whole);
// A player's action asks for this scene, and it is not queued yet.
bool scene_waits(uint32_t scene);
#if NXRT_TESTTOOLS
// Test bridge: queues a scene, or an event with the number of its callback, by the game's own call. False while the queue is full.
bool stage_scene(::Ctx* c, uint32_t scene);
bool stage_event(::Ctx* c, uint32_t event, uint32_t callback);
#endif
void game_frame(::Ctx* c, bool stage_up);

}  // namespace nxrt::games::pkp::world::server::story_notices
