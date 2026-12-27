// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the shared save regions to every client (modding-docs world-server/P6-NOTES.md; PLAN.md sections 6, 14). What the
// world shares (story and quest flags, requests, recipes and the item and dex histories, abilities, challenges, the shop's stock, the
// placement records, the containers: layout::kSharedRegions) lives in fixed regions of the save root; the server's game changes them
// (intents, talks, its own ticks), and every change goes to every client as a FieldDelta.
//   scan       every kScanFrames game frames, or at once when a player waits for a change (scan_soon), the regions are compared with a shadow copy; the changed bytes become runs (gaps of up to
//              kMergeGap bytes merged), cut into messages of at most kMessageBytes.
//   hot blocks a kBlock-byte block that changed in kHotScans of the last 16 scans is a counter or a timer the game ticks on its own: from
//              then on it is sent whole every kHotSendScans (logged once with its offset), so the stream stays small and every player
//              still sees it move on. After 16 scans without a change it is sent once more and is an ordinary block again. A region
//              marked `keep` holds progress and no counters: its changes are always sent at once.
//   cost       every kCostScans scans the log says how many blocks and bytes of each region changed.
//   catch-up   the join's snapshot is the save the server's autosave wrote after the ask. baseline(gen) keeps the regions as they were at
//              the ask (pkp_world_snapshot.h calls it there); stream(slot, gen) asks for the slot's catch-up: at the next scan every byte
//              that differs between that baseline and the scan goes to that slot only (kFieldCatchUp). Bytes the snapshot already holds
//              are written again with the same value, so nothing in between is lost.
// Threads: baseline() and game_frame() on the game thread, stream() and take() on the main thread.
#pragma once
#include <cstdint>
#include <vector>

#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::server::regions {

inline constexpr int kScanFrames = 15;
inline constexpr size_t kMergeGap = 16;
inline constexpr size_t kMessageBytes = 256 * 1024;
inline constexpr size_t kBlock = 64;
inline constexpr int kHotScans = 8;
inline constexpr int kHotSendScans = 10;       // a hot block is sent this often: 5 s at 30 frames a second
inline constexpr uint64_t kCostScans = 240;   // how often the cost of each region is logged: 2 minutes at 30 frames a second
inline constexpr unsigned kBaselines = 4;   // asks kept (a rejoin during a save, a retry)

void start(uint64_t base);
void stop();
void baseline(uint32_t gen);                  // game thread, at the autosave ask
void baseline_copied(uint32_t gen);           // game thread, when the autosave finishes copying
void stream(unsigned slot, uint32_t gen);     // main thread: the slot's stream started from the save of ask `gen`
// Game thread, area travel. leave: the server goes to another area. What the players have now is kept as the baseline kLeftGen, and nothing
// of this area is sent any more. stay: the move came to nothing.
inline constexpr uint32_t kLeftGen = UINT32_MAX;
void leave();
void stay();
void game_frame(bool stage_up);

struct Out {
    int slot = -1;   // -1: every streaming player; else that slot's catch-up
    proto::FieldDelta delta;
};
std::vector<Out> take();
// Game thread: a player waits for a change made now, so the next game_frame() scans instead of waiting for its turn.
void scan_soon();
uint64_t scans();   // game thread: scans made so far. After one more, take() holds every change made up to now

// The report-only state check (pkp_world_state_check.h): the regions in groups of `group` bytes (a multiple of kBlock), with a bit per block
// that is hot and so left out of the stream. *seq: the last delta made. False unless this very frame scanned, when the live regions and
// everything handed to take() agree. Game thread, right after game_frame().
struct Group {
    uint32_t at = 0;       // save root offset
    uint16_t hot = 0;
};
bool groups(uint32_t group, std::vector<Group>* out, uint32_t* seq);

}  // namespace nxrt::games::pkp::world::server::regions
