// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the acting scope (pkp_world_acting.h).
#include "world/server/pkp_world_acting.h"

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::acting {
namespace {

namespace L = layout;
int g_current_slot = -1;
int g_current_into = -1;
uint64_t g_server_own_body = 0;

uint64_t slot_ptr(uint64_t pm, unsigned slot) { return pm + L::kManagerPlayer + 8ull * slot; }

}  // namespace

bool enter(uint64_t base, unsigned slot, const bag::Contents& player_bag, Scope* s, std::string* why, unsigned into) {
    *s = Scope{};
    s->slot = slot;
    s->into = into;
    const uint64_t pm = players::manager(base);
    s->own_body = players::in_slot(base, into);
    s->body = players::in_slot(base, slot);
    // An empty PM slot `into` (no player seated there; never slot 0, the server's own body) takes the body as it is: the swap leaves
    // the player's own slot empty for the scope.
    if (!pm || (!s->own_body && into == 0) || !s->body || into >= players::kSlots) {
        *why = !pm ? "no player manager" : !s->own_body ? "no body in PM slot " + std::to_string(into) : "no server body in the player's slot";
        return false;
    }
    if (!bag::read(base, &s->own_bag) || !bag::write(base, player_bag)) {
        *why = "the bag could not be swapped in";
        return false;
    }
    if (slot != into) {
        guest::wr<uint64_t>(slot_ptr(pm, into), s->body);
        // H12: when the 4th player (slot 0) acts in another lane's PM slot (e.g. talk lane 1), keep pm[0] pointing to
        // slot 0's body instead of writing s->own_body (which is null when slot 1 is empty, or another player's body).
        if (slot != 0) guest::wr<uint64_t>(slot_ptr(pm, slot), s->own_body);
        s->swapped = true;
    }
    friends::swap_in(base, slot, &s->friends);
    s->prev_slot = g_current_slot;
    s->prev_into = g_current_into;
    s->prev_own = g_server_own_body;
    g_current_slot = static_cast<int>(slot);
    g_current_into = static_cast<int>(into);
    if (!g_server_own_body) g_server_own_body = (into == 0) ? s->own_body : players::in_slot(base, 0);
    s->ok = true;
    return true;
}

void leave(uint64_t base, Scope& s, bag::Contents* after) {
    if (!s.ok) return;
    g_current_slot = s.prev_slot;
    g_current_into = s.prev_into;
    g_server_own_body = s.prev_own;
    friends::swap_out(base, s.friends);
    bag::read(base, after);
    bag::write(base, s.own_bag);
    if (s.swapped) {
        const uint64_t pm = players::manager(base);
        guest::wr<uint64_t>(slot_ptr(pm, s.into), s.own_body);
        guest::wr<uint64_t>(slot_ptr(pm, s.slot), s.body);
    }
    s.ok = false;
}

int current_slot() { return g_current_slot; }
int current_into() { return g_current_into; }
uint64_t server_own_body(uint64_t base) { return g_server_own_body ? g_server_own_body : players::in_slot(base, 0); }

}  // namespace nxrt::games::pkp::world::server::acting
