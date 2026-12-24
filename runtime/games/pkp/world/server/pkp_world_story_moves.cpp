// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the story moves a player (pkp_world_story_moves.h).
#include "world/server/pkp_world_story_moves.h"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <numbers>
#include <string>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_executor.h"
#include "world/server/pkp_world_story_players.h"
#include "world/server/pkp_world_tunnel.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::story_moves {
namespace {

using proto::kTag;
namespace L = layout;

uint64_t g_base = 0;
bool g_moving = false;   // the game's own step runs from here
std::mutex g_mu;
std::vector<Move> g_moves;

bool ours() { return g_base && !g_moving && tunnel::active() && acting::current_slot() < 0; }

// The game's own step finds the place and puts the server's body there. The player gets the same place.
int on_to_point(::Ctx* c, uint64_t addr, void*) {
    if (!ours()) return 0;
    const uint64_t point = c->x[0], second = c->x[1], degrees = c->x[2];
    std::string how;
    const int who = story_players::owner(&how);
    if (who < 0) {
        NXLOG_I(kTag, "story: moves the player to its place %u: nobody is here, only the server's body goes", static_cast<unsigned>(point & 0xffff));
        return 0;
    }
    g_moving = true;
    const bool found = (guest::call(c, addr, point, second, degrees) & 1) != 0;
    g_moving = false;
    c->x[0] = found;
    const uint64_t body = players::in_slot(g_base, 0);
    float at[4] = {};
    if (!found || !body || !players::position(body, at)) {
        NXLOG_W(kTag, "story: was to move %s to its place %u, but the game does not find that place: the player stays",
                actions::who_in(static_cast<unsigned>(who)).c_str(), static_cast<unsigned>(point & 0xffff));
        return 1;
    }
    Move m;
    m.slot = static_cast<unsigned>(who);
    std::copy_n(at, 3, m.pos);
    m.heading = std::remainder(static_cast<float>(static_cast<int32_t>(degrees)), 360.f) * std::numbers::pi_v<float> / 180.f;
    NXLOG_I(kTag, "story: moves %s, who %s, to its place %u at %.0f %.0f %.0f, heading %.2f", actions::who_in(m.slot).c_str(), how.c_str(),
            static_cast<unsigned>(point & 0xffff), m.pos[0], m.pos[1], m.pos[2], m.heading);
    std::lock_guard<std::mutex> lk(g_mu);
    g_moves.push_back(m);
    return 1;
}

int on_push(::Ctx* c, uint64_t, void*) {
    if (!ours()) return 0;
    std::string how;
    const int who = story_players::owner(&how);
    if (who < 0) return 0;
    proto::Cue cue;
    cue.kind = proto::CueKind::StoryPush;
    cue.id = static_cast<uint16_t>(guest::rd<uint32_t>(c->x[0] + 4));
    executor::cue(who, std::move(cue));
    NXLOG_I(kTag, "story: pushes %s back, who %s", actions::who_in(static_cast<unsigned>(who)).c_str(), how.c_str());
    return 1;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    stop();
    if (!L::kStoryToPoint) return;
    g_base = base;
    if (!hooks.add_entry(base + L::kStoryToPoint, &on_to_point) || !hooks.add_entry(base + L::kStoryPush, &on_push))
        NXLOG_E(kTag, "story: a hook of its moves is missing: a player it moves or pushes back stays where they are");
}

void stop() {
    g_base = 0;
    g_moving = false;
    std::lock_guard<std::mutex> lk(g_mu);
    g_moves.clear();
}

std::vector<Move> take() {
    std::lock_guard<std::mutex> lk(g_mu);
    return std::exchange(g_moves, {});
}

}  // namespace nxrt::games::pkp::world::server::story_moves
