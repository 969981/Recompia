// SPDX-License-Identifier: GPL-3.0-or-later
// World server: talks run by the server (pkp_world_talks.h).
#include "world/server/pkp_world_talks.h"

#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <optional>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_talk_window.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::server::talks {
namespace {

using proto::kTag;
namespace L = layout;
constexpr unsigned kLanes = L::kTalkLanes;
constexpr uint32_t kIdle = 9;                    // runner states >= 9 are idle
constexpr std::array<unsigned, kLanes> kLaneOrder = {1, 0};
static_assert(kLanes == talk_window::kLanes, "one window per lane");

struct Talk {
    uint32_t id = 0;
    unsigned slot = 0;
    uint16_t chara = 0, client_actor = 0, actor_id = 0;
    int lane = -1;
    double asked_s = 0, started_s = 0, wait_s = 0, orphan_s = 0;
    uint32_t wait_seq = 0;
    bool seen_busy = false, told_queued = false, orphan = false, forced = false, skip_set = false;
    std::string orphan_why;
    std::map<uint32_t, uint64_t> cmds;   // command id -> dispatches
    uint64_t last_track = 0, last_cmd = 0, ticks = 0;
    unsigned answered = 0, defaulted = 0;
    uint64_t last_trace = ~0ull, trace_repeats = 0;   // the dispatcher trace (command, steps, result) and how often it repeated
    uint64_t camera_ends = 0;                         // lane 1 event-camera moves ended here (end_camera_move)
};

uint64_t g_base = 0;
// shared (g_mu)
std::mutex g_mu;
std::vector<std::pair<unsigned, proto::Intent>> g_asks_in;
std::vector<std::pair<unsigned, proto::Answer>> g_answers_in;
std::vector<std::pair<unsigned, std::string>> g_gone_in;
std::array<std::string, players::kSlots> g_names_in;
std::array<bool, players::kSlots> g_seated_in{};
std::vector<Out> g_out;
std::vector<std::string> g_status;
// game thread
std::deque<Talk> g_queue;
std::array<std::optional<Talk>, kLanes> g_lanes;
std::array<std::string, players::kSlots> g_names;
std::array<bool, players::kSlots> g_seated{};
std::array<bool, kLanes> g_tick_in{}, g_dispatch_in{}, g_dispatch_orig{};
uint32_t g_ids = 0;
uint64_t g_started = 0, g_ended = 0, g_refused = 0, g_act_fail = 0;
double g_status_s = 0;

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

std::string who(unsigned slot) { return g_names[slot].empty() ? "slot " + std::to_string(slot) : g_names[slot] + " (slot " + std::to_string(slot) + ")"; }

uint64_t runners() { return guest::deref(g_base + L::kEventRunners); }
uint64_t queue() { return guest::deref(g_base + L::kEventQueue); }
uint64_t runner(unsigned lane) {
    const uint64_t er = runners();
    return er ? er + lane * L::kRunnerSize : 0;
}

struct LaneState {
    uint32_t now = kIdle, next = kIdle, pending = 0;
    uint16_t event = 0;
    bool busy() const { return now < kIdle || next < kIdle || pending; }
};
LaneState lane_state(unsigned lane) {
    LaneState s;
    const uint64_t r = runner(lane), q = queue();
    if (!guest::ok(r, L::kRunnerSize) || !guest::ok(q + lane * L::kQueueSlot, L::kQueuePending + 4)) return s;
    s.now = guest::rd<uint32_t>(r + L::kRunnerNow);
    s.next = guest::rd<uint32_t>(r + L::kRunnerNext);
    s.event = guest::rd<uint16_t>(r + L::kRunnerEvent);
    s.pending = guest::rd<uint32_t>(q + lane * L::kQueueSlot + L::kQueuePending);
    return s;
}
std::string lane_line(unsigned lane) {
    const LaneState s = lane_state(lane);
    char t[96];
    std::snprintf(t, sizeof t, "runner state %u asked %u event %u, %u pending", s.now, s.next, s.event, s.pending);
    return t;
}

// The lane a runner pointer is, or -1.
int lane_of_runner(uint64_t r) {
    const uint64_t er = runners();
    if (!er || r < er) return -1;
    const uint64_t d = r - er;
    return d % L::kRunnerSize == 0 && d / L::kRunnerSize < kLanes ? static_cast<int>(d / L::kRunnerSize) : -1;
}

void emit(unsigned slot, const proto::Present& p) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.push_back({slot, p});
}

