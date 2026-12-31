// SPDX-License-Identifier: GPL-3.0-or-later
// World server: talks (pkp_world_talks.h).
#include "world/server/pkp_world_talks.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_arrival.h"
#include "world/server/pkp_world_entities.h"
#include "world/server/pkp_world_event_lane.h"
#include "world/server/pkp_world_executor.h"
#include "world/server/pkp_world_reservations.h"
#include "world/server/pkp_world_scene_limits.h"
#include "world/server/pkp_world_snapshot.h"
#include "world/server/pkp_world_story_moves.h"
#include "world/server/pkp_world_story_notices.h"
#include "world/server/pkp_world_story_players.h"
#include "world/server/pkp_world_talk_commands.h"
#include "world/server/pkp_world_talk_hand.h"
#include "world/server/pkp_world_talk_photo.h"
#include "world/server/pkp_world_talk_screen.h"
#include "world/server/pkp_world_talk_window.h"
#include "world/shared/pkp_world_party.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_residents.h"
#include "world/shared/pkp_world_search.h"

namespace nxrt::games::pkp::world::server::talks {
namespace {

using proto::kTag;
using event_lane::Runner;
using talk_commands::Run;
namespace L = layout;

constexpr unsigned kLane = event_lane::kLane;
constexpr double kStartSeconds = 10.0;   // a queued event must start by then
constexpr double kBehindSeconds = 45.0;  // a queued event waits this long for an event of the world's
// The player's game says every proto::kStillUpSeconds that a text, a list or a screen is up. As long as it does, the player reads. Without a
// word for this long there is nothing on the player's screen, and nobody would ever answer.
constexpr double kSilentSeconds = 15.0;
constexpr double kIdleSaveSeconds = 300.0, kIdleJoinSeconds = 120.0;   // the same while the talk keeps a due save, or a joining player, waiting
constexpr double kIdleSeconds = 900.0;   // nobody else can talk meanwhile: so long without a key nobody is there
// Shorter when another player wants to talk. One press of theirs counts for kWantedSeconds, so an old one does not shorten it for good.
constexpr double kIdleWantedSeconds = 300.0, kWantedSeconds = 60.0;
constexpr double kAloneSeconds = 180.0;  // the script goes on without anything for the player; the longest of the game's takes 160 s at most
// The same command and step with nobody waited on. The game ends most of its own waits after 8 s. It gives kSlowCommands 14 to 30 s, or no
// limit at all.
constexpr double kStallSeconds = 16.0, kSlowStallSeconds = 32.0;
constexpr uint32_t kSlowCommands[] = {0x1c, 0x21, 0x3c, 0x2d, 0x4c, 0x5c, 0x72, 0x7c, 0x94, 0xd0,
                                      0x00, 0x03, 0x04, 0x05, 0x0a, 0x1a, 0x1b, 0x1d, 0x1e, 0x25, 0x26, 0x27, 0x29, 0x2a, 0x2b, 0x31, 0x32, 0x39,
                                      0x3a, 0x42, 0x43, 0x47, 0x4a, 0x4b, 0x60, 0x61, 0x62, 0x63, 0x65, 0x6c, 0x81, 0x82, 0x86, 0x88, 0x8e, 0x97,
                                      0x9b, 0xa4, 0xca, 0xcf,
                                      0x24, 0x89,   // 14 or 30 s
                                      // 3.0.0's own
                                      0x92, 0xd1, 0xd2, 0xd4, 0xd6, 0xda, 0xdd, 0xe1, 0xe3, 0xe4,
                                      // these never ask for the game's limit
                                      0x2c, 0x33, 0x34, 0x3b, 0x56, 0x68, 0x6a, 0x93, 0x95, 0x96, 0x9c, 0x9e, 0xa6, 0xa8, 0xaa, 0xb3, 0xbb, 0xc0, 0xcb};
constexpr double kStateSeconds = V300(13.0, 10.0);   // a runner state other than the script's; one of 3.0.0's may take 10 s
constexpr double kRecordSeconds = 5.0;   // a forced end lets the states that record and call back finish this long
constexpr uint32_t kTypesAgain = 0x45;   // goes back to a keyboard's command
constexpr uint32_t kNobodysTalk = ~0u;   // the window's talk while a scene without a player asks something
constexpr double kDrainSeconds = 30.0;   // default answers must bring the talk to its end by then
constexpr double kForceSeconds = 10.0;   // a forced end must free the lane by then

// An event the talk queued: the queue node and the record it holds.
struct Rec {
    uint64_t node = 0, rec = 0;
    uint16_t event = 0;
    uint32_t scene = 0;
};
struct Talk {
    uint32_t id = 0;
    unsigned slot = 0;
    uint16_t chara = 0, actor_id = 0;
    int row = -1;                             // the shaking grass this scene is about
    bool meeting = false;                     // that scene is not over yet: the first talk follows from its end
    double start_s = 0;
    std::vector<Rec> queued;
    std::optional<Rec> current;
    bool scanned = false;                     // the current event's commands were looked up
    unsigned events = 0;                      // how many ran so far, without the scene of a meeting
    const char* defaults = nullptr;           // why every wait is answered by default
    double defaults_s = 0, defaults_limit = kDrainSeconds;
    std::string force;                        // why the talk is forced to end
    double force_s = 0;
    bool let_go = false;                      // the player heard the end already; what is left plays without them
    double wait_s = 0;
    uint32_t wait_seq = 0;
    uint32_t bag = 0;                         // the player's record version when the current event started
    double sign_s = 0;                        // the player's game last said that what it waits for is up
    double key_s = 0, asked_s = 0;            // the player last did something, and last had something to answer
    double wanted_s = 0;                      // another player last asked for a talk, 0: none did
    double slow_s = 0, behind_s = 0;          // one of kSlowCommands ran last; the queued event waits since
    uint32_t state = ~0u;                     // the runner state logged last
    double state_s = 0, moved_s = 0;
    uint64_t trace = ~0ull;
    uint32_t command = 0, step = 0;
    std::map<uint32_t, unsigned> commands;
    unsigned answers = 0, by_default = 0;
    bool friend_before = false;               // of a newcomer: somebody had befriended it before this scene
    bool doll = false;                        // Inspect at a Drifloon doll
    bool worlds = false;                      // a scene the world's story started
    uint16_t town = 0;                        // which event of the town's introduction it is, 0: none
    item_out::Hand hand;                      // the player's, as the game sees it while this talk runs
    uint16_t search = 0, search_asked = 0;    // the creature the player searches for: now, and as the ask had it
};

uint64_t g_base = 0;
std::optional<Talk> g_talk;
std::vector<Rec> g_abandoned;                 // events of a talk that was given up: they never run in anyone's scope
bool g_blocked = false;                       // the lane did not come free after a forced end: no talks until it does
bool g_in_tick = false, g_in_dispatch = false, g_in_queue = false, g_in_script = false, g_scope = false;
bool g_seen_busy = false;
bool g_judged = false;                        // whose window the world's running event gets is settled
uint64_t g_asker = 0;                         // the track of a scene without a player that asks something, 0: none
bool g_taken_over = false;                    // a talk took the world's event over in this very tick: none of its commands runs yet
uint32_t g_ids = 0;
int g_tests = -1;                             // online/offline tests the selector made for the ask under way, -1 outside one
constexpr int kTestsShown = 20;
// shared
std::mutex g_mu;
struct Ask {
    unsigned slot = 0;
    proto::Intent in;
    int row = -1;   // a newcomer's scene instead of a talk
};
std::vector<Ask> g_asks;
std::vector<arrival::Held> g_rows;            // shaking grass to give back
std::vector<std::pair<unsigned, proto::Answer>> g_answers;
std::vector<std::pair<unsigned, std::string>> g_leavers;
std::vector<Out> g_out;
int g_running = -1;                           // the seat a talk belongs to
bool g_busy = false, g_finishing = false;
bool g_end = false;   // the console wants the running talk forced to its end
std::string g_finish_why;

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

std::string text(const char* f, ...) __attribute__((format(printf, 1, 2)));
std::string text(const char* f, ...) {
    char b[320];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(b, sizeof b, f, ap);
    va_end(ap);
    return b;
}

uint64_t lane_queue() { return event_lane::queue(g_base); }
Runner runner() { return event_lane::runner(g_base); }
uint8_t bus_byte() {
    const uint64_t gm = guest::deref(g_base + L::kGameState);
    const uint64_t bus = gm ? guest::deref(gm + L::kStateEvent) : 0;
    return bus && guest::ok(bus + L::kEventHold, 1) ? guest::rd<uint8_t>(bus + L::kEventHold) : 0;
}
// Which talk, who, with whom and where it stands: what every line about a limit names.
std::string where(const Talk& t) {
    const Runner r = runner();
    return text("talk %u, slot %u, creature %u, event %u, command 0x%x step %u, runner %u/%u, event bus hold %u", t.id, t.slot, t.chara, r.event,
                t.command, t.step, r.now, r.next, bus_byte());
}

void emit(int slot, proto::Present p) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.push_back({slot, std::move(p)});
}
void send(const Talk& t, proto::Present p) {
    p.talk = t.id;
    p.causer = static_cast<uint8_t>(t.slot);
    p.lane = kLane;
    p.chara = t.chara;
    emit(static_cast<int>(t.slot), std::move(p));
}
void send_shown(const Talk& t) {
    for (proto::Present& p : talk_window::take())
        if (!t.let_go) send(t, std::move(p));
    for (proto::Present& p : talk_screen::take())
        if (!t.let_go) send(t, std::move(p));
}
void send_end(unsigned slot, uint16_t chara, uint32_t talk, const std::string& why, uint32_t value = 0,
              uint16_t search = proto::kSearchKept) {
    proto::Present p;
    p.type = proto::PresentType::End;
    p.search = search;
    p.talk = talk;
    p.causer = static_cast<uint8_t>(slot);
    p.lane = kLane;
    p.chara = chara;
    p.value = value;
    p.why = why;
    emit(static_cast<int>(slot), std::move(p));
}
// What the talk did to the player's search: only the server's body of that player has it, and the search goes on in the player's own game.
uint16_t new_search(const Talk& t) {
    if (t.search == t.search_asked) return proto::kSearchKept;
    NXLOG_I(kTag, "talks: talk %u changed the search of slot %u: creature %u -> %u (0: none)", t.id, t.slot, t.search_asked, t.search);
    return t.search;
}
proto::Present line_present(bool on) {
    proto::Present p;
    p.type = proto::PresentType::Line;
    p.value = on ? 1 : 0;
    return p;
}
// The seat the line belongs to, -1 when it is free. Everyone hears a change.
void set_line(int slot) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_running = slot;
    if (g_busy == (slot >= 0)) return;
    g_busy = slot >= 0;
    g_out.push_back({kEveryone, line_present(g_busy)});
}

