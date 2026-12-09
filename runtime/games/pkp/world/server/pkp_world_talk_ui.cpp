// SPDX-License-Identifier: GPL-3.0-or-later
// World server: script commands of a talk that wait on the causer's own UI (pkp_world_talk_ui.h).
#include "world/server/pkp_world_talk_ui.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <map>
#include <optional>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/server/pkp_world_talk_window.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::talk_ui {
namespace {

using proto::kTag;
namespace L = layout;

constexpr uint32_t kWindow[] = {0x03, 0x04, 0x1e, 0x68, 0xa4, 0xb3};
constexpr uint32_t kServer[] = {0x79, 0x7e};
constexpr uint32_t kStub[] = {0x44, 0x76, 0x82, 0x83};
constexpr uint32_t kRemote[] = {0x05, 0x25, 0x26, 0x29, 0x2a, 0x2b, 0x39, 0x3a, 0x42, 0x43, 0x4a, 0x4b, 0x57, 0x65,
                                0x71, 0x81, 0x88, 0x8a, 0x8b, 0x8c, 0x8d, 0x8e, 0x97, 0x9b, 0xad, 0xca, 0xcf};
// R4 class P, the lane's own camera and the screen fade (re/R4-script-commands.tsv, R15-TALK-REPLAY-CENSUS.md): camera 0x06 0x07 0x08 0x0a
// 0x59 0x5a 0x5b 0x60 0x61 0x62 0x64 0x6d (0x5c dropped: leaks 0x8d2f20 refcounts and reads runner+0x1a88), fade in / out 0x1a 0x1b.
constexpr uint32_t kCue[] = {0x06, 0x07, 0x08, 0x0a, 0x1a, 0x1b, 0x59, 0x5a, 0x5b, 0x60, 0x61, 0x62, 0x64, 0x6d};
constexpr uint64_t kCmdArgs = 8, kCmdCount = 0x10;

// The lane's runner and the command's arguments, as a Ui or a Cue present carries them; false when the track is not inside its runner.
bool fill_image(uint64_t track, uint64_t cmd, proto::Present* p, std::string* args_text) {
    const uint64_t runner = guest::rd<uint64_t>(track + L::kTrackRunner);
    if (!guest::ok(runner, proto::kRunnerImage) || track < runner || track + proto::kTrackBytes > runner + proto::kRunnerImage) return false;
    p->ui_track = static_cast<uint32_t>(track - runner);
    const uint64_t args = guest::rd<uint64_t>(cmd + kCmdArgs);
    p->ui_argc = guest::rd<uint32_t>(cmd + kCmdCount);
    const size_t k = std::min<size_t>(p->ui_argc, proto::kUiArgsMax) * 8;
    if (args && k && guest::ok(args, k)) p->ui_args.assign(reinterpret_cast<const uint8_t*>(args), reinterpret_cast<const uint8_t*>(args) + k);
    p->ui_image.assign(reinterpret_cast<const uint8_t*>(runner), reinterpret_cast<const uint8_t*>(runner) + proto::kRunnerImage);
    for (size_t i = 0; i + 8 <= p->ui_args.size(); i += 8) {
        uint32_t tag, v;
        std::memcpy(&tag, p->ui_args.data() + i, 4);
        std::memcpy(&v, p->ui_args.data() + i + 4, 4);
        *args_text += (args_text->empty() ? "" : ", ") + std::to_string(tag) + ":" + std::to_string(v);
    }
    return true;
}

struct Wait {
    uint32_t seq = 0, command = 0;
    uint64_t track = 0, cmd = 0;
    double since = 0;
    std::optional<proto::Answer> done;
    std::string default_why;
};

std::map<uint32_t, Wait> g_waits;   // by talk
uint32_t g_seq = 0;
uint64_t g_cues = 0;                // cue commands ended here and sent to their causers

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

template <size_t N>
bool in(const uint32_t (&set)[N], uint32_t id) { return std::find(std::begin(set), std::end(set), id) != std::end(set); }

// The causer's bag change applied to the bag in the game now (the causer's, inside its acting scope); what it could not apply is logged.
void apply_bag(uint64_t base, uint32_t talk, const proto::Answer& a) {
    if (a.items.empty() && !a.money) return;
    bag::Contents b;
    if (!bag::read(base, &b)) {
        NXLOG_W(kTag, "talk ui: talk %u: the causer's bag change could not be applied (no bag here)", talk);
        return;
    }
    for (const proto::ItemDelta& d : a.items) {
        int left = d.count;
        for (proto::BagSlot& s : b.slots) {
            if (!left) break;
            if (left < 0 && s.count && (s.item & 0x7fffffffu) == d.item) {
                const int k = std::min<int>(s.count, -left);
                s.count = static_cast<uint8_t>(s.count - k);
                left += k;
                if (!s.count) s.item &= 0x80000000u;
            }
        }
        for (proto::BagSlot& s : b.slots) {
            if (left <= 0) break;
            if (s.count && (s.item & 0x7fffffffu) == d.item) {
                const int k = std::min<int>(255 - s.count, left);
                s.count = static_cast<uint8_t>(s.count + k);
                left -= k;
            }
        }
        for (proto::BagSlot& s : b.slots) {
            if (left <= 0) break;
            if (!s.count) {
                s.item = (s.item & 0x80000000u) | d.item;
                const int k = std::min(255, left);
                s.count = static_cast<uint8_t>(k);
                left -= k;
            }
        }
        NXLOG_I(kTag, "talk ui: talk %u: item 0x%x %+d in the causer's bag here%s", talk, d.item, d.count,
                left ? (" (" + std::to_string(left) + " could not be applied)").c_str() : "");
    }
    if (a.money) {
        const int64_t m = static_cast<int64_t>(b.money) + a.money;
        b.money = static_cast<uint32_t>(m < 0 ? 0 : m);
        NXLOG_I(kTag, "talk ui: talk %u: money %+d in the causer's bag here (now %u)", talk, a.money, b.money);
    }
    if (!bag::write(base, b)) NXLOG_W(kTag, "talk ui: talk %u: the changed bag could not be written", talk);
}

// UiDone applied: the runner's bytes outside the waiting track, the bag, the body fields, the window. The handler's own result.
uint64_t apply(uint64_t base, uint32_t talk, unsigned lane, const Wait& w, const proto::Answer& a) {
    const uint64_t runner = guest::rd<uint64_t>(w.track + L::kTrackRunner);
    const uint64_t t0 = w.track - runner, t1 = t0 + proto::kTrackBytes;
    size_t patched = 0, skipped = 0;
    for (const proto::UiPatch& p : a.patches) {
        const uint64_t at = p.at, end = at + p.bytes.size();
        if (end > proto::kRunnerImage || (at < t1 && end > t0) || at >= L::kRunnerSlot) {
            ++skipped;
            continue;
        }
        std::memcpy(reinterpret_cast<void*>(runner + at), p.bytes.data(), p.bytes.size());
        patched += p.bytes.size();
    }
    apply_bag(base, talk, a);
    const uint64_t body = players::in_slot(base, lane);
    for (const proto::BodyField& f : a.fields) {
        if (!body || !guest::ok(body + f.at, f.size)) continue;
        if (f.size == 1) guest::wr<uint8_t>(body + f.at, static_cast<uint8_t>(f.value));
        else if (f.size == 2) guest::wr<uint16_t>(body + f.at, static_cast<uint16_t>(f.value));
        else if (f.size == 4) guest::wr<uint32_t>(body + f.at, f.value);
        NXLOG_I(kTag, "talk ui: talk %u: body +0x%x = 0x%x (%u bytes) from the causer", talk, f.at, f.value, f.size);
    }
    if (!a.window_up && talk_window::up(talk)) talk_window::closed_by_causer(talk);
    const uint64_t r = a.index == 2 ? 2 : 0;
    NXLOG_I(kTag, "talk ui: talk %u lane %u command 0x%x (wait %u) done by the causer after %.1f s: result %llu, %zu runner bytes patched in %zu "
                  "patches (%zu outside the work area skipped), %zu item changes, money %+d, %zu body fields, its window %s",
            talk, lane, w.command, w.seq, now_s() - w.since, static_cast<unsigned long long>(r), patched, a.patches.size() - skipped, skipped,
            a.items.size(), a.money, a.fields.size(), a.window_up ? "up" : "down");
    return r;
}

}  // namespace

