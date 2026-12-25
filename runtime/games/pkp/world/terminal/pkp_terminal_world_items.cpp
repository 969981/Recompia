// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: fallen fruit and hand-picked plants from the server (pkp_terminal_world_items.h).
#include "world/terminal/pkp_terminal_world_items.h"

#include <atomic>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/shared/pkp_world_items.h"
#include "world/shared/pkp_world_players.h"
#include "world/terminal/pkp_terminal_input.h"
#include "world/terminal/pkp_terminal_tunnel.h"

extern "C" bool pkp_terminal_applying();

namespace nxrt::games::pkp::world::terminal::world_items {
namespace {

namespace L = layout;
namespace wi = world::world_items;
using proto::kTag;

constexpr uint64_t kSlowNs = 1'000'000'000ull;         // a row that takes this long to empty gets a warning, once
constexpr uint64_t kSummaryEveryNs = 5'000'000'000ull;

uint64_t g_base = 0;
std::mutex g_mu;
std::deque<std::pair<uint64_t, proto::GameEvent>> g_in;
bool g_new_area = false;

// Game thread. A row whose fruit was told to go, until the game has freed it, with what the server sent for the row since.
struct Going {
    uint64_t since_ns = 0;
    bool warned = false;
    unsigned again = 0;
    std::deque<proto::GameEvent> next;
};
std::map<uint16_t, Going> g_going;
bool g_checked = false, g_usable = false;
uint64_t g_applied = 0, g_summary_at = 0;
wi::Summary g_summary;

void clear() {
    g_going.clear();
    g_checked = g_usable = false;
    std::lock_guard<std::mutex> lk(g_mu);
    g_in.clear();
}

void log(uint32_t row, const char* what) {
    const uint64_t n = ++g_applied;
    if (n <= 60 || n % 20 == 0)
        NXLOG_I(kTag, "fruit: change %llu: row %u item 0x%x %s, taker %d", static_cast<unsigned long long>(n), row, unsigned(wi::item(g_base, row)), what,
                int(int8_t(wi::taker(g_base, row))));
}

void remove_quietly(::Ctx* c, uint16_t row) { wi::read_event(c, g_base, row, wi::kState, wi::gone_record()); }

void apply(::Ctx* c, const proto::GameEvent& m) {
    if (const auto it = g_going.find(m.row); it != g_going.end()) {
        if (wi::is_gone(m.parts, m.data)) it->second.next.clear();   // gone again: what waited is out of date, and the old fruit is on its way
        else it->second.next.push_back(m);
        return;
    }
    const bool here = wi::alive(g_base, m.row);
    if (wi::is_gone(m.parts, m.data)) {
        if (!here) return;
        log(m.row, "goes");
        wi::read_event(c, g_base, m.row, m.parts, m.data);
        g_going[m.row].since_ns = qpc::now_ns();
        return;
    }
    if (here && wi::is_create(m.parts, m.data) && !wi::same_fruit(g_base, m.row, m.data)) {
        log(m.row, "is not the server's fruit of this row: goes");
        remove_quietly(c, m.row);
        Going& g = g_going[m.row];
        g.since_ns = qpc::now_ns();
        g.next.push_back(m);
        return;
    }
    wi::read_event(c, g_base, m.row, m.parts, m.data);
    if (here) log(m.row, "changes or falls");
    else if (wi::is_create(m.parts, m.data)) log(m.row, wi::alive(g_base, m.row) ? "appears" : "NOT MADE by the game");
}

// Crop plant hit (Cut and stronger swings): the game has no request for it, because its host sees the visitor swing. The client's drop
// helper skips the fall on a visitor and would otherwise write to the save mirror; send the hit to the server and skip the helper here.
int on_crop_drop(::Ctx* c, uint64_t, void*) {
    if (!g_base || L::kCropHitDropReturn == 0 || !terminal::tunnel::active() || pkp_terminal_applying()) return 0;
    if (c->x[30] != g_base + L::kCropHitDropReturn) return 0;
    const uint64_t crop = c->x[0];
    if (!guest::ok(crop, L::kCropRipe + 1)) return 1;
    const uint64_t hitter = c->x[2];
    const uint32_t kind = static_cast<uint32_t>(c->x[8] & 0xffu);
    const auto id = [](uint64_t body) { return body && guest::ok(body + L::kPlayerActorId, 2) ? guest::rd<uint16_t>(body + L::kPlayerActorId) : uint16_t{0}; };
    const uint64_t own = players::in_slot(g_base, 0);
    const bool mine = own && (hitter == own || (id(own) && id(hitter) == id(own)));
    proto::Intent in;
    in.type = proto::IntentType::TreeHit;
    std::memcpy(in.cell, reinterpret_cast<const void*>(crop + L::kFruitTreeKey), sizeof in.cell);
    in.block = static_cast<uint16_t>(kind);
    if (mine) terminal::input::queue_intent(in);
    static std::atomic<uint32_t> count{0};
    const uint32_t n = ++count;
    if (n <= 60 || n % 50 == 0)
        NXLOG_I(kTag, "fruit: crop hit %u %s: kind %u, crop (%d,%d,%d) row %d, slots (%d,%d,%d), hitter %u, own player %u", n,
                mine ? "sent" : "by another, not sent", kind, in.cell[0], in.cell[1], in.cell[2], guest::rd<int32_t>(crop + L::kCropRow),
                guest::rd<int32_t>(crop + L::kCropSlots), guest::rd<int32_t>(crop + L::kCropSlots + 4),
                guest::rd<int32_t>(crop + L::kCropSlots + 8), unsigned(id(hitter)), unsigned(id(own)));
    return 1;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    if (base && L::kCropDrop != 0) hooks.add_entry(base + L::kCropDrop, &on_crop_drop);
}

void start(uint64_t base) {
    clear();
    g_base = base;
}

void stop() {
    clear();
    g_base = 0;
}

void on_incoming(proto::GameEvent msg, uint64_t wire_seq) {
    if (msg.event != L::kGameEventWorldItem || msg.row >= L::kWorldItemRows || !(msg.parts & 3) || msg.parts > 3) {
        NXLOG_W(kTag, "fruit: event 0x%x row %u parts %u is not one this client knows", msg.event, msg.row, msg.parts);
        return;
    }
    std::lock_guard<std::mutex> lk(g_mu);
    g_in.emplace_back(wire_seq, std::move(msg));
}

void on_travel() {
    std::lock_guard<std::mutex> lk(g_mu);
    g_in.clear();
    g_new_area = true;
}

uint64_t peek_wire_seq() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_in.empty() ? 0 : g_in.front().first;
}

void step_one(::Ctx* c) {
    proto::GameEvent m;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_in.empty()) return;
        if (std::exchange(g_new_area, false)) {
            g_going.clear();
            g_checked = g_usable = false;
        }
        m = std::move(g_in.front().second);
        g_in.pop_front();
    }
    if (!g_checked) {
        g_checked = true;
        const std::string bad = wi::check(g_base);
        g_usable = bad.empty();
        if (g_usable) NXLOG_I(kTag, "fruit: the game's list, writer, reader and event are as expected (%u rows)", L::kWorldItemRows);
        else NXLOG_E(kTag, "fruit: the server's fruit is not shown: %s", bad.c_str());
    }
    if (!g_usable) return;
    apply(c, m);
}