// To the causer and (not a Cue) to every seated player whose body is within kWatchRadius of the causer's.
void present(const Talk& t, proto::Present p) {
    p.talk = t.id;
    p.causer = static_cast<uint8_t>(t.slot);
    p.lane = static_cast<uint8_t>(t.lane < 0 ? 0xff : t.lane);
    p.chara = t.chara;
    p.flags = 0;
    emit(t.slot, p);
    if (p.type == proto::PresentType::Cue || p.type == proto::PresentType::Queued) return;
    float at[4] = {};
    if (!players::position(players::in_slot(g_base, t.slot), at)) return;
    p.flags = proto::kPresentWatcher;
    for (unsigned s = 0; s < players::kSlots; ++s) {
        float o[4] = {};
        if (s == t.slot || !g_seated[s] || !players::position(players::in_slot(g_base, s), o)) continue;
        const float dx = o[0] - at[0], dy = o[1] - at[1], dz = o[2] - at[2];
        if (std::sqrt(dx * dx + dy * dy + dz * dz) > kWatchRadius) continue;
        if (p.type == proto::PresentType::Start)
            NXLOG_I(kTag, "talks: talk %u: %s watches (%.0f units from the causer)", t.id, who(s).c_str(), std::sqrt(dx * dx + dy * dy + dz * dz));
        emit(s, p);
    }
}

void end_present(const Talk& t, const std::string& why) {
    proto::Present p;
    p.type = proto::PresentType::End;
    p.why = why;
    present(t, p);
}

// What the bound lanes' windows showed: a Present each, for the lane's talk.
void route_shown() {
    for (talk_window::Shown& s : talk_window::take()) {
        if (s.lane >= kLanes || !g_lanes[s.lane]) {
            NXLOG_I(kTag, "talks: lane %u window %s with no talk of ours there: dropped", s.lane, proto::present_name(s.type));
            continue;
        }
        proto::Present p;
        p.type = s.type;
        p.seq = s.seq;
        p.mode = s.mode;
        p.msg = std::move(s.msg);
        p.choice_kinds = std::move(s.kinds);
        p.choice_ids = std::move(s.ids);
        std::memcpy(p.choice_tail, s.tail, sizeof p.choice_tail);
        p.value = s.value;
        present(*g_lanes[s.lane], std::move(p));
    }
}

std::string cmds_line(const Talk& t) {
    std::string s;
    char b[32];
    for (const auto& [id, n] : t.cmds) {
        std::snprintf(b, sizeof b, "%s0x%x x%llu", s.empty() ? "" : ", ", id, static_cast<unsigned long long>(n));
        s += b;
    }
    return s.empty() ? "none" : s;
}

void end(unsigned lane, const std::string& why) {
    route_shown();
    Talk& t = *g_lanes[lane];
    const std::string census = talk_window::census(lane);
    if (t.skip_set) {
        const uint64_t r = runner(lane);
        if (guest::ok(r, L::kRunnerSize)) guest::wr<uint16_t>(r + L::kRunnerSkip, guest::rd<uint16_t>(r + L::kRunnerSkip) & ~uint16_t{1});
    }
    talk_window::unbind(lane);
    route_shown();
    ++g_ended;
    NXLOG_I(kTag, "talks: talk %u of %s with resident %u on lane %u over after %.1f s: %s; %llu ticks, %u answers (%u by default)%s; commands: %s; "
                  "window: %s; lane now %s",
            t.id, who(t.slot).c_str(), t.chara, lane, now_s() - t.started_s, why.c_str(), static_cast<unsigned long long>(t.ticks), t.answered,
            t.defaulted, t.orphan ? (", orphaned: " + t.orphan_why).c_str() : "", cmds_line(t).c_str(), census.c_str(), lane_line(lane).c_str());
    end_present(t, why);
    g_lanes[lane].reset();
}

