// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the story moves a player (pkp_world_story_moves.h).
#include "world/server/pkp_world_story_moves.h"

#include <mutex>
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

namespace nxrt::games::pkp::world::server::story_moves {
namespace {

using proto::kTag;
namespace L = layout;

uint64_t g_base = 0;
std::mutex g_mu;
std::vector<Move> g_moves;

int recipient(std::string* how) {
    if (const int slot = acting::current_slot(); slot >= 0) {
        *how = "is acting";
        return slot;
    }
    return story_players::owner(how);
}

// Both story warps have resolved their destination and facing here. Observe the actual
// call so failed lookups never move a visitor. Leave the native call and its result alone.
void on_warp(const ::Ctx* c) {
    if (!g_base || !tunnel::active()) return;
    std::string how;
    const int who = recipient(&how);
    Move m;
    if (who < 0 || !guest::read(c->x[1], m.pos, sizeof m.pos)) {
        NXLOG_I(kTag, "story: warp stays on server (%s)", who < 0 ? "no player here" : "unreadable destination");
        return;
    }
    m.slot = static_cast<unsigned>(who);
    m.heading = c->v[0].f[0];
    NXLOG_I(kTag, "story: warp for %s, who %s, to %.0f %.0f %.0f, heading %.2f",
            actions::who_in(m.slot).c_str(), how.c_str(), m.pos[0], m.pos[1], m.pos[2], m.heading);
    std::lock_guard<std::mutex> lk(g_mu);
    g_moves.push_back(m);
}

int on_push(::Ctx* c, uint64_t, void*) {
    if (!g_base || !tunnel::active()) return 0;
    std::string how;
    const int who = recipient(&how);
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
    if (!L::kStoryCellWarp) return;
    g_base = base;
    if (!hooks.add_entry(base + L::kStoryPush, &on_push))
        NXLOG_E(kTag, "story: a hook of its moves is missing: a player it moves or pushes back stays where they are");
}

void stop() {
    g_base = 0;
    std::lock_guard<std::mutex> lk(g_mu);
    g_moves.clear();
}

void push(unsigned slot, const float pos[3], float heading) {
    if (!tunnel::active()) return;
    Move m;
    m.slot = slot;
    for (int i = 0; i < 3; ++i) m.pos[i] = pos[i];
    m.heading = heading;
    std::lock_guard<std::mutex> lk(g_mu);
    g_moves.push_back(m);
}

std::vector<Move> take() {
    std::lock_guard<std::mutex> lk(g_mu);
    return std::exchange(g_moves, {});
}

}  // namespace nxrt::games::pkp::world::server::story_moves

// The call in which a story warp puts its own player somewhere (server_story_warp_300.py).
extern "C" void pkp_story_warp(const ::Ctx* c) {
    nxrt::games::pkp::world::server::story_moves::on_warp(c);
}
