// SPDX-License-Identifier: GPL-3.0-or-later
// Client: the thought bubbles of the creatures ("Wait... Could it be?!"), as the server's creatures have them.
#pragma once

#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::client::thoughts {

// Game thread, every frame for each creature of the server. talk: the talk its thought offers on the server, 0 none.
void creature(::Ctx* c, uint64_t base, uint16_t chara, uint64_t actor, uint16_t talk);
void reset();

}  // namespace nxrt::games::pkp::world::client::thoughts