void orphan(Talk& t, const std::string& why) {
    if (t.orphan) return;
    t.orphan = true;
    t.orphan_s = now_s();
    t.orphan_why = why;
    NXLOG_I(kTag, "talks: talk %u of %s on lane %d orphaned (%s): its waits get their default answers and the runner's skip bit is set; it must end "
                  "within %.0f s",
            t.id, who(t.slot).c_str(), t.lane, why.c_str(), kOrphanSeconds);
}

void set_skip(Talk& t, uint64_t r) {
    if (!t.orphan || !guest::ok(r, L::kRunnerSize)) return;
    const uint16_t f = guest::rd<uint16_t>(r + L::kRunnerSkip);
    if (!(f & 1)) {
        guest::wr<uint16_t>(r + L::kRunnerSkip, static_cast<uint16_t>(f | 1));
        t.skip_set = true;
    }
}

// A runner tick or queue dispatch of a lane with our talk: the original inside the causer's scope (body in the lane's PM slot).
uint64_t scoped(::Ctx* c, unsigned lane, std::array<bool, kLanes>& guard, uint64_t fn, uint64_t a0, uint64_t a1) {
    Talk& t = *g_lanes[lane];
    uint64_t r = 0;
    std::string why;
    guard[lane] = true;
    // Only x0 / x1 set: the other argument registers keep the caller's values, as in the game's own call.
    const bool ok = actions::act(c, t.slot, lane, "talk", [&] { r = guest::call_n<2>(c, g_base + fn, {a0, a1}); }, &why);
    if (!ok) {
        if (++g_act_fail <= 5 || g_act_fail % 600 == 0)
            NXLOG_W(kTag, "talks: talk %u lane %u: no acting scope for %s (%s): the lane ran with the server's own body (%llu)", t.id, lane,
                    who(t.slot).c_str(), why.c_str(), static_cast<unsigned long long>(g_act_fail));
        r = guest::call_n<2>(c, g_base + fn, {a0, a1});
        orphan(t, "no acting scope: " + why);
    }
    guard[lane] = false;
    return r;
}

int on_runner_tick(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    const int lane = lane_of_runner(c->x[0]);
    if (lane < 0 || !g_lanes[lane] || g_tick_in[lane]) return 0;
    Talk& t = *g_lanes[lane];
    ++t.ticks;
    set_skip(t, c->x[0]);
    c->x[0] = scoped(c, static_cast<unsigned>(lane), g_tick_in, L::kRunnerTick, c->x[0], 0);
    return 1;
}

int on_queue_dispatch(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    const unsigned lane = static_cast<unsigned>(c->x[1]);
    if (lane >= kLanes || !g_lanes[lane] || g_dispatch_in[lane]) return 0;
    c->x[0] = scoped(c, lane, g_dispatch_in, L::kQueueDispatch, c->x[0], lane);
    return 1;
}

// A message held at step 1 (layout kLaneStates / kRunnerHoldMotion): which of its two holds is up, from the next log.
void log_hold(::Ctx* c, const Talk& t, unsigned lane, uint64_t runner) {
    const uint64_t states = guest::rd<uint64_t>(g_base + L::kLaneStates);
    const uint64_t st = states ? states + lane * L::kLaneStateStride : 0;
    const int mode = st && guest::ok(st + L::kLaneStateMode, 4) ? guest::rd<int32_t>(st + L::kLaneStateMode) : -1;
    const int busy = st && guest::ok(st + L::kLaneStateBusy, 1) ? guest::rd<uint8_t>(st + L::kLaneStateBusy) : -1;
    const uint32_t hold = guest::rd<uint32_t>(runner + L::kRunnerHoldMotion);
    const uint64_t pm = guest::rd<uint64_t>(g_base + L::kPlayerManager);
    const uint64_t body = pm ? guest::rd<uint64_t>(pm + L::kManagerPlayer + (lane ? 8 : 0)) : 0;
    long long motion = -1;
    if (body && ((hold - 1) & 0xffff) < 2000) motion = static_cast<long long>(guest::call(c, g_base + L::kBodyMotion, body) & 0xffff);
    NXLOG_I(kTag, "talks: talk %u lane %u message held at step 1 (%llu repeats): lane state mode %d busy %d (holds when mode 1 and busy); "
            "hold motion %u, body 0x%llx motion %lld (holds when equal)", t.id, lane, static_cast<unsigned long long>(t.trace_repeats), mode,
            busy, hold, static_cast<unsigned long long>(body), motion);
}

