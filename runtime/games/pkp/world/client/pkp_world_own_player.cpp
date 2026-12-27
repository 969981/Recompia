// SPDX-License-Identifier: GPL-3.0-or-later
// World client: this player's own body (pkp_world_own_player.h).
#include "world/client/pkp_world_own_player.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_anim.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::client::own_player {
namespace {

using proto::kTag;
uint64_t g_base = 0;
bool g_up = false;
bool g_done = false;      // this stage's slot 0 has the member index (or cannot get it)
bool g_body_ready = false;   // game thread: body_ready()
double g_up_s = 0, g_done_s = 0;
unsigned g_stages = 0;
// the Place and the look (g_mu)
std::mutex g_mu;
bool g_have_place = false;
bool g_place_new = false;   // a Place came since the game thread last looked (a later one: the operator's `tp`, P6d)
proto::Place g_place;
std::vector<uint8_t> g_look;
bool g_look_new = false;
std::atomic<bool> g_placed{false};
// game thread
int g_tries = 0;
bool g_checking = false;
double g_warp_s = 0;
struct Wait {   // what the place waits for before its warp, each with its own time
    const char* what;
    double limit_s;
    double since_s = 0;   // 0: not yet
    bool over = false;    // the limit is reached: this place no longer waits for it
};
Wait g_event_wait{"the end of an event", kEventWaitSeconds}, g_landing_wait{"the landing", kLandingWaitSeconds};
Wait g_get_up_wait{"the player to get up", kGetUpWaitSeconds};
bool g_standing_asked = false;   // the game took the standing motion for this place
unsigned g_look_stage = 0;   // the stage whose avatar has the look
double g_placed_s = 0;       // when the place held (the guard runs kGuardSeconds from then)
bool g_guarding = false, g_have_last = false;
float g_last[4] = {};
int g_replaces = 0;
// the input component (game thread): slot 0's, seen by the update hook; the evidence lines
namespace L = layout;
bool g_rebind_due = false;   // a remake made pad 0's player again: its pad router is bound again on the next frame
uint64_t g_input_calls = 0;
uint32_t g_input_mask = 0;
uint64_t g_input_bound = 1;   // the owner word last logged (1: none yet)
uint8_t g_input_pad = 0xfe;
uint8_t g_input_gate = 0xfe;

constexpr double kLineUpWaitSeconds = 5.0;   // for an event or a fall to end, before a player is left where the area put it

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

void new_wait() {
    for (Wait* w : {&g_event_wait, &g_landing_wait, &g_get_up_wait}) {
        w->since_s = 0;
        w->over = false;
    }
    g_standing_asked = false;
}

bool still_waits(Wait& w, uint64_t own, double t) {
    if (w.over) return false;
    const unsigned form = guest::rd<uint16_t>(own + L::kPlayerForm);
    if (w.since_s == 0) {
        w.since_s = t;
        NXLOG_I(kTag, "own player: the place waits for %s, %.0f s at most (form %u)", w.what, w.limit_s, form);
    }
    if (t - w.since_s < w.limit_s) return true;
    w.over = true;
    NXLOG_W(kTag, "own player: the place waited %.1f s for %s, which did not come (form %u, in the air %d): the player is warped as it is",
            t - w.since_s, w.what, form, int(players::airborne(own)));
    return false;
}

uint8_t rest_mode(uint64_t own) {   // 0: not resting
    const uint8_t mode = guest::ok(own + L::kPlayerPickupStateOff, 1) ? guest::rd<uint8_t>(own + L::kPlayerPickupStateOff) : 0;
    return mode == L::kRestSpotMode || mode == L::kBedMode ? mode : 0;
}

bool start_standing(::Ctx* c, uint64_t base, uint64_t own) {
    const uint64_t manager = guest::deref(base + L::kMovementManager);
    const uint16_t index = anim::movement_index(c, base, own);
    if (!L::kStartMotion || !manager || index >= L::kMovementCount) return false;
    return (guest::call(c, base + L::kStartMotion, manager, index, L::kStandMotion, 1, 0, guest::scratch(c, 0x200)) & 1) != 0;
}

// A warp does not end a rest. The standing motion does: with it the game leaves the place itself and gives it back. True: not up yet.
bool still_rests(::Ctx* c, uint64_t own, double t) {
    const uint8_t mode = rest_mode(own);
    if (!mode) {
        if (g_get_up_wait.since_s != 0 && !g_get_up_wait.over) {
            NXLOG_I(kTag, "own player: up from the rest after %.2f s, by the game's own leaving of the place (motion %u)", t - g_get_up_wait.since_s,
                    unsigned(anim::motion_index(c, g_base, own)));
            g_get_up_wait.over = true;
        }
        return false;
    }
    if (still_waits(g_get_up_wait, own, t)) {
        if (!g_standing_asked && (g_standing_asked = start_standing(c, g_base, own)))
            NXLOG_I(kTag, "own player: resting (mode %u, motion %u): the standing motion is asked for", unsigned(mode),
                    unsigned(anim::motion_index(c, g_base, own)));
        return true;
    }
    NXLOG_W(kTag, "own player: still resting (mode %u, motion %u, standing motion %s): the rest is ended as for a place that is gone", unsigned(mode),
            unsigned(anim::motion_index(c, g_base, own)), g_standing_asked ? "taken" : "refused");
    end_rest(c, g_base, own, mode);
    return false;
}

// The server's Place, once per session: warp on the ground, check the frame after, give up after kPlaceTries (logged).
void apply_place(::Ctx* c, uint64_t own, double t, HomeArrival home) {
    const bool event_running = home == HomeArrival::Running || home == HomeArrival::Late;
    proto::Place p;
    {
        std::lock_guard<std::mutex> l(g_mu);
        if (!g_have_place) return;
        p = g_place;
    }
    // The arrival event moves the player and owns the player's motion: nothing is asked of the body under it. pkp_terminal_return_home.h bounds
    // the wait without a place, kEventWaitSeconds the one with a place.
    if (!p.has && home == HomeArrival::Running) return;
    if (p.has && event_running && !g_checking && still_waits(g_event_wait, own, t)) return;
    if (!g_checking && !(event_running && !p.has) && still_rests(c, own, t)) return;
    float at[4] = {};
    players::position(own, at);
    if (!p.has) {   // a first join, or the arrival in another area: everyone starts from the area's one arrival spot
        if (home == HomeArrival::Over || home == HomeArrival::Late) {
            g_placed = true;
            NXLOG_I(kTag, "own player: returned home: the player stays where the game's own arrival event left it, %.1f %.1f %.1f; placed", at[0], at[1],
                    at[2]);
            return;
        }
        const bool busy = players::airborne(own);   // a warp does not hold then
        if (busy && t - g_done_s < kPlaceAfterSeconds + kLineUpWaitSeconds) return;
        g_placed = true;
        const uint64_t pm = guest::deref(g_base + L::kPlayerManager);
        if (busy || !L::kLineUpPlayers || !pm) {
            NXLOG_I(kTag, "own player: the server has no place for this player: it stays where the area put it (%s); placed",
                    busy ? "in the air" : "no line-up");
            return;
        }
        guest::call(c, g_base + L::kLineUpPlayers, pm, 0, 0, 0, 0, guest::scratch(c, 0x200));
        float to[4] = {};
        players::position(own, to);
        NXLOG_I(kTag, "own player: the server has no place for this player: member %u goes to its own arrival spot %.1f %.1f %.1f (the area put it at "
                      "%.1f %.1f %.1f); placed", players::member_index(own), to[0], to[1], to[2], at[0], at[1], at[2]);
        return;
    }
    if (g_checking) {
        if (t - g_warp_s < 0.2) return;
        g_checking = false;
        const float dx = at[0] - p.pos[0], dy = at[1] - p.pos[1], dz = at[2] - p.pos[2];
        const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (d <= kPlacedUnits || g_tries >= kPlaceTries) {
            g_placed = true;
            g_guarding = d <= kPlacedUnits && t - g_up_s < kGuardSeconds;   // later on, a jump is a door or the like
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
    // A jump keeps its arc: warp after it, but not later than its limit.
    if (players::airborne(own) && still_waits(g_landing_wait, own, t)) return;
    ++g_tries;
    players::warp_to(c, g_base, own, p.pos);
    players::set_heading(c, own, p.heading);
    g_checking = true;
    g_warp_s = t;
    NXLOG_I(kTag, "own player: warp %d to the server's place %.1f %.1f %.1f heading %.2f (was at %.1f %.1f %.1f)", g_tries, p.pos[0], p.pos[1], p.pos[2],
            p.heading, at[0], at[1], at[2]);
}

// After the place held: a one-frame jump away from it is the game moving the player (the stage-entry event); place it again.
// Never revert while the native hazard-respawn FSM is active (deep water / void fall shore warp).
void guard_place(uint64_t own, double t) {
    if (!g_guarding) return;
    if (t - g_placed_s > kGuardSeconds) {
        g_guarding = false;
        NXLOG_I(kTag, "own player: place guard over after %.0f s (%d re-places)", kGuardSeconds, g_replaces);
        return;
    }
    float at[4] = {};
    players::position(own, at);
    if (hazard_active()) {
        std::memcpy(g_last, at, sizeof g_last);
        g_have_last = true;
        return;
    }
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
    new_wait();
    NXLOG_I(kTag, "own player: the game moved the player to %.1f %.1f %.1f, %.0f units from the place, %.1f s after it held: placed again "
                  "(re-place %d)", at[0], at[1], at[2], d, t - g_placed_s, g_replaces);
}

// The player input component's update: remembers slot 0's component for the rebind, and logs which player it serves, its pad
// listener state and the held actions and hold timers (the first calls, every change of the held set or the binding, every 600th).
int on_input_update(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    const uint64_t comp = c->x[0];
    if (!guest::ok(comp, L::kInputLocal + 1)) return 0;
    const uint64_t ch = guest::rd<uint64_t>(comp + 8);
    const bool own = ch && ch == players::in_slot(g_base, 0);
    const uint64_t ids = guest::deref(g_base + L::kInputActionIds);
    char held[96] = {}, timers[160] = {};
    size_t hn = 0, tn = 0;
    uint32_t mask = 0;
    for (unsigned i = 0; i < L::kInputActions; ++i) {
        const uint16_t id = ids && guest::ok(ids + 2 * i, 2) ? guest::rd<uint16_t>(ids + 2 * i) : 0;
        const uint8_t h = guest::ok(comp + L::kInputHeld + id, 1) ? guest::rd<uint8_t>(comp + L::kInputHeld + id) : 0;
        const float tm = guest::rd<float>(comp + L::kInputTimers + 4 * i);
        if (h && hn < sizeof held - 8) {
            mask |= 1u << i;
            hn += std::snprintf(held + hn, sizeof held - hn, " %u", i);
        }
        if (tm != 0.f && tn < sizeof timers - 16) tn += std::snprintf(timers + tn, sizeof timers - tn, " %u:%.2f", i, tm);
    }
    ++g_input_calls;
    const uint64_t bound = guest::rd<uint64_t>(comp + L::kInputBound);
    const uint8_t pad = guest::rd<uint8_t>(comp + L::kInputPad);
    const uint64_t groot = guest::deref(g_base + L::kPadGateRoot);
    const uint8_t gate = groot && guest::ok(groot + L::kPadGateFlags, 1) ? guest::rd<uint8_t>(groot + L::kPadGateFlags) : 0xff;
    const uint64_t lroot = guest::deref(g_base + L::kPadListenersRoot);
    const uint64_t list = lroot && guest::ok(lroot + L::kPadListenerList, 8) ? guest::rd<uint64_t>(lroot + L::kPadListenerList) : 0;
    const uint64_t listeners = list && guest::ok(list + 0x20, 8) ? guest::rd<uint64_t>(list + 0x20) : ~0ull;
    const bool bound_changed = bound != g_input_bound || pad != g_input_pad || gate != g_input_gate;
    g_input_gate = gate;
    if (g_input_calls > 3 && mask == g_input_mask && !bound_changed && g_input_calls % 600) return 0;
    g_input_mask = mask;
    g_input_bound = bound;
    g_input_pad = pad;
    NXLOG_I(kTag, "own player: input component 0x%llx update %llu: player 0x%llx (%s), local pad %u, pad listener %s (owner 0x%llx, pad %u), "
                  "held actions:%s, timers:%s; pad gate flags 0x%02x (bit 0x%02x %s), listener list %llu entries",
            static_cast<unsigned long long>(comp), static_cast<unsigned long long>(g_input_calls), static_cast<unsigned long long>(ch),
            own ? "PM slot 0" : "NOT PM slot 0", guest::rd<uint8_t>(comp + L::kInputLocal), bound == comp ? "bound" : "NOT bound",
            static_cast<unsigned long long>(bound), pad, hn ? held : " none", tn ? timers : " none", gate, L::kPadGateBit,
            (gate & L::kPadGateBit) ? "SET: pad callbacks skipped" : "clear", static_cast<unsigned long long>(listeners));
    return 0;
}

// After the remake, pad 0's router block has the new player (+ 0x468, set by the spawn) but its two sub-objects are deinited and
// their listener nodes are out of the list (pkp_layout.h kPadRouter). Redo for pad 0 what the router's stage setup 0x2ffe04 does:
// init both sub-objects, set each node's owner and pad, add both nodes to the list. At the frame tick, outside the list's walk.
// Once per remake (g_rebind_due); anything missing is logged and left.
void rebind_pad(::Ctx* c, uint64_t own) {
    if (!g_rebind_due) return;
    g_rebind_due = false;
    const uint64_t gm = guest::deref(guest::deref(g_base + L::kGameManagerGot));
    const uint64_t r = gm && guest::ok(gm + L::kPadRouter, 8) ? guest::rd<uint64_t>(gm + L::kPadRouter) : 0;
    const uint64_t lroot = guest::deref(g_base + L::kPadListenersRoot);
    const uint64_t list = lroot && guest::ok(lroot + L::kPadListenerList, 8) ? guest::rd<uint64_t>(lroot + L::kPadListenerList) : 0;
    if (!r || !guest::ok(r, L::kRouterBPad2 + 1) || !list || !guest::ok(list, 0x30)) {
        NXLOG_W(kTag, "own player: pad router 0x%llx or pad listener list 0x%llx not there: the remade player's buttons are not bound again",
                static_cast<unsigned long long>(r), static_cast<unsigned long long>(list));
        return;
    }
    const uint64_t a = r + L::kRouterA, b = r + L::kRouterB;
    const uint64_t player = guest::rd<uint64_t>(r + L::kRouterAPlayer);
    const uint64_t a_owner = guest::rd<uint64_t>(r + L::kRouterANode + 8), b_owner = guest::rd<uint64_t>(r + L::kRouterBNode + 8);
    const uint64_t before = guest::rd<uint64_t>(list + L::kListCount);
    if (player != own) {
        NXLOG_W(kTag, "own player: pad 0's router block holds player 0x%llx, not the remade own player 0x%llx: its buttons are not bound again",
                static_cast<unsigned long long>(player), static_cast<unsigned long long>(own));
        return;
    }
    if (a_owner == a && b_owner == b) {
        NXLOG_I(kTag, "own player: pad 0's router nodes are bound already (list %llu entries): nothing to do", static_cast<unsigned long long>(before));
        return;
    }
    guest::call(c, guest::rd<uint64_t>(guest::rd<uint64_t>(a) + L::kVfInit), a);
    guest::wr<uint64_t>(b + 8, 0);
    guest::call(c, guest::rd<uint64_t>(guest::rd<uint64_t>(b) + L::kVfInit), b);
    guest::wr<uint64_t>(r + L::kRouterANode + 8, a);
    guest::wr<uint8_t>(r + L::kRouterANode + 0x10, 0);
    guest::wr<uint8_t>(r + L::kRouterAPad2, 0);
    guest::call(c, g_base + L::kPadListenerAdd, list, r + L::kRouterANode);
    guest::wr<uint8_t>(r + L::kRouterBPad2, 0);
    guest::wr<uint64_t>(r + L::kRouterBNode + 8, b);
    guest::wr<uint8_t>(r + L::kRouterBNode + 0x10, 0);
    guest::call(c, g_base + L::kPadListenerAdd, list, r + L::kRouterBNode);
    NXLOG_I(kTag, "own player: pad 0's router (0x%llx) bound again to the remade player 0x%llx: sub-objects inited, both listener nodes "
                  "added (owners were 0x%llx / 0x%llx; list %llu -> %llu entries)",
            static_cast<unsigned long long>(r), static_cast<unsigned long long>(own), static_cast<unsigned long long>(a_owner),
            static_cast<unsigned long long>(b_owner), static_cast<unsigned long long>(before),
            static_cast<unsigned long long>(guest::rd<uint64_t>(list + L::kListCount)));
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    g_rebind_due = false;
    g_input_calls = 0;
    g_input_mask = 0;
    g_input_bound = 1;
    g_input_pad = 0xfe;
    g_input_gate = 0xfe;
    hooks.add_entry(base + L::kInputUpdate, &on_input_update);
    g_up = g_done = g_body_ready = false;
    g_stages = 0;
    g_tries = 0;
    g_checking = false;
    new_wait();
    g_look_stage = 0;
    g_placed = false;
    g_guarding = g_have_last = false;
    g_replaces = 0;
    std::lock_guard<std::mutex> l(g_mu);
    g_have_place = false;
    g_place_new = false;
    g_look.clear();
    g_look_new = false;
}

void stop() { g_base = 0; }

void on_place(const proto::Place& p) {
    std::lock_guard<std::mutex> l(g_mu);
    g_place = p;
    g_have_place = true;
    g_place_new = true;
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

std::vector<uint8_t> server_look() {
    std::lock_guard<std::mutex> l(g_mu);
    return g_look_new || g_look_stage != g_stages ? std::vector<uint8_t>{} : g_look;
}

void on_travel() {
    std::lock_guard<std::mutex> l(g_mu);
    g_have_place = false;   // the new area's Place comes with its stream (Done); until it is applied the positions are not placed
    g_place_new = false;
    g_placed = false;
    NXLOG_I(kTag, "own player: area travel: not placed until the new area's Place from the server is applied");
}

// A deliberate same-area warp supersedes the join position. A menu or a cancelled request never reaches here.
void on_return_home() {
    if (!g_guarding) return;
    g_guarding = false;
    NXLOG_I(kTag, "own player: Return Home ends the join place guard (%d re-places)", g_replaces);
}

bool body_ready() { return g_body_ready; }

bool placed() { return g_placed.load(std::memory_order_acquire); }

void end_rest(::Ctx* c, uint64_t base, uint64_t own, uint8_t mode) {
    guest::call(c, base + L::kPickupModeRequest, own, L::kNeutralMode, 0, 0, 1, guest::scratch(c, 0x200));
    const bool stands = start_standing(c, base, own);
    guest::call(c, base + L::kPlayerEvent, mode == L::kBedMode ? L::kBedEvent : L::kRestEvent, 0, guest::deref(base + L::kDropEventPtr), 0, 0,
                guest::scratch(c, 0x200));
    NXLOG_I(kTag, "own player: ended the rest (mode %u, now %u), standing motion %s, motion now %u", unsigned(mode),
            unsigned(guest::rd<uint8_t>(own + L::kPlayerPickupStateOff)), stands ? "taken" : "refused",
            unsigned(anim::motion_index(c, base, own)));
}

bool hazard_active() {
    if constexpr (L::kGmHazardRespawnOff == 0) return false;
    const uint64_t base = g_base;
    if (!base) return false;
    const uint64_t gm = guest::deref(guest::deref(base + L::kGameManagerGot));
    if (!gm) return false;
    const uint64_t st_addr = gm + L::kGmHazardRespawnOff + L::kHazardStateOff;
    return guest::ok(st_addr, 1) && guest::rd<uint8_t>(st_addr) <= L::kHazardStateActiveMax;
}

void game_frame(::Ctx* c, bool up, int member, HomeArrival home) {
    if (!g_base) return;
    const double t = now_s();
    if (up != g_up) {
        g_up = up;
        g_done = g_body_ready = false;
        if (up) {
            g_up_s = t;
            ++g_stages;
            if (!g_placed.load(std::memory_order_relaxed)) {   // P7: an area travel's new stage: the Place's tries start again
                g_tries = 0;
                g_checking = g_guarding = false;
                new_wait();
            }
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
            g_rebind_due = true;
            NXLOG_I(kTag, "own player: stage %u: PM slot 0 made again with member index %u (was %u); the server knows this player as actor 0x%x",
                    g_stages, static_cast<unsigned>(member), have, 0x1000u | (static_cast<unsigned>(member) + 1));
        } else {
            NXLOG_W(kTag, "own player: stage %u: PM slot 0 could not be made with member index %d (logged above); it keeps %u", g_stages, member, have);
        }
        return;   // the remade player is read from the next frame
    }
    if (!own) return;
    rebind_pad(c, own);
    apply_look(c, own);
    g_body_ready = true;
    bool fresh = false;
    {
        std::lock_guard<std::mutex> l(g_mu);
        fresh = g_place_new;
        g_place_new = false;
    }
    if (fresh && g_placed.load(std::memory_order_relaxed)) {   // a later Place (the operator's `tp`): warped again, the same checks
        g_placed = false;
        g_tries = 0;
        g_checking = false;
        g_guarding = false;
        new_wait();
        g_done_s = t - kPlaceAfterSeconds;
        NXLOG_I(kTag, "own player: a new Place from the server after the player was placed: placed again");
    }
    if (!g_placed.load(std::memory_order_relaxed) && t - g_done_s >= kPlaceAfterSeconds) apply_place(c, own, t, home);
    else guard_place(own, t);
}

}  // namespace nxrt::games::pkp::world::client::own_player
