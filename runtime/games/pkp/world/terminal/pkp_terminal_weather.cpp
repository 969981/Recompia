// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: the log of a weather the game shows before it is a visitor (recomp/games/pkp/client_rain_start_201.py, which calls it
// where the game would have started the rain's work on the ground itself). Game thread.
#include <cstdint>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/terminal/pkp_terminal_weather.h"

namespace nxrt::games::pkp::world::terminal::weather {
namespace {
uint64_t g_base = 0;
}

void start(uint64_t base) { g_base = base; }

}  // namespace nxrt::games::pkp::world::terminal::weather

extern "C" void pkp_terminal_weather_shown() {
    namespace P = nxrt::games::pkp;
    namespace L = P::layout;
    static uint32_t n = 0;
    const uint64_t base = P::world::terminal::weather::g_base;
    const uint64_t root = base ? P::guest::deref(base + L::kSaveRoot) : 0;
    if (!root || !P::guest::ok(root + L::kRainWork, 16) || (++n > 40 && n % 100)) return;
    NXLOG_I(P::world::proto::kTag, "weather: the game shows weather %u; the rain's work on the ground stays as the server saved it (state %u, "
                                   "%.2f s left) (%u so far)",
            P::guest::rd<uint8_t>(root + L::kWeatherId), P::guest::rd<uint8_t>(root + L::kRainWork + L::kRainWorkState),
            P::guest::rd<float>(root + L::kRainWork + L::kRainWorkLeft), n);
}
