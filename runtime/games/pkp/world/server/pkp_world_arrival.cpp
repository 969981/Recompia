// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: who meets the creature that waits in shaking grass (pkp_world_arrival.h).
#include "world/server/pkp_world_arrival.h"

#include <cstdio>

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

// The creature's home record in the save, 0 when there is none.
uint64_t home(uint64_t base, uint16_t creature) {
    const uint64_t save = guest::deref(base + L::kSaveRoot);
    const uint32_t chara = uint32_t{creature} + L::kCreatureChara;
    if (!save || !creature || chara >= L::kHomeCount) return 0;
    const uint64_t p = save + L::kSaveHome + uint64_t{chara} * L::kHomeSize;
    return guest::ok(p, L::kHomeSize) ? p : 0;
}

// It lives in a habitat, but in none: what a creature has from the moment it waits in the grass until it is settled.
bool homeless(uint64_t base, uint16_t creature) {
    const uint64_t p = home(base, creature);
    return p && guest::rd<uint8_t>(p + L::kHomeKind) == L::kHomeHabitat && !guest::rd<uint16_t>(p + L::kHomeHouse);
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

bool friend_of_any(::Ctx* c, uint64_t base, uint16_t creature) {
    return L::kFriendOfAny && creature && (guest::call(c, base + L::kFriendOfAny, creature, 0) & 1);
}

std::string home_text(uint64_t base, uint16_t creature) {
    const uint64_t p = home(base, creature);
    if (!p) return "no home record";
    char b[80];
    std::snprintf(b, sizeof b, "home type %u, habitat or house %u, stage %u", unsigned(guest::rd<uint8_t>(p + L::kHomeKind)),
                  unsigned(guest::rd<uint16_t>(p + L::kHomeHouse)), unsigned(guest::rd<uint8_t>(p + L::kHomeStage)));
    return b;
}

void give_back(::Ctx* c, uint64_t base, const Held& h) {
    const uint8_t by = holder(base, h.row);
    NXLOG_I(proto::kTag, "arrival: shaking grass row %d of slot %u is let go: creature %u is %s; the row now has creature %u, held by %u%s; "
                          "befriended %d (before the scene %d), %s",
            h.row, h.slot, h.creature, residents::actor_of(base, uint32_t{h.creature} + L::kCreatureChara) ? "in the world" : "NOT in the world", creature(base, h.row), by,
            by == h.slot ? ": given back" : "", int(friend_of_any(c, base, h.creature)), int(h.friend_before), home_text(base, h.creature).c_str());
    // Nobody else may be meeting it. The same step twice would take the home away again, hence only for a friend from before the scene.
    if (L::kArrivalSettle && h.friend_before && creature(base, h.row) == h.creature && (by == 0xff || by == h.slot) && homeless(base, h.creature)) {
        guest::call(c, base + L::kArrivalSettle, guest::deref(base + L::kArrivalManager), h.creature);
        NXLOG_I(proto::kTag, "arrival: creature %u was a friend without a home: settled as after a befriending; %s; row %d has creature %u now", h.creature,
                home_text(base, h.creature).c_str(), h.row, creature(base, h.row));
        return;
    }
    if (by != h.slot) return;
    const uint64_t sp = guest::scratch(c, 0x200), m = guest::deref(base + L::kArrivalManager);
    guest::wr<uint8_t>(sp + 0x10, static_cast<uint8_t>(h.slot));
    guest::call_n<4>(c, base + L::kArrivalClaim, {m, static_cast<uint64_t>(h.row), sp + 0x10, 0}, sp);
}

}  // namespace nxrt::games::pkp::world::server::arrival
