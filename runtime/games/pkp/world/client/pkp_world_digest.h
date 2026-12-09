// SPDX-License-Identifier: GPL-3.0-or-later
// World client: drift detection & resync (H13 / P8, PLAN.md 6.5).
// Verifies periodic DigestCheck messages from the server against the client's live replica across
// all 4 domains (SharedRegions, WorldCells, PlayerData, EntityState). A domain is a mismatch only
// when it differs two digests in a row; then the client asks the server for that single domain's
// snapshot, logs the first differing field with both values, and replaces the domain wholesale
// (no merge, ever). A gap in digest_seq requests a full resync.
// Test hook: NXRT_PKP_WORLD_CORRUPT_DOMAIN (regions|cells|player|entities) flips 1 byte once after
// the first clean digest so the rig can prove the full detection and resync loop.
#pragma once
#include <cstdint>
#include <vector>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::client::digest {

void start(uint64_t base);
void stop();
// Main thread.
void on_check(proto::DigestCheck d);
void on_resync(proto::DigestResync r);
void on_travel();
bool take_out(std::vector<proto::DigestResync>* out);
// Game thread.
void game_frame(::Ctx* c, bool stage_up, bool logic_off);

}  // namespace nxrt::games::pkp::world::client::digest
