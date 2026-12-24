// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the event lane the game itself ticks, read only: what its runner does now, and which of its queue's records hold a scene.
// Game thread only.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"

namespace nxrt::games::pkp::world::server::event_lane {

inline constexpr unsigned kLane = 0;   // its player is PM slot 0

struct Runner {
    uint64_t at = 0;
    uint32_t now = layout::kRunnerIdleFrom, next = layout::kRunnerIdleFrom, pending = 0, scene = 0;
    uint16_t event = 0;
    bool busy() const { return now < layout::kRunnerIdleFrom || next < layout::kRunnerIdleFrom; }
};

inline uint64_t queue(uint64_t base) {
    const uint64_t q = guest::deref(base + layout::kEventQueue);
    return q ? q + kLane * layout::kQueueSlot : 0;
}

inline Runner runner(uint64_t base) {
    Runner r;
    const uint64_t er = guest::deref(base + layout::kEventRunners), q = queue(base);
    if (!er || !q) return r;
    r.at = er + kLane * layout::kRunnerSize;
    r.now = guest::rd<uint32_t>(r.at + layout::kRunnerNow);
    r.next = guest::rd<uint32_t>(r.at + layout::kRunnerNext);
    r.event = guest::rd<uint16_t>(r.at + layout::kRunnerEvent);
    r.scene = guest::rd<uint32_t>(r.at + layout::kRunnerScene);
    r.pending = guest::rd<uint32_t>(q + layout::kQueuePending);
    return r;
}

inline std::string line(const Runner& r) {
    char b[128];
    std::snprintf(b, sizeof b, "state %u asked %u event %u scene %d, %u pending", r.now, r.next, r.event, static_cast<int32_t>(r.scene), r.pending);
    return b;
}

// The queue's records that hold a scene, waiting ones too. The game does not save while there is one.
struct Queued {
    uint64_t rec = 0;
    uint16_t scene = 0, event = 0;
};
inline std::vector<Queued> scenes(uint64_t base) {
    std::vector<Queued> v;
    const uint64_t q = queue(base);
    if (!guest::ok(q, uint64_t{layout::kQueueRecords} * layout::kQueueRecSize)) return v;
    for (uint32_t i = 0; i < layout::kQueueRecords; ++i) {
        const uint64_t rec = q + i * layout::kQueueRecSize;
        const uint16_t scene = guest::rd<uint16_t>(rec + layout::kQueueRecScene);
        if (scene >= 1 && scene <= layout::kSceneIdMax) v.push_back({rec, scene, guest::rd<uint16_t>(rec + layout::kQueueRecId)});
    }
    return v;
}

}  // namespace nxrt::games::pkp::world::server::event_lane
