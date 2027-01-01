// SPDX-License-Identifier: GPL-3.0-or-later
// World server: who sits in which player slot, and the one piece of game data that belongs to a player's character: its ability points.
// All progress is the world's and lives in the save; the bag and money are in pkp_world_records.
// The file is the world folder's <[fs] save_dir>/world-server/player-data.txt (text; line 1 the format, then per player, tab-separated:
// uuid, ability points). Files of the first format also held each player's challenge claims, friendships and stamp card: their ability
// points are kept, the rest is ignored. Loaded at start, written whole (temp file + rename) with each world save. The points in it are
// those of that save, as the bags in the records are: after a crash, what a player paid and got is of one moment with the world.
// Threads: seat / unseat on the main thread (the session layer knows the UUIDs); everything else on the game thread.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::bodies {
struct AppliedBody;
}

namespace nxrt::games::pkp::world::server::player_data {

inline constexpr double kFlushSeconds = 5.0;

void load();
// Main thread: the player in PM slot `slot` is `uuid`, named `name` (its join name: what the game gets as m_PlayerName in the acting
// scope); `who` is its log label (name + UUID head). Its ability points are sent once the game thread took the seat; unseat forgets the slot.
void seat(unsigned slot, const std::string& uuid, const std::string& name, const std::string& who);
void unseat(unsigned slot);
void rename(unsigned slot, const std::string& name, const std::string& who);   // main thread: the seated player chose a name
// Main thread: a joining player's stream started: its ability points go again (the client writes them after its snapshot).
void resend(unsigned slot);

// Game thread: gives a new player the game's initial PP, queues join PP once,
// and mirrors the balance on remote bodies. The server body's row is scoped to the action.
void sync_pp(::Ctx* c, uint64_t base, bool up);
// Main thread: stores the balance the player's game reports. One that does not fit the stored u16 is refused and the stored one sent back.
bool update_pp(unsigned slot, int32_t pp, std::string* why);
// Main thread: the meal block the player's game reports (proto::kMealBytes), stored with its points and given back at a join or travel.
void update_meal(unsigned slot, std::vector<uint8_t> meal);
// Game thread: ability points the server's game gave this player, added to the stored balance and sent to the player.
void grant_pp(unsigned slot, uint32_t more);
// Game thread: the game took its copy for a world save, the points as they are now are that save's. Main thread: the save is on disk, they
// go into the file (the caller flushes).
void hold();
void keep(uint32_t save);
void game_frame(double now_s);
bool seated(unsigned slot);
std::optional<uint16_t> pp_for(const std::string& uuid);
std::string who(unsigned slot);
std::string name(unsigned slot);   // the seated player's join name, empty for nobody (who() is a log label, never shown in game)
std::string uuid(unsigned slot);   // the seated player's UUID (32 hex digits), empty for nobody

struct Send {
    unsigned slot = 0;
    proto::PlayerData data;
};
std::vector<Send> take();
void flush(double now_s, bool force, const char* why);

}  // namespace nxrt::games::pkp::world::server::player_data
