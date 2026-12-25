// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: photos count for the world's challenges ("Take pictures!"). The album and the camera are the player's own, the challenges
// are everyone's. Where the game counts a photo the player kept, this tells the server, which runs the same count of the game
// (world/server/pkp_world_photo_count.h). The first kept photo of a creature also marks it as photographed; that is told the same way,
// and so are the creatures in a photo with the player, because a creature can ask for one.
#pragma once
#include <cstdint>
#include <vector>

#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp {
class HookSet;
}

namespace nxrt::games::pkp::world::terminal::photo_count {

void install(HookSet& hooks, uint64_t base);
std::vector<proto::Photo> take();   // main thread: the photos to tell the server about

}  // namespace nxrt::games::pkp::world::terminal::photo_count
