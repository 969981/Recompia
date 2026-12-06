// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: seamless co-op's flight recorder part (runtime/include/nxrt/coop_flight.h; schema in pkp_coop_flight_schema.inc, kept
// identical to tools/coop-flight/schemas/recompia.json). At a session change it names this node and a random session number, hides
// the private message types and gives the recorder the schema; every 30 s of a session each process digests the authority-owned
// stores (pkp_coop_stores.h, categories 65..) with the per-key detail, so diverge can name the keys that differ. The intent and lease
// parts record their steps through the small functions below; a digest MISMATCH writes a desync dump.
#pragma once
#include <cstdint>

#include "nxrt/abi.h"

namespace nxrt::games::pkp::coop::flight {

void on_session_change(bool joined, bool authority);
void on_member(int node, bool joined);
void tick(::Ctx* c, bool in_game);

// Intent record (custom type 34). phase: 0 send, 1 ack, 2 resend, 3 retire, 4 give-up.
void intent(uint8_t kind, uint32_t seq, uint8_t phase, uint8_t verdict);
// Claim record (custom type 35). op: 0 grant, 1 beat, 2 end, 3 give-up, 4 refuse.
void claim(uint8_t lease_kind, uint64_t key, int owner, uint8_t op, double ttl_s);
// A member's digest domain differs from the host's for good: both hashes as digests, then a desync dump.
void mismatch(uint8_t domain, const char* name, uint32_t host_hash, uint32_t host_count, uint32_t here_hash, uint32_t here_count);

}  // namespace nxrt::games::pkp::coop::flight