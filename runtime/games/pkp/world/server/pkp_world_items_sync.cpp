// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: fallen fruit and hand-picked plants to the players (pkp_world_items_sync.h).
#include "world/server/pkp_world_items_sync.h"

#include <array>
#include <map>
#include <mutex>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/server/pkp_world_tunnel.h"
#include "world/shared/pkp_world_items.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::items_sync {
namespace {

namespace L = layout;
using proto::kTag;

constexpr size_t kMaxWaiting = size_t{L::kWorldItemRows} * (players::kSlots + 1);   // a snapshot for each player and room for changes
constexpr uint64_t kSummaryEveryNs = 5'000'000'000ull;

uint64_t g_base = 0;
// Game thread.
bool g_was_active = false, g_usable = false;
std::array<bool, L::kWorldItemRows> g_sent_alive{};
uint64_t g_changes = 0, g_unlogged = 0, g_summary_at = 0;
world_items::Summary g_summary;

std::mutex g_mu;
std::map<uint16_t, uint8_t> g_raised;   // row -> parts the game raised since the last frame
std::array<bool, players::kSlots> g_snapshot{};
bool g_snapshot_all = false;
std::vector<Outgoing> g_out;

// x1 = event, x2 = row, x3 = part number. Only noted: the game changes the row after this.
int on_raise(::Ctx* c, uint64_t, void*) {
    const uint32_t event = static_cast<uint32_t>(c->x[1]), row = static_cast<uint32_t>(c->x[2]), part = static_cast<uint32_t>(c->x[3]);
    if (event != L::kGameEventWorldItem || row >= L::kWorldItemRows || part > 1 || !tunnel::active()) return 0;
    std::lock_guard<std::mutex> lk(g_mu);
    g_raised[static_cast<uint16_t>(row)] |= static_cast<uint8_t>(1u << part);
    return 0;
}

void log_change(uint32_t row, const char* what) {
    ++g_changes;
    if (g_changes > 60 && g_changes % 20) {
        ++g_unlogged;
        return;
    }
    NXLOG_I(kTag, "fruit: change %llu: row %u item 0x%x %s, taker %d (%llu not logged)", static_cast<unsigned long long>(g_changes), row,
            unsigned(world_items::item(g_base, row)), what, int(int8_t(world_items::taker(g_base, row))), static_cast<unsigned long long>(g_unlogged));
}

void add(std::vector<Outgoing>* out, int slot, uint32_t row, uint8_t parts, std::vector<uint8_t>&& data) {
    out->push_back({slot, {L::kGameEventWorldItem, static_cast<uint16_t>(row), parts, std::move(data)}});
}

void add_change(::Ctx* c, std::vector<Outgoing>* out, uint32_t row, uint8_t parts) {
    const bool alive = world_items::alive(g_base, row);
    // The row was freed and used again within this frame: the players' games need the old fruit gone first.
    if (alive && (parts & world_items::kCreate) && g_sent_alive[row]) add(out, -1, row, world_items::kState, world_items::gone_record());
    std::vector<uint8_t> data;
    if (!world_items::write_event(c, g_base, static_cast<uint16_t>(row), parts, &data)) {
        NXLOG_W(kTag, "fruit: row %u (parts %u, there %d) could not be written; the players keep what they have", row, parts, int(alive));
        return;
    }
    log_change(row, !alive ? "gone" : parts & world_items::kCreate ? "new" : "changed");
    g_sent_alive[row] = alive;
    add(out, -1, row, parts, std::move(data));
}

void add_snapshot(::Ctx* c, std::vector<Outgoing>* out, int slot) {
    unsigned there = 0, sent = 0;
    for (uint32_t row = 0; row < L::kWorldItemRows; ++row) {
        std::vector<uint8_t> data;
        const bool alive = world_items::alive(g_base, row);
        g_sent_alive[row] = alive;
        there += alive;
        if (!alive) {
            add(out, slot, row, world_items::kState, world_items::gone_record());
        } else if (world_items::write_event(c, g_base, static_cast<uint16_t>(row), world_items::kCreate | world_items::kState, &data)) {
            add(out, slot, row, world_items::kCreate | world_items::kState, std::move(data));
            ++sent;
        }
    }
    const world_items::Summary s = world_items::summary(g_base);
    NXLOG_I(kTag, "fruit snapshot: to %s: rows alive %u, sent %u, and %u empty rows; not leaving %u, hash %08x",
            slot < 0 ? "every player" : std::to_string(slot).c_str(), there, sent, L::kWorldItemRows - there, s.rows, s.hash);
}

void log_summary() {
    const uint64_t now = qpc::now_ns();
    if (now - g_summary_at < kSummaryEveryNs) return;
    g_summary_at = now;
    const world_items::Summary s = world_items::summary(g_base);
    if (s == g_summary) return;
    g_summary = s;
    NXLOG_I(kTag, "fruit: %u rows here, hash %08x", s.rows, s.hash);
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    if (base && L::kGameEventRaise) hooks.add_entry(base + L::kGameEventRaise, &on_raise);
}

void stop() {
    g_base = 0;
    g_was_active = false;
    std::lock_guard<std::mutex> lk(g_mu);
    g_raised.clear();
    g_snapshot.fill(false);
    g_snapshot_all = false;
    g_out.clear();
}

void request_snapshot(unsigned slot) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (slot < g_snapshot.size()) g_snapshot[slot] = true;
}

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base) return;
    if (!stage_up || !tunnel::active()) {
        g_was_active = false;
        return;
    }
    if (!g_was_active) {
        g_was_active = true;
        const std::string bad = world_items::check(g_base);
        g_usable = bad.empty();
        g_sent_alive.fill(false);
        if (g_usable) NXLOG_I(kTag, "fruit: the game's list, writer, reader and event are as expected (%u rows)", L::kWorldItemRows);
        else NXLOG_E(kTag, "fruit: not sent to players: %s", bad.c_str());
        std::lock_guard<std::mutex> lk(g_mu);
        g_raised.clear();
        g_out.clear();
        g_snapshot_all = true;
    }
    if (!g_usable) return;
    std::map<uint16_t, uint8_t> raised;
    std::array<bool, players::kSlots> snapshot{};
    bool all = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        raised.swap(g_raised);
        std::swap(snapshot, g_snapshot);
        std::swap(all, g_snapshot_all);
    }
    std::vector<Outgoing> out;
    if (all) {
        add_snapshot(c, &out, -1);
    } else {
        for (const auto& [row, parts] : raised) add_change(c, &out, row, parts);
        for (unsigned slot = 0; slot < snapshot.size(); ++slot)
            if (snapshot[slot]) add_snapshot(c, &out, static_cast<int>(slot));
    }
    log_summary();
    if (out.empty()) return;
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_out.size() + out.size() > kMaxWaiting) {
        NXLOG_W(kTag, "fruit: %zu changes wait to be sent, limit %zu: dropped, every player gets all rows again", g_out.size() + out.size(), kMaxWaiting);
        g_out.clear();
        g_snapshot_all = true;
        return;
    }
    g_out.insert(g_out.end(), std::make_move_iterator(out.begin()), std::make_move_iterator(out.end()));
}

std::vector<Outgoing> take() {
    std::vector<Outgoing> r;
    std::lock_guard<std::mutex> lk(g_mu);
    r.swap(g_out);
    return r;
}

}  // namespace nxrt::games::pkp::world::server::items_sync
