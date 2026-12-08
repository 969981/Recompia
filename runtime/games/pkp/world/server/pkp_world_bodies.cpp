// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the players' bodies in the server's game (pkp_world_bodies.h).
#include "world/server/pkp_world_bodies.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>

#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::bodies {
namespace {

using proto::kTag;
constexpr double kSettleSeconds = 2.0;   // after the stage comes up, before players are made (the stage's own players first)
constexpr float kSpacing = 70.0f;        // units beside slot 0 (~1 cm each; 70 = side by side, G0.1-RUNTIME)

struct Seat {
    std::atomic<bool> want{false};
    // the player's own position (drive(), under g_mu); applied counts on the game thread
    bool have_target = false, target_new = false;
    float target[3] = {}, heading = 0;
    uint64_t applied = 0, warps = 0;
    bool made = false;           // game thread: we made the player in this slot (and have not seen it go)
    unsigned spawns = 0;
    std::string who;             // under g_mu
};
std::array<Seat, players::kSlots> g_seats;
std::mutex g_mu;
uint64_t g_base = 0;
bool g_up = false;                   // game thread: the stage was up last frame
double g_up_s = 0;
unsigned g_loads = 0;

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

}  // namespace

void start(uint64_t base) {
    g_base = base;
    g_up = false;
    g_loads = 0;
    for (Seat& s : g_seats) {
        s.want = false;
        s.made = false;
        s.spawns = 0;
        s.have_target = s.target_new = false;
        s.applied = s.warps = 0;
    }
}

void stop() { g_base = 0; }

void seat(unsigned pm_slot, bool taken, const std::string& who) {
    if (pm_slot >= players::kSlots) return;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_seats[pm_slot].who = who;
        g_seats[pm_slot].have_target = false;   // a new player (or none): no position until it sends one
    }
    g_seats[pm_slot].want.store(taken, std::memory_order_release);
    if (pm_slot == 0)
        NXLOG_I(kTag, "bodies: PM slot 0 (the server's own body) is %s %s", taken ? "now played by" : "idle again, left by", who.c_str());
    else
        NXLOG_I(kTag, "bodies: PM slot %u %s for %s (%s on the game thread)", pm_slot, taken ? "wanted" : "to be removed", who.c_str(),
                taken ? "made once the stage is up" : "removed");
}

void drive(unsigned pm_slot, const float pos[3], float heading) {
    if (pm_slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    Seat& s = g_seats[pm_slot];
    std::memcpy(s.target, pos, sizeof s.target);
    s.heading = heading;
    s.have_target = s.target_new = true;
}

namespace {
// Game thread: each seated body to its player's newest position.
void apply_targets(::Ctx* c) {
    for (unsigned i = 0; i < players::kSlots; ++i) {
        Seat& s = g_seats[i];
        float t[3], h;
        bool fresh;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (!s.have_target || !s.want.load(std::memory_order_relaxed)) continue;
            std::memcpy(t, s.target, sizeof t);
            h = s.heading;
            fresh = s.target_new;
            s.target_new = false;
        }
        const uint64_t ch = players::in_slot(g_base, i);
        if (!ch) continue;
        if (i == 0) {   // the server's own body has a movement controller: warp on a new position only
            float p[4] = {};
            players::position(ch, p);
            const float dx = p[0] - t[0], dy = p[1] - t[1], dz = p[2] - t[2];
            if (!fresh || dx * dx + dy * dy + dz * dz < kWarpUnits * kWarpUnits) continue;
            players::warp_to(c, g_base, ch, t);
            ++s.warps;
        } else {
            players::set_transform(c, g_base, ch, t, h);
        }
        if (++s.applied == 1) NXLOG_I(kTag, "bodies: PM slot %u follows its player's own position now (%.1f %.1f %.1f)", i, t[0], t[1], t[2]);
    }
}
}  // namespace

void game_frame(::Ctx* c, bool up) {
    if (!g_base) return;
    if (up) apply_targets(c);
    const double t = now_s();
    if (up != g_up) {
        g_up = up;
        if (up) {
            g_up_s = t;
            ++g_loads;
            NXLOG_I(kTag, "bodies: stage up (%u); PM slots 0..3 0x%llx 0x%llx 0x%llx 0x%llx", g_loads,
                    static_cast<unsigned long long>(players::in_slot(g_base, 0)), static_cast<unsigned long long>(players::in_slot(g_base, 1)),
                    static_cast<unsigned long long>(players::in_slot(g_base, 2)), static_cast<unsigned long long>(players::in_slot(g_base, 3)));
        } else {
            NXLOG_I(kTag, "bodies: stage down (an area load): slots 1..3 are made again when it is back");
        }
    }
    if (!up || t - g_up_s < kSettleSeconds) return;
    for (unsigned s = 1; s < players::kSlots; ++s) {
        Seat& seat = g_seats[s];
        const bool want = seat.want.load(std::memory_order_acquire);
        const uint64_t ch = players::in_slot(g_base, s);
        std::string who;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            who = seat.who;
        }
        if (want && !ch) {
            float at[4] = {};
            if (!players::position(players::in_slot(g_base, 0), at)) continue;
            at[0] += kSpacing * static_cast<float>(s);
            if (seat.made) NXLOG_I(kTag, "bodies: PM slot %u (%s) is gone (an area load wiped it): making it again", s, who.c_str());
            if (players::spawn_remote(c, g_base, s, s, at)) {
                seat.made = true;
                ++seat.spawns;
                NXLOG_I(kTag, "bodies: PM slot %u is %s's body (made %u times)", s, who.c_str(), seat.spawns);
            } else {
                seat.want = false;   // logged by spawn_remote; not tried every frame
                NXLOG_W(kTag, "bodies: PM slot %u for %s could not be made; the player is seated without a body", s, who.c_str());
            }
        } else if (!want && seat.made) {
            if (ch) players::remove(c, g_base, s);
            seat.made = false;
        }
    }
}

}  // namespace nxrt::games::pkp::world::server::bodies
