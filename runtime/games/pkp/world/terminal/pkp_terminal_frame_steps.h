// SPDX-License-Identifier: GPL-3.0-or-later
// What the co-op client's frame leaves out of the game's own, said in the log. Log only: nothing here changes the game.
#pragma once
#include <cstdint>

#include "nxrt/dispatch.h"

namespace nxrt::games::pkp::world::terminal::frame_steps {

// Game thread, after the bodies' steps of a frame. The first time it compares the list of the game's frame steps (core/pkp_layout_frame.h)
// with the game's code: one line per part of the frame, one with the steps left out, and a warning for each step the list does not know.
// Then: which bodies this game counts as its own, the lights in the list, and the numbers a
// walk is chosen by. Each line is written when its content changes.
void observe(::Ctx* c, uint64_t base);

}  // namespace nxrt::games::pkp::world::terminal::frame_steps
