// SPDX-License-Identifier: GPL-3.0-or-later
// World server protocol: who is connected (pkp_world_proto.h).
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::proto {

std::vector<uint8_t> encode(const Roster& m) {
    Writer w;
    w.u8(static_cast<uint8_t>(m.players.size()));
    for (const Roster::Player& p : m.players) {
        w.u8(p.member).u8(p.sex).u32(p.picture);
        w.bytes(p.uid, sizeof p.uid);
        w.str(p.name);
    }
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, Roster* m, std::string* why) {
    Reader r(body, n);
    m->players.resize(r.u8());
    for (Roster::Player& p : m->players) {
        p.member = r.u8();
        p.sex = r.u8();
        p.picture = r.u32();
        r.bytes(p.uid, sizeof p.uid);
        p.name = r.str();
        if (!r.ok || p.member >= players::kSlots || p.name.size() > kMaxRosterName) {
            if (why) *why = "Roster too short, or a seat or name is out of range";
            return false;
        }
    }
    if (r.done()) return true;
    if (why) *why = "Roster has trailing bytes";
    return false;
}

}  // namespace nxrt::games::pkp::world::proto
