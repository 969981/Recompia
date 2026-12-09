// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the world's dig spots and buried items as their glows show them (modding-docs coop/GLOW-RE.md; #1275 "the treasure
// stays glowing for the other player"). The server ends a spot: its break runs 0x980ca0 (the drop, the found bit or the relic save
// entry). This client's 0x980ca0 is cut whole (cuts.h), and with the reward went the game's own clear of the manager's entry and its
// glow; nothing the server sends brings that back (the per-frame rebuild skips a found id without touching the live entry, and list 1
// is never rebuilt from the save while entries exist). So the clear is done here, never the reward:
//   at      the cut 0x980ca0 call at a cell: the entries at that cell end (list 1 and list 2, the game's own field clears).
//   frame   every kReconcileFrames frames: a list-2 entry whose found bit the server set, and a list-1 entry whose save entry the server
//           emptied (its cell no longer the entry's), end too (the bit or the entry came by a field delta or a resync replace, which
//           never ran the cell writer).
//   census  at the stage's first frame and every kCensusSeconds: the valid entries of both lists.
// Game thread only.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::client::glows {

inline constexpr int kReconcileFrames = 30;
inline constexpr double kCensusSeconds = 60.0;

void start(uint64_t base);
void stop();
// The cut 0x980ca0 at cell (x, y, z); `applying`: the server's cell delta is being written; `from`: the caller (main-relative).
void on_removed(::Ctx* c, uint16_t x, uint16_t y, uint16_t z, bool applying, uint64_t from);
void game_frame(::Ctx* c, bool stage_up, double now_s);

}  // namespace nxrt::games::pkp::world::client::glows
