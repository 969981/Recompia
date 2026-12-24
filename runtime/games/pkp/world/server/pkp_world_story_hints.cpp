// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the story's hints on the players' screens (pkp_world_story_hints.h).
#include "world/server/pkp_world_story_hints.h"

#include <algorithm>
#include <array>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_executor.h"
#include "world/server/pkp_world_story_players.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::story_hints {
namespace {

using proto::kTag;
namespace L = layout;

uint64_t g_base = 0;
bool g_showing = false;                            // the game's own action runs from here
std::array<uint16_t, players::kSlots> g_guide{};   // the guide each seat's screen has, 0 = none

void send(int slot, proto::CueKind kind, uint16_t tip, uint16_t time) {
    proto::Cue cue;
    cue.kind = kind;
    cue.id = tip;
    cue.actor_id = time;
    executor::cue(slot, std::move(cue));
}

bool shown_before(uint16_t tip) {
    const uint64_t root = guest::deref(g_base + L::kSaveRoot), at = root + L::kTipSeenBase + tip * 2ull;
    return root && guest::ok(at, 1) && (guest::rd<uint8_t>(at) & 1);
}

int on_hint(::Ctx* c, uint64_t addr, void*) {
    if (!g_base || g_showing) return 0;
    const uint64_t action = c->x[0];
    const uint32_t tip = guest::rd<uint32_t>(action + 4), mode = guest::rd<uint32_t>(action + 8);
    if (!tip || tip > L::kTipMax || (mode != 1 && mode != 2)) return 0;   // the game does nothing with it either
    const uint16_t id = static_cast<uint16_t>(tip);
    if (mode == 2) {
        send(-1, proto::CueKind::HintEnd, id, 0);
        NXLOG_I(kTag, "story: hint %u is taken off every screen", tip);
        return 0;
    }
    const uint16_t time = static_cast<uint16_t>(std::min<uint32_t>(guest::rd<uint32_t>(action + 12), 0xffff));
    const bool before = shown_before(id);
    g_showing = true;
    guest::call(c, addr, action);
    g_showing = false;
    std::string how;
    const int who = story_players::starter(&how);
    send(who, proto::CueKind::Hint, id, time);
    NXLOG_I(kTag, "story: hint %u (time %u) sent to %s%s%s; shown before: %d, in the world's save now: %d", tip, unsigned(time),
            who < 0 ? "everyone" : actions::who_in(static_cast<unsigned>(who)).c_str(), who < 0 ? "" : ", who ", how.c_str(), before ? 1 : 0, shown_before(id) ? 1 : 0);
    return 1;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    stop();
    if (!L::kStoryHint) return;
    if (!hooks.add_entry(base + L::kStoryHint, &on_hint)) NXLOG_E(kTag, "story: its hints stay on the server: no hook at the hint action");
    g_base = base;
    NXLOG_I(kTag, "story: its hints and its guide go to the players' screens");
}

void stop() {
    g_base = 0;
    g_showing = false;
    g_guide.fill(0);
}

void game_frame(bool stage_up) {
    if (!g_base || !stage_up) return;
    const uint64_t root = guest::deref(g_base + L::kSaveRoot), at = root + L::kSaveEffectRecord + L::kEffectTipId;
    if (!root || !guest::ok(at, 2)) return;
    const uint16_t stored = guest::rd<uint16_t>(at), guide = stored <= L::kTipMax ? stored : 0;
    for (unsigned i = 0; i < players::kSlots; ++i) {
        if (!story_players::here(i)) {
            g_guide[i] = 0;   // it gets the guide again when it is back
            continue;
        }
        if (g_guide[i] == guide) continue;
        if (g_guide[i]) send(static_cast<int>(i), proto::CueKind::HintEnd, g_guide[i], 0);
        if (guide) send(static_cast<int>(i), proto::CueKind::Hint, guide, 0);
        NXLOG_I(kTag, "story: %s has guide %u on the screen now (before: %u, 0 = none)", actions::who_in(i).c_str(), unsigned(guide), unsigned(g_guide[i]));
        g_guide[i] = guide;
    }
}

}  // namespace nxrt::games::pkp::world::server::story_hints
