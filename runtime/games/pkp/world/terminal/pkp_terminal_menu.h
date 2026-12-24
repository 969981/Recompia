// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: menu actions the server runs for this player (world/server/pkp_world_menu_ops.h).
//   buy   the game's buy is asked of the server. The shop screen waits as it does natively when it asks a host, and shows the outcome when
//         the answer came. After kAnswerSeconds, or when the area goes, it goes on as after a failed buy. The same buy again
//         then waits for the first one's answer, or takes it if it came, instead of buying twice.
//   claim the game goes on at once: the reward is shown and the challenge counts as claimed here. The server claims it once for the
//         world and pays this player. Its answer carries the challenge's state, which then stands here, also after a refusal.
//         Without an answer after kAnswerSeconds it can be claimed again.
//   stamp the card is the world's. The screen waits for a pressed stamp as it does natively when it asks a host, and goes on with the
//         answer, or after kAnswerSeconds as after a failed one. The exchange and a new card go on at once here; the server pays and
//         empties the card in one step.
//   take-out  a button of the PC's Get Items page. The page stays as it is until the answer. Then the same button runs once more and shows
//         the server's result as its own, if the page is still open and idle. A refused one only draws the list again. The player is
//         never held: without an answer after kAnswerSeconds, or when the page closes, the press is forgotten and the buttons work again.
// Threads: on_answer() on the main thread, everything else on the game thread.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::terminal::menu {

inline constexpr double kAnswerSeconds = 10.0;

void install(HookSet& hooks, uint64_t base);
void on_answer(proto::IntentAnswer a);
void game_frame(::Ctx* c, bool stage_up);   // after everything received was applied
void stop();

}  // namespace nxrt::games::pkp::world::terminal::menu

// Called by the transformed lift (client_pc_world_reads_201.py) where a button of the Get Items page calls its take function: c has that
// call's arguments and x19 the page, `button` is a proto::TakeOut. False: the server was asked, or is being asked; the button ends as if
// nothing was pressed. True: the server's result stands where the take function would have put it.
extern "C" bool pkp_take_out(Ctx* c, uint32_t button);