void game_frame(::Ctx* c) {
    if (!g_usable) return;
    const uint64_t now = qpc::now_ns();
    for (auto it = g_going.begin(); it != g_going.end();) {
        const uint16_t row = it->first;
        Going& g = it->second;
        if (!wi::alive(g_base, row)) {
            const std::deque<proto::GameEvent> next = std::move(g.next);
            it = g_going.erase(it);
            for (const proto::GameEvent& m : next) apply(c, m);
            continue;
        }
        // The reader does nothing when it does not find the taker's body, and the game's answer to a refused pick-up takes the mark off again.
        if (!wi::leaving(g_base, row)) {
            if (++g.again <= 3)
                NXLOG_W(kTag, "fruit: row %u was told to go and stays (taker %d): taken out quietly, time %u", row, int(int8_t(wi::taker(g_base, row))), g.again);
            remove_quietly(c, row);
        }
        if (!g.warned && now - g.since_ns > kSlowNs) {
            g.warned = true;
            NXLOG_W(kTag, "fruit: row %u is still not free after %.1f s; %zu newer changes of this row wait", row,
                    static_cast<double>(now - g.since_ns) / 1e9, g.next.size());
        }
        ++it;
    }
    if (now - g_summary_at < kSummaryEveryNs) return;
    g_summary_at = now;
    const wi::Summary s = wi::summary(g_base);
    if (s == g_summary) return;
    g_summary = s;
    NXLOG_I(kTag, "fruit: %u rows here, hash %08x (%zu on their way out)", s.rows, s.hash, g_going.size());
}

}  // namespace nxrt::games::pkp::world::terminal::world_items

// The own player's hit on a fruit tree (Headbutt, Cut and their stronger forms), called by the tree's own hit function
// (client_fruit_tree_201.py) once the game let the hit through. The tree shakes here at once. Its fruit and its record are the server's,
// and the game has no request for such a hit, because its host sees the visitor swing. So the hit is sent, and the server's tree answers
// it (world/server/pkp_world_tree_hits). Another player's swing shown here hits the tree too; that hit is for that player's game to send.
extern "C" void pkp_visitor_tree_hit(uint64_t tree, uint64_t hitter, uint32_t kind) {
    using namespace nxrt::games::pkp;
    using namespace nxrt::games::pkp::world;
    namespace L = layout;
    if (!terminal::tunnel::active() || pkp_terminal_applying() || !guest::ok(tree, L::kFruitTreePending + 4)) return;
    const auto id = [](uint64_t body) { return body && guest::ok(body + L::kPlayerActorId, 2) ? guest::rd<uint16_t>(body + L::kPlayerActorId) : uint16_t{0}; };
    const uint64_t own = players::in_slot(terminal::world_items::g_base, 0);
    const bool mine = own && (hitter == own || (id(own) && id(hitter) == id(own)));
    proto::Intent in;
    in.type = proto::IntentType::TreeHit;
    std::memcpy(in.cell, reinterpret_cast<const void*>(tree + L::kFruitTreeKey), sizeof in.cell);
    in.block = static_cast<uint16_t>(kind);
    if (mine) terminal::input::queue_intent(in);
    static std::atomic<uint32_t> count{0};
    const uint32_t n = ++count;
    if (n <= 60 || n % 50 == 0)
        NXLOG_I(proto::kTag, "fruit: tree hit %u %s: kind %u, tree (%d,%d,%d) part %u row %d, hitter %u, own player %u", n,
                mine ? "sent" : "by another, not sent", kind, in.cell[0], in.cell[1], in.cell[2],
                unsigned(guest::rd<uint16_t>(tree + L::kFruitTreePart)), guest::rd<int32_t>(tree + L::kFruitTreeRow), unsigned(id(hitter)), unsigned(id(own)));
}