Kind kind(uint32_t id) {
    if (in(kWindow, id)) return Kind::Window;
    if (in(kServer, id)) return Kind::Server;
    if (in(kStub, id)) return Kind::Stub;
    if (in(kRemote, id)) return Kind::Remote;
    if (in(kCue, id)) return Kind::Cue;
    return Kind::Other;
}

const char* kind_name(Kind k) {
    switch (k) {
        case Kind::Window: return "window";
        case Kind::Server: return "server";
        case Kind::Stub: return "stub";
        case Kind::Remote: return "remote";
        case Kind::Cue: return "cue";
        case Kind::Other: return "other";
    }
    return "?";
}

uint64_t dispatch(uint64_t base, uint32_t talk, unsigned lane, uint64_t track, uint64_t cmd, uint32_t id, const Emit& emit) {
    if (kind(id) == Kind::Stub) {
        NXLOG_I(kTag, "talk ui: talk %u lane %u command 0x%x not run in server play (%s): ends at once", talk, lane, id,
                id == 0x44 ? "the name entry: a player's name is its join name"
                : id == 0x76 ? "town name entry writes local save directly"
                             : "a Link Play screen inside a script");
        return 0;
    }
    if (kind(id) == Kind::Cue) {
        proto::Present p;
        p.type = proto::PresentType::Cue;
        p.value = id;
        std::string a;
        const bool img = fill_image(track, cmd, &p, &a);
        ++g_cues;
        if (g_cues <= 20 || g_cues % 100 == 0)
            NXLOG_I(kTag, "talk ui: talk %u lane %u command 0x%x (camera / fade) not run here: ends at once; %s (%u args [%s]; %llu cues so far)", talk,
                    lane, id, img ? "the causer plays it on its own lane 0" : "the track is not inside its runner, sent for the log only",
                    p.ui_argc, a.c_str(), static_cast<unsigned long long>(g_cues));
        emit(std::move(p));
        return 0;
    }
    auto it = g_waits.find(talk);
    if (it != g_waits.end() && (it->second.track != track || it->second.cmd != cmd)) {
        NXLOG_W(kTag, "talk ui: talk %u: wait %u (command 0x%x) dropped: the track runs another command now (0x%x)", talk, it->second.seq,
                it->second.command, id);
        g_waits.erase(it);
        it = g_waits.end();
    }
    if (it == g_waits.end()) {
        proto::Present p;
        p.type = proto::PresentType::Ui;
        p.value = id;
        std::string a;
        if (!fill_image(track, cmd, &p, &a)) {
            NXLOG_W(kTag, "talk ui: talk %u lane %u command 0x%x: track 0x%llx is not inside its runner 0x%llx: ends at once (result 0)", talk, lane,
                    id, static_cast<unsigned long long>(track), static_cast<unsigned long long>(guest::rd<uint64_t>(track + L::kTrackRunner)));
            return 0;
        }
        Wait w;
        w.seq = ++g_seq;
        w.command = id;
        w.track = track;
        w.cmd = cmd;
        w.since = now_s();
        p.seq = w.seq;
        NXLOG_I(kTag, "talk ui: talk %u lane %u command 0x%x waits on the causer's own UI: wait %u sent (track +0x%x, %u args [%s], window %s)", talk,
                lane, id, w.seq, p.ui_track, p.ui_argc, a.c_str(), talk_window::up(talk) ? "up" : "down");
        g_waits[talk] = std::move(w);
        emit(std::move(p));
        return 1;
    }
    Wait& w = it->second;
    if (w.done) {
        const uint64_t r = apply(base, talk, lane, w, *w.done);
        g_waits.erase(it);
        return r;
    }
    if (!w.default_why.empty()) {
        NXLOG_I(kTag, "talk ui: talk %u lane %u command 0x%x (wait %u) ends with no answer after %.1f s (%s): result 0, nothing changed", talk, lane,
                w.command, w.seq, now_s() - w.since, w.default_why.c_str());
        g_waits.erase(it);
        return 0;
    }
    return 1;
}

