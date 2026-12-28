// SPDX-License-Identifier: GPL-3.0-or-later
// World server: creatures that exist for one step of the story only (pkp_world_story_actors.h).
#include "world/server/pkp_world_story_actors.h"

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_event_lane.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::server::story_actors {
namespace {

using proto::kTag;
namespace L = layout;

constexpr float kFirstSeconds = 4.0f;   // the chooser runs once a second
bool g_up = false;

// Only so many bodies get their models, the nearest first, and a scene waits for those of its creatures. In solo that is measured from where
// the scene is looked at. Nobody looks at it here and its players may stand far away, so in a full area a creature of the player's team came
// last and the scene stood still (#1654). The game's own "chosen first" time puts the creatures that take part in front.
void first_for_scene(uint64_t base) {
    if constexpr (L::kResidentVisFirst == 0) return;
    const event_lane::Runner r = event_lane::runner(base);
    if (!r.at || !r.busy()) return;
    for (uint32_t i = 0; i < L::kRunnerPartSlots; ++i) {
        const uint64_t actor = residents::actor_by_id(base, guest::rd<uint16_t>(r.at + L::kRunnerPartStore + 2 * i));
        if (actor && guest::rd<float>(actor + L::kResidentVisFirst) < kFirstSeconds / 2) guest::wr<float>(actor + L::kResidentVisFirst, kFirstSeconds);
    }
}

}  // namespace

void game_frame(::Ctx* c, uint64_t base, bool stage_up) {
    if (stage_up) first_for_scene(base);
    if (stage_up == g_up) return;
    g_up = stage_up;
    const uint64_t root = stage_up ? guest::deref(base + L::kSaveRoot) : 0;
    if (!root) return;
    for (const L::StoryActor& a : L::kStoryActors) {
        const uint32_t chara = a.data + L::kSpawnCharaBias;
        const uint64_t actor = residents::actor_of(base, chara);
        if (!actor) continue;
        const unsigned state = static_cast<unsigned>(guest::call(c, base + L::kQuestState, root + L::kSaveStory, a.quest) & 0xff);
        if (state != L::kQuestDone) {
            NXLOG_I(kTag, "story actors: creature %u is here for quest %u (state %u)", chara, a.quest, state);
            continue;
        }
        const bool gone = residents::remove_for_good(c, base, actor);
        NXLOG_W(kTag, "story actors: creature %u was left over from quest %u, which is completed: %s", chara, a.quest,
                gone ? "it leaves the world" : "it could NOT be removed");
    }
}

}  // namespace nxrt::games::pkp::world::server::story_actors
