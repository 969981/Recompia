// SPDX-License-Identifier: GPL-3.0-or-later
// World client: a server talk's UI command (or cue) run on this player's own screen and lane 0 (pkp_world_talk_ui.h).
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
// Runner 0 keeps its own state words (+kRunnerNow / +kRunnerNext: idle, so the game's tick of lane 0 runs nothing while the command
// runs from here) and its own tail from the slot byte on (slot 0); everything between comes from the server's image.
constexpr size_t kImageFrom = L::kRunnerNext + 4;
constexpr uint32_t kRunnerIdle = 0xffffffffu;   // runner + kRunnerNow / kRunnerNext of a lane that runs nothing (P6b run 5: -1 / -1)

struct Run {
    bool cue = false;   // a cue: played, nothing answered
    uint32_t talk = 0, seq = 0, command = 0, track_at = 0, argc = 0;
    std::vector<uint8_t> image, args, kept;   // image: runner 0 as the command began (the patch base); kept: runner 0 before
    bag::Contents before;
    bool bag_ok = false;
    double since = 0;
    uint64_t frames = 0, last = ~0ull;
    uint64_t player = 0;
    uint8_t busy = 0, lock = 0;   // the own player's busy byte and first lock byte before
};

// What a replayed command leaves on this screen that only the talk's end takes away (the game's talk end runs on the server only;
// census modding-docs world-server/re/R15-TALK-REPLAY-CENSUS.md). The closer runs when the server's talk ends here.
struct Leaves {
    uint32_t command;
    uint64_t close;   // main + close(0, 0), safe with all-zero integer args
    const char* what;
};
constexpr Leaves kLeaves[] = {
    {0x3a, L::kStatusPanelClose, "the creature status panel"},
    {0x8a, L::kMaterialsDropClose, "the materials drop widget"},
    {0x06, L::kEventCamRestore, "the event camera"},
    {0x07, L::kEventCamRestore, "the event camera"},
    {0x08, L::kEventCamRestore, "the event camera"},
    {0x0a, L::kEventCamRestore, "the event camera"},
    {0x59, L::kEventCamRestore, "the event camera"},
    {0x5a, L::kEventCamRestore, "the event camera"},
    {0x5b, L::kEventCamRestore, "the event camera"},
    {0x60, L::kEventCamRestore, "the event camera"},
    {0x61, L::kEventCamRestore, "the event camera"},
    {0x62, L::kEventCamRestore, "the event camera"},
    {0x64, L::kEventCamRestore, "the event camera"},
};

// Mid-wait closers for kRemote UI waits if the talk ends early while the command is still running (R15-TALK-REPLAY-CENSUS.md).
struct MidWaitCloser {
    uint32_t command;
    uint64_t close;   // main + close(0, 0, 0)
    bool unload_preview;
    const char* what;
};
constexpr MidWaitCloser kMidWaitClosers[] = {
    {0x05, L::kTipPopupClose, false, "the tutorial popup"},
    {0x25, L::kInfoCardClose, true, "the model preview info card"},
    {0x29, L::kBagUiClose, false, "the creature storage UI"},
    {0x2b, L::kShopUiClose, false, "the shop menu"},
    {0x39, L::kInfoCardClose, false, "the info card"},
    {0x42, L::kBagUiClose, false, "the bag picker"},
    {0x57, L::kMenuLockClear, false, "the PC menu lock"},
    {0x9b, L::kGateUiClose, false, "the gate destination UI"},
    {0xca, L::kInfoCardClose, true, "the info card"},
};

uint64_t g_base = 0;
std::optional<Run> g_run;
uint64_t g_cues = 0, g_cues_skipped = 0;
std::vector<const Leaves*> g_left;   // what this talk's replayed commands left open (closed at its end)
uint32_t g_left_talk = 0;
bool g_left_fade = false;   // command 0x1b faded the screen out during g_left_talk

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

uint64_t runner0() {
    const uint64_t er = guest::deref(g_base + L::kEventRunners);
    return er && guest::ok(er, L::kRunnerSize) ? er : 0;
}

// The field off the pad while the command's screen runs (its press handler and action handlers), as an event has it.
void hold_field(const Run& r) {
    guest::wr<uint8_t>(r.player + L::kPressBusy, 1);
    guest::wr<uint8_t>(r.player + L::kPlayerLocks, 1);
}

