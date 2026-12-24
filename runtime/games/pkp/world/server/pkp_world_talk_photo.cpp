// SPDX-License-Identifier: GPL-3.0-or-later
// World server: temporary photo album row bridge for photo contest judging (pkp_world_talk_photo.h).
#include "world/server/pkp_world_talk_photo.h"

#include <cstdio>
#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/server/pkp_world_snapshot.h"

namespace nxrt::games::pkp::world::server::talk_photo {
namespace {

using proto::kTag;
namespace L = layout;

// Game thread only.
bool g_active = false;
uint16_t g_number = 0;
std::array<uint8_t, proto::kPhotoRowBytes> g_row{};
bool g_entered_before = false;
bool g_entered_after = false;
Guard* g_open = nullptr;   // outermost open Guard in talks::scoped()

uint64_t photo_list(uint64_t base) {
    if (!base || !L::kPhotoListOff) return 0;
    const uint64_t mgr = guest::deref(base + L::kRenderViewMgr);
    if (!mgr) return 0;
    const uint64_t list = mgr + L::kPhotoListOff;
    return guest::ok(list + L::kPhotoListCount, 8) ? list : 0;
}

}  // namespace

bool held() { return g_active; }

void prepare(uint64_t runner) {
    if (!L::kRunnerPhotoPick || !runner || !guest::ok(runner + L::kRunnerPhotoPick, 4)) return;
    guest::wr<int32_t>(runner + L::kRunnerPhotoPick, -1);
}

void apply(::Ctx* c, uint64_t base, uint64_t runner, const proto::Answer& a, std::string* note) {
    drop();
    if (!L::kRunnerPhotoPick || !runner || !guest::ok(runner + L::kRunnerPhotoPick, 4)) return;
    if (a.photo_row.empty()) {
        guest::wr<int32_t>(runner + L::kRunnerPhotoPick, -1);
        *note = "photo picker cancelled";
        return;
    }
    if (a.photo_row.size() != proto::kPhotoRowBytes || a.photo_number > proto::kPhotoMaxNumber) {
        guest::wr<int32_t>(runner + L::kRunnerPhotoPick, -1);
        *note = "photo row rejected (invalid size or number)";
        NXLOG_W(kTag, "talk photo: rejected photo %u with %zu bytes", static_cast<unsigned>(a.photo_number), a.photo_row.size());
        return;
    }
    if (!photo_list(base)) {
        guest::wr<int32_t>(runner + L::kRunnerPhotoPick, -1);
        *note = "photo list not readable on server";
        NXLOG_W(kTag, "talk photo: photo %u dropped because server photo list is not readable", static_cast<unsigned>(a.photo_number));
        return;
    }
    g_active = true;
    g_number = a.photo_number;
    std::memcpy(g_row.data(), a.photo_row.data(), proto::kPhotoRowBytes);
    g_entered_before = (g_row[L::kPhotoEnteredOff] & L::kPhotoEnteredBit) != 0;
    g_entered_after = g_entered_before;
    guest::wr<int32_t>(runner + L::kRunnerPhotoPick, 0);
    char t[96];
    std::snprintf(t, sizeof t, "photo %u (%zu B, entered=%d)", static_cast<unsigned>(g_number), a.photo_row.size(), int(g_entered_before));
    *note = t;
    NXLOG_I(kTag, "talk photo: holding %s for judging", t);
    if (g_open) g_open->engage(c, base);
}

Guard::Guard(::Ctx* c, uint64_t base) {
    if (g_open) return;   // nested scope: outermost guard already owns injection and restore
    owns_slot_ = true;
    g_open = this;
    engage(c, base);
}

void Guard::engage(::Ctx* c, uint64_t base) {
    if (!owns_slot_ || active_ || !g_active || !L::kPhotoIndexToRow) return;
    if (snapshot::copying()) {
        NXLOG_W(kTag, "talk photo: photo %u skipped because a save copy is running", static_cast<unsigned>(g_number));
        return;
    }
    const uint64_t list = photo_list(base);
    if (!list) return;
    saved_count_ = guest::rd<uint32_t>(list + L::kPhotoListCount);
    saved_entry0_ = guest::rd<uint32_t>(list + L::kPhotoListEntries);
    guest::wr<uint32_t>(list + L::kPhotoListCount, 1);
    guest::wr<uint32_t>(list + L::kPhotoListEntries, g_number);
    const uint64_t row = guest::call(c, base + L::kPhotoIndexToRow, list, 0);
    if (!row || !guest::ok(row, proto::kPhotoRowBytes)) {
        guest::wr<uint32_t>(list + L::kPhotoListCount, saved_count_);
        guest::wr<uint32_t>(list + L::kPhotoListEntries, saved_entry0_);
        return;
    }
    list_ = list;
    row_addr_ = row;
    std::memcpy(saved_row_.data(), reinterpret_cast<const void*>(row), proto::kPhotoRowBytes);
    std::memcpy(reinterpret_cast<void*>(row), g_row.data(), proto::kPhotoRowBytes);
    active_ = true;
}

Guard::~Guard() {
    if (active_) {
        std::memcpy(g_row.data(), reinterpret_cast<const void*>(row_addr_), proto::kPhotoRowBytes);
        g_entered_after = (g_row[L::kPhotoEnteredOff] & L::kPhotoEnteredBit) != 0;
        std::memcpy(reinterpret_cast<void*>(row_addr_), saved_row_.data(), proto::kPhotoRowBytes);
        guest::wr<uint32_t>(list_ + L::kPhotoListCount, saved_count_);
        guest::wr<uint32_t>(list_ + L::kPhotoListEntries, saved_entry0_);
    }
    if (owns_slot_) g_open = nullptr;
}

uint32_t take_entered_and_drop() {
    uint32_t out = 0;
    if (g_active) {
        if (!g_entered_before && g_entered_after) {
            out = static_cast<uint32_t>(g_number) + 1;
            NXLOG_I(kTag, "talk photo: photo %u marked as entered by the game, returning mark to player", static_cast<unsigned>(g_number));
        } else {
            NXLOG_I(kTag, "talk photo: photo %u released (entered %d -> %d)", static_cast<unsigned>(g_number), int(g_entered_before),
                    int(g_entered_after));
        }
    }
    drop();
    return out;
}

void drop() {
    g_active = false;
    g_number = 0;
    g_row.fill(0);
    g_entered_before = false;
    g_entered_after = false;
}

}  // namespace nxrt::games::pkp::world::server::talk_photo
