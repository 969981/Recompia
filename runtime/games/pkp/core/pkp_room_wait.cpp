// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: what entering a house still waits for (pkp_room_wait.h).
#include "core/pkp_room_wait.h"

#include <cmath>
#include <cstdio>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"

namespace nxrt::games::pkp {

// Reads state 4's wait blockers (0xa249c8 in 3.0.0 / 0x95a608 in 2.0.1a; #1297) without calling into guest code.
std::string room_load_text(uint64_t base, uint64_t seq) {
    const float px = guest::rd<float>(seq + 0), py = guest::rd<float>(seq + 4), pz = guest::rd<float>(seq + 8);
    const int32_t cx = static_cast<int16_t>(std::trunc((px + 102400.0f) / 100.0f)) >> 5;
    const int32_t cz = static_cast<int16_t>(std::trunc((pz + 102400.0f) / 100.0f)) >> 5;
    uint32_t chunk_id = 0xffff;
    int chunk_ready = -1;
    const uint64_t cm_slot = guest::rd<uint64_t>(base + layout::kGotChunkMesh);
    const uint64_t cm = cm_slot && guest::ok(cm_slot, 8) ? guest::rd<uint64_t>(cm_slot) : 0;
    if (cm && (static_cast<uint32_t>(cx | cz) <= 63u) && guest::ok(cm + layout::kChunkTableOff, 8)) {
        const uint64_t tbl = guest::rd<uint64_t>(cm + layout::kChunkTableOff);
        const uint64_t idx = static_cast<uint64_t>(cx + (cz << 6));
        if (tbl && guest::ok(tbl + idx * 2, 2)) {
            chunk_id = guest::rd<uint16_t>(tbl + idx * 2);
            if (chunk_id <= 255u) {
                const uint64_t raddr = cm + static_cast<uint64_t>(chunk_id) * layout::kChunkSlotStride + layout::kChunkReadyOff;
                if (guest::ok(raddr, 1)) chunk_ready = guest::rd<uint8_t>(raddr);
            }
        }
    }
    const uint64_t mp = guest::rd<uint64_t>(base + layout::kMotionPackMgr);
    char bytes[64] = "unreadable";
    if (mp && guest::ok(mp + layout::kRoomWaitByte0, 4)) {
        std::snprintf(bytes, sizeof bytes, "b0=%u b1=%u b2=%u b3=%u", guest::rd<uint8_t>(mp + layout::kRoomWaitByte0),
                      guest::rd<uint8_t>(mp + layout::kRoomWaitByte1), guest::rd<uint8_t>(mp + layout::kRoomWaitByte2),
                      guest::rd<uint8_t>(mp + layout::kRoomWaitByte3));
    }
    char line[256];
    std::snprintf(line, sizeof line, "pos=(%.1f,%.1f,%.1f) chunk=(%d,%d) id=%u ready=%d; load-gate %s", static_cast<double>(px),
                  static_cast<double>(py), static_cast<double>(pz), cx, cz, chunk_id, chunk_ready, bytes);
    return line;
}

}  // namespace nxrt::games::pkp
