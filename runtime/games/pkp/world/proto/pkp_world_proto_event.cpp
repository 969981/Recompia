// SPDX-License-Identifier: GPL-3.0-or-later
// World server protocol: one of the game's own host events (pkp_world_proto.h).
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::proto {

std::vector<uint8_t> encode(const GameEvent& m) {
    if (!m.event || m.data.empty() || m.data.size() > kMaxGameEventBytes) return {};
    Writer w;
    w.u8(m.event).u16(m.row).u8(m.parts).u16(static_cast<uint16_t>(m.data.size()));
    w.bytes(m.data.data(), m.data.size());
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, GameEvent* m, std::string* why) {
    Reader r(body, n);
    m->event = r.u8();
    m->row = r.u16();
    m->parts = r.u8();
    const size_t len = r.u16();
    if (!r.ok || !m->event || !len || len > kMaxGameEventBytes || !r.need(len)) {
        if (why) *why = "GameEvent too short, or its event or length is out of range";
        return false;
    }
    m->data.resize(len);
    r.bytes(m->data.data(), len);
    if (r.done()) return true;
    if (why) *why = "GameEvent has trailing bytes";
    return false;
}

}  // namespace nxrt::games::pkp::world::proto
