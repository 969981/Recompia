// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the item the player who asks for a talk has selected, found in that player's bag on the server.
// Game thread only.
#pragma once
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_item_out.h"

namespace nxrt::games::pkp::world::server::talk_hand {

// The bag may have moved on since the press: the same item counts where it is now. Nothing selected when the bag no longer has it.
item_out::Hand of(unsigned slot, const proto::Intent& in);

}  // namespace nxrt::games::pkp::world::server::talk_hand