// A message on a lane other than 0 waits at step 1 for that slot's event camera to finish its move (layout kLaneStates), and offline
// the game ticks only slot 0's camera, so it never does (run 6). The server has no view: the move is ended here (its busy byte
// cleared) before the message's step 1 runs. Each client moves its own camera.
void end_camera_move(Talk& t, unsigned lane, uint64_t track) {
    if (lane == 0 || guest::rd<uint32_t>(track + L::kTrackStep) != 1) return;
    const uint64_t states = guest::rd<uint64_t>(g_base + L::kLaneStates);
    if (!states) return;
    const uint64_t st = states + lane * L::kLaneStateStride;
    if (!guest::ok(st + L::kLaneStateBusy, 1) || guest::rd<int32_t>(st + L::kLaneStateMode) != 1 || !guest::rd<uint8_t>(st + L::kLaneStateBusy))
        return;
    guest::wr<uint8_t>(st + L::kLaneStateBusy, 0);
    if (++t.camera_ends <= 3 || t.camera_ends % 100 == 0)
        NXLOG_I(kTag, "talks: talk %u lane %u: slot %u's event camera move ended by the server (nothing ticks that camera here; %llu so far "
                "this talk), so the message goes on", t.id, lane, lane, static_cast<unsigned long long>(t.camera_ends));
}

// The script dispatcher: every command of a talk's lane counted; a new (track, command) pair is a Cue. The dispatch itself runs here
// (under a guard) so its result and the track's step (the message body's step machine) are logged whenever they change: where a
// command waits shows in the log.
int on_dispatch(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    const uint64_t track = c->x[0], cmd = c->x[1];
    if (!guest::ok(track + L::kTrackRunner, 8) || !guest::ok(cmd, 4)) return 0;
    const uint64_t r = guest::rd<uint64_t>(track + L::kTrackRunner);
    if (!guest::ok(r + L::kRunnerSlot, 1)) return 0;
    const unsigned lane = guest::rd<uint8_t>(r + L::kRunnerSlot);
    if (lane >= kLanes || !g_lanes[lane] || g_dispatch_orig[lane]) return 0;
    Talk& t = *g_lanes[lane];
    const uint32_t id = guest::rd<uint32_t>(cmd);
    end_camera_move(t, lane, track);
    const uint32_t step0 = guest::rd<uint32_t>(track + L::kTrackStep);
    g_dispatch_orig[lane] = true;
    const uint64_t ret = guest::call_n<2>(c, g_base + L::kScriptDispatch, {track, cmd});
    g_dispatch_orig[lane] = false;
    const uint32_t step1 = guest::rd<uint32_t>(track + L::kTrackStep);
    const uint64_t trace = uint64_t{id} | uint64_t{step0 & 0xff} << 32 | uint64_t{step1 & 0xff} << 40 | (ret & 0xff) << 48;
    if (trace != t.last_trace) {
        NXLOG_I(kTag, "talks: talk %u lane %u command 0x%x: step %u -> %u, dispatch says %llu (the previous state repeated %llu times)", t.id, lane, id,
                step0, step1, static_cast<unsigned long long>(ret & 0xff), static_cast<unsigned long long>(t.trace_repeats));
        t.last_trace = trace;
        t.trace_repeats = 0;
    } else ++t.trace_repeats;
    if (step0 == 1 && step1 == 1 && (ret & 0xff) == 1 && (t.trace_repeats == 1 || t.trace_repeats % 600 == 60)) log_hold(c, t, lane, r);
    c->x[0] = ret;
    ++t.cmds[id];
    if (track != t.last_track || cmd != t.last_cmd) {
        t.last_track = track;
        t.last_cmd = cmd;
        if (t.cmds[id] == 1)
            NXLOG_I(kTag, "talks: talk %u lane %u runs command 0x%x (%u) first (track 0x%llx, step %u)", t.id, lane, id, id,
                    static_cast<unsigned long long>(track), guest::rd<uint32_t>(track + L::kTrackStep));
        proto::Present p;
        p.type = proto::PresentType::Cue;
        p.value = id;
        present(t, p);
    }
    return 1;   // the dispatch ran above
}

