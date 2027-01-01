// SPDX-License-Identifier: GPL-3.0-or-later
// The PC lists' "looked at" marks (pkp_world_list_marks.h).
#include "world/shared/pkp_world_list_marks.h"

#include "core/pkp_guest.h"

namespace nxrt::games::pkp::world::list_marks {

Edit plan(uint64_t root, uint32_t at, uint32_t value, uint32_t bits) {
    Edit e;
    for (const layout::ListMark& m : layout::kListMarks) {
        if (at < m.from || at >= m.to || (at - m.from) % m.step >= m.span) continue;
        if (!root || !guest::read(root + at, &e.before, m.width)) return e;
        bits &= m.bits | (value & m.set_only);
        e.after = (e.before & ~bits) | (value & bits);
        e.mark = &m;
        return e;
    }
    return e;
}

}  // namespace nxrt::games::pkp::world::list_marks
