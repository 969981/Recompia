// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: which ordinary ability a stronger one belongs to (pkp_terminal_moves.h).
#include "world/terminal/pkp_terminal_moves.h"

#include <array>
#include <atomic>
#include <cstddef>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_tables.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_hits.h"

namespace nxrt::games::pkp::world::terminal::moves {
namespace {

namespace L = layout;
using proto::kTag;

struct Stronger {
    uint8_t move = 0, ordinary = 0;
    uint16_t ordinary_action = 0;
    std::array<uint16_t, std::size(L::kMoveActions)> actions{};
};

// Written once, before g_known says how many there are.
std::array<Stronger, 2 * L::kPowerUpRows> g_stronger{};
std::atomic<size_t> g_known{0};

uint64_t row_data(::Ctx* c, uint64_t base, uint64_t table, uint32_t id, size_t bytes) {
    const uint64_t row = tables::row(c, base, table, id);
    const uint64_t data = row && guest::ok(row + 8, 8) ? guest::rd<uint64_t>(row + 8) : 0;
    return guest::ok(data, bytes) ? data : 0;
}

}  // namespace

void learn(::Ctx* c, uint64_t base) {
    if (!L::kPowerUpTable || !L::kMoveTable || !base || g_known.load(std::memory_order_acquire)) return;
    size_t n = 0;
    for (uint32_t id = 1; id <= L::kPowerUpRows; ++id) {
        const uint64_t up = row_data(c, base, L::kPowerUpTable, id, 3);
        if (!up) continue;
        const uint8_t ordinary = guest::rd<uint8_t>(up + L::kPowerUpOrdinary);
        const uint64_t own = ordinary ? row_data(c, base, L::kMoveTable, ordinary, L::kMoveRowBytes) : 0;
        if (!own) continue;
        for (const uint64_t at : {L::kPowerUpStrong, L::kPowerUpStrongest}) {
            const uint8_t move = guest::rd<uint8_t>(up + at);
            const uint64_t data = move ? row_data(c, base, L::kMoveTable, move, L::kMoveRowBytes) : 0;
            if (!data) continue;
            Stronger& s = g_stronger[n++];
            s.move = move;
            s.ordinary = ordinary;
            s.ordinary_action = guest::rd<uint16_t>(own + L::kMoveAction);
            for (size_t i = 0; i < s.actions.size(); ++i) s.actions[i] = guest::rd<uint16_t>(data + L::kMoveActions[i]);
            NXLOG_I(kTag, "abilities: move %u is a stronger %u: action %u in place of %u, charge %u, releases %u %u %u", unsigned(move),
                    unsigned(ordinary), unsigned(s.actions[0]), unsigned(s.ordinary_action), unsigned(s.actions[1]), unsigned(s.actions[2]),
                    unsigned(s.actions[3]), unsigned(s.actions[4]));
        }
    }
    g_known.store(n, std::memory_order_release);
}

uint32_t ordinary(uint32_t move) {
    const size_t n = g_known.load(std::memory_order_acquire);
    for (size_t i = 0; i < n; ++i)
        if (g_stronger[i].move == move) return g_stronger[i].ordinary;
    return move;
}

bool cuts(uint8_t hit) { return ordinary(hits::move(hit)) == L::kCutAbility; }

uint32_t ordinary_action(uint32_t action) {
    const size_t n = g_known.load(std::memory_order_acquire);
    for (size_t i = 0; action && i < n; ++i)
        for (const uint16_t a : g_stronger[i].actions)
            if (a == action) return g_stronger[i].ordinary_action;
    return action;
}

void note_cast(uint32_t move, uint32_t wheel) {
    static std::atomic<uint32_t> last{0};
    const uint32_t key = move << 8 | wheel;
    if (move == wheel || ordinary(move) == wheel || last.exchange(key) == key) return;
    NXLOG_W(kTag, "abilities: the game casts move %u in place of %u from the wheel, and no table names it as a stronger one (%zu known): it "
                  "goes its own way, without the ability's requests",
            move, wheel, g_known.load(std::memory_order_acquire));
}

}  // namespace nxrt::games::pkp::world::terminal::moves
