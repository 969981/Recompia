// SPDX-License-Identifier: GPL-3.0-or-later
// World server: no event may cost the world its save (pkp_world_scene_limits.h).
#include "world/server/pkp_world_scene_limits.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <iterator>
#include <map>
#include <utility>
#include <vector>

#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_event_lane.h"

namespace nxrt::games::pkp::world::server::scene_limits {
namespace {

using event_lane::Runner;
using proto::kTag;
using talk_commands::Run;
namespace L = layout;

constexpr double kWaitSeconds = 60.0;     // a started scene waits this long for somebody to play for
constexpr double kStallSeconds = 30.0;    // no command moved on; the game ends its own waits after 8 to 20 s
constexpr double kQueuedSaySeconds = 20.0, kQueuedSeconds = 120.0;   // a queued scene while the lane is idle: the game starts one within some frames
constexpr double kSceneSeconds = 300.0;   // a scene nobody sees
constexpr double kTripSeconds = 300.0;    // a trip without any progress: its own limits are shorter
constexpr double kHangSeconds = 3.0;      // a cut scene does not wait longer for one command
constexpr double kStopCutSeconds = 6.0, kStopStateSeconds = 3.0, kStopHangSeconds = 1.0, kStopTripSeconds = 10.0;   // while the server stops

// Record: the state that records the scene, and its callback. CleanUp: asked for its clean-up. Stuck: not even that helped.
enum class Stage { Plays, Cut, Record, CleanUp, Stuck };
struct Held {
    uint64_t cmd = 0;
    uint64_t step = 0;                       // both of the track's steps: a message counts in its own
    double since = 0;
};
struct Event {
    bool on = false, trip = false;
    bool recorded = false;                   // the state that records it is behind it
    uint16_t event = 0;
    uint32_t scene = 0;
    Stage stage = Stage::Plays;
    double began_s = 0, moved_s = 0, stage_s = 0, wait_s = 0, cut_s = 0;
    uint64_t print = 0;
    std::string why;                         // of the cut
    std::map<uint64_t, Held> held;           // per track: the command a cut scene is at
    std::map<uint32_t, unsigned> lost;       // command -> how often it was left out
};

uint64_t g_base = 0;
Event g_ev;
double g_queued_s = 0;                       // since when scenes are queued and nothing runs
bool g_queued_said = false;
std::map<std::pair<uint16_t, uint16_t>, unsigned> g_stop_played;   // event, scene that ran while the server stops -> how often it was refused after
std::atomic<bool> g_stopping{false}, g_holds{false}, g_stuck{false};

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

std::string hex(uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "0x%x", v);
    return b;
}
std::string name(const Event& e) { return "event " + std::to_string(e.event) + " scene " + std::to_string(static_cast<int32_t>(e.scene)); }

template <class F>
void each_track(const Runner& r, F&& fn) {
    const uint32_t n = std::min(guest::rd<uint32_t>(r.at + L::kRunnerTrackCount), L::kRunnerTrackMax);
    for (uint32_t i = 0; i < n; ++i) {
        const uint64_t track = r.at + L::kRunnerTracks + i * proto::kTrackBytes, script = guest::rd<uint64_t>(track + L::kTrackScript);
        if (!guest::ok(script, L::kScriptCommandCount + 4)) continue;
        fn(i, track, guest::rd<uint64_t>(script + L::kScriptCommandArray), guest::rd<uint32_t>(track + L::kTrackCommandIndex),
           guest::rd<uint32_t>(script + L::kScriptCommandCount));
    }
}
// Where every track of the event stands, and what it has not run yet.
std::string rest(const Runner& r) {
    if (r.now < L::kRunnerScript) return "its script never started";
    std::string s;
    each_track(r, [&s](uint32_t i, uint64_t track, uint64_t cmds, uint32_t at, uint32_t n) {
        if (at >= n || s.size() > 400) return;
        s += (s.empty() ? "track " : "; track ") + std::to_string(i) + " at " + std::to_string(at) + " of " + std::to_string(n) + ", step " +
             std::to_string(guest::rd<uint32_t>(track + L::kTrackHandlerStep)) + ":";
        for (uint32_t k = at; k < n && s.size() < 400 && guest::ok(cmds + k * L::kScriptCommandSize, 4); ++k)
            s += " " + hex(guest::rd<uint32_t>(cmds + k * L::kScriptCommandSize));
    });
    return s.empty() ? "every track is done" : s;
}
uint64_t print_of(const Runner& r) {
    uint64_t h = r.now * 31ull + r.next;
    each_track(r, [&h](uint32_t, uint64_t track, uint64_t, uint32_t at, uint32_t) {
        h = (h ^ at) * 0x100000001b3ull;
        h = (h ^ guest::rd<uint64_t>(track + L::kTrackHandlerStep)) * 0x100000001b3ull;
    });
    return h;
}

void to(Stage s) {
    g_ev.stage = s;
    g_ev.stage_s = now_s();
}

void ended() {
    if (g_ev.on && g_ev.stage != Stage::Plays) {
        std::string lost;
        for (const auto& [id, n] : g_ev.lost) lost += (lost.empty() ? "" : ", ") + hex(id) + " x" + std::to_string(n);
        NXLOG_I(kTag, "events: %s is over %.1f s after it was cut (%s); left out: %s", name(g_ev).c_str(), now_s() - g_ev.cut_s, g_ev.why.c_str(),
                lost.empty() ? "nothing" : lost.c_str());
    }
    if (g_ev.on && g_stopping) g_stop_played.try_emplace({g_ev.event, static_cast<uint16_t>(g_ev.scene)});
    g_ev = {};
    g_stuck = false;
}

// Nothing runs. A scene that stays queued now keeps the world from saving and every talk from starting, and no limit of a running one ends it.
void queued_frame(bool stage_up, bool talk, const Runner& r) {
    const std::vector<event_lane::Queued> waiting = event_lane::scenes(g_base);
    if (waiting.empty() || !stage_up || talk || g_stopping) {
        if (waiting.empty() && g_queued_said) NXLOG_I(kTag, "events: no scene is queued any more");
        g_queued_s = 0;
        g_queued_said = false;
        if (waiting.empty()) g_stuck = false;
        return;
    }
    const double now = now_s();
    if (g_queued_s == 0) g_queued_s = now;
    const double since = now - g_queued_s;
    if (since < kQueuedSaySeconds || g_stuck || (g_queued_said && since < kQueuedSeconds)) return;
    std::string list;
    for (const event_lane::Queued& q : waiting) list += (list.empty() ? "" : ", ") + std::to_string(q.event) + "/" + std::to_string(q.scene);
    if (!g_queued_said) {
        g_queued_said = true;
        NXLOG_W(kTag, "events: the game does not start what is queued (event/scene %s) for %.0f s, nothing else runs: %s", list.c_str(), since,
                event_lane::line(r).c_str());
        return;
    }
    g_stuck = true;
    NXLOG_E(kTag, "events: event/scene %s NEVER started in %.0f s: %s. The world cannot be saved and nobody can talk until the server starts again",
            list.c_str(), since, event_lane::line(r).c_str());
}

// A scene whose clean-up hangs. It is recorded, or it was given up as a talk that can be asked for again: only the queue still names it.
void open_save(const Event& e) {
    for (const event_lane::Queued& q : event_lane::scenes(g_base)) {
        if (q.event != e.event || q.scene != static_cast<uint16_t>(e.scene)) continue;
        guest::wr<uint32_t>(q.rec + L::kQueueRecScene, L::kNoScene);
        NXLOG_W(kTag, "events: %s no longer keeps the world from saving; %s", name(e).c_str(),
                e.recorded ? "it is recorded" : "nothing of it is recorded, it can be played again");
    }
}

}  // namespace

