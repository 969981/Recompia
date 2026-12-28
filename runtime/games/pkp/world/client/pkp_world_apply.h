// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the server's world changes on this client (modding-docs world-server/PLAN.md 6.2, 6.3, D9; P4-NOTES.md). The session
// layer hands in what the server sent (main thread); the game thread applies it:
//   cells   each row (the server's serialized cell: block and anchored placed part) through the game's cell apply
//           (world/shared/pkp_world_cells.h), as a Link Play member applies the host's cells; it adds, removes or turns the part and sets
//           the block. The game can refuse a part for now (a finished building comes while the building site still stands in its place);
//           its own receiver leaves such a cell open until it is taken, so the row is kept and applied again.
//           The client's own cut hooks (pkp_world_cuts.h) let these writes through while applying() is true.
//   items   every server ground item has a client entry: one this client already has (its world came from the server's save: same item
//           within kAdoptUnits) is adopted, else one is spawned through the game's spawn; a despawn removes it through the game's removal.
//   bag     the server's record of this player's bag and money is written into the game's one bag (world/shared/pkp_world_bag.h) and
//           the item bar told to read it again. A bag that drifts from the record (a local change that was no intent, P4 cuts only
//           break / place / pickup / drop / bag order) for kDriftFrames frames gets the record written again, logged; a rearranged
//           bag (same items) is left for the cuts to send as a bag order.
#pragma once
#include <cstdint>
#include <vector>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::client::apply {

inline constexpr float kAdoptUnits = 30.0f;
inline constexpr int kDriftFrames = 60;

// Game thread. A queued or deferred replica has not been observed yet.
uint32_t cell_revision(uint32_t word);
void start(uint64_t base);
void stop();
// Main thread. Optional monotonic wire_seq preserves strict wire FIFO ordering across apply and tunnel queues.
void on_cells(const proto::CellDelta& d, uint64_t wire_seq = 0);
void on_item_spawn(const proto::EntitySpawn& s, uint64_t wire_seq = 0);
void on_item_despawn(uint16_t net, uint8_t taker, uint64_t wire_seq = 0);
void on_stream_ready(uint64_t wire_seq = 0);
void on_record(const proto::PlayerRecord& r, uint64_t wire_seq = 0);
// P7: an area travel began: the old area's queued cells and items are dropped, the ground item map goes once the stage is down.
void on_travel();
// Game thread.
void handle_stage_down(bool stage_up);
uint64_t peek_wire_seq();
// Game thread, once a frame, inside OwnerScope: what could not take hold when it came. Cells the game refused are applied again, object
// states whose object was not there are read once it is. Each ends taken or given up, with a log line.
void object_frame(::Ctx* c);
bool cells_refused();   // a cell the game did not take yet waits for its next try
bool step_one(::Ctx* c, bool stage_up, bool logic_off);
void game_frame(::Ctx* c, bool stage_up, bool logic_off);
// Defer incoming online records while the game owns the open Bag.
void set_online_bag(bool on);
// Defer them too from an edit in an open box until the request that carries it is answered or given up.
void hold_online_bag(bool on);
bool online_bag_held();
// Restore kBagOnline from the server's last authoritative PlayerRecord and refresh the item bar.
// Caller must hold OwnerScope or TunnelResponseScope.
bool restore_online_bag(::Ctx* c, const char* why);
// The bag as it was before the last restore changed it (a sort that never went to the server), empty without one. Taken once.
std::vector<proto::BagSlot> take_edited_bag();
bool has_deferred_bag();
void flush_deferred_bag(::Ctx* c);
uint64_t record_apply_count();         // monotonic counter incremented on every accepted PlayerRecord
int net_of(uint64_t client_entry);     // the server's net slot of this client's ground item entry; -1 for one the server never sent
// The server's last record of this player's bag (false before one came) and its record version (P6c: what an Outcome starts from).
bool server_bag(std::vector<proto::BagSlot>* out, uint32_t* version = nullptr);
bool server_money(uint32_t* out);   // the record's money (false: no record yet)

}  // namespace nxrt::games::pkp::world::client::apply
