// SPDX-License-Identifier: GPL-3.0-or-later
// World client: back to the title (pkp_world_leave.h).
#include "world/client/pkp_world_leave.h"

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::client::leave {

namespace L = layout;
using proto::kTag;

bool to_title(::Ctx* c, uint64_t base, std::string* why) {
    const uint64_t gm = guest::deref(base + L::kGameState), tm = guest::deref(base + L::kTripManager);
    if (!guest::ok(gm, L::kQuitRequest + 0x12) || !guest::ok(tm, 8)) {
        *why = "no game state or trip manager";
        return false;
    }
    const uint64_t q = gm + L::kQuitRequest;
    NXLOG_I(kTag, "client leave: quit request before: type %u kind 0x%llx; trip request stage %u", guest::rd<uint32_t>(q),
            static_cast<unsigned long long>(guest::rd<uint64_t>(q + 8)), guest::rd<uint8_t>(gm + 0x48));
    guest::wr<uint32_t>(q, 2);
    guest::wr<uint16_t>(q + 4, 0);
    guest::wr<uint8_t>(q + 6, 0);
    guest::wr<uint64_t>(q + 8, L::kQuitNoSave);
    guest::wr<uint16_t>(q + 0x10, 0xffff);
    guest::call(c, base + L::kSceneSubmit, tm, L::kSceneLeave);
    NXLOG_I(kTag, "client leave: the leave scene is submitted (no save); the title follows once the stage is unloaded");
    return true;
}

}  // namespace nxrt::games::pkp::world::client::leave