void start(uint64_t base) {
    stop();
    g_base = base;
}

void stop() {
    g_base = 0;
    g_ev = {};
    g_queued_s = 0;
    g_queued_said = false;
    g_stop_played.clear();
    g_stopping = g_holds = g_stuck = false;
}

void on_dispatch() {
    if (!g_base || !L::kQueueRecRequiredMode) return;
    for (const event_lane::Queued& q : event_lane::scenes(g_base)) {
        const uint64_t at = q.rec + L::kQueueRecRequiredMode;
        const uint32_t mode = guest::rd<uint32_t>(at);
        if (mode >= L::kModeCount) continue;
        guest::wr<uint32_t>(at, L::kNoMode);
        NXLOG_I(kTag, "events: event %u, scene %u is for a player with screen %u open; the server has no screens, it starts without one", q.event, q.scene,
                mode);
    }
}

bool refuses(uint64_t rec) {
    if (!g_base || !g_stopping || !guest::ok(rec, L::kQueueRecSize)) return false;
    const uint16_t event = guest::rd<uint16_t>(rec + L::kQueueRecId), scene = guest::rd<uint16_t>(rec + L::kQueueRecScene);
    if (scene < 1 || scene > L::kSceneIdMax) return false;   // only a scene keeps the world from saving
    const auto it = g_stop_played.find({event, scene});
    if (it == g_stop_played.end()) return false;
    if (++it->second == 1)
        NXLOG_W(kTag, "events: event %u scene %u is asked for again while the server stops: refused, or the world could not be saved", event, scene);
    return true;
}

