// SPDX-License-Identifier: GPL-3.0-or-later
// World server: pause-when-empty (D4, [pkp] world_pause_when_empty).
// When enabled and 0 players are connected (after the stage settles and no event runs), freezes the game's clock (R + kClockState =
// kClockFastForward, which makes f_71001f79b8 return early before m_daytime, the 10 s real-clock poll 0x1f9140, day rollover 0x1fa6e4,
// and daily reset 0x1facd4) and skips creature AI (0x31bc10), population driver (0xba8c0), resident updates (0x298b20), and character
// manager frames (0x2ca740, between comfort passes).
// When somebody joins: after a short pause (under kShortSeconds in all, same day) the world goes on where it stood, its clock that much behind.
// After a longer one the game's own clock tick is asked to take over the time that passed, as after a console's sleep: today's date and one
// daily change for all the days. The save for the joining player waits until that is done (catching_up).
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp {
class HookSet;
}

namespace nxrt::games::pkp::world::server::pause {

// Installs the hooks when enabled is true; when false, does nothing and leaves zero overhead.
void install(HookSet& hooks, uint64_t main_base, bool enabled);

// Called from the main thread each frame with the current connected player count.
void set_players(int count);

// Called from the game thread each frame.
void game_frame(::Ctx* c, bool stage_up);

// Called on server shutdown: restores the clock state and logs totals.
void stop();

// True while the server is actively paused because 0 players are connected.
bool paused();

// A player is there and the world is still paused, or takes over the time it was empty: no save for a joining player yet. Has a limit.
bool catching_up();

}  // namespace nxrt::games::pkp::world::server::pause
