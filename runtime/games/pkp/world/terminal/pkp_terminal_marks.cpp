// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: the PC lists' "looked at" marks (pkp_terminal_marks.h).
#include "world/terminal/pkp_terminal_marks.h"

#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_list_marks.h"
#include "world/terminal/pkp_terminal_input.h"
#include "world/terminal/pkp_terminal_tunnel.h"
#include "world/terminal/pkp_terminal_wall.h"

namespace nxrt::games::pkp::world::terminal::marks {

bool store(uint64_t root, uint64_t at, uint32_t value, uint32_t bits) {
    namespace L = layout;
    if (!tunnel::active()) return false;
    uint64_t copy = 0;   // where a visitor's game reads the same record
    for (const L::HostCopy& h : L::kHostCopies) {
        const uint32_t size = h.to - h.from;
        if (at >= h.copy && at < h.copy + size) at = h.from + (at - h.copy);
        if (at >= h.from && at < h.to) copy = h.copy + (at - h.from);
    }
    const list_marks::Edit e = list_marks::plan(root, static_cast<uint32_t>(at), value, bits);
    if (!e.mark) return false;
    if (e.before == e.after) return true;
    wall::write_save(root, static_cast<uint32_t>(at), &e.after, e.mark->width);
    if (copy) wall::write_save(root, static_cast<uint32_t>(copy), &e.after, e.mark->width);
    proto::Intent in;
    in.type = proto::IntentType::Mark;
    in.menu[0] = static_cast<uint32_t>(at);
    in.menu[1] = e.after;
    // A store of a whole value goes whole. Of flags only the changed ones go: another player may be changing the rest.
    const bool whole = bits == ~0u && !e.mark->flags && e.mark->bits + 1ull == 1ull << (e.mark->width * 8);
    in.menu[2] = whole ? e.mark->bits : e.before ^ e.after;
    input::queue_intent(in);
    static uint32_t n = 0;
    if (++n <= 40 || n % 100 == 0)
        NXLOG_I(proto::kTag, "marks: looked at %s: save root +0x%x 0x%x -> 0x%x (%u so far)", e.mark->name, in.menu[0], e.before, e.after, n);
    return true;
}

}  // namespace nxrt::games::pkp::world::terminal::marks