void use_defaults(Talk& t, const char* why, double limit = kDrainSeconds) {
    if (t.defaults) {
        t.defaults_limit = std::min(t.defaults_limit, limit + now_s() - t.defaults_s);
        return;
    }
    t.defaults = why;
    t.defaults_s = now_s();
    t.defaults_limit = limit;
    NXLOG_I(kTag, "talks: talk %u gets default answers from now on (%s); it must end within %.0f s: %s; not run yet: %s", t.id, why, limit,
            where(t).c_str(), scene_limits::rest().c_str());
}
void force_end(Talk& t, const std::string& why) {
    if (!t.force.empty()) return;
    t.force = why;
    t.force_s = now_s();
    // Tracks run side by side: the command that moved last is not always the one that stands still.
    NXLOG_W(kTag, "talks: forced end after %.1f s, the player is let go (%s): %s; not run yet: %s", t.force_s - t.start_s, why.c_str(), where(t).c_str(),
            scene_limits::rest().c_str());
    send_shown(t);
    send_end(t.slot, t.chara, t.id, why, 0, new_search(t));
    t.let_go = true;   // the event's own way out can take longer
    if (t.worlds) scene_limits::cut(why);   // unrecorded, the story would wait for this scene for ever
}

// The talk came to something co-op has closed. A player who already answered in it is told with the game's own
// line; one who saw nothing yet hears it from their own game when the talk ends.
void end_closed(Talk& t, const std::string& why) {
    if (t.force.empty() && t.answers) {
        proto::Cue cue;
        cue.kind = proto::CueKind::Banner;
        cue.id = L::kLineNotNow;
        cue.text = "the talk came to something co-op does not have";
        executor::cue(static_cast<int>(t.slot), std::move(cue));
    }
    force_end(t, why);
}

// Asks the runner for its clean-up. Up to the script that skips the states which record the event and run its callback. Those two are
// not cut in half: once there, they get kRecordSeconds.
void push_out(const Runner& r, double since, double now) {
    if (!r.at || !r.busy() || r.next >= L::kRunnerCleanUp) return;
    if (r.next >= L::kRunnerRecord && now - since < kRecordSeconds) return;
    guest::wr<uint32_t>(r.at + L::kRunnerNext, L::kRunnerCleanUp);
    NXLOG_W(kTag, "talks: runner asked for its clean-up from %s; %s", event_lane::line(r).c_str(),
            r.next < L::kRunnerRecord ? "nothing of this event is recorded" : "its record was under way");
}

bool holds(const std::vector<Rec>& v, uint64_t node) {
    return std::any_of(v.begin(), v.end(), [node](const Rec& r) { return r.node == node; });
}
// Where the queued events are now. When an event ends with one follower, the game folds the chain: the parent's node takes the follower's
// record and the follower's own node is emptied, so from the third event of a talk on the node changes while the record stays.
// An event whose record no node holds any more left the queue without running.
void follow(std::vector<Rec>& v) {
    const uint64_t q = lane_queue();
    if (!q) return;
    const auto holds_it = [](const Rec& r, uint64_t node) {
        return guest::rd<uint64_t>(node + L::kQueueNodeRec) == r.rec && guest::rd<uint16_t>(r.rec + L::kQueueRecId) == r.event;
    };
    for (Rec& r : v) {
        if (holds_it(r, r.node)) continue;
        for (unsigned i = 0; i < L::kQueueRecords; ++i) {
            const uint64_t node = q + L::kQueueNodes + i * L::kQueueNodeSize;
            if (!holds_it(r, node)) continue;
            NXLOG_I(kTag, "talks: queued event %u moved from node %u to node %u: the game folded its chain", r.event,
                    static_cast<unsigned>((r.node - q - L::kQueueNodes) / L::kQueueNodeSize), i);
            r.node = node;
            break;
        }
    }
    std::erase_if(v, [&](const Rec& r) {
        if (holds_it(r, r.node)) return false;
        NXLOG_W(kTag, "talks: queued event %u, scene %d left the queue without running", r.event, static_cast<int32_t>(r.scene));
        return true;
    });
}

// Nobody's question is over, left out, or its scene is: nothing of its window stays for the next talk.
void drop_question() {
    if (!g_asker) return;
    g_asker = 0;
    talk_window::end();
    talk_window::take();
}

// The runner goes idle after every event, and the queue's dispatch starts the next one. Called there and before each tick: a started
// event is looked up, whose is it?
void look() {
    const Runner r = runner();
    const uint64_t q = lane_queue();
    if (!q) return;
    const bool started = r.busy() && !g_seen_busy;
    if (g_talk && (!r.busy() || started)) g_talk->current.reset();
    if (!r.busy() || started) drop_question();
    g_seen_busy = r.busy();
    if (!started) return;
    g_judged = false;
    scene_limits::began(r.event, r.scene);
    const uint64_t node = guest::rd<uint64_t>(q + L::kQueueChain);
    const uint64_t rec = node ? guest::rd<uint64_t>(node + L::kQueueNodeRec) : 0;
    if (L::kQueueRecTip && guest::ok(rec, L::kQueueRecSize) && guest::rd<uint32_t>(rec + L::kQueueRecKind) == L::kTipEventKind)
        NXLOG_I(kTag, "talks: tutorial %u started on lane %u", guest::rd<uint32_t>(rec + L::kQueueRecTip), kLane);
    std::string by = "the world";
    if (g_talk) {
        const auto it = std::find_if(g_talk->queued.begin(), g_talk->queued.end(), [node](const Rec& x) { return x.node == node; });
        if (it != g_talk->queued.end()) {
            g_talk->current = *it;
            if (!g_talk->meeting) ++g_talk->events;
            g_talk->bag = actions::record_version(g_talk->slot);
            g_talk->queued.erase(it);
            g_talk->scanned = g_talk->worlds = false;
            g_talk->state = ~0u;
            g_talk->state_s = g_talk->moved_s = g_talk->asked_s = now_s();
            by = "talk " + std::to_string(g_talk->id);
        }
    }
    if (holds(g_abandoned, node)) {
        by = "a talk that was given up";
        std::erase_if(g_abandoned, [node](const Rec& x) { return x.node == node; });
        guest::wr<uint32_t>(r.at + L::kRunnerNext, L::kRunnerCleanUp);
    }
    NXLOG_I(kTag, "events: lane %u started event %u, scene %d, by %s", kLane, r.event, static_cast<int32_t>(r.scene), by.c_str());
}

