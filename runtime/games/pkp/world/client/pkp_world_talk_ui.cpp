// SPDX-License-Identifier: GPL-3.0-or-later
// World client: a server talk's UI command run on this player's own screen (pkp_world_talk_ui.h).
#include "world/client/pkp_world_talk_ui.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::client::talk_ui {
namespace {

using proto::kTag;
namespace L = layout;
static_assert(proto::kRunnerImage == L::kRunnerSize, "the image is one runner");
constexpr uint64_t kCmdArgs = 8, kCmdCount = 0x10;
constexpr size_t kPatchGap = 8;   // changed runs closer than this are one patch

// The game's UI code for a script's player reads and writes the runner of the runner's slot byte (layout kRunnerSlotReads): with slot 0
// that is runner 0, while the command runs from runner 1 here (runner 0 is the lane the game ticks). So while the command runs, runner 0
// mirrors runner 1's work area (kMirrorFrom..kRunnerSlot; its own header with the lane's states stays, so the game's tick of lane 0 runs
// nothing): what the UI writes into runner 0 is moved into runner 1, what the command writes into runner 1 is copied to runner 0, and
// runner 0 is put back whole at the end. When runner 0 is busy (its lane runs an event of this PC), only its answer area is watched:
// what the UI writes there is moved into runner 1 and runner 0 put back.
constexpr size_t kMirrorFrom = 0x38, kAnswerFrom = 0x1f80, kAnswerTo = 0x2000;
constexpr uint32_t kRunnerIdle = 0xffffffffu;   // runner + kRunnerNow / kRunnerNext of a lane that runs nothing (P6b run 5: -1 / -1)

struct Run {
    uint32_t talk = 0, seq = 0, command = 0, track_at = 0, argc = 0;
    std::vector<uint8_t> image, args, kept, lane0, mirror;   // lane0: runner 0 as it was when the command began; mirror: what runner 0 got
    bool mirrored = false;                                   // runner 0 was idle: it mirrors runner 1's work area
    uint64_t moved = 0, pushed = 0;                          // bytes the UI wrote into runner 0 / bytes the command wrote into runner 1
    bag::Contents before;
    bool bag_ok = false;
    double since = 0;
    uint64_t frames = 0, last = ~0ull;
    uint64_t player = 0;
    uint8_t busy = 0, lock = 0;   // the own player's busy byte and first lock byte before
};

// The field off the pad while the command's screen runs (its press handler and action handlers), as an event has it.
void hold_field(const Run& r) {
    guest::wr<uint8_t>(r.player + L::kPressBusy, 1);
    guest::wr<uint8_t>(r.player + L::kPlayerLocks, 1);
}

uint64_t g_base = 0;
std::optional<Run> g_run;

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

uint64_t runner1() {
    const uint64_t er = guest::deref(g_base + L::kEventRunners);
    return er && guest::ok(er, 2 * L::kRunnerSize) ? er + L::kRunnerSize : 0;
}

void restore(const char* why) {
    const uint64_t r = runner1();
    if (r && g_run->kept.size() == L::kRunnerSize) std::memcpy(reinterpret_cast<void*>(r), g_run->kept.data(), L::kRunnerSize);
    if (r && g_run->mirrored && g_run->lane0.size() == L::kRunnerSize)
        std::memcpy(reinterpret_cast<void*>(r - L::kRunnerSize), g_run->lane0.data(), L::kRunnerSize);
    if (g_run->player && players::in_slot(g_base, 0) == g_run->player) {
        guest::wr<uint8_t>(g_run->player + L::kPressBusy, g_run->busy);
        guest::wr<uint8_t>(g_run->player + L::kPlayerLocks, g_run->lock);
    }
    NXLOG_I(kTag, "talk ui: talk %u wait %u command 0x%x: runner 1 put back (%s) after %.1f s, %llu frames; runner 0 %s (%llu bytes the UI wrote "
                  "there moved to runner 1, %llu bytes of the command mirrored to it)",
            g_run->talk, g_run->seq, g_run->command, why, now_s() - g_run->since, static_cast<unsigned long long>(g_run->frames),
            g_run->mirrored ? "put back whole" : "was busy (answer area watched)", static_cast<unsigned long long>(g_run->moved),
            static_cast<unsigned long long>(g_run->pushed));
    g_run.reset();
}

// Runner 0 and runner 1 (`r`) kept in step (kMirrorFrom above): what the UI wrote into runner 0 since the last sync goes to runner 1;
// then (mirrored) runner 1's work area is copied to runner 0, or (busy) runner 0's answer area is put back.
void sync(uint64_t r) {
    if (g_run->mirror.size() != L::kRunnerSlot) return;
    uint8_t* r0 = reinterpret_cast<uint8_t*>(r - L::kRunnerSize);
    uint8_t* r1 = reinterpret_cast<uint8_t*>(r);
    const size_t from = g_run->mirrored ? kMirrorFrom : kAnswerFrom, to = g_run->mirrored ? L::kRunnerSlot : kAnswerTo;
    const size_t t0 = g_run->track_at, t1 = t0 + proto::kTrackBytes;
    size_t moved = 0, first = 0, pushed = 0;
    for (size_t i = from; i < to; ++i) {
        if (r0[i] == g_run->mirror[i] || (i >= t0 && i < t1)) continue;
        if (!moved++) first = i;
        r1[i] = r0[i];
    }
    for (size_t i = from; i < to; ++i) {
        const uint8_t want = g_run->mirrored ? r1[i] : g_run->mirror[i];
        if (r0[i] != want && g_run->mirrored) ++pushed;
        r0[i] = want;
        g_run->mirror[i] = want;
    }
    g_run->moved += moved;
    g_run->pushed += pushed;
    if (moved)
        NXLOG_I(kTag, "talk ui: talk %u command 0x%x: the UI wrote into runner 0 (%zu bytes from +0x%zx; answer +0x%llx now 0x%x): moved to runner 1",
                g_run->talk, g_run->command, moved, first, static_cast<unsigned long long>(L::kRunnerAnswer), guest::rd<uint32_t>(r + L::kRunnerAnswer));
}

std::vector<proto::UiPatch> patches(uint64_t r) {
    std::vector<proto::UiPatch> v;
    const uint8_t* now = reinterpret_cast<const uint8_t*>(r);
    const size_t t0 = g_run->track_at, t1 = t0 + proto::kTrackBytes;
    size_t i = 0;
    while (i < L::kRunnerSlot) {
        if ((i >= t0 && i < t1) || now[i] == g_run->image[i]) {
            ++i;
            continue;
        }
        size_t end = i + 1, quiet = 0;
        for (size_t j = i + 1; j < L::kRunnerSlot && !(j >= t0 && j < t1) && quiet < kPatchGap; ++j) {
            if (now[j] != g_run->image[j]) {
                end = j + 1;
                quiet = 0;
            } else ++quiet;
        }
        proto::UiPatch p;
        p.at = static_cast<uint16_t>(i);
        p.bytes.assign(now + i, now + end);
        v.push_back(std::move(p));
        i = end;
    }
    return v;
}

void bag_delta(proto::Answer* a) {
    bag::Contents after;
    if (!g_run->bag_ok || !bag::read(g_base, &after)) return;
    std::map<uint32_t, int32_t> d;
    for (const proto::BagSlot& s : g_run->before.slots)
        if (s.count) d[s.item & 0x7fffffffu] -= s.count;
    for (const proto::BagSlot& s : after.slots)
        if (s.count) d[s.item & 0x7fffffffu] += s.count;
    for (const auto& [item, n] : d)
        if (n) a->items.push_back({item, n});
    a->money = static_cast<int32_t>(static_cast<int64_t>(after.money) - static_cast<int64_t>(g_run->before.money));
}

proto::Answer done(::Ctx* c, uint64_t r, uint64_t result, const char* how) {
    proto::Answer a;
    a.talk = g_run->talk;
    a.seq = g_run->seq;
    a.type = proto::AnswerType::UiDone;
    a.text_id = static_cast<uint16_t>(g_run->command);
    a.index = result == 2 ? 2 : 0;
    a.patches = patches(r);
    bag_delta(&a);
    const uint64_t body = players::in_slot(g_base, 0);
    for (const L::UiBodyField& f : L::kUiBodyFields) {
        if (f.command != g_run->command || !body || !guest::ok(body + f.at, f.size)) continue;
        proto::BodyField b;
        b.at = f.at;
        b.size = f.size;
        b.value = f.size == 1 ? guest::rd<uint8_t>(body + f.at) : f.size == 2 ? guest::rd<uint16_t>(body + f.at) : guest::rd<uint32_t>(body + f.at);
        a.fields.push_back(b);
    }
    a.window_up = guest::call(c, g_base + L::kWinUp, 0) & 1;
    size_t bytes = 0;
    for (const proto::UiPatch& p : a.patches) bytes += p.bytes.size();
    std::string items, fields;
    for (const proto::ItemDelta& d : a.items) items += (items.empty() ? "" : ", ") + std::to_string(d.item) + (d.count > 0 ? " +" : " ") + std::to_string(d.count);
    for (const proto::BodyField& f : a.fields) {
        char b[48];
        std::snprintf(b, sizeof b, "%s+0x%x = 0x%x", fields.empty() ? "" : ", ", f.at, f.value);
        fields += b;
    }
    NXLOG_I(kTag, "talk ui: talk %u wait %u command 0x%x %s after %.1f s (%llu frames): result %llu; %zu runner patches (%zu bytes); bag [%s], "
                  "money %+d; body [%s]; own window %s",
            a.talk, a.seq, g_run->command, how, now_s() - g_run->since, static_cast<unsigned long long>(g_run->frames),
            static_cast<unsigned long long>(result), a.patches.size(), bytes, items.c_str(), a.money, fields.c_str(), a.window_up ? "up" : "down");
    return a;
}

}  // namespace

