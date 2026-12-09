// SPDX-License-Identifier: GPL-3.0-or-later
// World server: crafting result replay (pkp_world_craft.h).
#include "world/server/pkp_world_craft.h"

#include <algorithm>
#include <deque>
#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/server/pkp_world_actions.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::craft {
namespace {

using proto::kTag;
namespace L = layout;

struct Pending {
    unsigned slot = 0;
    std::string who;
    proto::CraftResult cr;
};

struct State {
    uint64_t base = 0;
    std::mutex mu;
    std::deque<Pending> queue;
    uint64_t total_ok = 0;
    uint64_t total_refused = 0;
};

State& st() {
    static State s;
    return s;
}

// Look up the recipe's u16 result item id via the game's recipe table (same sequence as 0x74df80):
//   mgr = **[base + kCraftRecipeTable]; offset = (mgr+0x2b70 > 0x66) ? 0x330 : 0;
//   tbl = [mgr + offset + 0x10]; rows = vf+0x38(tbl, 0); entry = vf+0x30(rows, recipe_id);
//   rec = [entry + 8] ? [entry + 8] : [base + kCraftResultNullRec]; result_item = *(u16*)(rec + 0x12).
uint16_t lookup_recipe_result(::Ctx* c, uint64_t base, uint16_t recipe_id) {
    const uint64_t mgr = guest::deref(base + L::kCraftRecipeTable);
    if (!mgr || !guest::ok(mgr + 0x2b70, 4)) return 0;
    const uint32_t count = guest::rd<uint32_t>(mgr + 0x2b70);
    const uint64_t off = count > 102u ? 0x330u : 0u;
    if (!guest::ok(mgr + off + 0x10, 8)) return 0;
    const uint64_t tbl = guest::rd<uint64_t>(mgr + off + 0x10);
    if (!tbl || !guest::ok(tbl, 8)) return 0;
    const uint64_t tbl_vt = guest::rd<uint64_t>(tbl);
    if (!tbl_vt || !guest::ok(tbl_vt + 0x38, 8)) return 0;
    const uint64_t fn_rows = guest::rd<uint64_t>(tbl_vt + 0x38);
    if (!fn_rows) return 0;
    const uint64_t rows = guest::call(c, fn_rows, tbl, 0);
    if (!rows || !guest::ok(rows, 8)) return 0;
    const uint64_t rows_vt = guest::rd<uint64_t>(rows);
    if (!rows_vt || !guest::ok(rows_vt + 0x30, 8)) return 0;
    const uint64_t fn_entry = guest::rd<uint64_t>(rows_vt + 0x30);
    if (!fn_entry) return 0;
    const uint64_t entry = guest::call(c, fn_entry, rows, recipe_id);
    if (!entry || !guest::ok(entry + 8, 8)) return 0;
    uint64_t rec = guest::rd<uint64_t>(entry + 8);
    if (!rec) rec = guest::rd<uint64_t>(base + L::kCraftResultNullRec);
    if (!rec || !guest::ok(rec + 0x12, 2)) return 0;
    return guest::rd<uint16_t>(rec + 0x12);
}

void replay_one(::Ctx* c, uint64_t base, const Pending& p) {
    State& s = st();
    const uint16_t recipe_id = p.cr.recipe_id;
    const uint16_t count = p.cr.count;
    if (recipe_id < 1 || recipe_id > L::kRecipeHistoryMax || count == 0 || count > 999u) {
        ++s.total_refused;
        NXLOG_W(kTag, "craft: refused CraftResult seq %u from %s (slot %u): recipe %u count %u out of range",
                p.cr.seq, p.who.c_str(), p.slot, static_cast<unsigned>(recipe_id), static_cast<unsigned>(count));
        return;
    }

    const uint16_t result_item = lookup_recipe_result(c, base, recipe_id);
    if (result_item == 0 || result_item >= L::kItemHistoryMax) {
        ++s.total_refused;
        NXLOG_W(kTag, "craft: refused CraftResult seq %u from %s (slot %u): recipe %u yielded invalid result item %u",
                p.cr.seq, p.who.c_str(), p.slot, static_cast<unsigned>(recipe_id), static_cast<unsigned>(result_item));
        return;
    }

    std::string why;
    const bool ran = actions::act(c, p.slot, 0, "craft result", [&]() {
        const uint64_t r = guest::deref(base + L::kSaveRoot);
        const uint64_t player = players::in_slot(base, 0);
        if (!r || !player) {
            NXLOG_W(kTag, "craft: CraftResult seq %u from %s skipped inside scope: root 0x%llx player 0x%llx",
                    p.cr.seq, p.who.c_str(), static_cast<unsigned long long>(r), static_cast<unsigned long long>(player));
            return;
        }

        const uint8_t item_hist_before = guest::rd<uint8_t>(r + L::kItemHistory + result_item);
        const uint16_t craft_cnt_before = guest::rd<uint16_t>(r + L::kCraftCountSave);
        const uint8_t recipe_flags_before = guest::rd<uint8_t>(r + L::kRecipeHistoryFlags + uint64_t{recipe_id} * L::kRecipeHistoryStride);

        // 1. Item history ("First one!" bits 0/1/6 + 0x1136580 report), quiet on server (w2 = 0).
        guest::call(c, base + L::kItemHistoryMark, player, result_item, 0, 0, count);

        // 2. Learn any recipes triggered by acquiring result_item (m_itemAcquireRecipe -> 0x2e75c0 -> 0x2e7240). Quiet (w2 1): the
        //    crafting client ran the same learn with its notice already, so the H16 moment hook (it skips quiet learns) sends no second one.
        guest::call(c, base + L::kItemAcquireRecipes, player, result_item, 1, 0, 0);

        // 3. Total craft count (R+0x7416b0, u16 clamped to 9999 = 0x270f).
        const uint32_t sum = static_cast<uint32_t>(craft_cnt_before) + static_cast<uint32_t>(count);
        const uint16_t craft_cnt_after = static_cast<uint16_t>(std::min<uint32_t>(sum, 0x270fu));
        guest::wr<uint16_t>(r + L::kCraftCountSave, craft_cnt_after);

        // 4. Challenge progress (0x63ff00(challenge_mgr, recipe_id, count, !already_crafted)).
        const uint32_t already_crafted = static_cast<uint32_t>(guest::call(c, base + L::kRecipeCraftedCheck, recipe_id) & 1u);
        const uint64_t challenge_mgr = guest::rd<uint64_t>(base + L::kChallengeManager);
        if (challenge_mgr) {
            guest::call(c, base + L::kChallengeCraft, challenge_mgr, recipe_id, count, already_crafted ? 0u : 1u);
        }

        // 5. Recipe "crafted before" bit 4 (0x10) in m_recipeHistory.
        guest::call(c, base + L::kRecipeSetCrafted, recipe_id, 1);

        // 6. Craft report (0x1136af4(result_item, count, total_craft_count)).
        guest::call(c, base + L::kCraftReport, result_item, count, craft_cnt_after);

        const uint8_t item_hist_after = guest::rd<uint8_t>(r + L::kItemHistory + result_item);
        const uint8_t recipe_flags_after = guest::rd<uint8_t>(r + L::kRecipeHistoryFlags + uint64_t{recipe_id} * L::kRecipeHistoryStride);
        NXLOG_I(kTag, "craft: replayed CraftResult seq %u for %s (slot %u): recipe %u x%u -> item %u; "
                      "item_hist 0x%02x->0x%02x, craft_cnt %u->%u, recipe_flags 0x%02x->0x%02x, first_craft=%u, challenge_mgr=%s",
                p.cr.seq, p.who.c_str(), p.slot, static_cast<unsigned>(recipe_id), static_cast<unsigned>(count),
                static_cast<unsigned>(result_item), static_cast<unsigned>(item_hist_before), static_cast<unsigned>(item_hist_after),
                static_cast<unsigned>(craft_cnt_before), static_cast<unsigned>(craft_cnt_after),
                static_cast<unsigned>(recipe_flags_before), static_cast<unsigned>(recipe_flags_after),
                already_crafted ? 0u : 1u, challenge_mgr ? "ok" : "null");
    }, &why);

    if (ran) {
        ++s.total_ok;
    } else {
        ++s.total_refused;
        NXLOG_W(kTag, "craft: CraftResult seq %u from %s (slot %u, recipe %u x%u) could not run: %s",
                p.cr.seq, p.who.c_str(), p.slot, static_cast<unsigned>(recipe_id), static_cast<unsigned>(count), why.c_str());
    }
}

}  // namespace

