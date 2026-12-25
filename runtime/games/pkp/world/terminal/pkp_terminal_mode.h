// SPDX-License-Identifier: GPL-3.0-or-later
// The own actor's native mode transitions. The mode request owner (0x2740a0) and the mode enter (0x3ee8fc) run natively on the
// client; the enter stores the requested mode into a per-character byte of the save root (the mode mirror), a write the wall stops.
//
// This module is NOT diagnostics-only. note_request only logs, but the lift hook pkp_diag_mode_store (called by the client lift transform
// recomp/games/pkp/visitor_mode_store_diag_201.py before that store; the name is the transform's symbol, so it is kept) answers whether the
// native store runs: it returns false, skipping the store, for a player's body (any slot) outside replicated apply. A creature's store runs,
// and may_write lets it past the wall: this client's own game puts the creature in a chair or bed, and reads the byte back when it makes the
// body again. Nothing is saved here, the server never gets the byte, and the players' entry stays guarded.
//
// Known parity risk (open): the native readers of that byte restore modes
// 42..50 when an object is built from the save, so a mode in that range entered on the client no longer reaches the mirror there, which solo
// parity would have. Whether any reader runs on the client for the own actor, and what it would see, is unproven; every skipped store is logged
// (mode, previous, pending, current, caller) for the next run. The mode 40 (inhale) request is answered by the input module.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::terminal::mode {

void install(uint64_t base);

// The request owner's entry callout for a request the native owner keeps. Logs each distinct (mode, current, pending) of the own actor.
void note_request(const ::Ctx* c);

bool may_write(uint64_t save_off);   // the write wall, any thread: the mode byte of a creature

}  // namespace nxrt::games::pkp::world::terminal::mode
