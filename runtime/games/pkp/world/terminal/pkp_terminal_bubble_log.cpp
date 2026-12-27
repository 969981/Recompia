// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: what the bubbles over the creatures show, for the log (pkp_terminal_bubble_log.h).
#include "world/terminal/pkp_terminal_bubble_log.h"

#include <compare>
#include <map>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_bubbles.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::terminal::bubble_log {
namespace {

namespace L = layout;
using proto::kTag;

constexpr uint32_t kEveryFrames = 10, kWindowFrames = 1800, kLinesPerWindow = 120;

// One creature's bubble and everything the game chooses it from.
struct Seen {
    uint16_t line = 0;                  // the line chosen: 0 none, kBubblePicture a picture instead of a line
    uint8_t icon = 0, nature = 0;       // the picture
    uint8_t important = 0;              // non-zero: orange/important speech bubble
    bool open = false;                  // it has a bubble on the screen
    uint16_t set[2] = {};               // the line a script or a mood put there itself, 0 none
    uint16_t request = 0;               // the talk part: the scene of its request's bubble, 0 none
    uint32_t requests = 0, talks = 0, others = 0;   // how many entries its three lists have
    uint16_t talk = 0;                  // the scene of the first entry of the second list, 0 none
    uint8_t busy = 0;                   // the mark that hides bubbles
    auto operator<=>(const Seen&) const = default;
};

// Game thread.
uint64_t g_base = 0;
uint32_t g_frame = 0, g_lines = 0, g_left_out = 0;
size_t g_pictures = 0;   // creatures with a picture bubble open at the last look
std::map<uint16_t, Seen> g_seen;

// The bubble a creature had on the screen when it went away or was made again. Its handle is in the creature, so nobody can close it then
// (#1625: texts piling up at a building site). A moment later the log says whether the game took it down itself.
struct Left {
    uint32_t chara = 0, handle = 0, kind = 0, at = 0;   // at: g_frame
    uint16_t id = 0, line = 0;
    const char* how = "";
};
struct Up {
    uint64_t actor = 0;
    uint32_t chara = 0, handle = UINT32_MAX;
};
constexpr uint32_t kLeftFrames = 60;
constexpr size_t kLeftMost = 32;
std::map<uint16_t, Up> g_up;
std::vector<Left> g_left;
uint32_t g_left_logged = 0;

bool read(::Ctx* c, uint16_t actor_id, Seen* out) {
    const uint64_t a = residents::actor_by_id(g_base, actor_id);
    if (!a) return false;
    const uint64_t vt = guest::rd<uint64_t>(a);
    if (!(guest::call(c, guest::rd<uint64_t>(vt + L::kActorIsResident), a) & 1)) return false;
    const uint64_t own = guest::call(c, guest::rd<uint64_t>(vt + L::kFollowPart), a);
    const uint64_t view = own + L::kBubbleView, talk = own + L::kTalkPart;
    if (!own || !guest::ok(view, 0xb0) || !guest::ok(talk, L::kTalkBusy + 1)) return false;
    out->line = guest::rd<uint16_t>(view + L::kBubbleLine);
    out->icon = guest::rd<uint8_t>(view + L::kBubbleIcon);
    out->nature = guest::rd<uint8_t>(view + L::kBubbleNature);
    out->important = guest::rd<uint8_t>(view + L::kBubbleImportant);
    out->open = guest::rd<uint32_t>(view + L::kBubbleHandle) != UINT32_MAX;
    for (uint32_t i = 0; i < 2; ++i) out->set[i] = guest::rd<uint16_t>(view + L::kBubbleSet + i * L::kBubbleSetSize + 2);
    out->request = guest::rd<uint16_t>(talk + L::kTalkBubbleScene);
    out->requests = guest::rd<uint32_t>(talk + L::kTalkRequests);
    out->talks = guest::rd<uint32_t>(talk + L::kTalkBubbles);
    if (out->talks) out->talk = guest::rd<uint16_t>(talk + L::kTalkBubbles + 4 + 2);
    out->others = guest::rd<uint32_t>(talk + L::kTalkOthers);
    out->busy = guest::rd<uint8_t>(talk + L::kTalkBusy);
    return true;
}

uint32_t handle_of(::Ctx* c, uint64_t actor) {
    const uint64_t view = bubbles::view_of(c, actor);
    return view ? guest::rd<uint32_t>(view + L::kBubbleHandle) : UINT32_MAX;
}

void watch_left(::Ctx* c, const std::map<uint32_t, uint16_t>& here) {
    if (!L::kBubbleUp) return;
    std::map<uint16_t, Up> up;
    for (const auto& [chara, id] : here)
        if (const uint64_t a = residents::actor_by_id(g_base, id)) up[id] = {a, chara, handle_of(c, a)};
    for (const auto& [id, was] : g_up) {
        const auto now = up.find(id);
        const bool gone = now == up.end();
        if (was.handle == UINT32_MAX || (!gone && now->second.actor == was.actor) || g_left.size() >= kLeftMost) continue;
        const auto seen = g_seen.find(id);
        const bool known = seen != g_seen.end();
        g_left.push_back({was.chara, was.handle, known && seen->second.important ? L::kBubbleOrange : L::kBubbleOrdinary, g_frame, id,
                          known ? seen->second.line : uint16_t{0}, gone ? "went away" : "was made again"});
    }
    g_up = std::move(up);
    std::erase_if(g_left, [&](const Left& l) {
        if (g_frame - l.at < kLeftFrames) return false;
        const bool stays = guest::call(c, g_base + L::kBubbleUp, l.handle, l.kind) & 1;
        if (++g_left_logged <= 60 || (stays && g_left_logged % 20 == 0))
            NXLOG_I(kTag, "bubbles: creature %u (0x%x) %s with a bubble on the screen (line %u, handle 0x%x, kind %u): a second later it is %s",
                    l.chara, l.id, l.how, l.line, l.handle, l.kind, stays ? "STILL UP" : "gone");
        return true;
    });
}

}  // namespace

