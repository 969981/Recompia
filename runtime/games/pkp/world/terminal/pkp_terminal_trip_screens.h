// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: screens that show a figure are closed before a trip takes the area from under them.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::terminal::trip_screens {

// Game thread, every frame of a trip while the old area is still up: closes the look editor and takes a shown figure away, with the game's
// own calls. A figure that outlives its area is stepped on ground that is not loaded yet, and the game crashes. True while still closing;
// false after a few seconds at the latest, so a trip never waits for good.
bool closing(::Ctx* c, uint64_t base, double now_s);

}  // namespace nxrt::games::pkp::world::terminal::trip_screens
