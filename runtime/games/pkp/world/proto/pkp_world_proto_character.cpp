// SPDX-License-Identifier: GPL-3.0-or-later
// World server protocol: the name or look a player chose (pkp_world_proto.h). Body = str name, str look (raw bytes).
#include "core/pkp_layout.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::proto {

std::vector<uint8_t> encode(const Character& m) {
    Writer w;
    w.str(m.name).str(std::string(m.look.begin(), m.look.end()));
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, Character* m, std::string* why) {
    Reader r(body, n);
    m->name = r.str();
    const std::string look = r.str();
    m->look.assign(look.begin(), look.end());
    const bool sizes = m->name.size() <= kMaxNameBytes && (look.empty() || look.size() == layout::kLookBytes);
    if (r.done() && sizes && !(m->name.empty() && look.empty())) return true;
    if (why) *why = "Character does not parse, is empty, or its name or look has a wrong length";
    return false;
}

}  // namespace nxrt::games::pkp::world::proto
