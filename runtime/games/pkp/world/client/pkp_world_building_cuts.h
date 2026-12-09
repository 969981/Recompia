// SPDX-License-Identifier: GPL-3.0-or-later
// World client: building kit cuts, construction-tick suppression, and live building-object sync from shared build records (H6).
//
// Cuts on the client:
// - kBuildKitStart (0x85b430): when the player closes the kit screen with Start (0xa93d44 && 0xa93d78), closes the local screen,
//   restores the pre-screen state (+0x52), and sends IntentType::BuildKit{Start, key, post-deposit bag} to the server.
// - kBuildRecall (0x8739f8): state-9 kit press (worker recall -> 0xa) sent as BuildKit{Recall, key}.
// - kBuildComplete (0x85ec8c): class 0x327d8d8 state-9 completion (-> 0xc) sent as BuildKit{Complete, key}.
// - kBuildTick7 (0x86adb0) and kBuildTick8 (0x86b3e0): skipped on the client while logic_off is active so construction advances
//   only on the server.
// Live object sync:
// - Build records (R + kBuildRecords + slot * 0x30) already arrive via FieldDelta (kSharedRegions), but live building objects do
//   not re-read rec+0x18 (state) or rec+0x19 (scaffold step) on their own. game_frame() reconciles live objects against the records
//   through SetBuildState (vt+0x778) so clients see construction start, scaffold steps, state 9, and completion without reloading.
#pragma once
#include <cstdint>
#include <vector>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp {
class HookSet;
}

namespace nxrt::games::pkp::world::client::building_cuts {

inline constexpr uint32_t kSeqBase = 0x50000000u;   // distinct from cuts, talk, menu_cuts, outcomes

void install(HookSet& hooks, uint64_t main_base);
void remove();
void game_frame(::Ctx* c, bool stage_up, bool logic_off);
std::vector<proto::Intent> take();

}  // namespace nxrt::games::pkp::world::client::building_cuts
