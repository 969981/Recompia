// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the log of the challenges this world itself is recorded in (recomp/games/pkp/server_challenge_players_201.py, which calls
// it right before the game's own code writes the record). Any thread.
#include <atomic>
#include <cstdint>
#include <iterator>

#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"

extern "C" void pkp_challenge_own_record(uint32_t what, uint64_t id) {
    static constexpr const char* kWhat[] = {"takes part in", "dates its claim of"};
    static std::atomic<uint32_t> count[std::size(kWhat)]{};
    if (what >= std::size(kWhat)) return;
    const uint32_t n = count[what].fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 40 || n % 100 == 0)
        NXLOG_I(nxrt::games::pkp::world::proto::kTag, "challenges: this world %s challenge %u (%u so far)", kWhat[what],
                static_cast<unsigned>(id & 0xffff), n);
}
