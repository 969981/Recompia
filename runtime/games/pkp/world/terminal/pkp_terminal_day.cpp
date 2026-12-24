// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: the day belongs to the server (pkp_terminal_day.h).
#include "world/terminal/pkp_terminal_day.h"

#include <ctime>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::terminal::day {
namespace {

namespace L = layout;
using proto::kTag;

uint64_t g_base = 0;

int left_out(::Ctx*, uint64_t, void*) { return 1; }

// At play start, and after a pause of the program: says what this PC's clock would have made of the server's day.
int on_real_time(::Ctx*, uint64_t, void*) {
    static uint32_t n = 0;
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    if (root && (++n <= 40 || n % 100 == 0)) {
        const std::time_t now = std::time(nullptr);
        std::tm pc{};
#ifdef _WIN32
        localtime_s(&pc, &now);
#else
        localtime_r(&now, &pc);
#endif
        const int at = static_cast<int>(guest::rd<float>(root + L::kDaytime));
        NXLOG_I(kTag, "day: left to the server: %u-%02u-%02u %02d:%02d, day %u; this PC's clock says %d-%02d-%02d %02d:%02d",
                guest::rd<uint16_t>(root + L::kWorldDate), guest::rd<uint8_t>(root + L::kWorldDate + 2),
                guest::rd<uint8_t>(root + L::kWorldDate + 3), at / 3600, at / 60 % 60, guest::rd<uint32_t>(root + L::kElapsedDays),
                pc.tm_year + 1900, pc.tm_mon + 1, pc.tm_mday, pc.tm_hour, pc.tm_min);
    }
    return 1;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    if (!base || !L::kClockRealTime) return;
    const uint32_t real = hooks.add_entry(base + L::kClockRealTime, &on_real_time), tick = hooks.add_entry(base + L::kClockTick, &left_out);
    const uint32_t card = hooks.add_entry(base + L::kStampCardAtStart, &left_out), begun = hooks.add_entry(base + L::kCampaignsBegun, &left_out);
    if (!real || !tick || !card || !begun) NXLOG_W(kTag, "day: a hook point is missing, this client can still change the day in its own copy");
}

}  // namespace nxrt::games::pkp::world::terminal::day
