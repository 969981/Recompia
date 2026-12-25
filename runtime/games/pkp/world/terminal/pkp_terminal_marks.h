// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: the "looked at" marks of the PC's lists (world/shared/pkp_world_list_marks.h). A list's own store changes this game's copy
// at once, so the list draws itself right, and the server is asked to make the same change for the world.
// Threads: the game thread.
#pragma once
#include <cstdint>

namespace nxrt::games::pkp::world::terminal::marks {

// `bits` of the value at save root + `at` become `value`. false: not a mark, or not in the world yet; nothing was done.
bool store(uint64_t root, uint64_t at, uint32_t value, uint32_t bits = ~0u);

}  // namespace nxrt::games::pkp::world::terminal::marks
