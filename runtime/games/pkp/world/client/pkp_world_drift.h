// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the client's own writes into the world's shared state, found and put back (modding-docs world-server/P7W-NOTES.md;
// PLAN.md 3.3: the replication layer is the only writer). Every shared region (layout::kSharedRegions: the dex, recipes, homes, habitats,
// abilities, histories, ...) is the server's; its field deltas are the only legal writes. This keeps the server's copy as this client
// should hold it (the image at the stage's first frame, plus every byte the shared layer wrote since: note()) and compares the live
// regions with it every kScanFrames frames:
//   drift     a block that differs from the server's copy and has not changed for kStableScans scans (so not a write the server's delta
//             is about to bring) is this client's own write: logged with its domain (layout::kWorldDomains) or region, offset, length
//             and the first bytes both ways, then put back to the server's copy.
//   hot       a block this client's game changes in kHotScans of the last 16 scans is a counter or a timer it ticks on its own (the
//             server leaves its own out of the deltas the same way): logged once and left alone.
//   own       the player's own bytes in the regions (the camera, layout::kClientOwnFrom..To) always follow the client.
//   digests   the world domains' digests (pkp_world_domains.h) logged like the server's, to set the two logs side by side.
// A new stage (an area load, a travel) takes a new image at its first frame. Game thread only (note() comes from the shared layer's
// writes on the game thread).
#pragma once
#include <cstddef>
#include <cstdint>

namespace nxrt::games::pkp::world::client::drift {

inline constexpr int kScanFrames = 30;
inline constexpr int kStableScans = 4;
inline constexpr int kHotScans = 8;

void start(uint64_t base);
void stop();
// The shared layer wrote save root + [at, at + n) (a field delta, the claims overlay).
void note(uint32_t at, size_t n);
// For the logs: what drift does with the block holding save root + `at`: "own" (the camera), "hot", "contested", "tracked" or "-".
const char* state_at(uint32_t at);
// The server's copy of save root + [at, at + n) as this client should hold it (false before the stage's first image, or when the range
// is not inside one region): the open container screen tells the server's change from the player's own move by it (menu_cuts).
bool server_bytes(uint32_t at, size_t n, uint8_t* out);
void game_frame(bool stage_up, double now_s);

}  // namespace nxrt::games::pkp::world::client::drift
