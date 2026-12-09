// SPDX-License-Identifier: GPL-3.0-or-later
// World server: drift detection & resync (H13 / P8, PLAN.md 6.5).
// Every kDigestIntervalSeconds the game thread hashes four domains at a tick boundary:
//   1. SharedRegions: the page-compare shadow copy (regions::shadow_digest), skipping hot blocks.
//   2. WorldCells:    a rotating loaded chunk's 3-byte cell array (W + kWorldCells).
//   3. PlayerData:    each seated player's bag, money, claims, and friendship rows.
//   4. EntityState:   the sorted alive (kind, key, actor_id) set from entities::current.
// A per-slot flight ring keeps the last kFlightSeconds of that client's intents, deltas and digests;
// any mismatch report dumps it to the server log and queues an authoritative single-domain snapshot
// replacement (zlib-compressed where large, no merge).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::server::digest {

inline constexpr double kDigestIntervalSeconds = 10.0;
inline constexpr double kFlightSeconds = 30.0;
inline constexpr size_t kFlightCap = 512;
inline constexpr double kBudgetBytesPerSec = 64.0 * 1024.0;

struct OutCheck {
    unsigned slot = 0;
    proto::DigestCheck check;
};
struct OutResync {
    unsigned slot = 0;
    proto::DigestResync resync;
};

void start(uint64_t base);
void stop();
// Main thread.
void seat(unsigned slot, bool seated, const std::string& who);
void on_travel();
void on_resync(unsigned slot, const proto::DigestResync& r);
// Any thread: append one event to slot's 30 s flight ring ("intent", "field", "cell", "pdata", "digest", ...).
void record_flight(unsigned slot, const char* tag, const std::string& summary);
void dump_flight_ring(unsigned slot, const char* why);
// Game thread: periodic digest generation and resync snapshot building.
void game_frame(bool stage_up);
// Main thread: take queued checks and resync snapshots to send.
bool take(std::vector<OutCheck>* checks, std::vector<OutResync>* resyncs);
// Main thread: account bytes sent for rate-budget logging.
void note_sent_bytes(size_t bytes);

}  // namespace nxrt::games::pkp::world::server::digest