void refuse(unsigned slot, const proto::Intent& in, const std::string& why) {
    ++g_refused;
    NXLOG_I(kTag, "talks: talk intent %u from %s (resident %u) refused: %s", in.seq, who(slot).c_str(), in.chara, why.c_str());
    proto::Present p;
    p.type = proto::PresentType::End;
    p.why = why;
    p.talk = 0;
    p.causer = static_cast<uint8_t>(slot);
    p.lane = 0xff;
    p.chara = in.chara;
    emit(slot, p);
}

bool has_talk(unsigned slot) {
    for (const auto& l : g_lanes)
        if (l && l->slot == slot) return true;
    for (const Talk& t : g_queue)
        if (t.slot == slot) return true;
    return false;
}

int free_lane() {
    for (unsigned lane : kLaneOrder)
        if (!g_lanes[lane] && !lane_state(lane).busy()) return static_cast<int>(lane);
    return -1;
}

// The game's talk start for the causer's body on the lane, then the contents notice (the press handler's own pair).
void start(::Ctx* c, Talk t, unsigned lane) {
    const uint64_t actor = residents::actor_of(g_base, t.chara);
    if (!actor) {
        Talk gone = t;
        NXLOG_I(kTag, "talks: talk %u of %s: resident %u is gone from the server's stage", t.id, who(t.slot).c_str(), t.chara);
        end_present(gone, "the resident is not there");
        return;
    }
    t.actor_id = guest::rd<uint16_t>(actor + L::kPlayerActorId);
    t.lane = static_cast<int>(lane);
    t.started_s = now_s();
    const std::string before = lane_line(lane);
    g_lanes[lane] = t;
    talk_window::bind(lane);
    const uint64_t ctx = guest::deref(guest::deref(g_base + L::kTalkCtxGot));
    uint64_t r = 0, notice = 0;
    std::string why;
    const bool ok = ctx && actions::act(c, t.slot, lane, "talk start", [&] {
        const uint64_t sp = guest::scratch(c, 0x200);
        guest::wr<uint16_t>(sp + 0x10, t.actor_id);
        r = guest::call_n<4>(c, g_base + L::kTalkStart, {ctx, lane, sp + 0x10, 1}, sp);
        if (!(r & 1)) return;
        const uint64_t gm = guest::deref(guest::deref(g_base + L::kGameManagerGot));
        const uint64_t contents = gm ? guest::deref(gm + L::kGameContents) : 0;
        if (contents) notice = 1 | (guest::call(c, g_base + L::kTalkedNotice, contents, sp + 0x10, 0, 0, 0, sp) << 1);
    }, &why);
    if (!ok || !(r & 1)) {
        if (ctx && ok) why = "the game's talk start said no (the selector: out of reach, or nothing to say)";
        else if (!ctx) why = "no talk context";
        NXLOG_I(kTag, "talks: talk %u of %s with resident %u (actor 0x%llx id 0x%x, client id 0x%x) on lane %u not started: %s; lane %s", t.id,
                who(t.slot).c_str(), t.chara, static_cast<unsigned long long>(actor), t.actor_id, t.client_actor, lane, why.c_str(), lane_line(lane).c_str());
        talk_window::unbind(lane);
        talk_window::take();
        g_lanes[lane].reset();
        end_present(t, why);
        return;
    }
    ++g_started;
    NXLOG_I(kTag, "talks: talk %u of %s with resident %u (actor 0x%llx id 0x%x, client id 0x%x) started on lane %u after %.1f s in the queue "
                  "(contents notice %s); lane before %s, now %s",
            t.id, who(t.slot).c_str(), t.chara, static_cast<unsigned long long>(actor), t.actor_id, t.client_actor, lane, t.started_s - t.asked_s,
            notice ? "sent" : "not sent (no contents)", before.c_str(), lane_line(lane).c_str());
    proto::Present p;
    p.type = proto::PresentType::Start;
    present(*g_lanes[lane], p);
}

