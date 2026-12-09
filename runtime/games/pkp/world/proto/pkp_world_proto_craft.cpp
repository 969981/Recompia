// SPDX-License-Identifier: GPL-3.0-or-later
// World server protocol: CraftResult (H14, kind 29).
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::proto {

std::vector<uint8_t> encode(const CraftResult& cr) {
    Writer w;
    w.u32(cr.seq).u16(cr.recipe_id).u16(cr.count);
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, CraftResult* cr, std::string* why) {
    Reader r(body, n);
    cr->seq = r.u32();
    cr->recipe_id = r.u16();
    cr->count = r.u16();
    if (!r.done()) {
        *why = "CraftResult of " + std::to_string(n) + " bytes does not parse";
        return false;
    }
    return true;
}

}  // namespace nxrt::games::pkp::world::proto
