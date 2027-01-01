// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server, for the log only: how many players the game counts in a room (layout::kRoomCounts). Game thread.
#pragma once
#include <cstdint>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"

namespace nxrt::games::pkp::world::server::room_count {

inline uint64_t row(uint64_t base, uint32_t room) {   // 0: no such room
    const uint64_t rooms = layout::kRoomCounts ? guest::deref(base + layout::kRoomManager) : 0;
    if (!rooms || !room || room > layout::kRoomCountRooms) return 0;
    const uint64_t at = rooms + layout::kRoomCounts + (room - 1) * layout::kRoomCountSize;
    return guest::ok(at, layout::kRoomCountSize) ? at : 0;
}
inline int inside(uint64_t base, uint32_t room) {   // -1: no such room
    const uint64_t at = row(base, room);
    return at ? int(guest::rd<uint8_t>(at)) : -1;
}
inline bool counted(uint64_t base, uint32_t room, unsigned member) {
    const uint64_t at = row(base, room);
    return at && member + 1 < layout::kRoomCountSize && guest::rd<uint8_t>(at + 1 + member) != 0;
}

}  // namespace nxrt::games::pkp::world::server::room_count
