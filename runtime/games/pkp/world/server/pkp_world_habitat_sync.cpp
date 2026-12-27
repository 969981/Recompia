// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: shaking grass, habitats, daily finds, buried items, rugs and posters to the players (pkp_world_habitat_sync.h).
#include "world/server/pkp_world_habitat_sync.h"

#include <array>
#include <iterator>
#include <mutex>
#include <set>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/server/pkp_world_arrival.h"
#include "world/server/pkp_world_tunnel.h"
#include "world/shared/pkp_world_covers.h"
#include "world/shared/pkp_world_habitats.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_shelves.h"
#include "world/shared/pkp_world_state_events.h"

namespace nxrt::games::pkp::world::server::habitat_sync {
namespace {

namespace L = layout;
namespace hb = world::habitats;
using proto::kTag;

// The lists as one, in the order they go out: a habitat before the grass that names it.
constexpr uint32_t kFirstFind = L::kHabitatRows + L::kArrivalRows, kFirstBuried = kFirstFind + L::kFindRows,
                   kFirstCover = kFirstBuried + L::kRelicCount, kFirstShelf = kFirstCover + L::kCoverRows,
                   kFirstContest = kFirstShelf + L::kShelfRows, kFirstTram = kFirstContest + L::kContestParts,
                   kFirstPhotoSlot = kFirstTram + L::kTramRows, kFirstCenterLook = kFirstPhotoSlot + L::kPhotoSlotRows,
                   kFirstState = kFirstCenterLook + L::kCenterLookRows,
                   kAll = kFirstState + state_events::kRows;
// After those the rooms of buildings: changes only, a player who joins makes them from the save.
constexpr uint32_t kRows = kAll + L::kBuildingSaveCount;
constexpr uint32_t kSnapshotRowsPerFrame = 64;
constexpr size_t kMaxWaiting = size_t{kRows} * (players::kSlots + 1);
constexpr uint64_t kSummaryEveryNs = 5'000'000'000ull;

uint64_t g_base = 0;
// Game thread. Per seat: the next row of its snapshot, kAll once it has them all, kNone while nobody asked.
constexpr uint32_t kNone = ~0u;
std::array<uint32_t, players::kSlots> g_next{};
bool g_was_active = false;
uint64_t g_changes = 0, g_summary_at = 0;
hb::Summary g_summary;
covers::Summary g_covers;
shelves::Summary g_shelves;

std::mutex g_mu;
std::set<uint32_t> g_raised;
std::array<bool, players::kSlots> g_asked{};
struct Found {
    unsigned slot = 0;
    uint16_t habitat = 0;
    uint16_t creature = 0;
    bool created = false;
};
std::vector<Found> g_found;
std::vector<items_sync::Outgoing> g_out;

std::pair<uint8_t, uint16_t> row_of(uint32_t i) {
    return i < L::kHabitatRows  ? std::pair{L::kGameEventHabitat, static_cast<uint16_t>(i)}
         : i < kFirstFind       ? std::pair{L::kGameEventArrival, static_cast<uint16_t>(i - L::kHabitatRows)}
         : i < kFirstBuried     ? std::pair{L::kGameEventFind, static_cast<uint16_t>(i - kFirstFind)}
         : i < kFirstCover      ? std::pair{L::kGameEventBuried, static_cast<uint16_t>(i - kFirstBuried)}
         : i < kFirstShelf      ? std::pair{L::kGameEventCover, static_cast<uint16_t>(i - kFirstCover)}
         : i < kFirstContest    ? std::pair{L::kGameEventShelf, static_cast<uint16_t>(i - kFirstShelf)}
         : i < kFirstTram       ? std::pair{L::kGameEventContest, static_cast<uint16_t>(i - kFirstContest)}
         : i < kFirstPhotoSlot  ? std::pair{L::kGameEventTram, static_cast<uint16_t>(i - kFirstTram)}
         : i < kFirstCenterLook ? std::pair{L::kGameEventPhotoSlot, static_cast<uint16_t>(i - kFirstPhotoSlot)}
         : i < kFirstState      ? std::pair{L::kGameEventCenterLook, static_cast<uint16_t>(i - kFirstCenterLook)}
         : i < kAll             ? state_events::at(i - kFirstState)
                                : std::pair{L::kGameEventRoom, static_cast<uint16_t>(i - kAll)};
}

uint32_t index_of(uint8_t event, uint32_t row) {
    if (state_events::rows(event)) return kFirstState + state_events::index(event, row);
    return row + (event == L::kGameEventHabitat ? 0 : event == L::kGameEventArrival ? L::kHabitatRows : event == L::kGameEventFind ? kFirstFind
                  : event == L::kGameEventBuried ? kFirstBuried : event == L::kGameEventCover ? kFirstCover
                  : event == L::kGameEventShelf ? kFirstShelf : event == L::kGameEventContest ? kFirstContest
                  : event == L::kGameEventTram ? kFirstTram
                  : event == L::kGameEventPhotoSlot ? kFirstPhotoSlot
                  : event == L::kGameEventCenterLook ? kFirstCenterLook : kAll);
}

// x1 = event, x2 = row, x3 = part number. Only noted: the game may change the row after this.
int on_raise(::Ctx* c, uint64_t, void*) {
    const uint32_t event = static_cast<uint32_t>(c->x[1]);
    const uint32_t row = static_cast<uint32_t>(event == L::kGameEventContest && L::kContestParts ? c->x[3] : c->x[2]);   // the contest's rows are its parts
    if (event > 0xff || row >= hb::rows(static_cast<uint8_t>(event)) || !tunnel::active()) {
        static thread_local unsigned counts[256]{};
        if (const auto n = ++counts[event & 255]; n <= 3 || !(n & (n - 1)))
            NXLOG_W(kTag, "story habitat drop event=%u row=%u reason=%s count=%u", event, row,
                    !tunnel::active() ? "inactive" : event > 255 || !hb::rows(static_cast<uint8_t>(event)) ? "unlisted" : "bad row", n);
        return 0;
    }
    if (event == L::kGameEventRoom && static_cast<uint32_t>(c->x[3]) != 0) return 0;   // the house's own record comes with the shared state
    std::lock_guard<std::mutex> lk(g_mu);
    g_raised.insert(index_of(static_cast<uint8_t>(event), row));
    return 0;
}

bool write(::Ctx* c, uint32_t i, uint8_t parts, proto::GameEvent* m) {
    const auto [event, row] = row_of(i);
    // Only a habitat has a quiet form. A buried item's reader looks at the first bit alone, so there it only keeps the log short.
    *m = {event, row, event == L::kGameEventHabitat || event == L::kGameEventBuried ? parts : hb::kLive, {}};
    if (hb::write_event(c, g_base, event, row, m->parts, &m->data)) return true;
    NXLOG_W(kTag, "habitats: event 0x%x row %u could not be written; the players keep what they have", unsigned(event), unsigned(row));
    return false;
}

void add_changes(::Ctx* c, const std::set<uint32_t>& raised, std::vector<items_sync::Outgoing>* out) {
    for (const uint32_t i : raised) {
        proto::GameEvent m;
        if (!write(c, i, hb::kLive, &m)) continue;
        unsigned to = 0;
        for (unsigned slot = 0; slot < g_next.size(); ++slot) {
            if (g_next[slot] == kNone || (i < kAll && i >= g_next[slot])) continue;   // its snapshot still comes to this row
            out->push_back({static_cast<int>(slot), m});
            ++to;
        }
        if (m.event == L::kGameEventCover) {
            NXLOG_I(kTag, "covers: row %u: object %u (0 = gone), to %u players", unsigned(m.row), unsigned(covers::object_in(m.data)), to);
            continue;
        }
        if (state_events::rows(m.event)) {   // brightness and humidity change all day
            static std::array<unsigned, 256> lines{};   // game thread
            if (const unsigned n = ++lines[m.event]; n <= 20 || n % 50 == 0)
                NXLOG_I(kTag, "state: change %u of %s row %u: %s, to %u players", n, hb::name(m.event), unsigned(m.row),
                        state_events::text(m.event, m.data).c_str(), to);
            continue;
        }
        if (++g_changes <= 60 || g_changes % 20 == 0 || m.event == L::kGameEventTram)
            NXLOG_I(kTag, "habitats: change %llu: %s row %u, %zu bytes, to %u players", static_cast<unsigned long long>(g_changes),
                    hb::name(m.event), unsigned(m.row), m.data.size(), to);
        if (m.event == L::kGameEventHabitat && m.parts == hb::kLive) {
            const uint64_t root = guest::deref(g_base + L::kSaveRoot);
            const uint64_t at = root + L::kHabitatRecords + (uint64_t{m.row} + 1) * L::kHabitatRecordSize + L::kHabitatRecordId;
            if (root && guest::ok(at, 2)) NXLOG_I(kTag, "habitats: live row %u has type %u", unsigned(m.row), unsigned(guest::rd<uint16_t>(at)));
        }
        if (m.event == L::kGameEventShelf)
            NXLOG_I(kTag, "shelves: row %u: item %u (0 = gone), to %u players", unsigned(m.row), unsigned(shelves::item_in(m.data)), to);
        if (m.event == L::kGameEventRoom)
            NXLOG_I(kTag, "build: building %u changed: it has a room here: %d (%u rooms), told to %u players", unsigned(m.row), int(hb::has_room(g_base, m.row)),
                    hb::rooms(g_base), to);
        if (m.event == L::kGameEventFind)
            if (const hb::Find f = hb::daily_find(g_base, m.row); f.item)
                NXLOG_I(kTag, "habitats: daily find row %u: item %u at cell %u %u %u", unsigned(m.row), unsigned(f.item), unsigned(f.cell[0]),
                        unsigned(f.cell[1]), unsigned(f.cell[2]));
        if (m.event == L::kGameEventBuried) {
            const hb::Buried b = hb::buried_item(g_base, m.row);
            NXLOG_I(kTag, "habitats: buried item row %u: %s at cell %u %u %u, relic %d, started %d, to %u players", unsigned(m.row), b.there ? "there" : "none",
                    unsigned(b.cell[0]), unsigned(b.cell[1]), unsigned(b.cell[2]), int(b.relic), int(b.started), to);
        }
        if (m.event != L::kGameEventArrival) continue;
        if (const hb::Arrival a = hb::arrival(g_base, m.row); a.creature)
            NXLOG_I(kTag, "habitats: creature %u waits in shaking grass row %u, habitat %u at cell %u %u %u; befriended %d, %s", unsigned(a.creature), unsigned(m.row),
                    a.habitat, unsigned(a.cell[0]), unsigned(a.cell[1]), unsigned(a.cell[2]), int(arrival::friend_of_any(c, g_base, a.creature)),
                    arrival::home_text(g_base, a.creature).c_str());
    }
}

void add_snapshots(::Ctx* c, std::vector<items_sync::Outgoing>* out) {
    for (unsigned slot = 0; slot < g_next.size(); ++slot) {
        uint32_t& next = g_next[slot];
        if (next >= kAll) continue;   // kNone too
        for (uint32_t n = 0; n < kSnapshotRowsPerFrame && next < kAll; ++n, ++next) {
            proto::GameEvent m;
            if (write(c, next, hb::kQuiet, &m)) out->push_back({static_cast<int>(slot), std::move(m)});
        }
        if (next < kAll) continue;
        const hb::Summary s = hb::summary(g_base);
        const covers::Summary r = covers::summary(g_base);
        NXLOG_I(kTag, "habitats: slot %u has every row: %u habitats, %u shaking grass, %u daily finds (%u shown), hash %08x; %u rugs and posters, hash %08x",
                slot, s.habitats, s.arrivals, s.finds, s.shown, s.hash, r.rows, r.hash);
        if (L::kShelfRows) {
            const shelves::Summary t = shelves::summary(g_base);
            NXLOG_I(kTag, "shelves: slot %u has every row: %u things in shelves, hash %08x, and the photo contest", slot, t.rows, t.hash);
        }
    }
}

// The world's one record. All calls keep what is already found and count a find once.
void record_found(::Ctx* c, const std::vector<Found>& found) {
    for (const Found& f : found) {
        const uint64_t root = guest::deref(g_base + L::kSaveRoot);
        const uint64_t at = root + L::kHabitatHistory + uint64_t{f.habitat} * L::kHabitatHistorySize;
        const unsigned was = root ? guest::rd<uint8_t>(at) : 0;
        if (f.creature && f.creature <= L::kHintCreatureMax) {
            const uint64_t sp = guest::scratch(c, 0x200);
            const uint64_t hint_at = root + L::kHabitatHints + uint64_t{f.creature} * L::kHabitatHintSize + (f.habitat >> 3);
            const bool had_hint = root && ((guest::rd<uint8_t>(hint_at) >> (f.habitat & 7)) & 1);
            guest::call_n<1>(c, g_base + L::kDexSetters[3], {f.creature}, sp);
            guest::call_n<1>(c, g_base + L::kHabitatFound, {f.habitat}, sp);
            guest::call_n<2>(c, g_base + L::kHintTold, {f.creature, f.habitat}, sp);
            const bool has_hint = root && ((guest::rd<uint8_t>(hint_at) >> (f.habitat & 7)) & 1);
            NXLOG_I(kTag, "habitats: trace hint creature %u in habitat %u by slot %u: %s (hint %d -> %d)", unsigned(f.creature), unsigned(f.habitat),
                    f.slot, had_hint ? "the world knew it" : "new to the world", int(had_hint), int(has_hint));
            continue;
        }
        if (!(was & (f.created ? 2 : 1)))
            guest::call(c, g_base + (f.created ? L::kHabitatSeen : L::kHabitatFound), f.habitat);
        NXLOG_I(kTag, "habitats: habitat %u %s by slot %u (record 0x%x -> 0x%x)", unsigned(f.habitat),
                f.created ? "created" : "discovered", f.slot, was, root ? unsigned(guest::rd<uint8_t>(at)) : 0u);
    }
}

void log_summary() {
    const uint64_t now = qpc::now_ns();
    if (now - g_summary_at < kSummaryEveryNs) return;
    g_summary_at = now;
    if (const covers::Summary r = covers::summary(g_base); r != g_covers) {
        g_covers = r;
        NXLOG_I(kTag, "covers: %u rugs and posters here, hash %08x", r.rows, r.hash);
    }
    if (const shelves::Summary t = shelves::summary(g_base); t != g_shelves) {
        g_shelves = t;
        NXLOG_I(kTag, "shelves: %u things in shelves here, hash %08x", t.rows, t.hash);
    }
    const hb::Summary s = hb::summary(g_base);
    if (s == g_summary) return;
    g_summary = s;
    NXLOG_I(kTag, "habitats: %u habitats, %u shaking grass, %u daily finds (%u shown) here, hash %08x; %u buried items (%u glow), %u story dig spots",
            s.habitats, s.arrivals, s.finds, s.shown, s.hash, s.buried, s.glowing, s.spots);
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    g_next.fill(kNone);
    if (base) hooks.add_entry(base + L::kGameEventRaise, &on_raise);
}

void stop() {
    g_base = 0;
    g_was_active = false;
    g_next.fill(kNone);
    std::lock_guard<std::mutex> lk(g_mu);
    g_raised.clear();
    g_asked.fill(false);
    g_found.clear();
    g_out.clear();
}

void request_snapshot(unsigned slot) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (slot < g_asked.size()) g_asked[slot] = true;
}

void found(unsigned slot, uint32_t habitat, uint32_t creature, bool created) {
    if (!habitat || habitat > L::kHabitatMax) return;
    if (creature > L::kHintCreatureMax) creature = 0;
    std::lock_guard<std::mutex> lk(g_mu);
    g_found.push_back({slot, static_cast<uint16_t>(habitat), static_cast<uint16_t>(creature), created});
}

void again(uint8_t event, uint16_t row) {
    if (row >= hb::rows(event)) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_raised.insert(index_of(event, row));
}

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base) return;
    if (!stage_up || !tunnel::active() || !hb::ready(g_base)) {
        g_was_active = false;
        return;
    }
    std::set<uint32_t> raised;
    std::array<bool, players::kSlots> asked{};
    std::vector<Found> found;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        raised.swap(g_raised);
        std::swap(asked, g_asked);
        found.swap(g_found);
    }
    if (!g_was_active) {   // another area's rows
        g_was_active = true;
        raised.clear();
        for (uint32_t& next : g_next)
            if (next != kNone) next = 0;
    }
    for (unsigned slot = 0; slot < asked.size(); ++slot)
        if (asked[slot]) g_next[slot] = 0;
    record_found(c, found);
    std::vector<items_sync::Outgoing> out;
    add_changes(c, raised, &out);
    add_snapshots(c, &out);
    log_summary();
    if (out.empty()) return;
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_out.size() + out.size() > kMaxWaiting) {
        NXLOG_W(kTag, "habitats: %zu changes wait to be sent, limit %zu: dropped, every player gets all rows again", g_out.size() + out.size(), kMaxWaiting);
        g_out.clear();
        for (uint32_t& next : g_next)
            if (next != kNone) next = 0;
        return;
    }
    g_out.insert(g_out.end(), std::make_move_iterator(out.begin()), std::make_move_iterator(out.end()));
}

void take(std::vector<items_sync::Outgoing>* out) {
    std::lock_guard<std::mutex> lk(g_mu);
    out->insert(out->end(), std::make_move_iterator(g_out.begin()), std::make_move_iterator(g_out.end()));
    g_out.clear();
}

}  // namespace nxrt::games::pkp::world::server::habitat_sync
