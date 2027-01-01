// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>

#include "core/pkp_hook_set.h"

namespace nxrt::games::pkp::world::terminal::activity {
void install(HookSet& hooks, uint64_t base);
void started(uint64_t actor, int id);
void reset();
void frame(uint64_t base, uint16_t rising, uint8_t bar);
void action(uint64_t base);
void intent(uint64_t base, uint32_t seq);
void held(uint64_t base, int bar);
std::string own_events(uint64_t base);   // the events this game plays and the script command each track is at, for the log
}  // namespace nxrt::games::pkp::world::terminal::activity
