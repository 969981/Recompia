// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the bag item a player holds out in its hand (pkp_world_item_out.h).
#include "world/shared/pkp_world_item_out.h"

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"

namespace nxrt::games::pkp::world::item_out {
namespace {

namespace L = layout;

// Save root + kSelectedSlot, or 0 when the hand cannot be read here.
uint64_t cursor(uint64_t base, uint64_t body) {
    const uint64_t r = base && body && L::kPlayerItemOut ? guest::deref(base + L::kSaveRoot) : 0;
    return r && guest::ok(r + L::kSelectedSlot, 2) && guest::ok(body + L::kPlayerItemOut, 1) ? r + L::kSelectedSlot : 0;
}

}  // namespace

bool read(uint64_t base, uint64_t body, Hand* h) {
    const uint64_t at = cursor(base, body);
    if (!at) return false;
    h->out = guest::rd<uint8_t>(body + L::kPlayerItemOut);
    h->place = guest::rd<uint16_t>(at);
    return true;
}

void write(uint64_t base, uint64_t body, const Hand& h) {
    const uint64_t at = cursor(base, body);
    if (!at) return;
    guest::wr<uint8_t>(body + L::kPlayerItemOut, h.out);
    guest::wr<uint16_t>(at, h.place);
}

}  // namespace nxrt::games::pkp::world::item_out
