// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: seamless co-op intents, shared by its files (pkp_coop_intents.cpp the queues, pkp_coop_intents_scan.cpp the
// authority's look at its contents scheduler for rule 2).
#pragma once
#include <cstdint>

#include "core/pkp_coop_internal.h"

namespace nxrt::games::pkp::coop::intents::scan {

// Q14: a live record of the notice's own trigger list on SC waits on this intent (a snapshot: nothing about contents armed later);
// a kind with no known list, or a list that cannot be read, counts as waiting.
bool record_waits(uint64_t sc, const Intent& it);
// The active contents entries as one value, and whether one of them is still loading.
uint64_t entries_sig(uint64_t sc, bool* loading);

}  // namespace nxrt::games::pkp::coop::intents::scan