void default_answer(Talk& t, unsigned lane, const talk_window::Wait& w, const char* why) {
    proto::Answer a;
    a.talk = t.id;
    a.seq = w.seq;
    if (w.type == proto::PresentType::Choices) {
        a.type = proto::AnswerType::Choice;
        a.index = static_cast<uint8_t>(w.cancel < w.n ? w.cancel : 0);
    }
    std::string err;
    const bool ok = talk_window::answer(lane, a, &err);
    ++t.defaulted;
    NXLOG_I(kTag, "talks: talk %u lane %u %s %u gets its default answer (%s) because %s%s", t.id, lane,
            w.type == proto::PresentType::Choices ? "choice list" : "message", w.seq,
            w.type == proto::PresentType::Choices ? ("index " + std::to_string(a.index)).c_str() : "advance", why,
            ok ? "" : (": NOT taken, " + err).c_str());
}

void progress(unsigned lane, double now) {
    Talk& t = *g_lanes[lane];
    const LaneState s = lane_state(lane);
    if (s.busy() && !t.seen_busy) {
        t.seen_busy = true;
        NXLOG_I(kTag, "talks: talk %u lane %u busy after %.2f s: %s", t.id, lane, now - t.started_s, lane_line(lane).c_str());
    }
    if (t.seen_busy && !s.busy()) return end(lane, t.orphan ? "ended as an orphan" : "done");
    if (!t.seen_busy && now - t.started_s > kStartSeconds) return end(lane, "never ran (the lane did not get busy)");
    if (!t.orphan && now - t.started_s > kTalkSeconds) orphan(t, "ran longer than " + std::to_string(static_cast<int>(kTalkSeconds)) + " s");
    if (t.orphan && !t.forced && now - t.orphan_s > kOrphanSeconds) {
        t.forced = true;
        const uint64_t r = runner(lane);
        if (guest::ok(r, L::kRunnerSize)) guest::wr<uint32_t>(r + L::kRunnerNext, kIdle);
        NXLOG_W(kTag, "talks: orphaned talk %u on lane %u did not end within %.0f s: its runner is asked to stop (state asked for set %u); lane %s",
                t.id, lane, kOrphanSeconds, kIdle, lane_line(lane).c_str());
    }
    if (t.forced && now - t.orphan_s > 2 * kOrphanSeconds) return end(lane, "given up (the runner would not stop)");
    talk_window::Wait w;
    if (!talk_window::waiting(lane, &w)) return;
    if (w.seq != t.wait_seq) {
        t.wait_seq = w.seq;
        t.wait_s = now;
    }
    if (t.orphan) return default_answer(t, lane, w, "the talk is orphaned");
    if (now - t.wait_s > kAnswerSeconds) default_answer(t, lane, w, "the causer did not answer in time");
}

void take_inputs(std::vector<std::pair<unsigned, proto::Intent>>* asks, std::vector<std::pair<unsigned, proto::Answer>>* answers,
                 std::vector<std::pair<unsigned, std::string>>* gone) {
    std::lock_guard<std::mutex> lk(g_mu);
    asks->swap(g_asks_in);
    answers->swap(g_answers_in);
    gone->swap(g_gone_in);
    g_names = g_names_in;
    g_seated = g_seated_in;
}

