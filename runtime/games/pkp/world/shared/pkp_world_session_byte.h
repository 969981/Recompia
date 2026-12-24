// SPDX-License-Identifier: GPL-3.0-or-later
// The game state's Link Play session bits (layout::kStateSession). A wrong offset fails without a crash: the game stays offline, sends
// nothing and answers nothing. So the offset is compared with the game's own code whenever a session is set.
#pragma once
#include <cstdint>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"

namespace nxrt::games::pkp::world {

inline void log_session_byte(uint64_t base, const char* tag) {
    const uint64_t load = base + layout::kIsOnline + layout::kIsOnlineLoad;
    const uint32_t word = guest::ok(load, 4) ? guest::rd<uint32_t>(load) : 0;
    const uint32_t reads = (word >> 10) & 0xfffu;   // ldrb's own offset
    if ((word & 0xffc00000u) == 0x39400000u && reads == layout::kStateSession)
        NXLOG_I(tag, "session byte: written where the game's own online question reads it (+0x%x)", reads);
    else
        NXLOG_W(tag, "session byte: WRONG PLACE, written at +0x%llx, the game's own online question has code %08x (+0x%x)",
                static_cast<unsigned long long>(layout::kStateSession), word, reads);
}

}  // namespace nxrt::games::pkp::world