bool waiting(uint32_t talk, uint32_t* seq, uint32_t* command, double* since) {
    auto it = g_waits.find(talk);
    if (it == g_waits.end() || it->second.done || !it->second.default_why.empty()) return false;
    *seq = it->second.seq;
    *command = it->second.command;
    *since = it->second.since;
    return true;
}

bool answer(uint32_t talk, const proto::Answer& a, std::string* why) {
    auto it = g_waits.find(talk);
    if (it == g_waits.end()) {
        *why = "no ui wait of the talk is open";
        return false;
    }
    if (a.seq != it->second.seq || a.text_id != it->second.command) {
        *why = "it answers wait " + std::to_string(a.seq) + " (command " + std::to_string(a.text_id) + "), the open one is " +
               std::to_string(it->second.seq) + " (command " + std::to_string(it->second.command) + ")";
        return false;
    }
    it->second.done = a;
    return true;
}

void give_default(uint32_t talk, const std::string& why) {
    auto it = g_waits.find(talk);
    if (it != g_waits.end() && !it->second.done && it->second.default_why.empty()) it->second.default_why = why;
}

void forget(uint32_t talk) {
    g_waits.erase(talk);
}

void stop() {
    g_waits.clear();
}

}  // namespace nxrt::games::pkp::world::server::talk_ui
