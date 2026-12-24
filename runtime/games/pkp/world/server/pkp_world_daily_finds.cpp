// SPDX-License-Identifier: GPL-3.0-or-later
// World server: a player took a daily find (pkp_world_daily_finds.h).
#include "world/server/pkp_world_daily_finds.h"

#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_habitat_sync.h"
#include "world/server/pkp_world_story_items.h"
#include "world/shared/pkp_world_habitats.h"

namespace nxrt::games::pkp::world::server::daily_finds {
namespace {

namespace L = layout;
namespace hb = world::habitats;
using proto::kTag;

unsigned kind_of(::Ctx* c, uint64_t base, uint16_t item) { return static_cast<unsigned>(guest::call(c, base + L::kItemCategory, item) & 0xff); }

// The player's game shows a tip after its first find, but may not write that it did. Recorded here as the game's own popup does.
void record_tip(::Ctx* c, uint64_t base) {
    const uint64_t root = guest::deref(base + L::kSaveRoot), at = root + L::kTipSeenBase + L::kFindTip * 2ull;
    if (!root || (guest::rd<uint8_t>(at) & 4)) return;
    guest::call(c, base + L::kTipUnlockCall, root + L::kTipUnlockRoot, L::kFindTip, 1);
    guest::wr<uint8_t>(at, guest::rd<uint8_t>(at) | 4);
    NXLOG_I(kTag, "daily finds: the tip about them is recorded as seen");
}

}  // namespace

void run(::Ctx* c, uint64_t base, unsigned slot, const proto::Intent& in) {
    const uint32_t row = in.menu[0];
    const std::string who = actions::who_in(slot);
    const uint64_t find = row < L::kFindRows ? hb::find(base, row) : 0, save = find ? hb::find_save(base, row) : 0;
    // The player's game waits for the host's word about this find; it comes with the row, also when there was nothing to give.
    const auto not_given = [&](const std::string& why) {
        NXLOG_W(kTag, "daily finds: %s took find %u (item %u there), nothing given: %s", who.c_str(), row, in.menu[1], why.c_str());
        if (find) habitat_sync::again(L::kGameEventFind, static_cast<uint16_t>(row));
    };
    if (!save) return not_given("no such find here");
    if (!hb::find_there(base, row)) return not_given("it is gone already");
    const uint8_t holder = guest::rd<uint8_t>(find + L::kFindHolder);
    uint16_t item = 0;
    unsigned kind = 0, count = 0, shown = 0;
    std::string why;
    const bool ran = actions::act(c, slot, 0, "daily find", [&] {
        const uint8_t lane = guest::rd<uint8_t>(find + L::kFindLane);
        guest::wr<uint8_t>(find + L::kFindLane, 0);   // the player who takes it is the game's own player here
        guest::call(c, base + L::kFindRenew, find);   // the game's own look whether the recipe is known by now: then another one
        item = guest::rd<uint16_t>(save + L::kFindSaveItem);
        count = guest::rd<uint8_t>(save + L::kFindSaveCount);
        kind = item ? kind_of(c, base, item) : 0;
        if (kind == L::kItemCategoryRecipe || kind == L::kItemCategoryRecipeSet) {
            guest::call(c, base + L::kFindTake, find);
        } else if (item) {
            // For an item the game opens a window whose script gives it. Nobody can close a window here, so the game's own giving action
            // runs, with the pickup message on the player's screen. The count is the host's for a find a visitor took.
            const uint64_t body = acting::acting_body(), sp = guest::scratch(c, 0x400), action = sp + 0x200;
            guest::wr<uint64_t>(action, 0);
            guest::wr<uint64_t>(action + 8, 0);
            guest::wr<uint16_t>(action + 4, item);
            guest::wr<uint8_t>(action + 8, static_cast<uint8_t>(count ? count : 1));
            guest::wr<uint64_t>(body + L::kToastCount, 0);
            guest::call(c, base + L::kStoryGiveItem, action, 0, 0, 0, 0, sp);
            shown = story_items::pass_on_messages(slot, body);
            guest::call(c, base + L::kFindCount, row >= L::kFindFirstOfSecond ? 1 : 0);
            const uint64_t told = guest::deref(base + L::kFindTold);
            if (told) guest::call(c, base + L::kFindTell, told, guest::rd<uint8_t>(find + L::kFindSecond));
        }
        if (row < L::kFindFirstOfSecond) record_tip(c, base);
        guest::wr<uint8_t>(find + L::kFindLane, lane);
        // What the host does when a visitor says that it is done with a find: the row is empty for everybody, and nobody holds it.
        guest::call(c, base + L::kFindRemove, find);
        if (guest::rd<uint8_t>(find + L::kFindHolder) == holder) guest::call(c, base + L::kFindHold, find, holder, 0);
    }, &why);
    if (!ran) return not_given(why);
    const bool gone = !hb::find_there(base, row);
    NXLOG_I(kTag, "daily finds: %s took find %u: item %u x%u (kind 0x%x, the player saw item %u), held by member %u, %u pickup messages; %s",
            who.c_str(), row, item, count, kind, in.menu[1], unsigned(holder), shown, gone ? "gone for everybody" : "STILL THERE");
    if (!item) NXLOG_W(kTag, "daily finds: find %u was empty: no recipe was left to give", row);
    habitat_sync::again(L::kGameEventFind, static_cast<uint16_t>(row));
}

}  // namespace nxrt::games::pkp::world::server::daily_finds
