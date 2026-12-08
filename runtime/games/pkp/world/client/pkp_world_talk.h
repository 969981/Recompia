// SPDX-License-Identifier: GPL-3.0-or-later
// World client: talks the server runs, shown here (modding-docs world-server/PLAN.md 3.4, D8, D9; P5-NOTES.md P5a). The press handler's
// talk start (layout::kTalkStart, return address kTalkStartFromPress) does not run here: an entry hook sends the resident's chara and
// actor id as a Talk intent and says "no talk" to the press handler. While a talk of this player is asked for or runs, further presses
// are swallowed (logged). The server's Presents for it are played on this PC's own message window (screen 0) with the same window calls
// the game's message body makes (layout::kWin*), in order:
//   Start      the own player turns to the resident.
//   Message    a new window (kWinOpen), the next text in the open one (kWinNext) or a timed one (kWinOpenTimed), from the server's message
//              object (its args pointer pointed at this copy); once the own window no longer shows it (kWinShowing 0, or kWinAuto), an
//              Advance goes back. A message that cannot go in yet (the window not ready) waits, at most kApplySeconds (then dropped, logged).
//   Choices    the list rebuilt (kChoiceListInit, the entries, the ids, the tail) and opened (kWinChoices, kWinChoiceArg); the pick
//              (kWinPicked >= 0, kWinPickedIndex) goes back as a Choice, then the list is closed as the game does.
//   Close/End  the own window closed (kWinClose / kWinCloseStyle) when it is up; End ends the talk here.
//   texts      a Message's / Choices' texts as the server resolved them, shown instead of this PC's (pkp_world_talk_text.h, P5b).
//   Ui         a command that waits on this player's own UI, run here until it ends; its UiDone goes back (pkp_world_talk_ui.h, P5b).
//   Queued     a notice: every talk place on the server is busy.
//   Cue        logged (the scene's commands).
// A Present marked for a watcher (another player's talk nearby) is a notice only. A Talk asked for with no answer from the server within
// kAskSeconds is given up (logged); one the server queued waits kQueuedSeconds (the server's own queue deadline plus its start
// deadline). The press handler (layout::kPressHandler, run every frame) is logged when its talk target changes. Hooks and game_frame:
// the game thread; on_present and take_*: the main thread.
#pragma once
#include <cstdint>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::client::talk {

inline constexpr double kApplySeconds = 10.0;
inline constexpr double kAskSeconds = 15.0;
inline constexpr double kQueuedSeconds = 75.0;   // server talks: kQueueSeconds 60 + kStartSeconds 10, and a margin
inline constexpr uint32_t kSeqBase = 0x80000000u;   // talk intents' sequence numbers (apart from the cut points' own)

void install(HookSet& hooks, uint64_t base);
void remove();
void on_present(const proto::Present& p);
void game_frame(::Ctx* c, bool stage_up);
std::vector<proto::Intent> take_intents();
std::vector<proto::Answer> take_answers();

}  // namespace nxrt::games::pkp::world::client::talk
