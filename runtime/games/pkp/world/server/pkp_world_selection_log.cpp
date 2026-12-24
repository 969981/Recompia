// SPDX-License-Identifier: GPL-3.0-or-later
// Observation of a visitor's direct ability selection (pkp_world_selection_log.h).
#include "world/server/pkp_world_selection_log.h"

#include <cstdio>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "world/shared/pkp_world_trace.h"

namespace nxrt::games::pkp::world::server::selection_log {

namespace L = layout;

void log_direct(::Ctx* c, uint64_t base, int slot, uint32_t seq, uint64_t actor, uint32_t requested) {
    const uint64_t comp = actor + L::kPlayerAbilityComp;
    if (!L::kAbilityWheelSlot || !guest::ok(comp, 0x20)) {
        trace::activity(slot, "selection seq=%u id=%u wheel not read: getter unmapped or no ability component", seq, requested);
        return;
    }
    char wheel[64] = {};
    size_t n = 0;
    bool listed = false;
    for (unsigned i = 0; i < L::kAbilityWheelSlots && n + 8 < sizeof wheel; ++i) {
        const auto id = static_cast<unsigned>(guest::call(c, base + L::kAbilityWheelSlot, comp, i, 0) & 0xffu);
        listed = listed || id == requested;
        n += static_cast<size_t>(std::snprintf(wheel + n, sizeof wheel - n, " %u", id));
    }
    int learned = -1;
    const uint64_t root = guest::deref(base + L::kSaveRoot);
    const uint64_t entry = root ? root + L::kSkillHistory + L::kSkillHistoryStride * requested : 0;
    if (entry && requested >= 1 && requested <= 60 && guest::ok(entry, 1)) learned = guest::rd<uint8_t>(entry) & 1;
    const int pad_byte = guest::ok(actor + L::kPlayerModeByte, 1) ? guest::rd<uint8_t>(actor + L::kPlayerModeByte) : -1;
    const int current = guest::ok(actor + L::kPlayerAbility, 1) ? guest::rd<uint8_t>(actor + L::kPlayerAbility) : -1;
    trace::activity(slot, "selection seq=%u direct id=%u observed (not gating): on_wheel=%d wheel=[%s ] learned=%d wheel_selector_byte=%d "
                          "current=%d body=0x%llx",
                    seq, requested, listed ? 1 : 0, wheel, learned, pad_byte, current, static_cast<unsigned long long>(actor));
}

}  // namespace nxrt::games::pkp::world::server::selection_log