void on_gone(unsigned slot, const std::string& why) {
    for (auto it = g_queue.begin(); it != g_queue.end();) {
        if (it->slot != slot) {
            ++it;
            continue;
        }
        NXLOG_I(kTag, "talks: queued talk %u of %s dropped: %s", it->id, who(slot).c_str(), why.c_str());
        it = g_queue.erase(it);
    }
    for (auto& l : g_lanes)
        if (l && l->slot == slot) orphan(*l, why);
}

void on_answer(unsigned slot, const proto::Answer& a) {
    for (unsigned lane = 0; lane < kLanes; ++lane) {
        if (!g_lanes[lane] || g_lanes[lane]->slot != slot) continue;
        Talk& t = *g_lanes[lane];
        if (a.talk != t.id) break;
        std::string why;
        if (!talk_window::answer(lane, a, &why)) {
            NXLOG_I(kTag, "talks: answer of %s to talk %u seq %u not taken: %s", who(slot).c_str(), a.talk, a.seq, why.c_str());
            return;
        }
        ++t.answered;
        NXLOG_I(kTag, "talks: talk %u lane %u: %s answers %u with %s%s (%.1f s after it was shown)", t.id, lane, who(slot).c_str(), a.seq,
                a.type == proto::AnswerType::Choice ? "pick " : a.type == proto::AnswerType::Text ? "text" : "advance",
                a.type == proto::AnswerType::Choice ? std::to_string(a.index).c_str() : "", now_s() - t.wait_s);
        return;
    }
    NXLOG_I(kTag, "talks: answer of %s to talk %u seq %u: no such talk of it runs (ended or orphaned): dropped", who(slot).c_str(), a.talk, a.seq);
}

void on_ask(unsigned slot, const proto::Intent& in, bool up, double now) {
    if (!up) return refuse(slot, in, "no stage on the server");
    if (has_talk(slot)) return refuse(slot, in, "a talk of yours is still running or waiting");
    if (!residents::actor_of(g_base, in.chara)) return refuse(slot, in, "resident " + std::to_string(in.chara) + " is not on the server's stage");
    Talk t;
    t.id = ++g_ids;
    t.slot = slot;
    t.chara = in.chara;
    t.client_actor = in.actor;
    t.asked_s = now;
    NXLOG_I(kTag, "talks: talk %u asked by %s (intent %u): resident %u (client actor id 0x%x); lane 0 %s; lane 1 %s", t.id, who(slot).c_str(), in.seq,
            in.chara, in.actor, lane_line(0).c_str(), lane_line(1).c_str());
    g_queue.push_back(std::move(t));
}

void status(double now) {
    if (now - g_status_s < 1.0) return;
    g_status_s = now;
    std::vector<std::string> v;
    for (unsigned lane = 0; lane < kLanes; ++lane) {
        std::string l = "lane " + std::to_string(lane) + ": ";
        if (g_lanes[lane]) {
            const Talk& t = *g_lanes[lane];
            char b[160];
            std::snprintf(b, sizeof b, "talk %u of %s with resident %u, %.0f s%s; ", t.id, who(t.slot).c_str(), t.chara, now - t.started_s,
                          t.orphan ? ", orphaned" : "");
            l += b;
        } else l += "no talk of ours; ";
        v.push_back(l + lane_line(lane));
    }
    v.push_back("talk queue: " + std::to_string(g_queue.size()) + " waiting; " + std::to_string(g_started) + " started, " + std::to_string(g_ended) +
                " ended, " + std::to_string(g_refused) + " refused");
    std::lock_guard<std::mutex> lk(g_mu);
    g_status = std::move(v);
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    talk_window::install(hooks, base);
    hooks.add_entry(base + L::kRunnerTick, &on_runner_tick);
    hooks.add_entry(base + L::kQueueDispatch, &on_queue_dispatch);
    hooks.add_entry(base + L::kScriptDispatch, &on_dispatch);
    NXLOG_I(kTag, "talks: up (%u lanes, lane 1 first; queue %.0f s, start %.0f s, answer %.0f s, talk %.0f s, orphan %.0f s; watchers within %.0f)",
            kLanes, kQueueSeconds, kStartSeconds, kAnswerSeconds, kTalkSeconds, kOrphanSeconds, kWatchRadius);
}

