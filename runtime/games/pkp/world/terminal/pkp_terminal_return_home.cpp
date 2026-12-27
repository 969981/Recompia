// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: the return home that ends in another area (pkp_terminal_return_home.h).
#include "world/terminal/pkp_terminal_return_home.h"

#include <cstdio>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_net_codec.h"
#include "world/shared/pkp_world_players.h"
#include "world/terminal/pkp_terminal_activity.h"
#include "world/terminal/pkp_terminal_tunnel.h"
#include "world/terminal/pkp_terminal_tunnel_session.h"

namespace nxrt::games::pkp::world::terminal::return_home {
namespace {

namespace L = layout;
using client::own_player::HomeArrival;
using proto::kTag;

constexpr double kWatchSeconds = 5.0;

struct State {
    HomeArrival arrival = HomeArrival::None;
    bool ran = false;
    double since_s = 0, ready_s = 0;        // ready_s 0: the own body is not ready yet
    double free_s = 0;                      // Late: since when no window of the event has been up
    enum class Entry : uint8_t { Unknown, ToTell, Told, Done } entry = Entry::Unknown;   // what this arrival entered without the session
    bool entry_running = false;             // its sequence has not ended yet
    uint32_t entry_room = 0;
    tunnel::Sent entry_sent;                // Told: the request
    double entry_s = 0;
    unsigned scan_steps = 0, scans = 0;     // the bridge below: steps taken, scans finished
    std::string last;                       // watch(): the last line without its running numbers
    double next_s = 0;
};
State g;

template <class T>
T peek(uint64_t at, T none = 0) {
    T v{};
    return at && guest::read(at, v) ? v : none;
}

uint32_t queued(uint64_t queue) {
    const uint32_t n = peek<uint32_t>(queue ? queue + L::kQueuePending : 0);
    return n <= L::kQueuePendingMax ? n : 0;
}

unsigned queued_event(uint64_t queue, uint32_t i) {   // 0: none
    const uint64_t node = guest::deref(queue + L::kQueuePendingList + uint64_t{i} * 8);
    const uint64_t record = node ? guest::deref(node + L::kQueueNodeRec) : 0;
    return record ? peek<uint16_t>(record + L::kQueueRecId) : 0;
}

unsigned waiting(uint64_t queue) {   // the home event that waits in the queue, 0: none
    for (uint32_t i = 0, n = queued(queue); i < n; ++i)
        if (const unsigned e = queued_event(queue, i); is_event(e)) return e;
    return 0;
}

unsigned session(uint64_t base) {
    const uint64_t gm = guest::deref(base + L::kGameState);
    return gm ? peek<uint8_t>(gm + L::kStateSession) : 0u;
}

bool runs_on() { return g.arrival == HomeArrival::Running || g.arrival == HomeArrival::Late; }

uint32_t room_step(uint64_t base) {
    const uint64_t rooms = guest::deref(base + L::kRoomMgr);
    return peek<uint32_t>(rooms ? rooms + L::kRoomSeq + L::kRoomSeqState : 0, ~0u);
}

void log_place(uint64_t base, const char* what) {
    float at[4] = {}, to[3] = {};
    if (const uint64_t own = players::in_slot(base, 0)) players::position(own, at);
    const uint64_t home = guest::deref(base + L::kHomeManager);
    if (home) guest::read(home + L::kHomePlace, to, sizeof to);
    NXLOG_I(kTag, "return home: %s after %.1f s: the player is at %.1f %.1f %.1f, the game's place is %.1f %.1f %.1f (in a building %u, room %u)", what,
            qpc::seconds() - g.since_s, at[0], at[1], at[2], to[0], to[1], to[2], home ? unsigned(peek<uint8_t>(home + L::kHomeInBuilding)) : 0u,
            home ? peek<uint32_t>(home + L::kHomeRoom) : 0u);
}

}  // namespace

void reset() {
    if (g.entry == State::Entry::Told) NXLOG_W(kTag, "return home: the area is left before the server answered the entry into room %u", g.entry_room);
    g = {};
}

HomeArrival arrival() { return g.arrival; }

bool is_event(unsigned event) { return event == L::kReturnHomeFallback || event == L::kReturnHomeBuilding; }

void first_frame(uint64_t base) {
    g = {};
    if constexpr (L::kRoomScanStep != 0) {
        const uint64_t gm = guest::deref(base + L::kGameState), root = guest::deref(base + L::kSaveRoot);
        if (!gm || !peek<uint8_t>(gm + L::kStateArriveHome)) return;
        const uint64_t queue = guest::deref(base + L::kEventQueue);
        const unsigned event = waiting(queue);
        const unsigned kind = root ? peek<uint16_t>(root + L::kHomeRecord) : 0u, building = root ? peek<uint32_t>(root + L::kHomeRecord + 4) : 0u;
        if (!event) {
            NXLOG_W(kTag, "return home: the game queued no arrival event of its own (%u queued, home record %u, building %u): placed as for any other "
                          "arrival", queued(queue), kind, building);
            return;
        }
        g.arrival = HomeArrival::Running;
        g.since_s = qpc::seconds();
        NXLOG_I(kTag, "return home: arrival event %u stays in the queue (home record %u, building %u, session bits 0x%02x); it starts with the own body",
                event, kind, building, session(base));
    }
}

// The bridge, and why: the game walks this scan in its world step. That step also holds the host's parts and runs here only once the session
// says this game is a visitor. The session waits until the player is placed, the player is placed when the arrival event is over, the event
// waits until the player is inside the building, and the entry waits for this scan. So the same function of the game is called here alone.
void scan_step(::Ctx* c, uint64_t base) {
    if constexpr (L::kRoomScanStep != 0) {
        if (!runs_on()) return;
        const uint64_t field = guest::deref(base + L::kFieldMgr);
        if (!field || !guest::ok(field + L::kRoomScan, L::kRoomScanSize)) return;
        guest::call(c, base + L::kRoomScanStep, field + L::kRoomScan);   // local player 0; w1 and w2 are 0 as in the world step
        ++g.scan_steps;
        g.scans += guest::rd<uint32_t>(field + L::kRoomScan + L::kRoomScanState) == L::kRoomScanDone;
    }
}

Turn turn(::Ctx* c, uint64_t base, uint64_t queue, uint64_t runner) {
    if (!runs_on()) return Turn::Go;
    const double t = qpc::seconds();
    const bool late = t - g.since_s > kEndSeconds;
    if (!g.ready_s && !late) {   // the body must not be made again under a running event
        if (!client::own_player::body_ready()) return Turn::Wait;
        g.ready_s = t;
        log_place(base, "the own body is ready, the arrival event may start");
        return Turn::Go;
    }
    const uint32_t now = guest::rd<uint32_t>(runner + L::kRunnerNow), next = guest::rd<uint32_t>(runner + L::kRunnerNext);
    const unsigned event = guest::rd<uint16_t>(runner + L::kRunnerEvent);
    const bool runs = (now < L::kRunnerIdleFrom || next < L::kRunnerIdleFrom) && is_event(event);
    if (runs && !g.ran) log_place(base, "the arrival event runs");
    g.ran = g.ran || runs;
    const bool waits = waiting(queue) != 0;
    if (g.arrival == HomeArrival::Late) {   // the hold is the event's until it ends
        if (guest::call(c, base + L::kWinUp, 0) & 1) g.free_s = t;
        const bool stuck = (runs || waits) && t - g.free_s > kStuckSeconds;
        if ((runs || waits) && !stuck) return Turn::Go;
        g.arrival = HomeArrival::Over;
        if (stuck)
            NXLOG_W(kTag, "return home: THE ARRIVAL EVENT IS STUCK, no window up for %.0f s (runner state %u asked %u event %u): the hold on the player is "
                          "taken away; last seen: %s", t - g.free_s, now, next, event, g.last.c_str());
        log_place(base, stuck ? "the hold is taken away" : "the late arrival event is over, the hold goes with it");
        return Turn::Ended;
    }
    const bool no_start = !g.ran && (late || !waits || t - g.ready_s > kStartSeconds);
    if (!no_start && !late && (runs || waits)) return Turn::Go;
    if (no_start) {
        NXLOG_W(kTag, "return home: THE ARRIVAL EVENT DID NOT START (runner state %u asked %u event %u, %u queued, own body %s): dropped, placed as for any "
                      "other arrival", now, next, event, queued(queue), client::own_player::body_ready() ? "ready" : "NOT ready");
        g.arrival = HomeArrival::None;
        return Turn::GaveUp;
    }
    if (runs || waits) {
        g.arrival = HomeArrival::Late;
        g.free_s = t;
        NXLOG_W(kTag, "return home: THE ARRIVAL EVENT STILL RUNS after %.0f s (runner state %u asked %u event %u): the player counts as placed, so that the "
                      "session opens, and stays held until the event ends; last seen: %s", kEndSeconds, now, next, event, g.last.c_str());
        log_place(base, "not waited for any longer");
        return Turn::Go;
    }
    g.arrival = HomeArrival::Over;
    log_place(base, "the arrival event is over");
    return Turn::Ended;
}

void watch(::Ctx* c, uint64_t base) {
    if constexpr (L::kRoomScanStep != 0) {
        if (!runs_on()) return;
        const uint64_t rooms = guest::deref(base + L::kRoomMgr), field = guest::deref(base + L::kFieldMgr);
        const uint64_t home = guest::deref(base + L::kHomeManager), own = players::in_slot(base, 0);
        const uint64_t ground = guest::deref(guest::deref(base + L::kGotChunkMesh));
        const float mesh = peek<float>(ground ? ground + L::kWorldMeshProgress : 0, -1.0f);
        const bool out = (guest::call(c, base + L::kFadeIsOut, 0) & 1) != 0, busy = (guest::call(c, base + L::kFadeBusy, 0) & 1) != 0;
        char b[256];
        std::snprintf(b, sizeof b, "; room step %d, loading sign %u; ground %s; rooms wait %u, form request %u; session bits 0x%02x; own body %s; black %d fading %d",
                      rooms ? int(peek<uint32_t>(rooms + L::kRoomSeq + L::kRoomSeqState, ~0u)) : -1,
                      rooms ? unsigned(peek<uint8_t>(rooms + L::kRoomSeq + L::kRoomSeqSign)) : 0u, mesh < 0.5f ? "NOT ready" : "ready",
                      home ? unsigned(peek<uint8_t>(home + L::kHomeRoomsWait)) : 0u,
                      own ? unsigned(peek<uint8_t>(own + L::kFormRequest + L::kFormRequestWaits)) : 0u, session(base),
                      client::own_player::body_ready() ? "ready" : "not ready", int(out), int(busy));
        const std::string line = activity::own_events(base) + b;
        const double t = qpc::seconds();
        const bool same = line == g.last;
        if (same && t < g.next_s) return;
        g.last = line;
        g.next_s = t + kWatchSeconds;
        NXLOG_I(kTag, "return home: %.1f s%s: %s; surroundings: step %u, %u steps, %u scans done, island phase %u, mesh %.2f", t - g.since_s,
                same ? ", STILL" : "", line.c_str(), field ? peek<uint32_t>(field + L::kRoomScan + L::kRoomScanState) : 0u, g.scan_steps, g.scans,
                field ? peek<uint32_t>(field + L::kIslandPhase) : 0u, mesh);
    }
}

// The bridge, and why: a visitor's game asks its host when it enters a room. This arrival can enter one before the session is there, and then the
// game takes itself for a solo game and counts the player in its own memory only. Leaving asks the host, which takes one off without a check.
// The game's enter function cannot be called again: it would enter a second time. So its request alone goes out, through its own sender.
// Its answer goes to the game only while that same entry still runs, which then waits for it like any other.
void tell_entry(::Ctx* c, uint64_t base) {
    if constexpr (L::kRoomCounts != 0) {
        using Entry = State::Entry;
        if (g.entry == Entry::Done || g.since_s == 0) return;   // told, nothing to tell, or no return home brought the player here
        const double t = qpc::seconds();
        const uint64_t world = guest::deref(base + L::kWorld), rooms = guest::deref(base + L::kRoomMgr);
        const uint32_t step = room_step(base), inside = peek<uint32_t>(world ? world + L::kRoomInside : 0);
        const bool entering = step < L::kRoomSeqLeaving, leaving = !entering && step < L::kRoomSeqIdle;
        if (g.entry == Entry::Unknown) {   // the first frame of the session: an entry that runs now began without it
            g.entry_room = leaving ? 0 : entering ? peek<uint32_t>(rooms + L::kRoomSeq + L::kRoomSeqRoom) + 1 : inside;
            g.entry_running = entering;
            const bool any = g.entry_room && g.entry_room <= L::kRoomCountRooms;
            g.entry = any ? Entry::ToTell : Entry::Done;
            if (!any) NXLOG_I(kTag, "return home: no entry to tell the server (room %u, step %d)", inside, int(step));
        }
        g.entry_running = g.entry_running && entering;
        if (g.entry == Entry::Told && t - g.entry_s > kAnswerSeconds) {
            NXLOG_W(kTag, "return home: NO ANSWER to the entry into room %u for %.0f s: the server may not count this player there", g.entry_room,
                    t - g.entry_s);
            g.entry = Entry::Done;
        }
        if (g.entry != Entry::ToTell || !tunnel::can_send()) return;   // while nothing goes out, a leaving does not either
        if (!g.entry_running && inside != g.entry_room) {
            g.entry = Entry::Done;
            NXLOG_W(kTag, "return home: the player is out of room %u again (now %u, step %d) before the entry could be told to the server", g.entry_room,
                    inside, int(step));
            return;
        }
        net_codec::Message ask(c, base, L::kMsgHashReqRoom);
        if (!ask) {
            g.entry = Entry::Done;
            NXLOG_W(kTag, "return home: the entry into room %u could not be told to the server: no such message", g.entry_room);
            return;
        }
        ask.enter_room(g.entry_room, tunnel_session::member());
        const uint64_t before = tunnel::last_sent().total;
        guest::call(c, base + L::kSendToHost, ask.ptr(), 0, 0, 0, 0, guest::scratch(c, 0x400));
        g.entry_sent = tunnel::last_sent();
        if (g.entry_sent.total == before) return;   // the stream changed this moment (the tunnel logs it): the next frame asks again
        g.entry = Entry::Told;
        g.entry_s = t;
        NXLOG_I(kTag, "return home: the entry into room %u was made before the session: told to the server now (request %u, seat %u, step %d)",
                g.entry_room, g.entry_sent.seq, unsigned(tunnel_session::member()), int(step));
    }
}

bool entry_answered(uint64_t base, uint64_t epoch, uint32_t seq, EntryAnswer answer) {
    // Never sent, and the entry still runs: the game asks for no room meanwhile, so it was the one told here, which is asked again.
    if (g.entry != State::Entry::Done && !seq && g.entry_running && room_step(base) < L::kRoomSeqLeaving) return true;
    if (g.entry != State::Entry::Told || !seq || seq != g.entry_sent.seq || epoch != g.entry_sent.epoch) return false;
    g.entry = State::Entry::Done;
    const uint32_t step = room_step(base);
    const bool to_game = g.entry_running && step < L::kRoomSeqLeaving;
    const double waited = qpc::seconds() - g.entry_s;
    const char* where = to_game ? "the entry still runs and gets the answer" : "the entry is over, the game does not get the answer";
    if (answer == EntryAnswer::Granted)
        NXLOG_I(kTag, "return home: the server counts this player in room %u, after %.2f s (%s, step %d)", g.entry_room, waited, where, int(step));
    else
        NXLOG_W(kTag, "return home: %s the entry into room %u, after %.2f s (%s, step %d)",
                answer == EntryAnswer::Refused ? "the server REFUSED" : "NO ANSWER of the server to", g.entry_room, waited, where, int(step));
    return !to_game;
}

}  // namespace nxrt::games::pkp::world::terminal::return_home