void restore(const char* why) {
    const uint64_t r = runner0();
    if (r && g_run->kept.size() == L::kRunnerSize) std::memcpy(reinterpret_cast<void*>(r), g_run->kept.data(), L::kRunnerSize);
    if (g_run->player && players::in_slot(g_base, 0) == g_run->player) {
        guest::wr<uint8_t>(g_run->player + L::kPressBusy, g_run->busy);
        guest::wr<uint8_t>(g_run->player + L::kPlayerLocks, g_run->lock);
    }
    if (!g_run->cue || g_cues <= 20 || g_cues % 100 == 0)
        NXLOG_I(kTag, "talk ui: talk %u %s %u command 0x%x: runner 0 put back (%s) after %.1f s, %llu frames", g_run->talk,
                g_run->cue ? "cue" : "wait", g_run->seq, g_run->command, why, now_s() - g_run->since, static_cast<unsigned long long>(g_run->frames));
    g_run.reset();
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

// The present's runner goes into runner 0 (see kImageFrom); false (logged, why) when it cannot.
bool load(uint32_t talk, const proto::Present& p, bool cue) {
    const uint64_t r = runner0();
    const char* what = cue ? "cue" : "ui wait";
    const char* bad = !g_base ? "no game"
                      : !r ? "no event runners here"
                      : p.ui_image.size() != L::kRunnerSize ? "the runner image has the wrong size"
                      : p.ui_track < L::kRunnerTracks || p.ui_track + proto::kTrackBytes > L::kRunnerSlot ? "the track is not inside the runner"
                      : p.value >= L::kScriptCommands ? "no such command"
                      : p.ui_args.size() != std::min<size_t>(p.ui_argc, proto::kUiArgsMax) * 8 ? "the arguments do not match their count"
                      : nullptr;
    const uint32_t now0 = r ? guest::rd<uint32_t>(r + L::kRunnerNow) : 0, next0 = r ? guest::rd<uint32_t>(r + L::kRunnerNext) : 0;
    // Lane 0 runs an event of this PC (the stage-entry event): its runner is not free for a server talk's command (logged).
    if (!bad && !((now0 == 0 || now0 == kRunnerIdle) && (next0 == 0 || next0 == kRunnerIdle))) bad = "lane 0 runs an event of this PC";
    if (bad) {
        NXLOG_W(kTag, "talk ui: talk %u %s %u command 0x%x cannot run here: %s (runner 0 states %u / %u)", talk, what, p.seq, p.value, bad, now0, next0);
        return false;
    }
    Run run;
    run.cue = cue;
    run.talk = talk;
    run.seq = p.seq;
    run.command = p.value;
    run.track_at = p.ui_track;
    run.argc = p.ui_argc;
    run.args = p.ui_args;
    run.kept.assign(reinterpret_cast<const uint8_t*>(r), reinterpret_cast<const uint8_t*>(r) + L::kRunnerSize);
    run.since = now_s();
    if (!cue) {
        run.bag_ok = bag::read(g_base, &run.before);
        run.player = players::in_slot(g_base, 0);
        if (run.player && (!guest::ok(run.player + L::kPressBusy, 1) || !guest::ok(run.player + L::kPlayerLocks, L::kPlayerLockBytes))) run.player = 0;
        if (run.player) {
            run.busy = guest::rd<uint8_t>(run.player + L::kPressBusy);
            run.lock = guest::rd<uint8_t>(run.player + L::kPlayerLocks);
        }
    }
    const uint8_t server_slot = p.ui_image[L::kRunnerSlot];
    std::memcpy(reinterpret_cast<void*>(r + kImageFrom), p.ui_image.data() + kImageFrom, L::kRunnerSlot - kImageFrom);
    guest::wr<uint64_t>(r + p.ui_track + L::kTrackRunner, r);
    // The image's script object, index, runner object, and actor-ID array are the server's (#1266, R15-TALK-REPLAY-CENSUS.md).
    const uint64_t server_script = guest::rd<uint64_t>(r + p.ui_track + L::kTrackScript);
    const uint32_t server_index = guest::rd<uint32_t>(r + p.ui_track + L::kTrackCommandIndex);
    guest::wr<uint64_t>(r + p.ui_track + L::kTrackScript, 0);
    guest::wr<uint32_t>(r + p.ui_track + L::kTrackCommandIndex, 0);
    guest::wr<uint64_t>(r + L::kRunnerActorArray, 0);
    guest::wr<uint32_t>(r + L::kRunnerActorCount, 0);
    guest::wr<uint64_t>(r + L::kRunnerObject, 0);
    if (g_left_talk != talk) {
        g_left.clear();
        g_left_fade = false;
        g_left_talk = talk;
    }
    if (p.value == 0x1b) {
        g_left_fade = true;
        NXLOG_I(kTag, "talk ui: talk %u command 0x1b may leave the screen faded out: faded in when the talk ends here", talk);
    }
    for (const Leaves& l : kLeaves)
        if (l.command == p.value) {
            const bool already = std::any_of(g_left.begin(), g_left.end(), [&](const Leaves* x) { return x->close == l.close; });
            if (!already) {
                g_left.push_back(&l);
                NXLOG_I(kTag, "talk ui: talk %u command 0x%x may leave %s on this screen: closed when the talk ends here", talk, p.value, l.what);
            }
        }
    // The patch base is runner 0 as set up here (its own state words, slot byte and the track's runner pointer are this PC's).
    run.image.assign(reinterpret_cast<const uint8_t*>(r), reinterpret_cast<const uint8_t*>(r) + L::kRunnerSize);
    g_run = std::move(run);
    if (!cue || ++g_cues <= 20 || g_cues % 100 == 0)
        NXLOG_I(kTag, "talk ui: talk %u %s %u: command 0x%x runs on this PC's lane 0 (the server's lane %u runner in runner 0, track +0x%x, handler "
                      "step %u, %u args%s%s; subject actor 0x%x)",
                talk, what, p.seq, p.value, server_slot, p.ui_track, guest::rd<uint32_t>(r + p.ui_track + L::kTrackHandlerStep), p.ui_argc,
                cue ? "" : "; bag ", cue ? "" : (g_run->bag_ok ? "read" : "NOT read (no bag change will be reported)"),
                guest::rd<uint16_t>(r + L::kRunnerSubject));
    if (!cue || g_cues <= 20 || g_cues % 100 == 0)
        NXLOG_I(kTag, "talk ui: talk %u command 0x%x: the server's track script 0x%llx index %u replaced by this PC's one-command script", talk,
                p.value, static_cast<unsigned long long>(server_script), server_index);
    return true;
}

}  // namespace

