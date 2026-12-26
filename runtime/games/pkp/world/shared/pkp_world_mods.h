// SPDX-License-Identifier: GPL-3.0-or-later
// Both co-op programs start the same shared mods before the first game instruction.
// pkp_coop.py records each program's own hook points at build time.
#pragma once
#include "nxrt/mods.h"

namespace nxrt::games::pkp {

inline void start_coop_mods(const char* version, mods::Role role) {
    mods::start({.host_version = version, .role = role,
                 .shared = {"bigger_stacks", "gathering_boost", "run_speed"},
                 .visitors_only = {{"play_as_pokemon", "1.9.11", "player_tick"}},
                 .held = {{"community_achievements", "it would count what everyone does in the shared world as this player's own"}},
                 .hooks_built = role == mods::Role::Dedicated ? "build/coop-server-mod-hooks-built.tsv" : "build/coop-mod-hooks-built.tsv"});
}

}  // namespace nxrt::games::pkp