// `fn` with the talking player as the game's own player and the lane's window answered here.
template <class F>
bool scoped(::Ctx* c, Talk& t, F&& fn, std::string* why) {
    const bool outer = !g_scope;
    const bool ok = actions::act(c, t.slot, kLane, "talk", [&] {
        g_scope = true;
        talk_window::live(true);
        const uint64_t body = acting::acting_body();
        item_out::Hand servers;   // the fields as they are outside this talk
        const bool hand = outer && item_out::read(g_base, body, &servers);
        if (hand) item_out::write(g_base, body, t.hand);
        uint16_t servers_search = 0;
        const bool search = outer && search::read(body, &servers_search);
        if (search) search::write(body, t.search);
        // Talk-side form/disguise checks (0x531bb8 cond 0x2c, 0x53f924 choice 0x190, 0x4ea1f4, 0x4a30bc) read the acting body's
        // kPlayerForm and kPlayerCarried. The server's own body never transforms, so expose the talking player's reported look (#1736).
        uint16_t saved_form = 0, saved_carried[3] = {};
        bool look_applied = false;
        if (outer && body && L::kPlayerCarried) {
            const proto::Anim rep = entities::reported(t.slot);
            if (rep.form && guest::ok(body + L::kPlayerForm, 2) && guest::ok(body + L::kPlayerCarried + L::kCarriedBlock, 6)) {
                saved_form = guest::rd<uint16_t>(body + L::kPlayerForm);
                saved_carried[0] = guest::rd<uint16_t>(body + L::kPlayerCarried + L::kCarriedBlock);
                saved_carried[1] = guest::rd<uint16_t>(body + L::kPlayerCarried + L::kCarriedPart);
                saved_carried[2] = guest::rd<uint16_t>(body + L::kPlayerCarried + L::kCarriedItem);
                guest::wr<uint16_t>(body + L::kPlayerForm, rep.form);
                guest::wr<uint16_t>(body + L::kPlayerCarried + L::kCarriedBlock, rep.carried.block);
                guest::wr<uint16_t>(body + L::kPlayerCarried + L::kCarriedPart, rep.carried.part);
                guest::wr<uint16_t>(body + L::kPlayerCarried + L::kCarriedItem, rep.carried.item);
                look_applied = true;
            }
        }
        std::optional<talk_photo::Guard> photo_guard;
        if (outer) photo_guard.emplace(c, g_base);
        fn();
        photo_guard.reset();
        if (look_applied) {
            guest::wr<uint16_t>(body + L::kPlayerForm, saved_form);
            guest::wr<uint16_t>(body + L::kPlayerCarried + L::kCarriedBlock, saved_carried[0]);
            guest::wr<uint16_t>(body + L::kPlayerCarried + L::kCarriedPart, saved_carried[1]);
            guest::wr<uint16_t>(body + L::kPlayerCarried + L::kCarriedItem, saved_carried[2]);
        }
        if (hand) {
            item_out::read(g_base, body, &t.hand);   // the talk's own commands change it too
            item_out::write(g_base, body, servers);
        }
        if (search) {
            search::read(body, &t.search);   // the search talks end or start one
            search::write(body, servers_search);
        }
        if (outer) talk_window::live(false);
        g_scope = !outer;
    }, why);
    return ok;
}

// The queue takes an event: one taken while the scope is open is the talk's.
int on_enqueue(::Ctx* c, uint64_t, void*) {
    if (g_base && !g_in_queue && static_cast<uint32_t>(c->x[1]) == kLane && scene_limits::refuses(c->x[2])) {
        c->x[0] = 0;
        return 1;
    }
    // A single-command queue record can have no event id. Trace its admission before
    // a talk exists, then follow its ordinary screen sequence through dismissal.
    if (g_base && !g_in_queue && static_cast<uint32_t>(c->x[1]) == kLane && L::kQueueRecTip &&
        guest::ok(c->x[2], L::kQueueRecSize) && guest::rd<uint32_t>(c->x[2] + L::kQueueRecKind) == L::kTipEventKind)
        NXLOG_I(kTag, "talks: tutorial %u offered to lane %u (talk %u)",
                guest::rd<uint32_t>(c->x[2] + L::kQueueRecTip), kLane, g_talk ? g_talk->id : 0);
    if (!g_scope || g_in_queue || !g_talk || static_cast<uint32_t>(c->x[1]) != kLane) return 0;
    const uint64_t q = lane_queue(), rec = c->x[2];
    if (!q) return 0;
    std::array<uint64_t, L::kQueueRecords> before{};
    const auto held = [q](unsigned i) { return guest::rd<uint64_t>(q + L::kQueueNodes + i * L::kQueueNodeSize + L::kQueueNodeRec); };
    for (unsigned i = 0; i < before.size(); ++i) before[i] = held(i);
    const uint16_t event = guest::ok(rec, L::kQueueRecSize) ? guest::rd<uint16_t>(rec + L::kQueueRecId) : 0;
    const uint32_t scene = guest::ok(rec, L::kQueueRecSize) ? guest::rd<uint32_t>(rec + L::kQueueRecScene) : 0;
    g_in_queue = true;
    const uint64_t taken = guest::call_n<3>(c, g_base + L::kEventQueueEnqueue, {c->x[0], c->x[1], rec});
    g_in_queue = false;
    bool found = false;
    for (unsigned i = 0; i < before.size() && (taken & 1); ++i) {
        const uint64_t now = held(i);
        if (!now || now == before[i]) continue;
        g_talk->queued.push_back({q + L::kQueueNodes + i * L::kQueueNodeSize, now, event, scene});
        found = true;
    }
    NXLOG_I(kTag, "talks: talk %u %s event %u, scene %d%s", g_talk->id, (taken & 1) ? "queued" : "was REFUSED by the queue:", event,
            static_cast<int32_t>(scene), (taken & 1) && !found ? " (NOT found in the queue: it will run as the world's)" : "");
    c->x[0] = taken;
    return 1;
}

int on_queue_dispatch(::Ctx* c, uint64_t, void*) {
    if (!g_base || g_in_dispatch || static_cast<uint32_t>(c->x[1]) != kLane) return 0;
    scene_limits::on_dispatch();
    const std::array<uint64_t, 2> args = {c->x[0], c->x[1]};
    uint64_t r = 0;
    const auto run = [&] { r = guest::call_n<2>(c, g_base + L::kQueueDispatch, args); };
    // The world's events may wait in the same queue. The scope is for the talk's own only, so with both waiting the game picks outside it.
    const Runner before = runner();
    if (g_talk) follow(g_talk->queued);
    follow(g_abandoned);
    const bool mixed = g_talk && before.pending > g_talk->queued.size();
    std::string why;
    g_in_dispatch = true;
    if (!g_talk || g_talk->queued.empty() || mixed || before.busy() || !scoped(c, *g_talk, run, &why)) run();
    g_in_dispatch = false;
    if (!before.busy()) {
        g_blocked = false;     // what did not let go has
        g_seen_busy = false;   // it was idle a moment ago: what runs now has just started
        look();
    }
    c->x[0] = r;
    return 1;
}

