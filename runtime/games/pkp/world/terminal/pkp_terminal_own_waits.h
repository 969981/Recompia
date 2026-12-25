// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: waits of the own player that the game itself puts no limit on. Each gets an end and a log line (invariant 7).
//   reply lock    the input lock the game sets while it waits for the host's answer. pkp_terminal_reply_wait answers every request it knows
//                 after 10 s; a lock still there at kLockSeconds is taken off by the game's own call, as its refusal does.
//   recovery      deep water or a fall: the player is hidden and locked until the game has put them on the shore. Past kRecoverySeconds the
//                 session ends; the server keeps the last place on land, and the next join starts there.
//   rest          sitting or sleeping ends when the game finds the place rested at. Gone for kRestSeconds (the server freed it while this
//                 player was silent, and somebody took it away), the two calls with which the game's give-back lets the player go are made here.
//   house         going in or out of a house, the screen black and the player locked. The game itself waits for the inside for good. A step
//                 that lasts kRoomSeconds ends the session (kRoomStoppedSeconds when the game has stopped loading, so nothing can come).
//                 kRoomSeconds is long on purpose: a slow card or disk still brings the inside, and the player can close the game at any time.
//                 A frame counts for kRoomFrameSeconds at most: a game that hangs (shaders, a slow disk, a PC that slept) does not use it up.
// Game thread, except take_session_end.
#pragma once
#include <cstdint>
#include <string>

struct Ctx;

namespace nxrt::games::pkp::world::terminal::own_waits {

inline constexpr double kLockSeconds = 15.0;
inline constexpr double kRecoverySeconds = 60.0;
inline constexpr double kRestSeconds = 3.0;
inline constexpr double kRoomSeconds = 180.0, kRoomStoppedSeconds = 15.0, kRoomFrameSeconds = 0.25;

void game_frame(::Ctx* c, uint64_t base, bool stage_up);
bool take_session_end(std::string* why);

}  // namespace nxrt::games::pkp::world::terminal::own_waits
