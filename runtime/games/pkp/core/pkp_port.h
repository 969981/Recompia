// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: which parts of co-op are ported to the game version this build is for (core/pkp_game_version.h). On 2.0.1a all of them. On
// 3.0.0 a part is switched on here once every address, offset and number it uses was checked in that version's code. Until then nothing
// of it is installed or run: its messages are refused before they change the world, and log_port_state names it in the start-up log.
// This is no setting: a player cannot switch a part on or off, and the list ends when the last part is ported.
#pragma once
#include <cstdint>

#include "core/pkp_game_version.h"

namespace nxrt::games::pkp {

// In the order a player meets them.
enum class Part : uint8_t {
    Base,        // start, join, walk, break and place blocks, the world's cells and parts, saving, both guards
    Items,       // the bag, things on the ground, boxes
    Talks,       // talks, scenes, tips and notices
    Follow,      // creatures that follow a player
    Abilities,   // ability points and strength; carrying
    Travel,      // other areas, leaving, the passcode boxes
    Shop,        // the PC, the shop and trader stands
    Quests,      // requests, challenges, the day's finds
    Buildings,   // building kits and building jobs
    Habitats,    // habitats, homes, newcomers, the dex
    Weather,
    Count
};

constexpr bool ported(Part p) {
    if constexpr (kGameBuild == 201) return true;
    return p == Part::Base || p == Part::Follow || p == Part::Items || p == Part::Abilities || p == Part::Talks || p == Part::Travel || p == Part::Shop || p == Part::Habitats || p == Part::Quests || p == Part::Buildings || p == Part::Weather;
}

// One line for each part that is off, with what of it is not checked yet. Nothing on 2.0.1a.
void log_port_state(const char* program);

}  // namespace nxrt::games::pkp
