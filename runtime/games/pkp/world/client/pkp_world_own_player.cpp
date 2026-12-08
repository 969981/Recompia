// SPDX-License-Identifier: GPL-3.0-or-later
// World client: this player's own body (pkp_world_own_player.h).
#include "world/client/pkp_world_own_player.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>

#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/client/pkp_world_logic_off.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::client::own_player {
namespace {

using proto::kTag;
uint64_t g_base = 0;
bool g_up = false;
bool g_done = false;      // this stage's slot 0 has the member index (or cannot get it)
double g_up_s = 0, g_done_s = 0;
unsigned g_stages = 0;
// the Place and the look (g_mu)
std::mutex g_mu;
bool g_have_place = false;
proto::Place g_place;
std::vector<uint8_t> g_look;
bool g_look_new = false;
std::atomic<bool> g_placed{false};
// game thread
int g_tries = 0;
bool g_checking = false;
double g_warp_s = 0;
uint64_t g_air_waits = 0, g_event_waits = 0;
unsigned g_look_stage = 0;   // the stage whose avatar has the look
double g_placed_s = 0;       // when the place held (the guard runs kGuardSeconds from then)
bool g_guarding = false, g_have_last = false;
float g_last[4] = {};
int g_replaces = 0;

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

void apply_look(::Ctx* c, uint64_t own) {
    std::vector<uint8_t> lk;
    {
        std::lock_guard<std::mutex> l(g_mu);
        if (g_look.size() != layout::kLookBytes || (!g_look_new && g_look_stage == g_stages)) return;
        lk = g_look;
        g_look_new = false;
    }
    g_look_stage = g_stages;
    const bool ok = players::set_look(c, g_base, own, lk);
    NXLOG_I(kTag, "own player: stage %u: the server's record of this player's look %s on the own avatar", g_stages, ok ? "applied" : "NOT applied");
}

// The server's Place, once per session: warp on the ground, check the frame after, give up after kPlaceTries (logged).
void apply_place(::Ctx* c, uint64_t own, double t) {
    proto::Place p;
    {
        std::lock_guard<std::mutex> l(g_mu);
        if (!g_have_place) return;
        p = g_place;
    }
    if (!p.has) {
        g_placed = true;
        NXLOG_I(kTag, "own player: the server has no place for this player (a first join): it stays where the boot put it; placed");
        return;
    }
    float at[4] = {};
    players::position(own, at);
    if (g_checking) {
        if (t - g_warp_s < 0.2) return;
        g_checking = false;
        const float dx = at[0] - p.pos[0], dy = at[1] - p.pos[1], dz = at[2] - p.pos[2];
        const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (d <= kPlacedUnits || g_tries >= kPlaceTries) {
            g_placed = true;
            g_guarding = d <= kPlacedUnits;
            g_placed_s = t;
            g_have_last = false;
            NXLOG_I(kTag, "own player: %s: at %.1f %.1f %.1f, %.0f units from the place %.1f %.1f %.1f (try %d); placed", d <= kPlacedUnits ? "PLACED" :
                    "the place did not hold, given up", at[0], at[1], at[2], d, p.pos[0], p.pos[1], p.pos[2], g_tries);
        } else {
            NXLOG_I(kTag, "own player: after warp %d the player is at %.1f %.1f %.1f, %.0f units from the place: tried again", g_tries, at[0], at[1],
                    at[2], d);
        }
        return;
    }
    if (logic_off::event_running()) {   // the stage-entry event moves the player to the spawn point: warp after it
        if (++g_event_waits == 1) NXLOG_I(kTag, "own player: an event runs: the place waits for its end");
        return;
    }
    if (players::airborne(own)) {   // G0.7: a warp in the air does not hold; wait for the landing
        if (++g_air_waits == 1) NXLOG_I(kTag, "own player: in the air: the place waits for the landing");
        return;
    }
    ++g_tries;
    players::warp_to(c, g_base, own, p.pos);
    players::set_heading(c, own, p.heading);
    g_checking = true;
    g_warp_s = t;
    NXLOG_I(kTag, "own player: warp %d to the server's place %.1f %.1f %.1f heading %.2f (was at %.1f %.1f %.1f)", g_tries, p.pos[0], p.pos[1], p.pos[2],
            p.heading, at[0], at[1], at[2]);
}

// After the place held: a one-frame jump away from it is the game moving the player (the stage-entry event); place it again.
void guard_place(uint64_t own, double t) {
    if (!g_guarding) return;
    if (t - g_placed_s > kGuardSeconds) {
        g_guarding = false;
        NXLOG_I(kTag, "own player: place guard over after %.0f s (%d re-places)", kGuardSeconds, g_replaces);
        return;
    }
    float at[4] = {};
    players::position(own, at);
    const float jx = at[0] - g_last[0], jy = at[1] - g_last[1], jz = at[2] - g_last[2];
    const bool jumped = g_have_last && std::sqrt(jx * jx + jy * jy + jz * jz) > kTeleportUnits;
    std::memcpy(g_last, at, sizeof g_last);
    g_have_last = true;
    if (!jumped) return;
    proto::Place p;
    {
        std::lock_guard<std::mutex> l(g_mu);
        p = g_place;
    }
    const float dx = at[0] - p.pos[0], dy = at[1] - p.pos[1], dz = at[2] - p.pos[2];
    const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (d <= kPlacedUnits) return;
    if (g_replaces >= kGuardReplaces) {
        g_guarding = false;
        NXLOG_W(kTag, "own player: the game moved the player to %.1f %.1f %.1f (%.0f units from the place) again; %d re-places done: it stays",
                at[0], at[1], at[2], d, g_replaces);
        return;
    }
    ++g_replaces;
    g_guarding = false;
    g_placed = false;   // its positions are not the player's place until the warp holds again
    g_tries = 0;
    NXLOG_I(kTag, "own player: the game moved the player to %.1f %.1f %.1f, %.0f units from the place, %.1f s after it held: placed again "
                  "(re-place %d)", at[0], at[1], at[2], d, t - g_placed_s, g_replaces);
}

}  // namespace