void began(uint16_t event, uint32_t scene) {
    ended();
    g_ev.on = true;
    g_ev.trip = std::find(std::begin(L::kTripEvents), std::end(L::kTripEvents), event) != std::end(L::kTripEvents);
    g_ev.event = event;
    g_ev.scene = scene;
    g_ev.began_s = g_ev.moved_s = g_ev.stage_s = now_s();
}

bool wait(const char* why) {
    if (g_ev.stage != Stage::Plays) return false;
    const double now = now_s();
    if (g_ev.wait_s == 0) {
        g_ev.wait_s = now;
        NXLOG_I(kTag, "events: %s waits before its first command, at most %.0f s: %s", name(g_ev).c_str(), kWaitSeconds, why);
    }
    g_ev.moved_s = now;
    if (now - g_ev.wait_s <= kWaitSeconds && !g_stopping) return true;
    cut(why);
    return false;
}

void cut(const std::string& why) {
    if (g_ev.stage != Stage::Plays) return;
    g_ev.why = why;
    to(Stage::Cut);
    g_ev.cut_s = g_ev.stage_s;
    if (g_stopping) g_stop_played.try_emplace({g_ev.event, static_cast<uint16_t>(g_ev.scene)});   // its cause may ask again before it is over
    const Runner r = event_lane::runner(g_base);
    NXLOG_W(kTag, "events: %s goes on without a player after %.1f s (%s); %s; not run yet: %s", name(g_ev).c_str(), now_s() - g_ev.began_s,
            why.c_str(), event_lane::line(r).c_str(), rest(r).c_str());
}

bool is_cut() { return g_ev.stage == Stage::Cut; }

std::string rest() {
    const Runner r = event_lane::runner(g_base);
    return r.busy() ? rest(r) : "no event runs";
}

Step command(uint64_t track, uint64_t cmd, Run run) {
    if (g_ev.stage != Stage::Cut) return Step::Run;
    const uint32_t id = guest::rd<uint32_t>(cmd);
    const uint64_t step = guest::rd<uint64_t>(track + L::kTrackHandlerStep);
    const double now = now_s();
    Held& h = g_ev.held[track];
    if (h.cmd != cmd) {
        h = {cmd, step, now};
        return run == Run::Server ? Step::Run : Step::Wait;   // one left out per tick: a script may loop until it gets another answer
    }
    if (h.step != step) h.step = step, h.since = now;
    if (run == Run::Server && now - h.since < (g_stopping ? kStopHangSeconds : kHangSeconds)) return Step::Run;
    if (!g_ev.lost.contains(id) || run == Run::Server)
        NXLOG_W(kTag, "events: %s command %s (%s) is left out: %s", name(g_ev).c_str(), hex(id).c_str(), talk_commands::run_name(run),
                run == Run::Server ? "it does not end" : "it needs a player");
    ++g_ev.lost[id];
    h = {};
    return Step::Skip;
}

