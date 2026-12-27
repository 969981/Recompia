// SPDX-License-Identifier: GPL-3.0-or-later
// Compare the daily shop the server selected with what a visitor sees at PC open. Never refresh the list here.
#pragma once
#include <array>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::shop_log {

struct Lineup {
    std::array<uint16_t, layout::kShopDailyCount> entries{};
    std::array<uint32_t, layout::kShopDailyCount> conditions{};   // 0: the game's list leaves the entry out
    uint32_t listed = 0;
    uint8_t area = 0, quest = 0, rotation = 0;
    bool unlocked = false;

    bool operator==(const Lineup&) const = default;

    bool read(uint64_t base, uint64_t root) {
        namespace L = layout;
        const uint64_t gm = guest::deref(base + L::kGameState);
        uint8_t flags = 0;
        if (!root || !guest::read(gm + L::kStateStage, area) || area == L::kStageCloudIsland ||
            !guest::read(root + L::quest_word(L::kShopDailyQuest), quest) ||
            !guest::read(root + L::kSaveAbilities + L::kShopDailyFlag / 8, flags) ||
            !guest::read(root + L::kShopDailyDay, rotation)) return false;
        unlocked = (flags >> (L::kShopDailyFlag & 7)) & 1;
        listed = 0;
        for (unsigned i = 0; i < entries.size(); ++i) {
            const uint64_t slot = root + L::kShopDailySlots + i * L::kShopDailyStride;
            if (!guest::read(slot, entries[i]) || !guest::read(slot + L::kShopDailyCondition, conditions[i])) return false;
            if (!entries[i] || entries[i] > L::kShopEntryMax) continue;
            if (!guest::read(root + L::kShopPurchases + entries[i] * L::kShopPurchaseStride, flags)) return false;
            if (flags & L::kShopListedBit) listed |= 1u << i;
        }
        return true;
    }

    // `more`: what only this side knows, put at the end of the line.
    void log(const char* role, uint32_t day, const std::string& more = {}) const {
        std::string slots, rows;
        for (size_t i = 0; i < entries.size(); ++i) {
            slots += (i ? "," : "") + std::to_string(entries[i]);
            rows += (i ? "," : "") + std::to_string(conditions[i]);
        }
        NXLOG_I(proto::kTag, "daily shop: %s area %u day %u quest %u state %u done %d flag %u set %d rotation %u slots [%s] conditions [%s] "
                "listed mask 0x%x%s",
                role, area, day, layout::kShopDailyQuest, quest, quest == layout::kQuestDone, layout::kShopDailyFlag, unlocked,
                rotation, slots.c_str(), rows.c_str(), listed, more.c_str());
    }
};

}  // namespace nxrt::games::pkp::world::shop_log
