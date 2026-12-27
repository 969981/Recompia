// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the ground the other players walk over (pkp_world_map_walk.h).
#include "world/shared/pkp_world_map_walk.h"

#include <array>
#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::map_walk {
namespace {

namespace L = layout;
constexpr char kTag[] = "world";

using Round = std::array<uint8_t, L::kMapRoundSize>;   // where a player last uncovered ground: u16 cell x, u16 cell z, u8 layer

Round round_at(uint64_t a) {
    Round r;
    std::memcpy(r.data(), reinterpret_cast<const void*>(a), r.size());
    return r;
}

// The game's own conditions for the step: the stage is up and no trip is under way.
bool steps_now(uint64_t base, uint64_t gs) {
    const uint64_t island = guest::deref(guest::deref(base + L::kIslandRoot));
    uint32_t phase = 0;
    return guest::rd<uint8_t>(gs + L::kStateStageReady) && island && guest::read(island + L::kIslandPhase, phase) && (phase < 3 || phase > 14);
}

// Nothing happens in it until the player reaches another cell or layer; the map keeps that place per player.
void step(::Ctx* c, uint64_t base, uint64_t map, unsigned slot) {
    const uint64_t place = map + L::kMapRounds + L::kMapRoundSize * slot;
    const Round before = round_at(place);
    guest::call(c, base + L::kMapStep, map, slot);
    const Round after = round_at(place);

    static uint64_t walked = 0;
    if (after != before && (++walked <= 20 || walked % 200 == 0))
        NXLOG_I(kTag, "map walk: player in slot %u uncovers the ground round cell %u %u, layer %u, area %u (%llu so far)", slot,
                guest::rd<uint16_t>(place), guest::rd<uint16_t>(place + 2), after[L::kMapRoundLayer],
                guest::rd<uint8_t>(map + L::kMapArea), static_cast<unsigned long long>(walked));
}

}  // namespace

void game_frame(::Ctx* c, uint64_t base, bool up) {
    if (!L::kMapStep || !up) return;
    const uint64_t gs = guest::deref(base + L::kGameState), ui = guest::deref(base + L::kUiOwner);
    if (!gs || !steps_now(base, gs)) return;
    const uint8_t area = guest::rd<uint8_t>(gs + L::kStateStage);
    if (area < 1 || area > L::kMapLastKept) return;
    const uint64_t map = ui ? guest::deref(ui + L::kUiMap) : 0;
    if (!map) {
        static bool said = false;
        if (!said) NXLOG_W(kTag, "map walk: the game has no map here, ground the other players walk over stays covered");
        said = true;
        return;
    }
    if (guest::rd<uint8_t>(map + L::kMapArea) != area) return;   // not reset for this area yet
    for (unsigned slot = 1; slot < players::kSlots; ++slot)
        if (players::in_slot(base, slot)) step(c, base, map, slot);
}

}  // namespace nxrt::games::pkp::world::map_walk