void is_trip() { g_ev.trip = true; }

void game_frame(bool stage_up, bool talk, bool busy) {
    if (!g_base) return;
    g_holds = busy || !event_lane::scenes(g_base).empty();
    const Runner r = event_lane::runner(g_base);
    if (!r.busy()) {
        if (g_ev.on) ended();
        return queued_frame(stage_up, talk || busy, r);
    }
    if (g_queued_said) NXLOG_I(kTag, "events: the game goes on after %.0f s: %s", now_s() - g_queued_s, event_lane::line(r).c_str());
    g_queued_s = 0;
    g_queued_said = false;
    if (!g_ev.on || g_ev.event != r.event) began(r.event, r.scene);   // it ran before anyone looked
    Event& e = g_ev;
    const double now = now_s();
    if (!stage_up) {
        e.moved_s = e.stage_s = now;
        return;
    }
    const uint64_t print = print_of(r);
    if (print != e.print || (talk && e.stage == Stage::Plays)) e.print = print, e.moved_s = now;
    if (r.now == L::kRunnerRecord ? r.next > L::kRunnerRecord : r.now > L::kRunnerRecord && r.now < L::kRunnerCleanUp) e.recorded = true;
    const double state_limit = g_stopping ? kStopStateSeconds : kStateSeconds;
    if (e.stage == Stage::Plays) {
        if (talk) return;
        const double still = now - e.moved_s, limit = !e.trip ? kStallSeconds : g_stopping ? kStopTripSeconds : kTripSeconds;
        if (still > limit) cut("no progress for " + std::to_string(static_cast<int>(still)) + " s");
        else if (!e.trip && g_stopping) cut("the server is stopping");
        else if (!e.trip && now - e.began_s > kSceneSeconds) cut("it runs for " + std::to_string(static_cast<int>(now - e.began_s)) + " s");
        return;
    }
    if (e.stage == Stage::Cut) {
        if (r.next >= L::kRunnerRecord) return to(r.next >= L::kRunnerCleanUp ? Stage::CleanUp : Stage::Record);   // its own end
        if (now - e.stage_s <= (g_stopping ? kStopCutSeconds : kCutSeconds)) return;
        NXLOG_W(kTag, "events: %s is recorded as played without its rest; NOT run: %s", name(e).c_str(), rest(r).c_str());
        to(Stage::Record);
    }
    if (e.stage == Stage::Record) {
        if (r.next >= L::kRunnerCleanUp) return to(Stage::CleanUp);
        if (r.next < L::kRunnerRecord) guest::wr<uint32_t>(r.at + L::kRunnerNext, L::kRunnerRecord);
        if (now - e.stage_s <= state_limit) return;
        if (!e.recorded) {
            NXLOG_E(kTag, "events: %s does not record: %s; %s. The world cannot be saved with it: its story would wait for this scene for ever",
                    name(e).c_str(), event_lane::line(r).c_str(), rest(r).c_str());
            g_stuck = true;
            return to(Stage::Stuck);
        }
        guest::wr<uint32_t>(r.at + L::kRunnerNext, L::kRunnerCleanUp);
        NXLOG_W(kTag, "events: %s is recorded, but what follows it did not finish in %.0f s and is LOST: %s", name(e).c_str(), state_limit,
                event_lane::line(r).c_str());
        return to(Stage::CleanUp);
    }
    if (e.stage == Stage::CleanUp && now - e.stage_s > state_limit) {
        NXLOG_E(kTag, "events: the clean-up of %s does not end: %s", name(e).c_str(), event_lane::line(r).c_str());
        open_save(e);
        to(Stage::Stuck);
    }
}

void stopping() { g_stopping = true; }
bool is_stopping() { return g_stopping; }
bool holds_save() { return g_holds; }
bool stuck() { return g_stuck; }

}  // namespace nxrt::games::pkp::world::server::scene_limits
