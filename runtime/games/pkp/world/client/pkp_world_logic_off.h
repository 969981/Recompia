// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the game's own world logic switched off (modding-docs world-server/gate0 G0.4/G0.5-RUNTIME.md, PLAN.md D2). The world
// belongs to the server, so a client's game must not move residents, spawn or despawn them, tally comfort or advance its clock on its
// own: the resident's own update (residents only, by vtable), the population driver, the character manager frame and the creature AI
// state tick (its behaviours start resident actions and speech bubbles; P2d) are skipped by entry hooks (the character manager frame
// only between comfort tally passes: a pass left half done blocks the PC's open and the carried-part placement, P6c), and the clock is held in its fast-forward state (it adds no time; m_daytime stays as the snapshot gave it; P2c streams the
// server's time). P7w: the habitat / home recompute and the population batch (they write m_Home and spawn or remove residents; the
// server's homes come as field deltas, its residents as entities) and the weather tick (its roll; the server's weather comes with the
// time) are skipped too, and the game's own habitat detection is logged (P7W-NOTES.md). Each stage first runs kSettleSeconds with its logic on (the population driver places the stage's residents), then the
// switches go on until the stage goes down (an area load), and again after the next one. Client mode only: nothing is installed otherwise.
// Hooks run on any thread (the resident update on the job workers); game_frame() on the game thread.
#pragma once
#include <cstdint>

namespace nxrt::games::pkp {
class HookSet;
}

namespace nxrt::games::pkp::world::client::logic_off {

inline constexpr double kSettleSeconds = 5.0;

void install(HookSet& hooks, uint64_t base);
void remove();
void game_frame(bool stage_up);   // stage_up: players::world_up this frame
bool on();                        // the switches are in force (this stage settled): the replica may drive the world now
bool event_running();             // an event runner (player slot 0 or 1) is not idle; the creature AI runs then (P3-NOTES section 6)

}  // namespace nxrt::games::pkp::world::client::logic_off
