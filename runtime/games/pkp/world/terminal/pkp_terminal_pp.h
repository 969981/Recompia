// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: client-owned ability points (PP) sync and ability-use credit reporting.
// Native PP writers (ability use, sustained debit, recovery, direct setter, food) write the own player's
// skill record directly in memory. This module detects changes to the live primary PP balance and sends
// sequenced AbilityPP updates, and receives credited ability uses from the transformed client lift of
// kAbilityUseSave (client_ability_use_201.py) to send sequenced AbilityCredit reports to the server.
#pragma once
#include <cstdint>
#include <vector>

#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::terminal::pp {

void start(uint64_t base);
void stop();
void on_travel();

// Game thread: called when the server's stored PP is applied on join (or to correct a refused update).
// Establishes the baseline so the server's own value is never echoed back.
void on_server_pp_applied(uint16_t pp);

// Game thread: polls live own primary PP after join seed is applied and queues sequenced AbilityPP on change.
void game_frame(bool stage_up);

// Main thread: drain outgoing reliable messages.
std::vector<proto::AbilityPP> take_pp();
std::vector<proto::AbilityCredit> take_credits();

}  // namespace nxrt::games::pkp::world::terminal::pp
