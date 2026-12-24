// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: who meets the creature that waits in shaking grass (pkp_world_arrival.h).
#include "world/server/pkp_world_arrival.h"

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::server::arrival {
namespace {

namespace L = layout;

// A field of the row, 0 when there is none.
uint64_t field(uint64_t base, int row, uint64_t at, uint64_t size) {
    const uint64_t m = guest::deref(base + L::kArrivalManager);
    if (!m || row < 0 || static_cast<uint32_t>(row) >= L::kArrivalRows) return 0;
    const uint64_t p = m + L::kArrivalFirst + static_cast<uint64_t>(row) * L::kArrivalSize + at;
    return guest::ok(p, size) ? p : 0;
}

}  // namespace

uint8_t holder(uint64_t base, int row) {
    const uint64_t p = field(base, row, L::kArrivalHolder, 1);
    return p ? guest::rd<uint8_t>(p) : 0xff;
}

uint16_t creature(uint64_t base, int row) {
    const uint64_t p = field(base, row, L::kArrivalCreature, 2);
    return p ? guest::rd<uint16_t>(p) : 0;
}

void give_back(::Ctx* c, uint64_t base, const Held& h) {
    const uint8_t by = holder(base, h.row);
    NXLOG_I(proto::kTag, "arrival: shaking grass row %d of slot %u is let go: creature %u is %s; the row now has creature %u, held by %u%s", h.row, h.slot,
            h.creature, residents::actor_of(base, h.creature) ? "in the world" : "NOT in the world", creature(base, h.row), by,
            by == h.slot ? ": given back" : "");
    if (by != h.slot) return;
    const uint64_t sp = guest::scratch(c, 0x200), m = guest::deref(base + L::kArrivalManager);
    guest::wr<uint8_t>(sp + 0x10, static_cast<uint8_t>(h.slot));
    guest::call_n<4>(c, base + L::kArrivalClaim, {m, static_cast<uint64_t>(h.row), sp + 0x10, 0}, sp);
}

}  // namespace nxrt::games::pkp::world::server::arrival