int on_runner_tick(::Ctx* c, uint64_t, void*) {
    if (!g_in_tick) g_taken_over = false;
    if (!g_base || g_in_tick || !g_talk) return 0;
    const Runner r = runner();
    if (c->x[0] != r.at || !r.at) return 0;
    look();
    if (!g_talk->current) return 0;   // the world's own event: the game ticks it as always
    Talk& t = *g_talk;
    const double now = now_s();
    if (!t.force.empty() && !t.worlds) push_out(runner(), t.force_s, now);
    uint64_t ret = 0;
    const uint64_t at = r.at;
    const auto run = [&] { ret = guest::call_n<1>(c, g_base + L::kRunnerTick, {at}); };
    std::string why;
    g_in_tick = true;
    if (t.meeting) g_tests = 0;   // log what its first talk is asked
    if (!scoped(c, t, run, &why)) {
        // Never a step of the talk with the server's own body: straight to the clean-up, which touches no player. A scene of the story is
        // recorded first, or the story would wait for it for ever.
        force_end(t, "the talking player cannot act: " + why);
        guest::wr<uint32_t>(at + L::kRunnerNext, std::max(runner().next, t.worlds ? L::kRunnerRecord : L::kRunnerCleanUp));
        run();
    }
    g_in_tick = false;
    g_tests = -1;
    send_shown(t);
    const Runner after = runner();
    if (t.meeting && (!after.busy() || after.now >= L::kRunnerCleanUp)) {
        t.meeting = false;
        const bool here = residents::actor_of(g_base, t.chara) != 0;
        if (here && !t.queued.empty()) {
            NXLOG_I(kTag, "talks: talk %u: the meeting is over, creature %u is in the world and its first talk is event %u", t.id, t.chara, t.queued[0].event);
        } else {
            NXLOG_W(kTag, "talks: talk %u: the meeting is over, but creature %u is %s and %s", t.id, t.chara, here ? "in the world" : "NOT in the world",
                    t.queued.empty() ? "no first talk is queued" : "its first talk is queued");
        }
    }
    if (after.now != t.state) {
        NXLOG_I(kTag, "talks: talk %u runner state %d -> %u (asked %u, event %u)", t.id, static_cast<int32_t>(t.state), after.now, after.next, after.event);
        t.state = after.now;
        t.state_s = now;
    }
    c->x[0] = ret;
    return 1;
}

// The world's story started an event with something for a player to see or answer. This process has no screen, and nobody would ever close
// its window: the scene becomes a talk of the player it is about. Nothing of it has run yet; its first command runs with the next tick.
// Nobody to play for: it waits, and then goes on without a player (pkp_world_scene_limits.h). True while its commands wait.
bool take_over(const Runner& r) {
    const talk_commands::Scan s = talk_commands::scan(r.at);
    std::string how;
    const bool letting_go = g_blocked || (g_talk && !g_talk->force.empty());
    const int slot = g_talk ? static_cast<int>(g_talk->slot) : story_players::owner(&how);
    const bool trip = s.trip || std::find(std::begin(L::kTripEvents), std::end(L::kTripEvents), r.event) != std::end(L::kTripEvents);
    const char* worlds = trip ? "it is part of a trip" : !s.shown ? "there is nothing to see in it" : nullptr;
    if (trip) scene_limits::is_trip();
    if (!worlds && (slot < 0 || letting_go)) {
        if (scene_limits::wait(letting_go ? "the last talk has not let go yet" : "nobody is here")) return true;
        worlds = "nobody could take it in time";
    }
    g_judged = true;
    NXLOG_I(kTag, "talks: the world's event %u scene %d commands [%s]%s%s: %s%s", r.event, static_cast<int32_t>(r.scene), s.list.c_str(),
            s.closed.empty() ? "" : ", closed ", s.closed.c_str(), worlds ? "stays the world's, " : "plays for one player", worlds ? worlds : "");
    if (worlds) return false;
    const uint64_t node = guest::rd<uint64_t>(lane_queue() + L::kQueueChain);
    const bool within = g_talk.has_value();   // it came between two events of a talk: that player sees it too
    if (!within) {
        g_talk.emplace();
        g_talk->id = ++g_ids;
        g_talk->slot = static_cast<unsigned>(slot);
        g_talk->start_s = g_talk->key_s = now_s();
    }
    g_talk->current = Rec{node, node ? guest::rd<uint64_t>(node + L::kQueueNodeRec) : 0, r.event, r.scene};
    g_talk->bag = actions::record_version(g_talk->slot);
    g_talk->scanned = g_talk->worlds = true;
    if (r.event == L::kTownFirstStart || r.event == L::kTownWelcome) g_talk->town = r.event;
    g_talk->state = ~0u;
    g_talk->state_s = g_talk->moved_s = g_talk->asked_s = now_s();
    g_taken_over = true;
    if (within) return true;
    talk_window::begin(g_talk->id);
    talk_screen::begin(g_talk->id);
    set_line(slot);
    NXLOG_I(kTag, "talks: talk %u started: the story's event %u for %s, who %s", g_talk->id, r.event,
            actions::who_in(g_talk->slot).c_str(), how.c_str());
    proto::Present p;
    p.type = proto::PresentType::Start;
    send(*g_talk, std::move(p));
    return true;
}

proto::Answer default_answer(uint32_t talk, const talk_window::Wait& w) {
    proto::Answer a;
    a.talk = talk;
    a.seq = w.seq;
    if (w.type == proto::PresentType::Choices) {
        a.type = proto::AnswerType::Choice;
        a.index = static_cast<uint8_t>(w.cancel < w.n ? w.cancel : 0);
    }
    return a;
}

// A question of a cut scene without a player: the game runs its command, the window is answered here and shown to nobody.
uint64_t ask_nobody(::Ctx* c, uint64_t track, uint64_t cmd) {
    if (g_asker != track) talk_window::begin(kNobodysTalk);
    g_asker = track;
    talk_window::live(true);
    g_in_script = true;
    const uint64_t ret = guest::call_n<2>(c, g_base + L::kScriptDispatch, {track, cmd});
    g_in_script = false;
    talk_window::live(false);
    talk_window::Wait w;
    std::string why;
    if (talk_window::waiting(&w)) {
        const proto::Answer a = default_answer(kNobodysTalk, w);
        const bool ok = talk_window::answer(a, &why);
        NXLOG_I(kTag, "talks: nobody is here for %u: %s by default%s%s", w.seq,
                w.type == proto::PresentType::Choices ? ("entry " + std::to_string(a.index)).c_str() : "advance", ok ? "" : ", NOT taken: ", why.c_str());
    }
    talk_window::take();
    if (!(ret & 1)) drop_question();
    return ret;
}

// The game takes an event for a new talk when its player is free as it starts, and a text of a new talk may end in the creature's list of
// topics. The body the server has for a player is free all the time, so each later event of a talk is told here that it is not a new one.
// Without this a goodbye asks once more what to talk about.
void no_new_topics(const Talk& t, const Runner& r) {
    if (t.events < 2 || t.worlds) return;
    const uint16_t flags = guest::rd<uint16_t>(r.at + L::kRunnerSkip);
    if (flags & L::kRunnerTopics) guest::wr<uint16_t>(r.at + L::kRunnerSkip, static_cast<uint16_t>(flags & ~L::kRunnerTopics));
    NXLOG_I(kTag, "talks: talk %u event %u goes on with the talk (its event %u, flags 0x%x): no new list of topics", t.id, r.event, t.events, flags);
}

