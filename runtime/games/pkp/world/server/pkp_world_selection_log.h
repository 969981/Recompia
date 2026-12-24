// SPDX-License-Identifier: GPL-3.0-or-later
// Observation of a visitor's direct ability selection. It only reads and logs: the native setter and the executor's own checks
// decide, and nothing here gates or changes a selection.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::server::selection_log {

// Before the native setter runs on the scoped acting body `actor`: logs the requested id, whether the native equipped wheel for that body
// lists it, the learned bit in the shared skill history, the body's wheel selector byte and its current selection.
void log_direct(::Ctx* c, uint64_t base, int slot, uint32_t seq, uint64_t actor, uint32_t requested);

}  // namespace nxrt::games::pkp::world::server::selection_log