void start(uint64_t base) {
    g_base = base;
    g_up = g_done = false;
    g_stages = 0;
    g_tries = 0;
    g_checking = false;
    g_air_waits = g_event_waits = 0;
    g_look_stage = 0;
    g_placed = false;
    g_guarding = g_have_last = false;
    g_replaces = 0;
    std::lock_guard<std::mutex> l(g_mu);
    g_have_place = false;
    g_look.clear();
    g_look_new = false;
}

void stop() { g_base = 0; }

void on_place(const proto::Place& p) {
    std::lock_guard<std::mutex> l(g_mu);
    g_place = p;
    g_have_place = true;
    NXLOG_I(kTag, "own player: Place from the server: %s %.1f %.1f %.1f heading %.2f", p.has ? "back to" : "none (first join)", p.pos[0], p.pos[1],
            p.pos[2], p.heading);
}

void on_look(const std::vector<uint8_t>& look) {
    std::lock_guard<std::mutex> l(g_mu);
    if (look == g_look) return;
    g_look = look;
    g_look_new = true;
    NXLOG_I(kTag, "own player: the server's record of this player's look came (%zu bytes)", look.size());
}

bool placed() { return g_placed.load(std::memory_order_acquire); }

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
    if (!up || t - g_up_s < kSettleSeconds) return;
    if (member < 0) return;   // no welcome yet (cannot happen once the server's world is loaded; waits quietly)
    const uint64_t own = players::in_slot(g_base, 0);
    if (!g_done) {
        g_done = true;
        g_done_s = t;
        const unsigned have = own ? players::member_index(own) : 0;
        if (static_cast<unsigned>(member) == have) {
            NXLOG_I(kTag, "own player: stage %u: PM slot 0 already has member index %u (actor id 0x%x)", g_stages, have, 0x1000u | (have + 1));
        } else if (players::remake_own(c, g_base, static_cast<unsigned>(member))) {
            NXLOG_I(kTag, "own player: stage %u: PM slot 0 made again with member index %u (was %u); the server knows this player as actor 0x%x",
                    g_stages, static_cast<unsigned>(member), have, 0x1000u | (static_cast<unsigned>(member) + 1));
        } else {
            NXLOG_W(kTag, "own player: stage %u: PM slot 0 could not be made with member index %d (logged above); it keeps %u", g_stages, member, have);
        }
        return;   // the remade player is read from the next frame
    }
    if (!own) return;
    apply_look(c, own);
    if (!g_placed.load(std::memory_order_relaxed) && t - g_done_s >= kPlaceAfterSeconds) apply_place(c, own, t);
    else guard_place(own, t);
}

}  // namespace nxrt::games::pkp::world::client::own_player