// The script dispatcher (track, command) -> 0 next command, 1 not finished.
int on_script(::Ctx* c, uint64_t, void*) {
    if (!g_base || g_in_script) return 0;
    if (!g_in_tick) {
        const Runner r = runner();
        const bool ours = r.at && guest::ok(c->x[0], proto::kTrackBytes) && guest::rd<uint64_t>(c->x[0] + L::kTrackRunner) == r.at;
        if (!ours) return 0;
        const bool waits = !g_judged && !(g_talk && g_talk->current) && take_over(r);
        const uint64_t cmd = c->x[1];
        if (!guest::ok(cmd, L::kScriptCommandSize)) return 0;
        const bool asks = !g_talk && scene_limits::is_cut() && talk_commands::asks(cmd);
        // One window: the next track's question waits for the first one's end.
        const auto step = waits || g_taken_over || (asks && g_asker && g_asker != c->x[0]) ? scene_limits::Step::Wait
                                                : scene_limits::command(c->x[0], cmd, asks ? Run::Server : talk_commands::run_of(cmd));
        if (step == scene_limits::Step::Run && !asks) return 0;
        if (step == scene_limits::Step::Skip && g_asker == c->x[0]) drop_question();
        // 1: not finished, again with the next tick
        c->x[0] = step == scene_limits::Step::Run ? ask_nobody(c, c->x[0], cmd) : step == scene_limits::Step::Wait;
        return 1;
    }
    if (!g_talk || !g_talk->current) return 0;
    const uint64_t track = c->x[0], cmd = c->x[1];
    if (!guest::ok(track, proto::kTrackBytes) || !guest::ok(cmd, L::kScriptCommandSize)) return 0;
    Talk& t = *g_talk;
    const Runner r = runner();
    if (guest::rd<uint64_t>(track + L::kTrackRunner) != r.at) return 0;
    if (!t.scanned) {
        t.scanned = true;
        no_new_topics(t, r);
        if (t.current->event && t.current->event != r.event)
            force_end(t, text("event %u started where event %u was queued", r.event, t.current->event));
        else {
            const talk_commands::Scan s = talk_commands::scan(r.at);
            if (!s.closed.empty()) end_closed(t, text("event %u holds command %s", r.event, s.closed.c_str()));
            NXLOG_I(kTag, "talks: talk %u event %u scene %d commands [%s]: %s", t.id, r.event, static_cast<int32_t>(r.scene), s.list.c_str(),
                    s.closed.empty() ? "allowed" : ("refused: " + t.force).c_str());
        }
    }
    const uint32_t id = guest::rd<uint32_t>(cmd);
    // Back to the typing only for somebody who types: default answers would go round until the limit.
    const bool no_typing = id == kTypesAgain && (t.defaults || !t.force.empty() || !t.commands.contains(proto::kNamesTown));
    const Run run = no_typing ? Run::Skip : talk_commands::run_of(cmd);
    const bool closed = !talk_commands::possible(run);
    if (closed && !t.worlds) end_closed(t, text("event %u reached command %s", r.event, talk_commands::closed_text(id, run).c_str()));
    if (!t.force.empty()) {   // nothing more of this event runs, or of a story's scene only what needs no player
        const auto step = t.worlds ? scene_limits::command(track, cmd, talk_commands::asks(cmd) ? Run::Server : run) : scene_limits::Step::Wait;
        c->x[0] = step == scene_limits::Step::Wait;
        if (step != scene_limits::Step::Run) return 1;
    } else if (run == Run::Skip || closed) {
        NXLOG_I(kTag, "talks: talk %u command 0x%x skipped: %s", t.id, id,
                closed ? talk_commands::closed_text(id, run).c_str()
                : no_typing ? "nobody types" : "only to be seen, and not shown to the player yet");
        ++t.commands[id];
        t.moved_s = now_s();
        c->x[0] = 0;
        return 1;
    }
    const uint32_t step = guest::rd<uint32_t>(track + L::kTrackStep);
    if (run == Run::Server || run == Run::Window) talk_screen::also_show(track, cmd);
    g_in_script = true;
    const bool talk_warp = run == Run::Server && id == L::kTalkWarpCommand;
    std::optional<party::AsOwnList> warp_party;
    if (talk_warp) warp_party.emplace(g_base, t.slot);
    const uint64_t ret = run == Run::Screen ? talk_screen::run(c, track, cmd) : guest::call_n<2>(c, g_base + L::kScriptDispatch, {track, cmd});
    warp_party.reset();
    g_in_script = false;
    if (run == Run::Server && (ret & 0xff) != 1 && t.force.empty() && talk_commands::also_seen(id)) talk_screen::also_seen(track, cmd);
    if (talk_warp && step > 0 && (ret & 0xff) == 0 && t.force.empty() && L::kTalkWarpState) {
        const uint64_t ws = guest::deref(guest::deref(g_base + L::kTalkWarpState));
        float pos[3]{}, yaw = 0;
        if (ws && guest::read(ws + L::kTalkWarpPos, pos, sizeof pos) && guest::read(ws + L::kTalkWarpYaw, yaw)) {
            story_moves::push(t.slot, pos, yaw);
            NXLOG_I(kTag, "talks: talk %u command 0xa5 warped slot %u to %.0f %.0f %.0f, heading %.2f",
                    t.id, t.slot, pos[0], pos[1], pos[2], yaw);
        } else {
            NXLOG_W(kTag, "talks: talk %u command 0xa5 finished without a readable warp target (ws=0x%llx)",
                    t.id, static_cast<unsigned long long>(ws));
        }
    }
    if ((ret & 0xff) == 1 && std::find(std::begin(kSlowCommands), std::end(kSlowCommands), id) != std::end(kSlowCommands)) t.slow_s = now_s();
    const uint32_t to = guest::rd<uint32_t>(track + L::kTrackStep);
    const uint64_t trace = (track - r.at) << 40 ^ uint64_t{id} << 16 ^ uint64_t{to & 0xff} << 8 ^ (ret & 0xff) ^ (cmd & 0xffff) << 24;
    if (trace != t.trace) {
        NXLOG_I(kTag, "talks: talk %u command 0x%x (%s): step %u -> %u, returned %llu", t.id, id, talk_commands::run_name(run), step, to,
                static_cast<unsigned long long>(ret & 0xff));
        if ((ret & 0xff) != 1) ++t.commands[id];
        t.trace = trace;
        t.moved_s = now_s();
        t.command = id;
        t.step = to;
    }
    c->x[0] = ret;
    return 1;
}

// What the game's selector asks before it offers a request, read in the scope just before the talk start.
std::string gates(::Ctx* c) {
    const uint64_t gm = guest::deref(g_base + L::kGameState), more = guest::deref(g_base + L::kTalkGateState);
    if (!gm) return "no game state";
    const auto byte = [more](uint64_t at) { return more && guest::ok(more + at, 1) ? static_cast<int>(guest::rd<uint8_t>(more + at)) : -1; };
    const auto ask = [c, gm](uint64_t fn) { return static_cast<unsigned>(guest::call(c, g_base + fn, gm) & 1); };
    return text("talk test %u (wants 1), player hold %u (wants 0), contents hold %u (wants 0); story word 0x%x, area word 0x%x, bytes %d %d %d (want 0)",
                ask(L::kTalkGate), ask(L::kContentsPlayerHold), ask(L::kContentsHold), guest::rd<uint32_t>(gm + L::kStateStoryOn),
                guest::rd<uint32_t>(gm + L::kTalkGateArea), byte(L::kTalkGateByteA), byte(L::kTalkGateByteB), byte(L::kTalkGateByteC));
}

// The selector's rules that ask whether the game is online. This server is, so a talk meant for offline play only is passed over; the log
// shows which. "Wants online" (0x22) belongs to talks with somebody else's visitor: "bring the owner of this place here", "nice to see
// you again". Here every player counts as the owner, so the answer is no and the creature gives the talk it gives in solo.
template <int Rule>
int on_online_rule(::Ctx* c, uint64_t, void*) {
    constexpr bool visitors = Rule == 0x22;
    if (g_tests >= 0 && g_talk && ++g_tests <= kTestsShown)
        NXLOG_I(kTag, "talks: talk %u creature %u: the selector asks rule 0x%x (%s)", g_talk->id, g_talk->chara, Rule,
                visitors ? "a talk for visitors: no, every player counts as the owner"
                         : (c->x[0] & 1) ? "wants offline: fails here" : "wants offline: passes");
    if (!visitors) return 0;
    c->x[0] = 0;
    return 1;
}