void start(uint64_t base) {
    stop();
    g_base = base;
}

void stop() {
    g_base = 0;
    g_frame = g_lines = g_left_out = 0;
    g_pictures = 0;
    g_seen.clear();
    g_up.clear();
    g_left.clear();
    g_left_logged = 0;
}

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base || !L::kBubbleView) return;
    if (!stage_up) {
        g_seen.clear();
        g_up.clear();
        g_left.clear();
        g_pictures = 0;
        return;
    }
    if (++g_frame % kEveryFrames) return;
    if (g_frame % kWindowFrames == 0) {
        if (g_left_out) NXLOG_I(kTag, "bubbles: %u changes left out", g_left_out);
        g_lines = g_left_out = 0;
    }
    std::map<uint32_t, uint16_t> here;
    residents::present(g_base, &here);
    watch_left(c, here);
    std::map<uint16_t, Seen> now;
    size_t pictures = 0;
    for (const auto& [chara, id] : here) {
        Seen s;
        if (!read(c, id, &s)) continue;
        now[id] = s;
        if (s.open && s.line == L::kBubblePicture) ++pictures;
        const auto was = g_seen.find(id);
        if (was == g_seen.end() ? s == Seen{} : s == was->second) continue;
        if (g_lines >= kLinesPerWindow) {
            ++g_left_out;
            continue;
        }
        ++g_lines;
        NXLOG_I(kTag, "bubbles: creature %u (0x%x): %s, line %u icon %u nature %u important %u; set by itself %u %u; request scene %u; lists %u %u %u, the second starts with scene %u; busy %u", chara,
                id, s.open ? "open" : "closed", s.line, s.icon, s.nature, s.important, s.set[0], s.set[1], s.request, s.requests, s.talks, s.others, s.talk,
                s.busy);
    }
    if (pictures != g_pictures && (pictures >= 3 || g_pictures >= 3))
        NXLOG_I(kTag, "bubbles: %zu of %zu creatures show a picture bubble now (%zu before)", pictures, now.size(), g_pictures);
    g_pictures = pictures;
    g_seen = std::move(now);
}

}  // namespace nxrt::games::pkp::world::terminal::bubble_log
