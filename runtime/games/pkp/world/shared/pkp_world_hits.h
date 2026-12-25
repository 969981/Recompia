// SPDX-License-Identifier: GPL-3.0-or-later
// The kind of hit a break carries, and the move that makes it. A meal's stronger ability hits with a kind of its own, so nothing should
// compare a kind with the ordinary ability's number: ask for the move.
#pragma once
#include <cstdint>

#include "core/pkp_layout.h"

namespace nxrt::games::pkp::world::hits {

// The move behind a kind of hit, 0 for a hit no ability of the wheel makes (Rollout, creatures).
constexpr uint8_t move(uint8_t kind) {
    for (const auto& h : layout::kHitMoves)
        if (h.kind == kind) return h.move;
    return 0;
}

}  // namespace nxrt::games::pkp::world::hits
