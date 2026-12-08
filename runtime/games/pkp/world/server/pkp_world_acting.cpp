// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the acting scope (pkp_world_acting.h).
#include "world/server/pkp_world_acting.h"

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::acting {
namespace {

namespace L = layout;

uint64_t slot_ptr(uint64_t pm, unsigned slot) { return pm + L::kManagerPlayer + 8ull * slot; }

}  // namespace

bool enter(uint64_t base, unsigned slot, const bag::Contents& player_bag, Scope* s, std::string* why) {
    *s = Scope{};
    s->slot = slot;
    const uint64_t pm = players::manager(base);
    s->own_body = players::in_slot(base, 0);
    s->body = players::in_slot(base, slot);
    if (!pm || !s->own_body || !s->body) {
        *why = !pm ? "no player manager" : !s->own_body ? "no body in PM slot 0" : "no server body in the player's slot";
        return false;
    }
    if (!bag::read(base, &s->own_bag) || !bag::write(base, player_bag)) {
        *why = "the bag could not be swapped in";
        return false;
    }
    if (slot != 0) {
        guest::wr<uint64_t>(slot_ptr(pm, 0), s->body);
        guest::wr<uint64_t>(slot_ptr(pm, slot), s->own_body);
        s->swapped = true;
    }
    s->ok = true;
    return true;
}

void leave(uint64_t base, Scope& s, bag::Contents* after) {
    if (!s.ok) return;
    bag::read(base, after);
    bag::write(base, s.own_bag);
    if (s.swapped) {
        const uint64_t pm = players::manager(base);
        guest::wr<uint64_t>(slot_ptr(pm, 0), s.own_body);
        guest::wr<uint64_t>(slot_ptr(pm, s.slot), s.body);
    }
    s.ok = false;
}

}  // namespace nxrt::games::pkp::world::server::acting
