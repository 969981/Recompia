// SPDX-License-Identifier: GPL-3.0-or-later
// World server and co-op client: the "looked at" marks the PC's lists keep in the save (layout::kListMarks). They are one record for the
// world, as all progress is: what one player looked at is no longer new for anyone. The client's lists change their own copy at once
// and send the change; the server makes the same change in the world's save.
#pragma once
#include <cstdint>

#include "core/pkp_layout.h"

namespace nxrt::games::pkp::world::list_marks {

struct Edit {
    const layout::ListMark* mark = nullptr;
    uint32_t before = 0, after = 0;
};

// What setting `bits` of the mark at save root + `at` to `value` does. mark null: no list keeps a mark there, or the save is not up.
Edit plan(uint64_t root, uint32_t at, uint32_t value, uint32_t bits);

}  // namespace nxrt::games::pkp::world::list_marks
