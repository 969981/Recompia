// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: the text for the players' own house, the one with the house mark. For a visitor the game writes its host's name there,
// and our host is the server, which has none. On Cloud Island, which several players own together, the game writes "Shared house" instead.
// The name window and the house label ask whether this is Cloud Island only for the house with the mark, and here that answer is yes.
// Threads: the game thread.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"

namespace nxrt::games::pkp::world::terminal::house_text {

void install(HookSet& hooks, uint64_t base);

}  // namespace nxrt::games::pkp::world::terminal::house_text
