// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: shaking grass, habitats, daily finds, buried items, rugs and posters from the server (pkp_terminal_habitats.h).
#include "world/terminal/pkp_terminal_habitats.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/client/pkp_world_apply.h"
#include "world/client/pkp_world_shared.h"
#include "world/shared/pkp_world_cells.h"
#include "world/shared/pkp_world_covers.h"
#include "world/shared/pkp_world_habitats.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_shelves.h"
#include "world/shared/pkp_world_state_events.h"
#include "world/terminal/pkp_terminal_input.h"
#include "world/terminal/pkp_terminal_tunnel_session.h"
#include "world/terminal/pkp_terminal_wall.h"

extern "C" bool pkp_newcomer_scene_lift();

// The scene with a new creature is the world's: the server plays it for this player as a talk. The game's own receiver calls this on the
// server's yes, where it would start the scene itself, and then lets the player go. The talk holds the player from its start.
extern "C" void pkp_client_newcomer_given(uint32_t row) {
    NXLOG_I(nxrt::games::pkp::world::proto::kTag, "arrival: the server gave this player shaking grass row %u: its scene comes as a talk", row);
}

namespace nxrt::games::pkp::world::terminal::habitats {
namespace {

namespace L = layout;
namespace hb = world::habitats;
using proto::kTag;

constexpr uint64_t kSummaryEveryNs = 5'000'000'000ull;

uint64_t g_base = 0;
std::mutex g_mu;
std::deque<std::pair<uint64_t, proto::GameEvent>> g_in;
// game thread
uint64_t g_live = 0, g_quiet = 0, g_failed = 0, g_summary_at = 0;
hb::Summary g_summary;
covers::Summary g_covers;
shelves::Summary g_shelves;
std::map<uint32_t, std::vector<uint8_t>> g_states;   // game thread: the last bytes of each small state, for the log

// The room of a building goes in after the building's part: the part makes the game let go of the building site's room. A part the game did
// not take at once is tried again by apply, so the rooms wait for that. Only the newest event of a building waits.
// The records of buildings and houses are the shared state's. An event that waited can be older than they are, and the server sends a record
// again only when it changes. So the event makes or removes the room, and the records are put back as the shared state left them.
constexpr uint32_t kRoomWaitFrames = 600;
constexpr uint32_t kRecordBytes = static_cast<uint32_t>(L::kHouseSave + L::kHouseSaveCount * L::kHouseSaveSize - L::kBuildingSave);
struct WaitingRoom {
    proto::GameEvent event;
    uint32_t frames = 0;
};
std::deque<WaitingRoom> g_rooms;
std::map<uint16_t, proto::GameEvent> g_last_room;   // game thread: the newest event of each building here, for a room the game lets go of after it was read
std::atomic<bool> g_drop_rooms{false};   // a trip began: what waits is the old area's

hb::Papers g_papers;   // game thread: what the room this player is in was last made to show

// A house's record comes with the shared state, and the room takes its papers from there only when it is entered. A player who is inside sees
// new wallpaper at once this way, the one who put it up too.
void papers_frame(::Ctx* c) {
    const hb::Papers now = hb::papers_here(g_base);
    bool changed = false;
    if (now == g_papers || !hb::show_papers(c, g_base, now, &changed)) return;
    if (changed)
        NXLOG_I(kTag, "wallpaper: the room of building %u shows its new papers: %u %u %u %u %u %u %u %u", now.room, now.on[0], now.on[1], now.on[2],
                now.on[3], now.on[4], now.on[5], now.on[6], now.on[7]);
    g_papers = now;
}

// Shaking grass as this game has it before and after a row from the server, and how far its own player stands from it. Changes only.
constexpr uint32_t kArrivalLines = 5;   // a second

void log_arrival(uint32_t row, uint8_t parts, const hb::Arrival& was) {
    const hb::Arrival now = hb::arrival(g_base, row);
    if (now == was) return;
    static uint64_t second = 0;   // game thread
    static uint32_t lines = 0, left_out = 0;
    if (const uint64_t s = qpc::now_ns() / 1'000'000'000ull; s != second) second = s, lines = 0;
    if (lines >= kArrivalLines) {
        ++left_out;
        return;
    }
    ++lines;
    const hb::Arrival& place = now.creature ? now : was;   // a cleared row may hold no place any more
    float own[4] = {};
    const uint64_t player = players::in_slot(g_base, 0);
    const float away = L::kArrivalAt && player && players::position(player, own)
                           ? std::hypot(place.at[0] - own[0], place.at[1] - own[1], place.at[2] - own[2])
                           : -1.0f;
    NXLOG_I(kTag,
            "arrival: row %u applied (parts %u): habitat %u -> %u, creature %u -> %u, marks %u %u %u -> %u %u %u, at %.1f %.1f %.1f (cell %u %u "
            "%u), own player %.1f away (-1: unknown), %u changes not logged before this",
            row, unsigned(parts), was.habitat, now.habitat, unsigned(was.creature), unsigned(now.creature), unsigned(was.marks[0]),
            unsigned(was.marks[1]), unsigned(was.marks[2]), unsigned(now.marks[0]), unsigned(now.marks[1]), unsigned(now.marks[2]), place.at[0],
            place.at[1], place.at[2], unsigned(place.cell[0]), unsigned(place.cell[1]), unsigned(place.cell[2]), away, left_out);
    left_out = 0;
}

// Story dig spots have no host event; their found bits come with the shared state. Clear any spot whose found bit is now set.
void spots_frame(::Ctx* c) {
    const uint32_t cleared = hb::clear_found_spots(c, g_base);
    if (!cleared) return;
    for (uint32_t id = 1; id <= L::kSpotCount; ++id)
        if (cleared & (1u << (id - 1)))
            NXLOG_I(kTag, "habitats: story dig spot %u was dug up: cleared and glow ended", id);
}

void drop_old_rooms() {
    if (!g_drop_rooms.exchange(false)) return;
    g_rooms.clear();
    g_last_room.clear();
}

void add_room(proto::GameEvent m) {
    drop_old_rooms();
    uint32_t frames = 0;
    std::erase_if(g_rooms, [&](const WaitingRoom& w) {
        if (w.event.row != m.row) return false;
        frames = w.frames;   // its wait goes on
        return true;
    });
    g_rooms.push_back({std::move(m), frames});
}

void read_room(::Ctx* c, uint64_t root, const WaitingRoom& w) {
    const proto::GameEvent& m = w.event;
    const bool had = hb::has_room(g_base, m.row);
    const uint32_t before = hb::rooms(g_base);
    const auto* live = reinterpret_cast<const uint8_t*>(root + L::kBuildingSave);
    const std::vector<uint8_t> records(live, live + kRecordBytes);
    unsigned put_back = 0;
    bool ok = false;
    {
        wall::OwnerScope owner;   // the server's rooms, and what the game derives from them
        ok = hb::read_event(c, g_base, m.event, m.row, m.parts, m.data);
        for (uint32_t i = 0; i < kRecordBytes; ++i) put_back += live[i] != records[i];
        if (put_back) client::shared::write_save(root, static_cast<uint32_t>(L::kBuildingSave), records.data(), records.size());
    }
    NXLOG_I(kTag, "build: building %u: room event %s after %u frames: room %d -> %d (%u -> %u rooms), %u bytes of the records put back", m.row,
            ok ? "read" : "NOT read", w.frames, int(had), int(hb::has_room(g_base, m.row)), before, hb::rooms(g_base), put_back);
}

void rooms_frame(::Ctx* c) {
    drop_old_rooms();
    const uint64_t root = g_rooms.empty() ? 0 : guest::deref(g_base + L::kSaveRoot);
    if (!root) return;
    const bool refused = client::apply::cells_refused();
    for (auto it = g_rooms.begin(); it != g_rooms.end();) {
        const uint32_t row = it->event.row;
        // Without its record a room cannot stand: a new building's comes with the shared state, up to a scan later than the event.
        const bool record = guest::rd<int8_t>(root + L::kBuildingSave + row * L::kBuildingSaveSize + L::kBuildingSaveType) > 0;
        const bool nothing = !record && !hb::has_room(g_base, row);
        if ((refused || nothing) && ++it->frames < kRoomWaitFrames) {
            ++it;
            continue;
        }
        if (nothing) {
            NXLOG_I(kTag, "build: building %u: no record and no room here after %u frames: nothing to do", row, it->frames);
        } else {
            if (refused) NXLOG_W(kTag, "build: building %u: its room goes in while a cell is still refused", row);
            read_room(c, root, *it);
        }
        it = g_rooms.erase(it);
    }
}

// A state goes out again with every snapshot. Only one that differs is a line.
void log_state(const proto::GameEvent& m) {
    std::vector<uint8_t>& last = g_states[state_events::index(m.event, m.row)];
    if (last == m.data) return;
    static std::array<unsigned, 256> lines{};   // game thread
    if (const unsigned n = ++lines[m.event]; n <= 20 || n % 50 == 0)
        NXLOG_I(kTag, "state: change %u of %s row %u: %s -> %s", n, hb::name(m.event), unsigned(m.row),
                last.empty() ? "none" : state_events::text(m.event, last).c_str(), state_events::text(m.event, m.data).c_str());
    last = m.data;
}

// Creation and discovery are separate. A trace can reveal a habitat before anyone creates it.
int on_history(::Ctx* c, uint64_t addr, void*) {
    const bool created = addr == g_base + L::kHabitatSeen;
    if (!tunnel_session::active()) return 0;
    const uint32_t id = static_cast<uint32_t>(c->x[0] & 0xffff);
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    if (!id || id > L::kHabitatMax || !root) return 1;
    if (guest::rd<uint8_t>(root + L::kHabitatHistory + uint64_t{id} * L::kHabitatHistorySize) & (created ? 2 : 1)) return 1;
    proto::Intent in;
    in.type = proto::IntentType::HabitatFound;
    in.menu[0] = id;
    in.menu[2] = created;
    input::queue_intent(in);
    NXLOG_I(kTag, "habitats: this player %s habitat %u: told to the server", created ? "created" : "discovered", id);
    return 1;
}

// The rewards of the Pokedex level are the world's: the server gives them, and the shared state brings the recipe and the "given" mark. The
// game gives a visitor none, but it also asks while an area loads, before the visitor session is open. So the visitor's answer is given here.
int on_dex_level_reward(::Ctx* c, uint64_t, void*) {
    static uint32_t early = 0;
    if (!tunnel_session::active() && (++early <= 20 || early % 100 == 0))
        NXLOG_I(kTag, "dex: a Pokedex level reward was asked for before the session is open (%s, %u times): the server gives those",
                c->x[1] & 1 ? "area start" : "in play", early);
    c->x[0] = 0;
    return 1;
}

// Creature trace hint: dex bit 3 and (creature, habitat) hint belong to the world's shared histories.
int on_dex_hint(::Ctx* c, uint64_t, void*) {
    if (!tunnel_session::active()) return 0;
    c->x[0] = 0;
    return 1;
}

int on_hint_told(::Ctx* c, uint64_t, void*) {
    if (!tunnel_session::active()) return 0;
    const uint32_t creature = static_cast<uint32_t>(c->x[0] & 0xffff);
    const uint32_t habitat = static_cast<uint32_t>(c->x[1] & 0xffff);
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    if (!creature || creature > L::kHintCreatureMax || !habitat || habitat > L::kHabitatMax || !root) {
        c->x[0] = 0;
        return 1;
    }
    const uint32_t trace_off = static_cast<uint32_t>(L::kHabitatHistory + uint64_t{habitat} * L::kHabitatHistorySize + 4);
    uint32_t trace_bits = 0;
    if (guest::read(root + trace_off, trace_bits) && trace_bits) {
        proto::Intent mark;
        mark.type = proto::IntentType::Mark;
        mark.menu[0] = trace_off;
        mark.menu[1] = trace_bits;
        mark.menu[2] = trace_bits;
        input::queue_intent(mark);
        NXLOG_I(kTag, "marks: creature trace hint: save root +0x%x |= 0x%x sent to the server", trace_off, trace_bits);
    }
    const uint64_t byte_at = root + L::kHabitatHints + uint64_t{creature} * L::kHabitatHintSize + (habitat >> 3);
    const bool known = (guest::rd<uint8_t>(byte_at) >> (habitat & 7)) & 1;
    c->x[0] = known ? 0 : 1;
    if (!known) {
        proto::Intent in;
        in.type = proto::IntentType::HabitatFound;
        in.menu[0] = habitat;
        in.menu[1] = creature;
        input::queue_intent(in);
        NXLOG_I(kTag, "habitats: this player found a trace hint for creature %u in habitat %u: told to the server", creature, habitat);
    }
    return 1;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    if (!base) return;
    hooks.add_entry(base + L::kHabitatSeen, &on_history);
    hooks.add_entry(base + L::kHabitatFound, &on_history);
    hooks.add_entry(base + L::kDexSetters[3], &on_dex_hint);
    hooks.add_entry(base + L::kHintTold, &on_hint_told);
    if (L::kDexLevelReward) hooks.add_entry(base + L::kDexLevelReward, &on_dex_level_reward);
    NXLOG_I(kTag, "arrival: the server plays the scene with a new creature (receiver changed %d)", int(pkp_newcomer_scene_lift()));
}

void stop() {
    g_base = 0;
    g_live = g_quiet = g_failed = 0;
    g_summary = {};
    g_covers = {};
    g_shelves = {};
    g_states.clear();
    g_rooms.clear();
    g_last_room.clear();
    g_papers = {};
    std::lock_guard<std::mutex> lk(g_mu);
    g_in.clear();
}

// The event can be here before the building's part. It then finds the building site's room, and that room goes when the part comes.
void room_released(uint32_t building) {
    if (!g_base) return;
    drop_old_rooms();
    const bool waits = std::ranges::any_of(g_rooms, [&](const WaitingRoom& w) { return w.event.row == building; });
    const auto last = g_last_room.find(static_cast<uint16_t>(building));
    const bool again = !waits && last != g_last_room.end();
    if (again) add_room(last->second);
    if (waits || again)
        NXLOG_I(kTag, "build: building %u: the site's room goes (%u rooms before that); the finished one is made after the part, from %s", building,
                hb::rooms(g_base), waits ? "the event that waits" : "its last event, read again");
    else
        NXLOG_W(kTag, "build: building %u: the site's room goes (%u rooms before that) and no event of it came here: no room until the server sends one",
                building, hb::rooms(g_base));
}

void on_travel() {
    size_t waiting = 0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        waiting = g_in.size();
        g_in.clear();
    }
    g_drop_rooms = true;
    NXLOG_I(kTag, "habitats: a trip begins: %zu waiting rows of the old area are dropped", waiting);
}

bool carries(uint8_t event) { return hb::rows(event) != 0; }

void on_incoming(proto::GameEvent msg, uint64_t wire_seq) {
    if (msg.row >= hb::rows(msg.event) || (msg.parts != hb::kLive && msg.parts != hb::kQuiet)) {
        NXLOG_W(kTag, "habitats: event 0x%x row %u parts %u is not one this client knows", msg.event, msg.row, msg.parts);
        return;
    }
    std::lock_guard<std::mutex> lk(g_mu);
    g_in.emplace_back(wire_seq, std::move(msg));
}

uint64_t peek_wire_seq() {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_in.empty()) return 0;
    // The game puts a rug at the event's row only while it is a visitor. Before that it would choose a row itself, so these wait for the role.
    // The look of the Center waits too: until the role is there this game chooses its own.
    // The small states go to a visitor's own places, or over the host's when there is no role yet.
    // The same goes for a thing in a shelf. The contest would go into the host's record instead of the visitor's.
    const uint8_t event = g_in.front().second.event;
    if ((event == L::kGameEventCover || event == L::kGameEventShelf || event == L::kGameEventContest || event == L::kGameEventTram ||
         event == L::kGameEventPhotoSlot || event == L::kGameEventCenterLook || state_events::rows(event)) &&
        !tunnel_session::active())
        return 0;
    return g_in.front().first;
}

void step_one(::Ctx* c) {
    proto::GameEvent m;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_in.empty()) return;
        m = std::move(g_in.front().second);
        g_in.pop_front();
    }
    if (m.event == L::kGameEventRoom) {
        drop_old_rooms();
        g_last_room[m.row] = m;
        add_room(std::move(m));
        return;
    }
    const bool buried = m.event == L::kGameEventBuried;
    const hb::Buried before = buried ? hb::buried_item(g_base, m.row) : hb::Buried{};
    const bool cover = m.event == L::kGameEventCover;
    const unsigned cover_before = cover ? covers::object(g_base, m.row) : 0;
    const bool arrival = m.event == L::kGameEventArrival;
    const hb::Arrival arrival_before = arrival ? hb::arrival(g_base, m.row) : hb::Arrival{};
    const uint32_t look_before = hb::center_look(g_base);
    bool ok = false;
    {
        wall::OwnerScope owner;   // the server's rows, and what the game derives from them
        // The game applies events with its receive mark up. For the end of a ride it looks at the mark: without it, it takes the end for its
        // own player's wish and asks the server, and nobody gets off here.
        std::optional<cells::ReceiveGate> received;
        if (m.event == L::kGameEventTram || m.event == L::kGameEventCenterLook || state_events::rows(m.event)) received.emplace(g_base);
        ok = hb::read_event(c, g_base, m.event, m.row, m.parts, m.data);
    }
    if (!ok) {
        if (++g_failed <= 20) NXLOG_W(kTag, "habitats: event 0x%x row %u not applied: the game's list is not there", m.event, m.row);
        return;
    }
    if (state_events::rows(m.event)) return log_state(m);
    if (arrival) log_arrival(m.row, m.parts, arrival_before);
    if (const uint32_t look = hb::center_look(g_base); look != look_before)
        NXLOG_I(kTag, "events: the Pokemon Center's look: event %u -> %u (0 = plain)", look_before, look);
    if (const hb::Buried now = buried ? hb::buried_item(g_base, m.row) : hb::Buried{}; now != before)
        NXLOG_I(kTag, "habitats: buried item row %u: %s%s at cell %u %u %u -> %s%s at cell %u %u %u", unsigned(m.row), before.there ? "there" : "none",
                before.glows ? ", glows" : "", unsigned(before.cell[0]), unsigned(before.cell[1]), unsigned(before.cell[2]), now.there ? "there" : "none",
                now.glows ? ", glows" : "", unsigned(now.cell[0]), unsigned(now.cell[1]), unsigned(now.cell[2]));
    if (cover) {
        const unsigned now = covers::object(g_base, m.row), wanted = covers::object_in(m.data);
        if (now != wanted)
            NXLOG_W(kTag, "covers: row %u: the server has object %u, this game %u after the event (%u before)", m.row, wanted, now, cover_before);
        else if (now != cover_before) NXLOG_I(kTag, "covers: row %u: object %u -> %u (0 = none)", m.row, cover_before, now);
        return;
    }
    if (m.event == L::kGameEventShelf)
        if (const unsigned now = shelves::item(g_base, m.row), wanted = shelves::item_in(m.data); now != wanted)
            NXLOG_W(kTag, "shelves: row %u: the server has item %u, this game %u after the event", m.row, wanted, now);
    const bool live = m.parts == hb::kLive;
    const uint64_t n = live ? ++g_live : ++g_quiet;
    if (live && (n <= 60 || n % 20 == 0 || m.event == L::kGameEventTram))
        NXLOG_I(kTag, "habitats: change %llu: %s row %u, %zu bytes", static_cast<unsigned long long>(n),
                hb::name(m.event), m.row, m.data.size());
}

void game_frame(::Ctx* c) {
    if (g_base) {
        rooms_frame(c);
        papers_frame(c);
        spots_frame(c);
        if (L::kPhotoMgrVisitorTick && tunnel_session::active()) {
            if (const uint64_t fm = guest::deref(g_base + L::kFieldMgr))
                guest::call(c, g_base + L::kPhotoMgrVisitorTick, fm + L::kPhotoMgrOff, 0, 0, 0, 0, guest::scratch(c, 0x200));
        }
    }
    const uint64_t now = qpc::now_ns();
    if (!g_base || !hb::ready(g_base) || now - g_summary_at < kSummaryEveryNs) return;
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

}  // namespace nxrt::games::pkp::world::terminal::habitats
