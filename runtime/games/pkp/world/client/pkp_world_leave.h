// SPDX-License-Identifier: GPL-3.0-or-later
// World client: back to the title when the session with the server ends (P2d; modding-docs world-server/re/R10-BOOT.md 5.1, P2D-NOTES
// section 3). The game's own Save and Quit tail with no save: the quit request in GM + kQuitRequest, then the leave scene through the
// trip manager, on the game thread. The game unloads the server's world and shows the title, which then waits for the player's own
// press (the caller holds the title hook and releases the save image first, so the next load reads this PC's own save).
#pragma once
#include <cstdint>
#include <string>

struct Ctx;

namespace nxrt::games::pkp::world::client::leave {

// Game thread, with a stage up. True once the leave scene is submitted; false with *why (no game state / trip manager yet).
bool to_title(::Ctx* c, uint64_t base, std::string* why);

}  // namespace nxrt::games::pkp::world::client::leave
