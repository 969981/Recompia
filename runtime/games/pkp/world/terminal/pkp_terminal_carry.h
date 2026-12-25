// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: this player's own character from the first online co-op. When the world was made from a save of that co-op, the server names
// it in the Welcome. This PC may have this player's own copy of the same save: the launcher lists those it finds ([pkp] world_v2_saves).
// The copy is only read, where it lies. What the player is told waits until they stand in the world.
#pragma once
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::terminal::carry {

proto::CarryOver read(const proto::Welcome& w);     // the answer to a Welcome with a v2_group
void on_result(const proto::CarryResult& r);
void frame(bool placed);                            // main thread
void stop();

}  // namespace nxrt::games::pkp::world::terminal::carry
