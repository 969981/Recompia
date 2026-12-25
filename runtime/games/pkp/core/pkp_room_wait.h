// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: what entering a house still waits for (pkp_layout.h kRoomSeq, step 4). Reads only.
#pragma once
#include <cstdint>
#include <string>

namespace nxrt::games::pkp {

inline constexpr int kRoomLoadStep = 4;   // the step that waits until the inside of the house is loaded

// `seq`: a readable room sequence. The inside's ground (its chunk) and the four load bytes.
std::string room_load_text(uint64_t base, uint64_t seq);

}  // namespace nxrt::games::pkp
