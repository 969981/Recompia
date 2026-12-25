// SPDX-License-Identifier: GPL-3.0-or-later
// World server: a card reader that was used while its scene never came to its end (layout::kReaderPlace). The scene opens the door and
// switches the machine on; without it the reader stays used, takes no second press, and the door stays shut for ever. When the area comes
// up in that state the reader is made unused again: the next press plays the game's own scene. A reader somebody has just used looks the
// same until its scene ends, so nothing is done while that scene is asked for, queued or playing. Game thread only.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::server::story_reader {

void game_frame(::Ctx* c, uint64_t base, bool stage_up);
// The machine behind the door is there and off: its talk was had. False, with a log line, when it is not found: the game's talk decides then.
bool machine_off(::Ctx* c, uint64_t base);
// The door is there and open: the accepting scene has been.
bool door_open(::Ctx* c, uint64_t base);

}  // namespace nxrt::games::pkp::world::server::story_reader
