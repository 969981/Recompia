// SPDX-License-Identifier: GPL-3.0-or-later
// World client: this player's own body (pkp_world_own_player.h).
#include "world/client/pkp_world_own_player.h"

#include <chrono>

#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::client::own_player {
namespace {

using proto::kTag;
uint64_t g_base = 0;
bool g_up = false;
bool g_done = false;      // this stage's slot 0 has the member index (or cannot get it)
double g_up_s = 0;
unsigned g_stages = 0;

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

}  // namespace

void start(uint64_t base) {
    g_base = base;
    g_up = g_done = false;
    g_stages = 0;
}

void stop() { g_base = 0; }

void game_frame(::Ctx* c, bool up, int member) {
    if (!g_base) return;
    const double t = now_s();
    if (up != g_up) {
        g_up = up;
        g_done = false;
        if (up) {
            g_up_s = t;
            ++g_stages;
        }
    }
    if (!up || g_done || t - g_up_s < kSettleSeconds) return;
    if (member < 0) return;   // no welcome yet (cannot happen once the server's world is loaded; waits quietly)
    const uint64_t own = players::in_slot(g_base, 0);
    const unsigned have = own ? players::member_index(own) : 0;
    if (static_cast<unsigned>(member) == have) {
        g_done = true;
        NXLOG_I(kTag, "own player: stage %u: PM slot 0 already has member index %u (actor id 0x%x)", g_stages, have, 0x1000u | (have + 1));
        return;
    }
    g_done = true;
    if (players::remake_own(c, g_base, static_cast<unsigned>(member)))
        NXLOG_I(kTag, "own player: stage %u: PM slot 0 made again with member index %u (was %u); the server knows this player as actor 0x%x",
                g_stages, static_cast<unsigned>(member), have, 0x1000u | (static_cast<unsigned>(member) + 1));
    else
        NXLOG_W(kTag, "own player: stage %u: PM slot 0 could not be made with member index %d (logged above); it keeps %u", g_stages, member, have);
}

}  // namespace nxrt::games::pkp::world::client::own_player
