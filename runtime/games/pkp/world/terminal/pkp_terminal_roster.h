// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: who is connected, in the game's own records of the players in a session. The game's player list (pause menu) and its
// name lookups walk those records; this fills them from the server's list and answers that walk for them, and it tells the game whether
// more than one player is online. Every other walk over the members finds nobody, as before: there is no session of the console's network
// service behind this client.
#pragma once
#include <cstdint>
#include <string>

#include "core/pkp_hook_set.h"

namespace nxrt::games::pkp::world::proto { struct Roster; }

namespace nxrt::games::pkp::world::terminal::roster {

void install(HookSet& hooks, uint64_t base);
void stop();
bool name_and_sex(uint8_t member, std::string& name, uint8_t& sex);   // snapshot for queued notices, any thread
void on_incoming(proto::Roster msg);   // any thread

}  // namespace nxrt::games::pkp::world::terminal::roster