void start_base(uint64_t base) { g_base = base; }

void stop() {
    if (g_run) abandon("the world client stops");
    if (g_cues || g_cues_skipped)
        NXLOG_I(kTag, "talk ui: %llu cues played here, %llu not played (another command ran or lane 0 was busy)", static_cast<unsigned long long>(g_cues),
                static_cast<unsigned long long>(g_cues_skipped));
    g_base = 0;
}

bool active() { return g_run.has_value() && !g_run->cue; }

bool begin(::Ctx* c, uint32_t talk, const proto::Present& p) {
    (void)c;
    if (g_run) abandon(g_run->cue ? "a ui wait came (the cue ends)" : "a new ui wait came");
    return load(talk, p, false);
}

void cue(::Ctx* c, uint32_t talk, const proto::Present& p) {
    (void)c;
    if (g_run && !g_run->cue) {   // the server's script waits on that command: a cue cannot come before it ended (logged)
        ++g_cues_skipped;
        NXLOG_W(kTag, "talk ui: talk %u cue command 0x%x while ui wait %u (command 0x%x) runs: not played", talk, p.value, g_run->seq, g_run->command);
        return;
    }
    if (g_run) abandon("the next cue came");
    if (!load(talk, p, true)) ++g_cues_skipped;
}

std::optional<proto::Answer> frame(::Ctx* c) {
    if (!g_run || !g_base) return std::nullopt;
    const uint64_t r = runner0();
    if (!r) {
        g_run.reset();
        return std::nullopt;
    }
    const uint64_t track = r + g_run->track_at;
    const double limit = g_run->cue ? kCueSeconds : kUiSeconds;
    if (now_s() - g_run->since > limit) {
        if (g_run->cue) {
            NXLOG_W(kTag, "talk ui: talk %u cue command 0x%x still runs after %.0f s: ended here", g_run->talk, g_run->command, limit);
            restore("cue too long");
            return std::nullopt;
        }
        proto::Answer a;
        a.talk = g_run->talk;
        a.seq = g_run->seq;
        a.type = proto::AnswerType::UiDone;
        a.text_id = static_cast<uint16_t>(g_run->command);
        a.window_up = guest::call(c, g_base + L::kWinUp, 0) & 1;
        NXLOG_W(kTag, "talk ui: talk %u wait %u command 0x%x still waits after %.0f s: given up here (result 0, no change sent)", g_run->talk,
                g_run->seq, g_run->command, limit);
        restore("given up");
        return a;
    }
    // The talk start never ran here (cut), so the field still takes the pad: the press handler (layout kPressHandler) would take the A
    // a screen of the command waits for (P5b runs 1-4: B reached the bag picker, A never did). The own player is held while it runs.
    if (g_run->player && players::in_slot(g_base, 0) == g_run->player) hold_field(*g_run);
    const uint64_t sp = guest::scratch(c, 0x600);
    const uint64_t cmd = sp + 0x10, script = sp + 0x30, args = sp + 0x60;
    static_assert(L::kScriptCommandSize <= 0x20 && L::kScriptCommandCount + 4 <= 0x30, "the record and the script fit their scratch");
    std::memset(reinterpret_cast<void*>(cmd), 0, 0x50);
    guest::wr<uint32_t>(cmd, g_run->command);
    if (!g_run->args.empty()) std::memcpy(reinterpret_cast<void*>(args), g_run->args.data(), g_run->args.size());
    guest::wr<uint64_t>(cmd + kCmdArgs, g_run->args.empty() ? 0 : args);
    guest::wr<uint32_t>(cmd + kCmdCount, g_run->argc);
    // This PC's one-command script for the track (#1266): what the handlers' skip / timeout test 0x4520c4 reads (the command id it times).
    guest::wr<uint64_t>(script + L::kScriptCommandArray, cmd);
    guest::wr<uint32_t>(script + L::kScriptCommandCount, 1);
    guest::wr<uint64_t>(track + L::kTrackScript, script);
    guest::wr<uint32_t>(track + L::kTrackCommandIndex, 0);
    // Six camera cues (0x07, 0x08, 0x0a arg5, 0x59, 0x62, 0x64) dereference kActorFind(PM, &id) with no null-check (R15).
    if (g_run->cue && g_run->frames == 0) {
        // A script arg is 8 bytes: u32 tag, u32 value; (tag & 5) == 1 is a plain int (the handlers' own int test).
        auto read_int_arg = [&](size_t idx, int32_t* out) -> bool {
            if ((idx + 1) * 8 > g_run->args.size()) return false;
            uint32_t tag = 0, val = 0;
            std::memcpy(&tag, g_run->args.data() + idx * 8, 4);
            std::memcpy(&val, g_run->args.data() + idx * 8 + 4, 4);
            if ((tag & 5u) != 1u) return false;
            *out = static_cast<int32_t>(val);
            return true;
        };
        int32_t code = 0;
        bool check = false;
        if (g_run->command == 0x07 || g_run->command == 0x08 || g_run->command == 0x59 || g_run->command == 0x62 || g_run->command == 0x64) {
            check = read_int_arg(0, &code) && code >= 1 && code <= L::kCueActorCodeMax;
        } else if (g_run->command == 0x0a) {
            int32_t a1 = 0, a3 = 0;
            if (read_int_arg(1, &a1) && a1 >= 1 && (!read_int_arg(3, &a3) || a3 < 1))
                check = read_int_arg(5, &code) && code >= 1 && code <= L::kCueActorCodeMax;
        }
        if (check) {
            const uint64_t id_slot = sp + 0x58;
            guest::wr<uint16_t>(id_slot, 0);
            guest::call_n<3>(c, g_base + L::kActorResolve, {track, static_cast<uint64_t>(code), id_slot}, sp);
            const uint16_t actor_id = guest::rd<uint16_t>(id_slot);
            const uint64_t pm = guest::deref(g_base + L::kPlayerManager);
            const uint64_t actor = (actor_id && pm) ? guest::call_n<2>(c, g_base + L::kActorFind, {pm, id_slot}, sp) : 0;
            if (!actor) {
                ++g_cues_skipped;
                NXLOG_W(kTag, "talk ui: talk %u cue command 0x%x skipped: actor code %d (id 0x%x) not present on this PC", g_run->talk,
                        g_run->command, code, actor_id);
                restore("actor missing");
                return std::nullopt;
            }
        }
    }
    // Command 0x43 calls 0x457320(0), which bails when runner 0 is idle (kRunnerNow >= 9 && kRunnerNext > 8). Set kRunnerNow = 1
    // only for the synchronous dispatch call so the game's own lane-0 tick never observes it (R15-TALK-REPLAY-CENSUS.md).
    const uint32_t saved_now = guest::rd<uint32_t>(r + L::kRunnerNow);
    if (g_run->command == 0x43) guest::wr<uint32_t>(r + L::kRunnerNow, 1);
    const uint64_t res = guest::call_n<2>(c, g_base + L::kScriptDispatch, {track, cmd}, sp) & 0xff;
    if (g_run->command == 0x43) guest::wr<uint32_t>(r + L::kRunnerNow, saved_now);
    ++g_run->frames;
    const uint32_t answer = guest::rd<uint32_t>(r + L::kRunnerAnswer);
    const uint64_t key = res | uint64_t{guest::rd<uint32_t>(track + L::kTrackHandlerStep) & 0xff} << 8 | uint64_t{answer} << 16;
    if (!g_run->cue && (key != g_run->last || g_run->frames % 600 == 0)) {
        const uint64_t pl = players::in_slot(g_base, 0);
        NXLOG_I(kTag, "talk ui: talk %u command 0x%x frame %llu: handler step %u, dispatch says %llu, answer handle 0x%x; own player busy %u lock %u "
                "state %u; runner 0 states %u / %u", g_run->talk, g_run->command, static_cast<unsigned long long>(g_run->frames),
                guest::rd<uint32_t>(track + L::kTrackHandlerStep), static_cast<unsigned long long>(res), answer, pl ? guest::rd<uint8_t>(pl + L::kPressBusy) : 0xffu,
                pl ? guest::rd<uint8_t>(pl + L::kPlayerLocks) : 0xffu, pl ? guest::rd<uint32_t>(pl + L::kPressState) : 0xffffffffu,
                guest::rd<uint32_t>(r + L::kRunnerNow), guest::rd<uint32_t>(r + L::kRunnerNext));
    }
    g_run->last = key;
    if (res == 1) return std::nullopt;
    if (g_run->cue) {
        restore("played");
        return std::nullopt;
    }
    proto::Answer a = done(c, r, res, "done");
    restore("done");
    return a;
}

