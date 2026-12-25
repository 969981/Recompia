// SPDX-License-Identifier: GPL-3.0-or-later
// World server: where unrequested parts come from (pkp_world_part_source.h).
#include "world/server/pkp_world_part_source.h"

#include <map>
#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_acting.h"
#include "world/shared/pkp_world_placing.h"

namespace nxrt::games::pkp::world::server::part_source {
namespace {

using proto::kTag;
namespace L = layout;

constexpr unsigned kFirst = 8, kEvery = 100;   // per call place: the first lines, then every hundredth

uint64_t g_base = 0;
std::mutex g_mutex;
struct Seen {
    uint64_t calls = 0, dropped = 0;
};
std::map<uint64_t, Seen> g_seen;   // by call place

int on_part_add(::Ctx* c, uint64_t, void*) {
    // x1 = the part record: +0 part id, +2/+4/+6 cell, +0xa direction (pkp_layout.h, kPartAdd).
    const uint64_t rec = c->x[1], from = c->x[30] - g_base;
    if (acting::current_slot() >= 0 || !guest::ok(rec, L::kPartRecBytes)) return 0;
    uint64_t dropped = 0;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        Seen& s = g_seen[from];
        if (++s.calls > kFirst && s.calls % kEvery != 0) {
            ++s.dropped;
            return 0;
        }
        dropped = s.dropped;
        s.dropped = 0;
    }
    const uint16_t part = guest::rd<uint16_t>(rec);
    NXLOG_I(kTag, "part add with no player acting: part 0x%x item %u cell (%d,%d,%d) direction %u, called from main+0x%llx (%llu lines dropped)",
            part, placing::part_item(c, g_base, part), guest::rd<int16_t>(rec + 2), guest::rd<int16_t>(rec + 4),
            guest::rd<int16_t>(rec + 6), guest::rd<uint8_t>(rec + 0xa), static_cast<unsigned long long>(from),
            static_cast<unsigned long long>(dropped));
    return 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    hooks.add_entry(base + L::kPartAdd, &on_part_add);
}

}  // namespace nxrt::games::pkp::world::server::part_source
