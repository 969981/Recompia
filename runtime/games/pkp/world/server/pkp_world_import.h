// SPDX-License-Identifier: GPL-3.0-or-later
// World server: proper single-player save import (modding-docs world-server/PLAN.md section 3.5, D6; re/R9-SLOTS.md).
// Cuts the importing player's personal singletons out of the world save into their own player record (world-server/players.txt):
//   - bag (R+0x13d5150, 130 slots) and money (R+0x7416ac) -> player record; world singleton cleared so other joiners get an empty bag.
//     In a world made from a save of the first online co-op the first import takes the items from the owner's bag file instead
//     (world/shared/pkp_world_v2_bag.h), when there is a valid one
//   - look (m_CharacterCreate[0], R+kLookRecords+kLookPayload, kLookBytes) and player name (R+kPlayerNameRaw, else R+kOwnPlayerName) -> player record
// Friendship and all other progress stay the world's.
// Runs automatically once when a fresh world folder (no world-server/players.txt at the server's start) finishes loading its stage, or
// on demand via the console `import [uuid]` command. Until the automatic one is done players.txt is not written (records::hold_file), so
// a player who joins while the world loads does not end it.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace nxrt::games::pkp::world::server::world_import {

// Main thread, after the records are loaded.
void start(uint64_t base, const std::string& configured_uuid);
void stop();

// Console `import [uuid]`: schedules an import on the next game frame with the world up.
std::string request(const std::string& uuid_override);

// Game thread, before any seat gets its bag: takes the character out of the world for the first-boot or a console-requested import.
void game_frame(bool world_up);
// Main thread: puts a character taken out into its player record.
void frame(double now_s);

// Console notes produced by completed imports; emptied.
std::vector<std::string> take_notes();

}  // namespace nxrt::games::pkp::world::server::world_import
