// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the operator's weather (pkp_world_weather.h).
#include "world/server/pkp_world_weather.h"

#include <array>
#include <atomic>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_story_players.h"
#include "world/server/pkp_world_tick.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::weather {
namespace {

using proto::kTag;
namespace L = layout;

uint64_t g_base = 0;
std::atomic<int> g_want{0};   // id | lock << 8, 0 none

// How far the game got around one player: the function keeps this in the weather itself, for its one player.
struct Rain {
    float timer = 0, ramp = 0;
    uint32_t cursor = 0;
};
std::array<Rain, players::kSlots> g_rain;
bool g_raining = false;

Rain read_rain(uint64_t w) { return {guest::rd<float>(w + L::kRainTimer), guest::rd<float>(w + L::kRainRamp), guest::rd<uint32_t>(w + L::kRainCursor)}; }
void write_rain(uint64_t w, const Rain& r) {
    guest::wr(w + L::kRainTimer, r.timer);
    guest::wr(w + L::kRainRamp, r.ramp);
    guest::wr(w + L::kRainCursor, r.cursor);
}

void rain_on_players(::Ctx* c, uint64_t w) {
    const bool raining = guest::rd<uint8_t>(w + L::kWeatherNow) == L::kRainNow;
    if (raining != g_raining) {
        g_raining = raining;
        g_rain = {};
        NXLOG_I(kTag, "weather: the rain %s", raining ? "starts: it reaches the ground and the rock around every player" : "is over");
    }
    if (!raining) return;
    const Rain own = read_rain(w);
    story_players::for_everyone([&](unsigned slot) {
        write_rain(w, g_rain[slot]);
        guest::call_nf<1, 1>(c, g_base + L::kWeatherEffects, {w}, {1.f / tick::kTickHz}, nullptr, guest::scratch(c));
        g_rain[slot] = read_rain(w);
    });
    write_rain(w, own);
}

}  // namespace

void start(uint64_t base) {
    g_base = base;
    g_want = 0;
    g_raining = false;
}

void stop() { g_base = 0; }

std::string set(unsigned id, bool lock) {
    if (!g_base) return "weather: the server's game is not up";
    if (id < 1 || id > kMaxId) return "weather: give an id 1.." + std::to_string(kMaxId) + " and optionally lock (1: no re-roll)";
    g_want = static_cast<int>(id | (lock ? 0x100u : 0u));
    return "weather: " + std::to_string(id) + (lock ? " (locked)" : "") + " is set on the next game frame with a stage up";
}

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base || !stage_up) return;
    if (const uint64_t e = guest::deref(g_base + L::kEnvironment); guest::ok(e, L::kEnvWeather + 0x50)) rain_on_players(c, e + L::kEnvWeather);
    const int w = g_want.exchange(0);
    if (!w) return;
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    const uint64_t env = guest::deref(g_base + L::kEnvironment);
    if (!root || !guest::ok(env, L::kEnvWeather + 0x50)) {
        NXLOG_W(kTag, "weather: no environment or save root: weather %d not set", w & 0xff);
        return;
    }
    const uint8_t was = guest::rd<uint8_t>(root + L::kWeatherId);
    guest::call_nf<3, 2>(c, g_base + L::kSetWeather, {env + L::kEnvWeather, static_cast<uint64_t>(w & 0xff), static_cast<uint64_t>(w >> 8)},
                         {0.f, -1.f}, nullptr, guest::scratch(c));
    NXLOG_I(kTag, "weather: set by the console: %u -> %d (now %u, lock %d)", was, w & 0xff, guest::rd<uint8_t>(root + L::kWeatherId), w >> 8);
}

}  // namespace nxrt::games::pkp::world::server::weather
