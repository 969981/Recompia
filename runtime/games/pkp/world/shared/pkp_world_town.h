// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op: whether the free-build town still waits for its introduction (layout::kTownFirstStart). The game's own two questions, without its
// third one, whether a session is open: a co-op world always has one.
#pragma once
#include <cstdint>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"

namespace nxrt::games::pkp::world::town {

inline bool is_new(uint64_t base) {
    const uint64_t gm = guest::deref(base + layout::kGameState), root = guest::deref(base + layout::kSaveRoot);
    uint8_t stage = 0;
    uint32_t flags = 0;
    return layout::kEventQueueAdd && gm && root && guest::read(gm + layout::kStateStage, stage) && stage == layout::kPaletteTown &&
           guest::read(root + layout::kTownFlags, flags) && !(flags & layout::kTownStarted);
}

}  // namespace nxrt::games::pkp::world::town
