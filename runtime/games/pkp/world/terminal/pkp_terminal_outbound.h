// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: what the game's own action code is doing while it sends an online message, and whether the message may go
// out. Block and part edits go out only from inside the action that owns them, which gives them their cast. Every other open type goes out
// as the game sends it. Game thread.
#pragma once
#include <cstdint>

namespace nxrt::games::pkp::world::terminal::tunnel {

struct Outbound {
    uint32_t selection_seq = 0, cast_serial = 0;
    uint8_t move = 0;
    struct Liquid {
        uint8_t origin = 0;       // proto::kLiquidNone
        uint32_t serial = 0, hand_state = 0;
        uint16_t hand_item = 0;
        bool queued = false;      // set by the send hook once the packet is in the TX queue
        uint32_t seq = 0;
    } liquid;
};
Outbound& outbound();             // this thread's

// Whether the policy admits the message where it is sent from. *sub: the block, part cell or kind it names, for the log.
bool may_send(uint32_t type_hash, uint64_t msg, uint32_t* sub);

// Thread-local scope stamping an admitted terrain cast onto its synchronous native request.
class OutboundCastScope {
public:
    OutboundCastScope(uint32_t selection_seq, uint32_t cast_serial, uint8_t move);
    ~OutboundCastScope();
    OutboundCastScope(const OutboundCastScope&) = delete;
    OutboundCastScope& operator=(const OutboundCastScope&) = delete;
};

// thread-local scope naming the contextual liquid origin of the one ChangeBlock the native visitor arm is about to send. It is
// separate from the wheel cast scope: a liquid request carries no selection or cast serial. queued() and seq() report whether
// the send inside the scope reached the TX queue and under which sequence.
class OutboundLiquidScope {
public:
    OutboundLiquidScope(uint8_t origin, uint32_t serial, uint32_t hand_state, uint16_t hand_item);
    ~OutboundLiquidScope();
    bool queued() const;
    uint32_t seq() const;
    OutboundLiquidScope(const OutboundLiquidScope&) = delete;
    OutboundLiquidScope& operator=(const OutboundLiquidScope&) = delete;
};

}  // namespace nxrt::games::pkp::world::terminal::tunnel