void start_base(uint64_t base) { g_base = base; }

void stop() {
    if (g_run) abandon("the world client stops");
    g_base = 0;
}

bool active() { return g_run.has_value(); }

bool begin(::Ctx* c, uint32_t talk, const proto::Present& p) {
    (void)c;
    if (g_run) abandon("a new ui wait came");
    const uint64_t r = runner1();
    const char* bad = !g_base ? "no game"
                      : !r ? "no event runners here"
                      : p.ui_image.size() != L::kRunnerSize ? "the runner image has the wrong size"
                      : p.ui_track < L::kRunnerTracks || p.ui_track + proto::kTrackBytes > L::kRunnerSlot ? "the track is not inside the runner"
                      : p.value >= L::kScriptCommands ? "no such command"
                      : p.ui_args.size() != std::min<size_t>(p.ui_argc, proto::kUiArgsMax) * 8 ? "the arguments do not match their count"
                      : nullptr;
    if (bad) {
        NXLOG_W(kTag, "talk ui: talk %u wait %u command 0x%x cannot run here: %s", talk, p.seq, p.value, bad);
        return false;
    }
    Run run;
    run.talk = talk;
    run.seq = p.seq;
    run.command = p.value;
    run.track_at = p.ui_track;
    run.argc = p.ui_argc;
    run.image = p.ui_image;
    run.args = p.ui_args;
    run.kept.assign(reinterpret_cast<const uint8_t*>(r), reinterpret_cast<const uint8_t*>(r) + L::kRunnerSize);
    const uint64_t r0 = r - L::kRunnerSize;
    run.lane0.assign(reinterpret_cast<const uint8_t*>(r0), reinterpret_cast<const uint8_t*>(r0) + L::kRunnerSize);
    run.mirror.assign(run.lane0.begin(), run.lane0.begin() + L::kRunnerSlot);
    const uint32_t now0 = guest::rd<uint32_t>(r0 + L::kRunnerNow), next0 = guest::rd<uint32_t>(r0 + L::kRunnerNext);
    run.mirrored = (now0 == 0 || now0 == kRunnerIdle) && (next0 == 0 || next0 == kRunnerIdle);
    run.bag_ok = bag::read(g_base, &run.before);
    run.since = now_s();
    run.player = players::in_slot(g_base, 0);
    if (run.player && (!guest::ok(run.player + L::kPressBusy, 1) || !guest::ok(run.player + L::kPlayerLocks, L::kPlayerLockBytes))) run.player = 0;
    if (run.player) {
        run.busy = guest::rd<uint8_t>(run.player + L::kPressBusy);
        run.lock = guest::rd<uint8_t>(run.player + L::kPlayerLocks);
    }
    std::memcpy(reinterpret_cast<void*>(r), p.ui_image.data(), L::kRunnerSize);
    const uint8_t server_slot = guest::rd<uint8_t>(r + L::kRunnerSlot);
    guest::wr<uint8_t>(r + L::kRunnerSlot, 0);
    guest::wr<uint64_t>(r + p.ui_track + L::kTrackRunner, r);
    // Its states stay the server's (an event runs: offline the game ticks lane 1 never, so nothing runs it but this module).
    // The image says what runs (copied back as the patch base): the slot byte and the track's runner pointer are this PC's.
    std::memcpy(run.image.data(), reinterpret_cast<const void*>(r), L::kRunnerSize);
    g_run = std::move(run);
    sync(r);
    NXLOG_I(kTag, "talk ui: talk %u wait %u: command 0x%x runs on this PC's screen (server lane %u's runner in runner 1 as slot 0, track +0x%x, "
                  "handler step %u, %u args; bag %s; runner 0 %s, subject actor 0x%x)",
            talk, p.seq, p.value, server_slot, p.ui_track, guest::rd<uint32_t>(r + p.ui_track + L::kTrackHandlerStep), p.ui_argc,
            g_run->bag_ok ? "read" : "NOT read (no bag change will be reported)",
            g_run->mirrored ? "idle: it mirrors runner 1's work area" : "busy: only its answer area is watched",
            guest::rd<uint16_t>(r0 + L::kRunnerSubject));
    if (!g_run->mirrored) NXLOG_W(kTag, "talk ui: runner 0 busy (states %u/%u): UI reads of runner 0 see this PC's lane, not the talk", now0, next0);
    return true;
}

