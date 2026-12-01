// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: seamless co-op intents, shared by its files (pkp_coop_intents.cpp the queues, pkp_coop_intents_kinds.cpp the kinds,
// pkp_coop_intents_scan.cpp the authority's look at its contents scheduler for rule 2).
#pragma once
#include <cstdint>

#include "core/pkp_coop_actor.h"
#include "core/pkp_coop_internal.h"

namespace nxrt::games::pkp::coop::intents {

// When the authority may apply an intent.
enum class Moment : uint8_t {
    Any,         // whenever its retry time has come (all of them a frame)
    Scheduler,   // the contents scheduler can take a notice (post_block; one a frame)
    World,       // the world is safe to change: in play, a player, no autosave (session::world_block; one a frame)
};

// What each kind is and who applies it.
struct Row {
    Kind kind;
    const char* name;
    bool area;         // waits for the origin's stage
    Moment moment;
    bool notice;       // a contents notice: retired by rules 1 and 2
    bool after_talk;   // a member sends it once its talk has ended
    actor::Why why;    // its apply runs in the origin's actor scope (pkp_coop_actor.h): what the game queues there is that member's
    bool (*valid)(const Intent&);
    Result (*apply)(::Ctx*, const Intent&, bool again);
    Result (*receive)(const Intent&, bool waiting);   // the authority, at receipt (nullptr: none)
};

// The kind's row (nullptr: not a kind), its name ("?" for none).
const Row* row_of(Kind kind);
const char* name_of(Kind kind);
// Rule 3: b replaces a (a waits, b is newer).
bool same_target(const Intent& a, const Intent& b);

}  // namespace nxrt::games::pkp::coop::intents

namespace nxrt::games::pkp::coop::intents::scan {

// Q14: a live record of the notice's own trigger list on SC waits on this intent (a snapshot: nothing about contents armed later);
// a kind with no known list, or a list that cannot be read, counts as waiting.
bool record_waits(uint64_t sc, const Intent& it);
// The active contents entries as one value, and whether one of them is still loading.
uint64_t entries_sig(uint64_t sc, bool* loading);

}  // namespace nxrt::games::pkp::coop::intents::scan
