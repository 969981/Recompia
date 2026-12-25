// SPDX-License-Identifier: GPL-3.0-or-later
// World server: creatures that exist for one step of the story only (pkp_world_story_actors.h).
#include "world/server/pkp_world_story_actors.h"

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::server::story_actors {
namespace {

using proto::kTag;
namespace L = layout;

bool g_up = false;

}  // namespace

void game_frame(::Ctx* c, uint64_t base, bool stage_up) {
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
