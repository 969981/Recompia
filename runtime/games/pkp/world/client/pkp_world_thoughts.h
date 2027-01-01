// SPDX-License-Identifier: GPL-3.0-or-later
// Client: the talks a creature offers with a bubble over it ("Wait... Could it be?!", a building is finished), as the server's creature
// has them.
#pragma once

#include <cstdint>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::client::thoughts {

// Game thread, every frame for each creature of the server. offers: the server's creature's list.
void creature(::Ctx* c, uint64_t base, uint16_t chara, uint64_t actor, const proto::TalkOffers& offers);
void reset();

}  // namespace nxrt::games::pkp::world::client::thoughts
