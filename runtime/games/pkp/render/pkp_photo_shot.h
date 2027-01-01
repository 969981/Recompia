// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: a photo taken with the game's camera also goes into the phone's gallery ([pkp] photo_gallery), as a picture of the whole
// screen in the screen's own size and shape. The game's album keeps its own 1920x1080 photo, untouched.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::photo_shot {

void frame(::Ctx* c, uint64_t base);   // the game thread, once a frame, before the scene's size is picked
bool active();                         // a shot is being drawn: the scene takes the highest resolution its targets allow

}  // namespace nxrt::games::pkp::photo_shot
