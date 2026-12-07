// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode (modding-docs world-server/PLAN.md): the feature that runs this launch as the world server or as its client,
// by [pkp] world_mode (off | server | client; the command line's --world-server / --connect set it). Off, the default, installs
// nothing, so single-player is untouched (D5). Server: the session layer (world/server/pkp_world_server.h), the terminal console
// (pkp_world_console.h), the join snapshot / world save (pkp_world_snapshot.h), the players' bodies (pkp_world_bodies.h) and the sim
// tick (pkp_world_tick.h). Client: the session layer (world/client/pkp_world_client.h), which also serves the save's world from the
// join snapshot (the runtime's save image provider), the logic-off switches (pkp_world_logic_off.h) and its own body
// (pkp_world_own_player.h). Both pass the title with no press (world/shared/pkp_world_title.h). The session layers run on play mode's
// frame (main thread); the game-side modules on the game frame, which also counts the sim ticks.
#pragma once

#include "core/pkp_feature.h"

namespace nxrt::games::pkp {

extern const Feature kWorldFeature;

}  // namespace nxrt::games::pkp
