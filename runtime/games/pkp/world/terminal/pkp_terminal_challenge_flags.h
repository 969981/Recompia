// SPDX-License-Identifier: GPL-3.0-or-later
// The challenge manager's cached list-state flags on the co-op client (2.0.1a). Opening a challenge list makes the game's pane builder
// recompute a set of bits per listed challenge (and per area) and store them in the challenge manager inside the save root; the Challenges
// UI writes the same store. The save root is a read-only render buffer on the client (only apply writes it), so the two flag setters are
// cut outside OwnerScope: the bits shown are the ones the server replicated. Each cut is logged so a run shows which native path
// reached the store, with which id, bit and value. Networking/ownership only: the native pane builder, its cards and badges still run.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"

namespace nxrt::games::pkp::world::terminal::challenge_flags {

// Registers the two setter cuts in the wall's hook set (a no-op on a build that does not map them).
void install(HookSet& hooks, uint64_t base);

}  // namespace nxrt::games::pkp::world::terminal::challenge_flags