void over(const char* how) {
    Talk& t = *g_talk;
    const uint32_t entered_photo = talk_photo::take_entered_and_drop();
    const std::string census = talk_window::census();
    talk_window::end();
    talk_screen::end();
    send_shown(t);
    std::string cmds;
    for (const auto& [id, n] : t.commands) cmds += text("%s0x%x x%u", cmds.empty() ? "" : ", ", id, n);
    NXLOG_I(kTag, "talks: talk %u of slot %u with creature %u over after %.1f s: %s%s%s; %u answers, %u by default; commands: %s; window: %s; seat's bag "
                  "revision %u; lane %s",
            t.id, t.slot, t.chara, now_s() - t.start_s, how, t.force.empty() ? "" : ", forced: ", t.force.c_str(), t.answers, t.by_default,
            cmds.empty() ? "none" : cmds.c_str(), census.c_str(), actions::record_version(t.slot), event_lane::line(runner()).c_str());
    if (!t.let_go) send_end(t.slot, t.chara, t.id, how, entered_photo, new_search(t));
    story_players::involved(t.slot, "had the last scene");
    if (t.doll) reservations::end_doll_call(g_base, "the doll's talk is over");   // the game keeps it held after a "no"
    if (t.town) story_notices::town_event_over(t.slot, t.town, !t.defaults && t.force.empty());
    if (t.row >= 0) {
        std::lock_guard<std::mutex> lk(g_mu);
        g_rows.push_back({t.slot, t.row, t.chara, t.friend_before});
    }
    g_talk.reset();
    set_line(-1);
}

void refuse(unsigned slot, const proto::Intent& in, const std::string& why) {
    NXLOG_I(kTag, "talks: ask %u from slot %u for creature %u refused: %s", in.seq, slot, in.chara, why.c_str());
    send_end(slot, in.chara, 0, why, g_talk && g_talk->slot != slot ? proto::kEndPlayerTalks : proto::kEndCreatureBusy);
}

// Why nothing can start on the lane now.
std::string lane_taken(const Runner& r) {
    if (g_talk) return text("talk %u of slot %u is running", g_talk->id, g_talk->slot);
    if (g_blocked) return "the last talk's event has not let go yet";
    if (r.busy() || r.pending) return "the world is playing an event";
    return {};
}

// Can the doll's scene run here? Drifloon comes everywhere, except that one that was moved to an area comes only there. The game's host says no
// with a banner, and this process has no screen: the player gets the refusal that a visitor of the game gets. Empty: go on.
std::string doll_refusal(bool here, uint32_t doll) {
    const uint64_t gm = guest::deref(g_base + L::kGameState), save = guest::deref(g_base + L::kSaveRoot);
    const unsigned area = gm ? guest::rd<uint8_t>(gm + L::kStateStage) : 0;
    const unsigned moved_to = save ? guest::rd<uint8_t>(save + L::kSaveHome + L::kDrifloonChara * L::kHomeSize + L::kHomeMovedTo) : 0;
    NXLOG_I(kTag, "talks: doll 0x%x: Drifloon %s, moved to area %u (0: not moved), present area %u, call held by %d", doll, here ? "here" : "not here", moved_to, area,
            reservations::doll_call(g_base));
    reservations::end_doll_call(g_base, "no doll talk runs");
    const bool moved = moved_to - 1u < L::kHomeAreaMax;   // the game's own test in the doll's scene and in its request handler
    if (here || !moved || area == L::kStageCloudIsland || moved_to == area) return {};   // Cloud Island has homes of its own: the game's scene judges
    return text("Drifloon was moved to area %u, this is area %u", moved_to, area);
}

void start(::Ctx* c, const Ask& ask, bool up) {
    const unsigned slot = ask.slot;
    const proto::Intent& in = ask.in;
    const bool newcomer = ask.row >= 0;
    const Runner r = runner();
    if (newcomer) {
        NXLOG_I(kTag, "talks: slot %u meets the newcomer of shaking grass row %d (creature %u, held by %u); lane %s, event bus hold %u", slot, ask.row,
                in.chara, arrival::holder(g_base, ask.row), event_lane::line(r).c_str(), bus_byte());
    } else {
        // The form: some creatures have another talk for a player who rolls or surfs (#1613, #1736).
        const entities::ReportedForms form = entities::reported_forms(slot);
        const uint64_t ago_ms = form.changed_ns ? (qpc::now_ns() - form.changed_ns) / 1'000'000ull : 0ull;
        NXLOG_I(kTag, "talks: ask %u from slot %u in form %u (before that %u, %llu ms ago), creature %u (actor 0x%x there); lane %s", in.seq, slot,
                form.current, form.previous, static_cast<unsigned long long>(ago_ms), in.chara, in.actor, event_lane::line(r).c_str());
        if (in.swap == proto::Intent::kTalkCraftInspect)
            NXLOG_I(kTag, "talks: ask %u is craft-station inspect (param 0x%x)", in.seq, in.swap_items[0] & 0xffffu);
        else if (in.swap == proto::Intent::kTalkWornTake)
            NXLOG_I(kTag, "talks: ask %u is take back worn items", in.seq);
        else if (in.swap == proto::Intent::kTalkPlateFood)
            NXLOG_I(kTag, "talks: ask %u is food 0x%x on a plate", in.seq, in.swap_items[0]);
        else if (in.swap)
            NXLOG_I(kTag, "talks: ask %u is swap %u at its stand: item 0x%x x%u for item 0x%x x%u", in.seq, in.swap, in.swap_items[0], in.swap_items[1],
                    in.swap_items[2], in.swap_items[3]);
    }
    if (!up) return refuse(slot, in, "no area is loaded on the server");
    if (const std::string busy = lane_taken(r); !busy.empty()) {
        if (g_talk && g_talk->slot != slot) {
            g_talk->wanted_s = now_s();
            NXLOG_I(kTag, "talks: slot %u waits for talk %u of slot %u, whose player last pressed something %.0f s ago", slot, g_talk->id, g_talk->slot,
                    g_talk->wanted_s - g_talk->key_s);
        }
        return refuse(slot, in, busy);
    }
    const uint64_t actor = newcomer ? 0 : residents::actor_of(g_base, in.chara);
    const uint64_t ctx = newcomer ? guest::deref(g_base + L::kArrivalManager) : guest::deref(guest::deref(g_base + L::kTalkCtxGot));
    const bool doll = !newcomer && in.swap == proto::Intent::kTalkCraftInspect;
    const bool comes = doll && !actor && in.chara == L::kDrifloonChara;   // the scene makes it
    if (!ctx || (!newcomer && !actor && !comes)) return refuse(slot, in, "that creature is not there");
    if (in.swap == proto::Intent::kTalkCraftInspect && !L::kCraftInspectStart)
        return refuse(slot, in, "this game version has no craft-station inspect");
    if (doll)
        if (const std::string no = doll_refusal(actor != 0, in.swap_items[0] & 0xffffu); !no.empty()) return refuse(slot, in, no);
    if (in.swap == proto::Intent::kTalkWornTake && !L::kWornTakeStart)
        return refuse(slot, in, "this game version has no worn-item take");
    if (in.swap == proto::Intent::kTalkPlateFood && !L::kPlateFoodStart)
        return refuse(slot, in, "this game version has no food on plates");
    if (in.swap && in.swap != proto::Intent::kTalkCraftInspect && in.swap != proto::Intent::kTalkWornTake &&
        in.swap != proto::Intent::kTalkPlateFood && !L::kSwapStart)
        return refuse(slot, in, "this game version has no swaps");
    Talk t;
    t.id = ++g_ids;
    t.slot = slot;
    t.chara = in.chara;
    t.row = ask.row;
    t.meeting = newcomer;
    t.friend_before = newcomer && arrival::friend_of_any(c, g_base, in.chara);
    t.doll = doll;
    // A newcomer and a called Drifloon are made by their scene. The doll's start then takes the game's "nobody".
    t.actor_id = newcomer ? 0 : guest::rd<uint16_t>(comes ? g_base + L::kActorIdNone : actor + L::kPlayerActorId);
    t.start_s = t.state_s = t.moved_s = t.key_s = t.asked_s = now_s();
    if (t.actor_id != in.actor)
        NXLOG_W(kTag, "talks: creature %u is actor 0x%x here and 0x%x for slot %u", in.chara, t.actor_id, in.actor, slot);
    t.hand = talk_hand::of(slot, in);
    t.search = t.search_asked = in.search <= L::kCreatureMax ? in.search : 0;
    if (t.search) NXLOG_I(kTag, "talks: ask %u: slot %u searches for creature %u, the talk may be about that", in.seq, slot, t.search);
    g_talk = std::move(t);
    talk_window::begin(g_talk->id);
    talk_screen::begin(g_talk->id);
    uint64_t said = 0;
    std::string why, gate;
    int tests = 0;
    const bool acted = scoped(c, *g_talk, [&] {
        const uint64_t sp = guest::scratch(c, 0x200);
        if (newcomer) {
            said = guest::call_n<4>(c, g_base + L::kArrivalMeet, {ctx, static_cast<uint64_t>(ask.row), 1, kLane}, sp) & 1;
            return;
        }
        guest::wr<uint16_t>(sp + 0x10, g_talk->actor_id);
        if (in.swap == proto::Intent::kTalkCraftInspect) {   // Drifloon doll inspect (Dream Island trip)
            guest::call_n<3>(c, g_base + L::kCraftInspectStart, {kLane, in.swap_items[0] & 0xffffu, sp + 0x10}, sp);
            said = !g_talk->queued.empty();
            return;
        }
        if (in.swap == proto::Intent::kTalkWornTake) {   // 3.0.0: take back worn accessories from a creature
            guest::call_n<2>(c, g_base + L::kWornTakeStart, {kLane, sp + 0x10}, sp);
            said = !g_talk->queued.empty();
            return;
        }
        if (in.swap == proto::Intent::kTalkPlateFood) {   // 3.0.0: the plate's own start; it picks the creature itself
            guest::call_n<2>(c, g_base + L::kPlateFoodStart, {kLane, in.swap_items[0]}, sp);
            said = !g_talk->queued.empty();
            return;
        }
        if (in.swap) {   // the game's own start for it; what it queues is the talk
            guest::call_n<7>(c, g_base + L::kSwapStart, {kLane, sp + 0x10, in.swap, in.swap_items[0], in.swap_items[1], in.swap_items[2], in.swap_items[3]}, sp);
            said = !g_talk->queued.empty();
            return;
        }
        gate = gates(c);
        g_tests = 0;
        said = guest::call_n<4>(c, g_base + L::kTalkStart, {ctx, kLane, sp + 0x10, 1}, sp) & 1;
        tests = std::exchange(g_tests, -1);
        if (!said) return;
        // The button handler tells the contents who was talked to right after a start. Here too, in the same order.
        const uint64_t gm = guest::deref(guest::deref(g_base + L::kGameManagerGot));
        const uint64_t contents = gm ? guest::deref(gm + L::kGameContents) : 0;
        if (contents && !g_talk->queued.empty()) guest::call(c, g_base + L::kTalkedNotice, contents, sp + 0x10, 0, 0, 0, sp);
    }, &why);
    if (acted && !newcomer && !in.swap) NXLOG_I(kTag, "talks: gates: %s; %d online rules asked", gate.c_str(), tests);
    if (!acted || !said || g_talk->queued.empty()) {
        if (acted) why = said ? "the game started the talk but queued no event" : "the game has nothing to say here";
        talk_window::end();
        talk_screen::end();
        talk_photo::drop();
        talk_window::take();
        g_talk.reset();
        return refuse(slot, in, why);
    }
    set_line(static_cast<int>(slot));
    NXLOG_I(kTag, "talks: talk %u started: slot %u with creature %u, event %u, scene %d", g_talk->id, slot, in.chara, g_talk->queued[0].event,
            static_cast<int32_t>(g_talk->queued[0].scene));
    proto::Present p;
    p.type = proto::PresentType::Start;
    send(*g_talk, std::move(p));
}

