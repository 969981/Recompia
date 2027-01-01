// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: the return home that ends in another area (#1517). The game queues an event for it while the area loads, and
// only that event's script moves the player to the home. The client's frame drops the other events of an arrival; this one it keeps, starts it
// once the own body has been made again, and leaves the player where the event does. An entry into a building made this way is told to the
// server once the session is there. All on the game thread.
#pragma once
#include <cstdint>

#include "world/client/pkp_world_own_player.h"

struct Ctx;

namespace nxrt::games::pkp::world::terminal::return_home {

inline constexpr double kStartSeconds = 15.0;   // from the ready body until the event runs
inline constexpr double kEndSeconds = 60.0;     // from the area's first frame until the session no longer waits for its end
// An event that runs on after that keeps its hold on the player, and its own end lets go. Most of what it can wait for comes with the session,
// and a window it shows ends with a press. With no window up for this long after kEndSeconds it counts as stuck, and the hold is taken away.
// An open window starts this time again, without an end of its own: taking the hold away under it could drop the player out of the window.
inline constexpr double kStuckSeconds = 120.0;
inline constexpr double kAnswerSeconds = 12.0;  // for the server's answer to the entry; the game's own refusal comes after 10

void reset();                      // another area, or none
void first_frame(uint64_t base);   // an area's first frame, before anything is dropped: is there such an event?
bool is_event(unsigned event);
client::own_player::HomeArrival arrival();
// Goes in place of the game's world step while that one waits for the session.
void scan_step(::Ctx* c, uint64_t base);
// Before the queue's step. Wait: leave the queue and the runner alone. Ended: the hold on the player can go. GaveUp: drop the event, it must
// not start any more.
enum class Turn : uint8_t { Go, Wait, Ended, GaveUp };
Turn turn(::Ctx* c, uint64_t base, uint64_t queue, uint64_t runner);
void watch(::Ctx* c, uint64_t base);   // log only: what the event waits for, on each change and every few seconds
// Each frame while the visitor session is open, before anything of this frame can ask to leave a room.
void tell_entry(::Ctx* c, uint64_t base);
// What became of request `seq` of stream `epoch`; None: the client gave up on it. True: it was the entry told here, and the game has no use for
// the answer: whatever sequence of a room runs now is another one, and would take it for its own.
enum class EntryAnswer : uint8_t { Granted, Refused, None };
bool entry_answered(uint64_t base, uint64_t epoch, uint32_t seq, EntryAnswer answer);

}  // namespace nxrt::games::pkp::world::terminal::return_home
