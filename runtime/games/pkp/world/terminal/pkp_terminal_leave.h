// SPDX-License-Identifier: GPL-3.0-or-later
// Leaving the world from the pause menu. Save & Quit waits for a save of this machine, which never happens (the world and its save are
// the server's), and Go Back Home would file a trip out of a session that does not exist. Once the player has confirmed either, this
// ends the connection like closing the window does, and the server saves.
#pragma once
#include <cstdint>

namespace nxrt::games::pkp {
class HookSet;
}

namespace nxrt::games::pkp::world::terminal::leave {

void install(HookSet& hooks, uint64_t base);
bool take();   // main thread, every frame: true once after a confirmed way out, when the photo album is written (pkp_terminal_album.h)

}  // namespace nxrt::games::pkp::world::terminal::leave
