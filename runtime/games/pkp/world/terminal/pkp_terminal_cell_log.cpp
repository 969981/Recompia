// SPDX-License-Identifier: GPL-3.0-or-later
// Log only: the game's own answer for each cell the own player hits (pkp_terminal_cell_log.h). The client's lift calls the three functions below.
#include "world/terminal/pkp_terminal_cell_log.h"

#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_cells.h"
#include "world/shared/pkp_world_players.h"

extern "C" bool pkp_terminal_applying();

namespace nxrt::games::pkp::world::terminal::cell_log {
namespace {

namespace L = layout;

uint64_t g_base = 0;

// The hit this thread is at, and the question the game asks about it.
struct Hit {
    bool own = false, asked = false;
    uint32_t flags = 0;
    unsigned tool = 0, power = 0, sub = 0, kind = 0, level = 0;
    int32_t x = 0, y = 0, z = 0;
    const char* reason = nullptr;
    unsigned value = 0;
};
thread_local Hit g_hit;

// The first 60 of each answer, then one a second with the number left out: a held ability cannot flood the log.
bool due(bool refused, uint32_t* skipped) {
    static std::mutex mu;
    static struct { uint32_t n = 0, skipped = 0; uint64_t at = 0; } counts[2];
    std::lock_guard<std::mutex> lock(mu);
    auto& k = counts[refused];
    const uint64_t now = qpc::now_ns();
    if (++k.n > 60 && now - k.at < 1000000000ull) {
        ++k.skipped;
        return false;
    }
    k.at = now;
    *skipped = k.skipped;
    k.skipped = 0;
    return true;
}

// What the game still remembers of earlier hits on this cell, read before this hit counts.
struct Crack {
    const char* what;
    float seconds = 0;
    unsigned left = 0, full = 0;
};
Crack crack_at(int32_t x, int32_t y, int32_t z) {
    const uint64_t own = players::in_slot(g_base, 0);
    const uint64_t rows = own + L::kPlayerCracks;
    if (!own || !L::kPlayerCracks || !guest::ok(rows, L::kCrackCount * L::kCrackSize)) return {"cracks not readable"};
    for (uint64_t row = rows; row != rows + L::kCrackCount * L::kCrackSize; row += L::kCrackSize) {
        if (!guest::rd<uint8_t>(row + L::kCrackUsed) || guest::rd<uint16_t>(row + L::kCrackX) != x || guest::rd<uint8_t>(row + L::kCrackY) != y ||
            guest::rd<uint16_t>(row + L::kCrackZ) != z)
            continue;
        return {"cracked before", guest::rd<float>(row), guest::rd<uint16_t>(row + L::kCrackLeft), guest::rd<uint16_t>(row + L::kCrackFull)};
    }
    return {"first hit"};
}

}  // namespace

void install(uint64_t base) { g_base = base; }

void hit(const ::Ctx* c) {
    g_hit = {};
    const uint64_t at = c->x[1];
    if (!g_base || pkp_terminal_applying() || !guest::ok(at, L::kDamageRecordSize)) return;
    const uint64_t own = players::in_slot(g_base, 0);
    uint16_t id = 0;
    if (!own || !guest::read(own + L::kPlayerActorId, id) || guest::rd<uint16_t>(at) != id) return;
    g_hit.own = true;
    g_hit.flags = guest::rd<uint32_t>(at + L::kDamageFlags);
    g_hit.tool = guest::rd<uint8_t>(at + L::kDamageTool);
    g_hit.power = guest::rd<uint16_t>(at + L::kDamagePower);
    g_hit.sub = guest::rd<uint8_t>(at + L::kDamageSub);
    g_hit.kind = guest::rd<uint8_t>(at + L::kDamageKind);
    g_hit.level = guest::rd<uint8_t>(at + L::kDamageLevel);
}

}  // namespace nxrt::games::pkp::world::terminal::cell_log

namespace cell_log = nxrt::games::pkp::world::terminal::cell_log;

// The game asks whether a cell can be broken. Only the questions of its step for a hit are of interest; others ask too.
extern "C" void pkp_cell_asked(const ::Ctx* c) {
    using namespace nxrt::games::pkp;
    auto& h = cell_log::g_hit;
    const uint64_t caller = c->x[30] - cell_log::g_base;
    h.asked = h.own && caller > layout::kTerrainCandidate && caller < layout::kTerrainImpact;
    if (!h.asked) return;
    h.x = static_cast<int32_t>(c->x[0]);
    h.y = static_cast<int32_t>(c->x[1]);
    h.z = static_cast<int32_t>(c->x[2]);
    h.reason = nullptr;
    h.value = 0;
}

// The last test that spoke against the break.
extern "C" void pkp_cell_reason(const char* reason, unsigned value) {
    cell_log::g_hit.reason = reason;
    cell_log::g_hit.value = value;
}

extern "C" void pkp_cell_verdict(bool refused) {
    using namespace nxrt::games::pkp;
    auto& h = cell_log::g_hit;
    if (!h.asked) return;
    h.asked = false;
    uint32_t skipped = 0;
    if (!cell_log::due(refused, &skipped)) return;
    uint16_t block = 0;
    uint8_t upper = 0;
    const bool read = world::cells::read(world::cells::world(cell_log::g_base), h.x, h.y, h.z, &block, &upper);
    // "lets it break" is not "breaks": the power has to use up the strength left.
    const auto crack = cell_log::crack_at(h.x, h.y, h.z);
    NXLOG_I(world::proto::kTag, "cell hit: (%d,%d,%d) block %d: the game %s%s (%u); kind=%u level=%u power=%u flags=%x tool=%u sub=%u; "
            "%s, strength left %u/%u for %.1f s; %u left out",
            h.x, h.y, h.z, read ? int(block & layout::kBlockIdMax) : -1, refused ? "keeps it: " : "lets it break",
            refused ? (h.reason ? h.reason : "a test without a name here") : "", h.value, h.kind, h.level, h.power, h.flags, h.tool, h.sub,
            crack.what, crack.left, crack.full, crack.seconds, skipped);
}
