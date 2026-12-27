// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the world's shared game data and the player's own ability points on this client. The session
// layer hands in what the server sent (main thread); the game thread writes it once the world is up:
//   fields       each run of a FieldDelta into the save root (a run outside layout::kSharedRegions is refused, logged); the game's
//                screens read the same bytes, so a shop's stock, a container, a request's state show the server's. Friendship and daily
//                requests are written a second time where a visitor's game reads its host's (layout::kHostCopies), and that second place
//                is filled whole each time the world comes up, since the records the join's save brought are only in the first.
//   player data  the player's own ability points.
#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::client::shared {

using ApplyPP = std::optional<uint16_t>(::Ctx*, uint64_t actor, uint16_t pp);
using WriteObserver = void (*)(uint32_t at, size_t n);
using SaveWriter = bool (*)(uint64_t root, uint32_t off, const void* data, size_t n);

void start(uint64_t base);
void stop();
void set_write_observer(WriteObserver fn);
void set_save_writer(SaveWriter fn);
// Main thread. The fields are written in the order the server sent them with its answers (terminal's game_frame): an answer that arrives in the
// same frame as what it changed must find the world as it was, or the game says "you already know this recipe" of a new one.
void on_fields(proto::FieldDelta d, uint64_t wire_seq);
uint64_t peek_wire_seq();                    // game thread, after game_frame. 0: nothing waits, or the world is not up
void step_one(::Ctx* c);                     // game thread: writes the first that waits
void on_player_data(proto::PlayerData p);    // main thread
void on_travel();   // main thread: retire pending PP until the server resends the player's record
// The world coming up, and the ability points.
void game_frame(::Ctx* c, bool stage_up, int member, ApplyPP& apply_pp);
// Game thread: bytes the server sent another way, into the save root past the write wall.
void write_save(uint64_t root, uint32_t off, const void* data, size_t n);
uint32_t last_field_seq();   // game thread: the newest field delta applied

// Resident comfort records in this visitor's copy. The field stream is their only source (layout::kSharedRegions, kHostCopies), and the
// server never sends again what it has not changed. Game thread: keep_comfort() before a native call that may write one,
// put_back_comfort() right after it, in the same frame step, so no field delta is applied in between.
struct ComfortKept {
    uint32_t chara = 0;
    std::vector<uint8_t> bytes;   // empty: nothing kept
};
struct ComfortChange {
    size_t bytes = 0;      // bytes that differed
    uint32_t offset = 0;   // the first of them
};
ComfortKept keep_comfort(uint32_t chara);
ComfortChange put_back_comfort(const ComfortKept& kept);

}  // namespace nxrt::games::pkp::world::client::shared
