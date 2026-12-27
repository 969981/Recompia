// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the story is told of a find dug out of a dig spot (recomp/games/pkp/server_dig_find_300.py, which calls this from the
// online arm of the game's own step). The game tells it only when it plays offline. Game thread, inside that step.
#include <atomic>
#include <cstdint>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"

extern "C" void pkp_server_dug_find(::Ctx* c) {
    namespace guest = nxrt::games::pkp::guest;
    namespace L = nxrt::games::pkp::layout;
    using nxrt::games::pkp::world::proto::kTag;
    static std::atomic<uint32_t> count{0};
    const uint64_t base = nxrt::mem::kMainBase;
    const uint64_t story = guest::deref(guest::deref(base + L::kGameState) + L::kContentsScheduler);
    if (!L::kDugFindNotice || !story) {
        NXLOG_W(kTag, "dig: a find is out, NOT told, the story is not loaded");
        return;
    }
    guest::call(c, base + L::kDugFindNotice, story, 0, 0, 0, 0, guest::scratch(c, 0x200));
    const uint32_t n = count.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 40 || n % 50 == 0) NXLOG_I(kTag, "dig: a find is out, the story is told (%u so far)", n);
}
