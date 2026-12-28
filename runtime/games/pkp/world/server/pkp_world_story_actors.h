// SPDX-License-Identifier: GPL-3.0-or-later
// World server: creatures that exist for one step of the story only (layout::kStoryActors). The story's script takes them out again before
// their quest ends. In a world where that step did not run on the world's own side they stay for ever: things to inspect that say nothing,
// and a creature without a name. When an area comes up, those whose quest is completed leave as the script would have it. And the creatures that take part
// in the scene that runs get their models first. Game thread only.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::server::story_actors {

void game_frame(::Ctx* c, uint64_t base, bool stage_up);

}  // namespace nxrt::games::pkp::world::server::story_actors
