// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the story's materials drop (pkp_world_story_drop.h).
#include "world/server/pkp_world_story_drop.h"

#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_story_players.h"
#include "world/shared/pkp_world_container.h"

namespace nxrt::games::pkp::world::server::story_drop {
namespace {

namespace L = layout;
using proto::kTag;

uint64_t g_base = 0;
bool g_confirmed = false;   // the game's close runs for a player who confirmed

int on_confirmed(::Ctx* c, uint64_t, void*) {
    if (g_confirmed) c->x[0] = 1;   // the server has no screen to ask
    return 0;
}

// One step wants a photo. The player picks it from the album, which is the player's own, and the player's game lets nobody confirm without.
int on_photo_picked(::Ctx* c, uint64_t, void*) {
    if (!g_confirmed) return 0;
    c->x[0] = 1;
    NXLOG_I(kTag, "story drop: the step wants a photo; the player's game looked at it");
    return 1;
}

std::string materials(::Ctx* c, uint64_t g) {
    const uint64_t sp = guest::scratch(c, 0x400), id = sp + 0x200;
    guest::wr<uint16_t>(id, 0);
    guest::call_n<6>(c, g_base + L::kContainerIdAt,
                     {L::kDropType, guest::rd<uint16_t>(g + L::kGimmickKey), guest::rd<uint16_t>(g + L::kGimmickKey + 2),
                      guest::rd<uint16_t>(g + L::kGimmickKey + 4), id + 8, id}, sp);
    container::Slice slice;
    if (!container::world_slice(c, g_base, L::kDropType, guest::rd<uint16_t>(id), false, &slice)) return " unknown";
    std::string s;
    for (const proto::BagSlot& b : container::read(slice))
        if (b.count) s += " " + std::to_string(b.item & 0x1fff) + " x" + std::to_string(b.count);
    return s.empty() ? " none" : s;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    g_confirmed = false;
    if (!L::kDropClose) return;
    hooks.add_mid(base + L::kDropConfirmed, &on_confirmed);
    hooks.add_entry(base + L::kDropTest, &on_photo_picked);
}

void stop() { g_base = 0; }

void box_closed(::Ctx* c, unsigned slot, uint64_t body) {
    if (!g_base || !L::kDropClose || guest::rd<uint16_t>(body + L::kResUseObjectTypeBodyOff) != L::kDropKind) return;
    const uint32_t cell = guest::rd<uint32_t>(body + L::kResUseCellBodyOff);
    const bool confirmed = guest::rd<uint8_t>(body + L::kResUseBoxStateBodyOff) != 0;
    const uint64_t sp = guest::scratch(c, 0x400), objects = guest::deref(g_base + L::kPlacedObjects);
    const uint64_t g = objects ? guest::call(c, g_base + L::kPlacedObjectAt, objects, cell & 0xfffu, (cell >> 12) & 0xffu, cell >> 20, 0, sp) : 0;
    if (!guest::ok(g, L::kDropTimer + 4) || guest::rd<uint64_t>(g) != g_base + L::kDropClass) {
        NXLOG_W(kTag, "story drop: slot %u closed the one at %08x, but it is not here: the materials stay in it, the step stays", slot, cell);
        return;
    }
    const std::string before = materials(c, g);
    const unsigned step = guest::rd<uint8_t>(g + L::kDropStage);
    if (confirmed) {
        g_confirmed = true;
        guest::call(c, g_base + L::kDropClose, g, 0, 0, 0, 0, sp);
        g_confirmed = false;
    }
    const unsigned now = guest::rd<uint8_t>(g + L::kDropStage);
    if (now != step) story_players::involved(slot, "handed in the materials the story waited for");
    NXLOG_I(kTag, "story drop: slot %u closed the one at %08x, %s: materials%s ->%s, step %u -> %u%s", slot, cell, confirmed ? "handed in" : "not confirmed",
            before.c_str(), materials(c, g).c_str(), step, now, confirmed && now == step ? " (the game found something missing)" : "");
}

}  // namespace nxrt::games::pkp::world::server::story_drop