void stop() {
    NXLOG_I(kTag, "talks: stop: %llu started, %llu ended, %llu refused, %zu queued", static_cast<unsigned long long>(g_started),
            static_cast<unsigned long long>(g_ended), static_cast<unsigned long long>(g_refused), g_queue.size());
    g_base = 0;
    talk_window::stop();
    g_queue.clear();
    for (auto& l : g_lanes) l.reset();
    std::lock_guard<std::mutex> lk(g_mu);
    g_asks_in.clear();
    g_answers_in.clear();
    g_gone_in.clear();
    g_out.clear();
}

void push(unsigned slot, const proto::Intent& in) {
    if (slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_asks_in.push_back({slot, in});
}

void answer(unsigned slot, const proto::Answer& a) {
    if (slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_answers_in.push_back({slot, a});
}

void seat(unsigned slot, const std::string& name) {
    if (slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_names_in[slot] = name;
    g_seated_in[slot] = true;
}

void gone(unsigned slot, const char* why) {
    if (slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_seated_in[slot] = false;
    g_gone_in.push_back({slot, why});
}

std::vector<Out> take() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<Out> v;
    v.swap(g_out);
    return v;
}

std::vector<std::string> status_lines() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_status;
}

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base) return;
    std::vector<std::pair<unsigned, proto::Intent>> asks;
    std::vector<std::pair<unsigned, proto::Answer>> answers;
    std::vector<std::pair<unsigned, std::string>> gone_now;
    take_inputs(&asks, &answers, &gone_now);
    const double now = now_s();
    for (const auto& [slot, why] : gone_now) on_gone(slot, why);
    for (const auto& [slot, in] : asks) on_ask(slot, in, stage_up, now);
    route_shown();   // what the game's own lane-0 tick showed this frame goes out before the answers move the windows on
    for (const auto& [slot, a] : answers) on_answer(slot, a);
    if (!stage_up) return status(now);
    for (unsigned lane = 0; lane < kLanes; ++lane)
        if (g_lanes[lane]) progress(lane, now);
    // Lane 1: the game never ticks it offline; its queue dispatch and runner tick here (both go through the scoped hooks above).
    if (g_lanes[1]) {
        const uint64_t q = queue(), r = runner(1);
        if (q && r) {
            guest::call(c, g_base + L::kQueueDispatch, q, 1);
            if (g_lanes[1]) guest::call(c, g_base + L::kRunnerTick, r);
        }
    }
    while (!g_queue.empty()) {
        const int lane = free_lane();
        if (lane < 0) break;
        Talk t = std::move(g_queue.front());
        g_queue.pop_front();
        start(c, std::move(t), static_cast<unsigned>(lane));
    }
    for (size_t i = 0; i < g_queue.size();) {
        Talk& t = g_queue[i];
        if (now - t.asked_s > kQueueSeconds) {
            NXLOG_I(kTag, "talks: talk %u of %s waited %.0f s for a lane: dropped (lane 0 %s; lane 1 %s)", t.id, who(t.slot).c_str(), kQueueSeconds,
                    lane_line(0).c_str(), lane_line(1).c_str());
            end_present(t, "both talk lanes stayed busy");
            g_queue.erase(g_queue.begin() + static_cast<long>(i));
            continue;
        }
        if (!t.told_queued) {
            t.told_queued = true;
            NXLOG_I(kTag, "talks: talk %u of %s waits for a lane: place %zu in the queue (lane 0 %s; lane 1 %s)", t.id, who(t.slot).c_str(), i + 1,
                    lane_line(0).c_str(), lane_line(1).c_str());
            proto::Present p;
            p.type = proto::PresentType::Queued;
            p.value = static_cast<uint32_t>(i + 1);
            p.why = "both talk lanes are busy";
            present(t, p);
        }
        ++i;
    }
    route_shown();
    status(now);
}

}  // namespace nxrt::games::pkp::world::server::talks