void start(uint64_t base) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.base = base;
    s.queue.clear();
    s.total_ok = s.total_refused = 0;
    NXLOG_I(kTag, "craft: server replay ready (kind %u)", static_cast<unsigned>(proto::Kind::CraftResult));
}

void stop() {
    State& s = st();
    uint64_t ok = 0, refused = 0;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        ok = s.total_ok;
        refused = s.total_refused;
        s.queue.clear();
        s.base = 0;
    }
    NXLOG_I(kTag, "craft: server off (%llu replayed, %llu refused)",
            static_cast<unsigned long long>(ok), static_cast<unsigned long long>(refused));
}

void push(unsigned pm_slot, const std::string& who, const proto::CraftResult& cr) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!s.base) return;
    s.queue.push_back(Pending{pm_slot, who, cr});
    NXLOG_I(kTag, "craft: queued CraftResult seq %u from %s (slot %u): recipe %u x%u",
            cr.seq, who.c_str(), pm_slot, static_cast<unsigned>(cr.recipe_id), static_cast<unsigned>(cr.count));
}

void game_frame(::Ctx* c, bool stage_up) {
    State& s = st();
    if (!s.base || !stage_up) return;
    std::deque<Pending> work;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (s.queue.empty()) return;
        work.swap(s.queue);
    }
    for (const Pending& p : work) replay_one(c, s.base, p);
}

}  // namespace nxrt::games::pkp::world::server::craft