std::optional<proto::Answer> frame(::Ctx* c) {
    if (!g_run || !g_base) return std::nullopt;
    const uint64_t r = runner1();
    if (!r) {
        g_run.reset();
        return std::nullopt;
    }
    const uint64_t track = r + g_run->track_at;
    if (now_s() - g_run->since > kUiSeconds) {
        proto::Answer a;
        a.talk = g_run->talk;
        a.seq = g_run->seq;
        a.type = proto::AnswerType::UiDone;
        a.text_id = static_cast<uint16_t>(g_run->command);
        a.window_up = guest::call(c, g_base + L::kWinUp, 0) & 1;
        NXLOG_W(kTag, "talk ui: talk %u wait %u command 0x%x still waits after %.0f s: given up here (result 0, no change sent)", g_run->talk,
                g_run->seq, g_run->command, kUiSeconds);
        restore("given up");
        return a;
    }
    // The talk start never ran here (cut), so the field still takes the pad: the press handler (layout kPressHandler) would take the A
    // a screen of the command waits for (P5b runs 1-4: B reached the bag picker, A never did). The own player is held while it runs.
    if (g_run->player && players::in_slot(g_base, 0) == g_run->player) hold_field(*g_run);
    sync(r);
    const uint64_t sp = guest::scratch(c, 0x600);
    const uint64_t cmd = sp + 0x10, args = sp + 0x40;
    std::memset(reinterpret_cast<void*>(cmd), 0, 0x30);
    guest::wr<uint32_t>(cmd, g_run->command);
    if (!g_run->args.empty()) std::memcpy(reinterpret_cast<void*>(args), g_run->args.data(), g_run->args.size());
    guest::wr<uint64_t>(cmd + kCmdArgs, g_run->args.empty() ? 0 : args);
    guest::wr<uint32_t>(cmd + kCmdCount, g_run->argc);
    const uint64_t res = guest::call_n<2>(c, g_base + L::kScriptDispatch, {track, cmd}, sp) & 0xff;
    ++g_run->frames;
    sync(r);   // what the command wrote this frame is in runner 0 before the UI's next frame reads it
    const uint32_t answer = guest::rd<uint32_t>(r + L::kRunnerAnswer);
    const uint64_t key = res | uint64_t{guest::rd<uint32_t>(track + L::kTrackHandlerStep) & 0xff} << 8 | uint64_t{answer} << 16;
    if (key != g_run->last || g_run->frames % 600 == 0) {
        const uint64_t pl = players::in_slot(g_base, 0);
        NXLOG_I(kTag, "talk ui: talk %u command 0x%x frame %llu: handler step %u, dispatch says %llu, answer handle 0x%x; own player busy %u lock %u "
                "state %u; runner state %u asked %u", g_run->talk, g_run->command, static_cast<unsigned long long>(g_run->frames),
                guest::rd<uint32_t>(track + L::kTrackHandlerStep), static_cast<unsigned long long>(res), answer, pl ? guest::rd<uint8_t>(pl + L::kPressBusy) : 0xffu,
                pl ? guest::rd<uint8_t>(pl + L::kPlayerLocks) : 0xffu, pl ? guest::rd<uint32_t>(pl + L::kPressState) : 0xffffffffu,
                guest::rd<uint32_t>(r + L::kRunnerNow), guest::rd<uint32_t>(r + L::kRunnerNext));
        g_run->last = key;
    }
    if (res == 1) return std::nullopt;
    proto::Answer a = done(c, r, res, "done");
    restore("done");
    return a;
}

void abandon(const char* why) {
    if (!g_run) return;
    restore(why);
}

}  // namespace nxrt::games::pkp::world::client::talk_ui
