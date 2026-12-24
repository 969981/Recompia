// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the creatures that follow players (modding-docs world-server/P7F-NOTES.md; coop-v2/HOUSES-FOLLOW-RE.md D,
// wave-1127/RIDGES-RE.md 5). Offline the game has ONE party: the local player's lists in the party manager (invite list, all list,
// story list) and, per creature, its party block (actor part + layout::kFollowBlock: + kFollowLeader the leader's actor id) and the
// saved follow row (save root + layout::kFollowRows, byte kFollowRowOn). Its invite 0x657a20 takes only a leader whose player is
// this process's own (0x658fc0: vt+0x200), and its area move carries the followers to the stage start's own player (0x6571a0 from
// 0xb4240, leader = PM slot 0).
// Online the host keeps one list per seat, and the game's own code decides who joins and who leaves it. This lets a seat's followers go
// when the player leaves, and the save's own followers go before a session begins.
// seat / unseat / release / command on the main thread; install, game_frame and the hooks on the game thread.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "core/pkp_hook_set.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::followers {

inline constexpr unsigned kScanFrames = 30;

void install(HookSet& hooks, uint64_t base);
void stop();
void seat(unsigned slot, const std::string& uuid, const std::string& who);
void unseat(unsigned slot, const std::string& why);    // a clean leave or a held slot running out: released, seat forgotten
void release(unsigned slot, const std::string& why);   // a drop (the slot is held): released, the seat kept for the rejoin
bool waiting(unsigned slot);    // game thread: a release is not done yet; the game needs the leader's body for it
void before_session(::Ctx* c);  // game thread, stage up, just before the host session starts
void session_ends(::Ctx* c, const char* why);   // game thread, stage up, just before it stops: every seat's followers are let go
// Console follower status only.
std::string command();
std::vector<std::string> status_lines();
void game_frame(::Ctx* c, bool stage_up);
// The game's own leave, as its leave-all does it per creature. It needs the leader's body, and the host's list loses the entry. Game thread.
void leave(::Ctx* c, uint16_t leader, uint16_t creature);

}  // namespace nxrt::games::pkp::world::server::followers