void answer_default(Talk& t, const talk_window::Wait& w, const char* why) {
    const proto::Answer a = default_answer(t.id, w);
    std::string err;
    const bool ok = talk_window::answer(a, &err);
    ++t.by_default;
    NXLOG_I(kTag, "talks: talk %u %u answered by default (%s) because %s, after %.1f s%s%s", t.id, w.seq,
            w.type == proto::PresentType::Choices ? ("entry " + std::to_string(a.index)).c_str() : "advance", why, now_s() - t.wait_s,
            ok ? "" : ": NOT taken, ", err.c_str());
}

void take_answer(unsigned slot, const proto::Answer& a) {
    std::string why = "no such talk of this player runs";
    if (g_talk && g_talk->slot == slot && a.talk == g_talk->id) {
        Talk& t = *g_talk;
        if (a.type == proto::AnswerType::StillUp) {   // also of a wait that was answered meanwhile: that one asks no more
            if (a.index) t.key_s = now_s();
            talk_window::Wait w;
            talk_screen::Wait s;
            if ((talk_window::waiting(&w) && w.seq == a.seq) || (talk_screen::waiting(&s) && s.seq == a.seq)) t.sign_s = now_s();
            return;
        }
        if (t.defaults) why = "the talk is on default answers";
        else if (a.type == proto::AnswerType::CommandDone) {
            if (talk_screen::answer(a, &why)) {
                ++t.answers;
                t.key_s = now_s();
                return;
            }
        } else if (talk_window::answer(a, &why)) {
            ++t.answers;
            t.key_s = now_s();
            NXLOG_I(kTag, "talks: talk %u %u answered after %.1f s: %s", t.id, a.seq, now_s() - t.wait_s,
                    a.type == proto::AnswerType::Choice ? ("entry " + std::to_string(a.index)).c_str() : "advance");
            return;
        }
    }
    NXLOG_I(kTag, "talks: answer of slot %u to talk %u, %u dropped: %s", slot, a.talk, a.seq, why.c_str());
}

// Nothing is on the player's screen for what was asked at `since`: the talk goes to its end on default answers.
void watch_player(Talk& t, double since, double now) {
    t.asked_s = now;
    if (now - std::max(since, t.sign_s) > kSilentSeconds) use_defaults(t, "the player's game shows nothing of it");
}

// The commands on the player's screen. True while one of them holds the script.
bool watch_screen(Talk& t, double now) {
    talk_screen::Wait s;
    if (!talk_screen::waiting(&s)) return false;
    t.moved_s = now;
    watch_player(t, s.since, now);
    if (t.defaults) t.by_default += talk_screen::cancel(t.defaults);
    return true;
}

// The script stands at a text, a list or a screen of the player's: nothing of the talk goes on before it gets an answer. What a player moves
// in a creature's storage comes with that answer, bag and storage in one.
bool at_text(const Talk& t) {
    talk_window::Wait w;
    talk_screen::Wait s;
    return t.current && t.force.empty() && runner().now == L::kRunnerScript && (talk_window::waiting(&w) || talk_screen::waiting(&s));
}

