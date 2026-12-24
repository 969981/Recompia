// SPDX-License-Identifier: GPL-3.0-or-later
// World server protocol: D0 native-visitor tunnel envelope (pkp_world_proto.h).
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::proto {

std::vector<uint8_t> encode(const NativeTunnel& m) {
    if (m.payload.size() > kMaxNativeTunnelBytes) return {};
    Writer w;
    w.u32(m.session)
        .u32(m.snapshot_id)
        .u64(m.epoch)
        .u32(m.seq)
        .u32(m.selection_seq)
        .u32(m.cast_serial)
        .u32(m.target_revision)
        .u32(m.reply_to)
        .u32(m.type_hash)
        .u8(m.mode)
        .u8(m.target)
        .u8(m.liquid_origin)
        .u32(m.liquid_serial)
        .u32(m.liquid_hand_state)
        .u16(m.liquid_hand_item)
        .u16(static_cast<uint16_t>(m.payload.size()));
    if (!m.payload.empty()) w.bytes(m.payload.data(), m.payload.size());
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, NativeTunnel* m, std::string* why) {
    Reader r(body, n);
    m->session = r.u32();
    m->snapshot_id = r.u32();
    m->epoch = r.u64();
    m->seq = r.u32();
    m->selection_seq = r.u32();
    m->cast_serial = r.u32();
    m->target_revision = r.u32();
    m->reply_to = r.u32();
    m->type_hash = r.u32();
    m->mode = r.u8();
    m->target = r.u8();
    m->liquid_origin = r.u8();
    m->liquid_serial = r.u32();
    m->liquid_hand_state = r.u32();
    m->liquid_hand_item = r.u16();
    const size_t len = r.u16();
    if (!r.ok || len > kMaxNativeTunnelBytes || !r.need(len)) {
        *why = len > kMaxNativeTunnelBytes ? "native tunnel payload exceeds limit" : "native tunnel message cut short";
        return false;
    }
    m->payload.resize(len);
    if (len) r.bytes(m->payload.data(), len);
    if (!r.done()) {
        *why = "native tunnel message has trailing bytes";
        return false;
    }
    if (m->mode > 2) {
        *why = "native tunnel mode out of range";
        return false;
    }
    if (m->liquid_origin > kLiquidRelease || (m->liquid_origin == kLiquidNone) != (m->liquid_serial == 0)) {
        *why = "native tunnel liquid origin or serial out of range";
        return false;
    }
    return true;
}

}  // namespace nxrt::games::pkp::world::proto