void abandon(const char* why) {
    if (!g_run) return;
    restore(why);
}

void talk_ended(::Ctx* c, uint32_t talk, const char* why) {
    const bool open = g_run.has_value();
    const bool open_wait = open && !g_run->cue;
    const uint32_t command = open ? g_run->command : 0;
    abandon(why);
    if (open) NXLOG_I(kTag, "talk ui: talk %u ended with command 0x%x still running here (%s)", talk, command, why);
    if (open_wait && g_base) {
        for (const MidWaitCloser& m : kMidWaitClosers)
            if (m.command == command) {
                guest::call(c, g_base + m.close, 0, 0, 0, 0, 0, guest::scratch(c));
                if (m.unload_preview) {
                    const uint64_t mgr = guest::deref(g_base + L::kPreviewModelMgr);
                    if (mgr) guest::call(c, g_base + L::kPreviewModelUnload, mgr, 0, 0, 0, 0, guest::scratch(c));
                }
                NXLOG_I(kTag, "talk ui: talk %u ended mid-wait (%s): %s closed here (main+0x%llx, command 0x%x)", talk, why, m.what,
                        static_cast<unsigned long long>(m.close), m.command);
                break;
            }
    }
    if (g_left_talk != talk) {
        g_left.clear();
        g_left_fade = false;
        return;
    }
    for (const Leaves* l : g_left) {
        guest::call(c, g_base + l->close, 0, 0, 0, 0, 0, guest::scratch(c));
        NXLOG_I(kTag, "talk ui: talk %u ended (%s): %s closed here (main+0x%llx, left by command 0x%x)", talk, why, l->what,
                static_cast<unsigned long long>(l->close), l->command);
    }
    if (g_left_fade && g_base && (guest::call(c, g_base + L::kFadeIsOut, 0, 0, 0, 0, 0, guest::scratch(c)) & 1)) {
        guest::call_nf<5, 1>(c, g_base + L::kFadeIn, {0, 0, 0, 0, 0}, {1.0f});
        NXLOG_I(kTag, "talk ui: talk %u ended (%s): screen was faded out by 0x1b, faded in here", talk, why);
    }
    g_left.clear();
    g_left_fade = false;
}

}  // namespace nxrt::games::pkp::world::client::talk_ui