// The limits of the running talk.
void watch(double now) {
    Talk& t = *g_talk;
    look();
    follow(t.queued);
    if (!t.current && t.queued.empty()) return over("done");
    const Runner r = runner();
    if (!t.force.empty()) {
        talk_window::Wait asked;   // the one kind of window a cut scene still opens
        if (t.worlds && talk_window::waiting(&asked)) answer_default(t, asked, "the scene goes on without a player");
        if (now - t.force_s <= (t.worlds ? scene_limits::kEndSeconds : kForceSeconds)) return;
        NXLOG_E(kTag, "talks: the lane is not free %.0f s after a forced end: %s; the seat is let go and no talk starts until the lane is idle",
                now - t.force_s, where(t).c_str());
        g_abandoned.insert(g_abandoned.end(), t.queued.begin(), t.queued.end());
        g_blocked = true;
        return over("given up");
    }
    const snapshot::Held held = snapshot::held();
    // One rule for every text, list and screen of a talk, the town computer too. Any button starts it again.
    const char* idle = now - t.key_s > kIdleSeconds ? "the player did nothing for too long"
                       : held.join && now - t.key_s > kIdleJoinSeconds ? "the player did nothing, and somebody waits to join"
                       : held.seconds > kIdleSaveSeconds && now - t.key_s > kIdleSaveSeconds ? "the player did nothing, and the world waits to be saved"
                       : t.wanted_s != 0 && now - t.wanted_s < kWantedSeconds && now - t.key_s > kIdleWantedSeconds
                           ? "the player did nothing, and another player waits to talk"
                           : nullptr;
    if (idle) use_defaults(t, idle);
    if (t.defaults && now - t.defaults_s > t.defaults_limit) return force_end(t, text("%.0f s of default answers did not end it", t.defaults_limit));
    if (!t.current) {   // queued: the world's own event may run first
        if (!r.busy() && now - std::max(t.start_s, t.state_s) > kStartSeconds) force_end(t, "its event never started");
        if (r.busy()) t.state_s = now;
        if (t.behind_s == 0) t.behind_s = now;
        if (now - t.behind_s > kBehindSeconds) {
            t.worlds = false;   // that was the event before: the world's own that runs now is not this talk's to end
            force_end(t, "the world's event before it does not end");
        }
        return;
    }
    t.behind_s = 0;
    const bool on_screen = watch_screen(t, now);
    talk_window::Wait w;
    if (talk_window::waiting(&w)) {
        if (w.seq != t.wait_seq) {
            t.wait_seq = w.seq;
            t.wait_s = now;
        }
        t.moved_s = now;
        watch_player(t, t.wait_s, now);
        if (t.defaults) answer_default(t, w, t.defaults);
        return;
    }
    if (on_screen) return;
    const double stall = now - t.slow_s < 5.0 ? kSlowStallSeconds : kStallSeconds;   // a hitch of the server is no other command
    if (r.now == L::kRunnerScript && now - t.moved_s > stall) return force_end(t, text("no progress for %.0f s", stall));
    if (r.now == L::kRunnerScript && now - t.asked_s > kAloneSeconds) return force_end(t, text("nothing for the player for %.0f s", kAloneSeconds));
    if (r.now != L::kRunnerScript && now - t.state_s > kStateSeconds) force_end(t, text("runner state %u for %.0f s", r.now, kStateSeconds));
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    stop();
    g_base = base;
    scene_limits::start(base);
    talk_window::install(hooks, base);
    talk_screen::start(hooks, base);
    hooks.add_entry(base + L::kEventQueueEnqueue, &on_enqueue);
    hooks.add_entry(base + L::kQueueDispatch, &on_queue_dispatch);
    hooks.add_entry(base + L::kRunnerTick, &on_runner_tick);
    hooks.add_entry(base + L::kScriptDispatch, &on_script);
    hooks.add_mid(base + L::kTalkCond19Mid, &on_online_rule<0x19>);
    hooks.add_mid(base + L::kTalkCond60Mid, &on_online_rule<0x60>);
    hooks.add_entry(base + L::kTalkCond22Entry, &on_online_rule<0x22>);
    NXLOG_I(kTag, "talks: up (one talk at a time; a player may read for %.0f s, a talk nobody sees ends after %.0f s, one that stands still after %.0f s)",
            kIdleSeconds, kSilentSeconds, kStallSeconds);
}

void stop() {
    if (g_talk) NXLOG_W(kTag, "talks: stopped during %s", where(*g_talk).c_str());
    g_base = 0;
    scene_limits::stop();
    talk_window::stop();
    talk_screen::stop();
    talk_photo::drop();
    g_talk.reset();
    g_abandoned.clear();
    g_blocked = g_seen_busy = g_judged = g_taken_over = false;
    g_asker = 0;
    std::lock_guard<std::mutex> lk(g_mu);
    g_asks.clear();
    g_rows.clear();
    g_answers.clear();
    g_leavers.clear();
    g_out.clear();
    g_running = -1;
    g_busy = g_finishing = g_end = false;
}

void push(unsigned slot, const proto::Intent& in) {
    if (slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_asks.push_back({slot, in});
}

void meet(unsigned slot, uint8_t row) {
    if (slot >= players::kSlots) return;
    Ask a{slot, {}, row};
    a.in.chara = arrival::creature(g_base, row);
    std::lock_guard<std::mutex> lk(g_mu);
    g_asks.push_back(std::move(a));
}

std::string taken() {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_finishing) return g_finish_why;
        if (g_running >= 0 || !g_asks.empty()) return "another talk is running or about to";
    }
    return lane_taken(runner());
}

void answer(unsigned slot, const proto::Answer& a) {
    if (slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_answers.push_back({slot, a});
}

void leaving(unsigned slot, const char* why) {
    std::lock_guard<std::mutex> lk(g_mu);
    std::erase_if(g_asks, [slot](const Ask& a) {
        if (a.slot != slot) return false;
        if (a.row >= 0) g_rows.push_back({slot, a.row, a.in.chara});
        return true;
    });
    if (g_running == static_cast<int>(slot)) g_leavers.push_back({slot, why ? why : ""});
}

bool running(unsigned slot) {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_running == static_cast<int>(slot);
}

void finish(const char* why) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_finishing) NXLOG_I(kTag, "talks: no new talks (%s)%s", why, g_busy ? "; the running one is brought to its end" : "");
    g_finishing = true;
    g_finish_why = why;
}

void resume() {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_finishing) NXLOG_I(kTag, "talks: talks are welcome again");
    g_finishing = false;
}

std::string end_now() {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_running < 0) return "endtalk: no talk runs";
    g_end = true;
    return "endtalk: the talk of slot " + std::to_string(g_running) + " is forced to its end; what it had not recorded yet is lost";
}

bool at_rest() {
    return !g_talk || (at_text(*g_talk) && !g_talk->defaults && actions::record_version(g_talk->slot) == g_talk->bag);
}

bool busy() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_running >= 0;
}

std::vector<Out> take() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<Out> v;
    v.swap(g_out);
    return v;
}

proto::Present line() {
    std::lock_guard<std::mutex> lk(g_mu);
    return line_present(g_busy);
}

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base) return;
    std::vector<Ask> asks;
    std::vector<arrival::Held> rows;
    std::vector<std::pair<unsigned, proto::Answer>> answers;
    std::vector<std::pair<unsigned, std::string>> leavers;
    bool finishing = false, end = false;
    std::string finish_why;
    const bool copying = stage_up && snapshot::copying();
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!copying) {
            answers.swap(g_answers);
            end = std::exchange(g_end, false);
        }
        leavers.swap(g_leavers);
        finishing = g_finishing;
        finish_why = g_finish_why;
        // One ask a frame. Its seat counts as talking from here on, so a player who quits now keeps body and bag until it is settled.
        if (!copying && !g_asks.empty()) {
            asks.push_back(g_asks.front());
            g_asks.erase(g_asks.begin());
            if (g_running < 0 && !finishing) g_running = static_cast<int>(asks[0].slot);
        }
    }
    const double now = now_s();
    if (!stage_up) {
        if (g_talk) {
            NXLOG_W(kTag, "talks: the area went away during talk %u of slot %u: it ends here and nothing more is recorded", g_talk->id, g_talk->slot);
            over("the area went away");
        }
        g_abandoned.clear();
        g_blocked = g_seen_busy = false;
        drop_question();
    } else {
        for (const auto& [slot, a] : answers) take_answer(slot, a);
        for (const auto& [slot, why] : leavers)
            if (g_talk && g_talk->slot == slot) use_defaults(*g_talk, "the player left");
        if (g_talk && finishing) use_defaults(*g_talk, "the server needs the talk to end", kFinishSeconds);
        if (g_talk && end) force_end(*g_talk, "asked for on the console");
        if (!g_talk) look();
        else if (!copying || !at_text(*g_talk)) watch(now);   // no default answer during the copy either
        if (g_blocked && !runner().busy()) {
            g_blocked = false;
            NXLOG_I(kTag, "talks: the lane is idle again: talks may start");
        }
    }
    for (const Ask& a : asks) {
        if (finishing) refuse(a.slot, a.in, finish_why);
        else start(c, a, stage_up);
        if (a.row >= 0 && !(g_talk && g_talk->row == a.row)) rows.push_back({a.slot, a.row, a.in.chara});
    }
    if (!asks.empty() && !g_talk) set_line(-1);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        rows.insert(rows.end(), g_rows.begin(), g_rows.end());
        g_rows.clear();
    }
    scene_limits::game_frame(stage_up, g_talk && g_talk->current, g_talk.has_value());
    if (!stage_up) return;   // the area took its grass along
    for (const arrival::Held& h : rows) arrival::give_back(c, g_base, h);
}

}  // namespace nxrt::games::pkp::world::server::talks
