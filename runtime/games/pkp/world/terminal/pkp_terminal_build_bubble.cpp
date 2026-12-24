// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: the bubble over a building's worker (pkp_terminal_build_bubble.h).
#include "world/terminal/pkp_terminal_build_bubble.h"

#include <algorithm>
#include <array>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::terminal::build_bubble {
namespace {

namespace L = layout;
using proto::kTag;

struct Site {
    bool waiting = false;   // the building waits for the talk with its worker
    uint16_t worker = 0;    // the creature with the bubble, 0 none yet
    bool refused = false;   // the game took no further bubble for it
};

// Game thread.
uint64_t g_base = 0;
std::array<Site, L::kBuildRecordCount> g_sites;

// The talk part of the creature with this actor id, or 0 when it is not here.
uint64_t talk_part(::Ctx* c, uint16_t actor_id) {
    if (!actor_id || !residents::actor_by_id(g_base, actor_id)) return 0;
    const uint64_t sp = guest::scratch(c), at = sp + 0x10;
    guest::wr<uint16_t>(at, actor_id);
    const uint64_t part = guest::call(c, g_base + L::kTalkPartOf, at, 0, 0, 0, 0, sp);
    return guest::ok(part, 0x200) && guest::rd<uint16_t>(part + L::kTalkPartActor) == actor_id ? part : 0;
}

bool has_bubble(uint64_t part) {
    const uint32_t n = std::min(guest::rd<uint32_t>(part + L::kTalkBubbles), L::kTalkBubbleMax);
    for (uint32_t i = 0; i < n; ++i)
        if (guest::rd<uint16_t>(part + L::kTalkBubbles + 4 + i * L::kTalkBubbleSize + 2) == L::kBuildDoneScene) return true;
    return false;
}

void add(::Ctx* c, uint32_t slot, Site& s, uint16_t actor_id) {
    const uint64_t part = talk_part(c, actor_id);
    if (!part || has_bubble(part)) return;
    if (s.worker == actor_id && s.refused) return;
    const uint64_t sp = guest::scratch(c), sender = sp + 0x10;
    guest::wr<uint16_t>(sender, actor_id);   // read only when the bubble is also sent, which it is not
    guest::call_n<7>(c, g_base + L::kTalkBubbleAdd, {part, L::kBuildDoneScene, L::kBuildDoneCallback, 0, 0, sender, 0}, sp);
    s.refused = !has_bubble(part);
    s.worker = actor_id;
    NXLOG_I(kTag, "build bubble: site %u waits for the talk with creature 0x%x: bubble %s (it has %u of this sort)", slot, actor_id,
            s.refused ? "NOT taken by the game" : "shown", guest::rd<uint32_t>(part + L::kTalkBubbles));
}

void clear(::Ctx* c, uint32_t slot, Site& s) {
    const uint64_t part = talk_part(c, s.worker);
    if (part) guest::call(c, g_base + L::kTalkBubbleRemove, part, L::kBuildDoneScene);
    NXLOG_I(kTag, "build bubble: site %u no longer waits: bubble of creature 0x%x %s", slot, s.worker, part ? "removed" : "gone with it");
    s = {};
}

}  // namespace

void start(uint64_t base) {
    stop();
    g_base = base;
}

void stop() {
    g_base = 0;
    g_sites = {};
}

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base || !L::kTalkBubbleAdd) return;
    const uint64_t root = guest::deref(g_base + L::kSaveRoot), players = guest::deref(g_base + L::kPlayerManager);
    if (!stage_up || !players || !root || !guest::ok(root + L::kBuildRecords, uint64_t{L::kBuildRecordCount} * L::kBuildRecordSize)) {
        g_sites = {};   // the creatures went with the area
        return;
    }
    for (uint32_t i = 0; i < L::kBuildRecordCount; ++i) {
        const uint64_t rec = root + L::kBuildRecords + uint64_t{i} * L::kBuildRecordSize;
        Site& s = g_sites[i];
        const bool waiting = (guest::rd<uint8_t>(rec + L::kBuildRecordActive) & 1) &&
                             guest::rd<int8_t>(rec + L::kBuildRecordState) == L::kBuildWaitsForTalk;
        if (!waiting) {
            if (s.worker) clear(c, i, s);
            s = {};
            continue;
        }
        const uint16_t named = guest::rd<uint16_t>(rec + L::kBuildRecordWorker);
        const uint64_t actor = named ? guest::call(c, g_base + L::kFirstResidentOf, players, named) : 0;   // as the building finds it
        const uint16_t actor_id = actor ? guest::rd<uint16_t>(actor + L::kPlayerActorId) : 0;
        if (!s.waiting) NXLOG_I(kTag, "build bubble: site %u is built and waits for creature %u, here 0x%x", i, named, actor_id);
        s.waiting = true;
        if (actor_id) add(c, i, s, actor_id);
    }
}

}  // namespace nxrt::games::pkp::world::terminal::build_bubble
