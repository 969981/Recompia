// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode (modding-docs world-server/PLAN.md): the feature that runs this launch as the world server or as its client,
// by [pkp] world_mode (off | server | client; the command line's --world-server / --connect set it). Off, the default, installs
// nothing, so single-player is untouched (D5). Server: the session layer (world/server/pkp_world_server.h) and the terminal console
// (world/server/pkp_world_console.h). Client: the session layer (world/client/pkp_world_client.h). Both are driven from play mode's
// frame on the main thread; the game-frame callback only counts the sim ticks for the server's status.
#pragma once

#include "core/pkp_feature.h"

namespace nxrt::games::pkp {

extern const Feature kWorldFeature;

}  // namespace nxrt::games::pkp
