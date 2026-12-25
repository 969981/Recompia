// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: outgoing message context (pkp_terminal_outbound.h).
#include "world/terminal/pkp_terminal_outbound.h"

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "world/shared/pkp_world_hits.h"
#include "world/shared/pkp_world_msg_policy.h"
#include "world/shared/pkp_world_net_codec.h"

namespace nxrt::games::pkp::world::terminal::tunnel {

namespace L = layout;

Outbound& outbound() {
    thread_local Outbound o;
    return o;
}

bool may_send(uint32_t type_hash, uint64_t msg, uint32_t* sub) {
    const Outbound& o = outbound();
    *sub = 0xffffffffu;
    if (!msg_policy::to_server(type_hash)) return false;
    const uint32_t kind = msg_policy::kind_of(type_hash, msg);
    if (!msg_policy::open(type_hash, o.liquid.origin ? 1 : kind)) {
        *sub = kind;
        return false;
    }
    if (type_hash == L::kMsgHashChangeBlock) {
        if (!guest::ok(msg + L::kChangeBlockDesired, 2)) return false;
        const uint16_t desired = guest::rd<uint16_t>(msg + L::kChangeBlockDesired);
        *sub = desired;
        if (o.liquid.origin) return !o.move;  // a liquid request is never also a wheel cast
        return hits::breaks_block(msg) ? o.move == L::kBrickBreakAbility : o.move == L::kWaterGunAbility || o.move == L::kRototillerAbility;
    }
    if (type_hash == L::kMsgHashSyncPartsActivate) {
        if (!guest::ok(msg, L::kActivateSize)) return false;
        const uint8_t desired = guest::rd<uint8_t>(msg + L::kActivateDesired);
        *sub = desired;
        // Outside a swing an object asks for its own on or off state. In a swing only Water Gun's "off" is an ability's.
        return !o.move || (o.move == L::kWaterGunAbility && !desired);
    }
    if (type_hash == L::kMsgHashAddParts) return o.move == L::kLeafageAbility && net_codec::add_parts_cell(msg, sub);
    if (type_hash == L::kMsgHashRemoveParts) return (o.move == L::kCutAbility || o.move == L::kBrickBreakAbility) && guest::ok(msg, L::kRemovePartsSize);
    if (type_hash == L::kMsgHashReplaceParts) return o.move && guest::ok(msg, L::kReplacePartsSize);   // a part an ability turns into another
    if (type_hash == L::kMsgHashTram) {
        if (!guest::ok(msg, L::kTramSize)) return false;
        *sub = kind;
        return kind == 0 || kind == 2 || kind == 4;
    }
    *sub = kind;
    return true;
}

OutboundCastScope::OutboundCastScope(uint32_t selection_seq, uint32_t cast_serial, uint8_t move) {
    Outbound& o = outbound();
    o.move = move;
    o.selection_seq = selection_seq;
    o.cast_serial = cast_serial;
}

OutboundCastScope::~OutboundCastScope() {
    Outbound& o = outbound();
    o.move = 0;
    o.selection_seq = o.cast_serial = 0;
}

OutboundLiquidScope::OutboundLiquidScope(uint8_t origin, uint32_t serial, uint32_t hand_state, uint16_t hand_item) {
    outbound().liquid = {origin, serial, hand_state, hand_item};
}

OutboundLiquidScope::~OutboundLiquidScope() { outbound().liquid = {}; }

bool OutboundLiquidScope::queued() const { return outbound().liquid.queued; }

uint32_t OutboundLiquidScope::seq() const { return outbound().liquid.seq; }

}  // namespace nxrt::games::pkp::world::terminal::tunnel
