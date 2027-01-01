// SPDX-License-Identifier: GPL-3.0-or-later
// World server: what the world remembers about items a player got through the tunnel (pkp_world_item_records.h).
#include "world/server/pkp_world_item_records.h"

#include <algorithm>
#include <map>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_tables.h"
#include "nxrt/log.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_story_notices.h"
#include "world/shared/pkp_world_drops.h"
#include "world/shared/pkp_world_net_codec.h"

namespace nxrt::games::pkp::world::server::item_records {
namespace {

namespace L = layout;
using proto::kTag;

constexpr uint32_t kItemIdMask = 0x1fffu;
constexpr uint32_t kMostCrafted = 9999;   // the game's own top of the count

uint64_t g_base = 0;
std::vector<uint16_t> g_pieces;   // game thread: memory pieces the request being answered gave

std::map<uint32_t, uint32_t> totals(const std::vector<proto::BagSlot>& bag) {
    std::map<uint32_t, uint32_t> r;
    for (const proto::BagSlot& s : bag)
        if (s.count && (s.item & kItemIdMask)) r[s.item & kItemIdMask] += s.count;
    return r;
}

// The item on the ground lay in a bag before.
bool dropped_by_a_player(uint64_t base, uint32_t net) {
    const uint64_t entry = net <= 0xffff ? drops::entry_of(base, static_cast<uint16_t>(net)) : 0;
    const uint64_t element = entry ? guest::rd<uint64_t>(entry) : 0;
    return guest::ok(element, L::kDropElemMarks + 1) && (guest::rd<uint8_t>(element + L::kDropElemMarks) & L::kDropElemHadBefore);
}

// The game does the same for every other item a visitor picks up, a few steps further down.
int on_piece(::Ctx* c, uint64_t, void*) {
    const uint64_t entry = c->x[21], element = guest::ok(entry, 8) ? guest::rd<uint64_t>(entry) : 0;
    uint32_t word = 0;
    if (!guest::read(element + L::kDropElemItem, word) || !(word & kItemIdMask)) {
        NXLOG_W(kTag, "memory piece: the game gave a player one, but its item is not readable: it stays where it lies");
        return 0;
    }
    g_pieces.push_back(static_cast<uint16_t>(word & kItemIdMask));
    guest::call(c, g_base + L::kDropRemove, entry, 0, 0, 0, 0, guest::scratch(c, 0x200));
    return 0;
}

// What a collected piece teaches, for the world. The player's own game shows it.
std::string teach(::Ctx* c, uint64_t base, uint64_t root, uint32_t piece, uint64_t sp) {
    const uint64_t row = tables::row(c, base, L::kPieceGiftTable, piece), gift = row ? guest::rd<uint64_t>(row + 8) : 0;
    if (!guest::ok(gift, L::kPieceGiftKind + 1)) return "teaches nothing (no row)";
    const uint8_t kind = guest::rd<uint8_t>(gift + L::kPieceGiftKind);
    const uint32_t what = guest::rd<uint16_t>(gift + L::kPieceGiftWhat);
    const std::string id = std::to_string(what);
    if (kind == 1 && what && what <= L::kEmoteMax) {
        const uint64_t mark = root + L::kEmoteKnown + what;
        const uint8_t had = guest::rd<uint8_t>(mark);
        if (had & 1) return "teaches emote " + id + " (known)";
        guest::wr<uint8_t>(mark, had | 1);
        guest::call_n<2>(c, base + L::kEmoteWheel, {0, what}, sp);
        return "teaches emote " + id;
    }
    if (kind == 2 && what && what <= L::kOutfitMax) {
        guest::call_n<2>(c, base + L::kOutfitKnown, {root + L::kPieceMarkRoot, what}, sp);
        return "teaches clothes " + id;
    }
    if (kind == 3 && what && what <= L::kHairMax) {
        guest::call_n<2>(c, base + L::kHairKnown, {root + L::kPieceMarkRoot, what}, sp);
        return "teaches hairstyle " + id;
    }
    if (kind == 4) return "brings skin patterns: the game works them out from the collected pieces";
    return "teaches nothing (kind " + std::to_string(kind) + ", " + id + ")";
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    g_pieces.clear();
    if (L::kPieceAnswered) hooks.add_mid(base + L::kPieceAnswered, &on_piece);
}

void mark_dropped(uint64_t base, uint32_t kind, uint64_t body) {
    if (kind != L::kResUseDropPickup || !dropped_by_a_player(base, guest::rd<uint32_t>(body + L::kResUseDropSlotBodyOff))) return;
    const uint64_t flags = body + L::kResUseWorldItemFlagsBodyOff;
    guest::wr<uint32_t>(flags, guest::rd<uint32_t>(flags) | L::kResUseHadBefore);
}

bool newly_got(::Ctx* c, uint64_t base, uint32_t kind, uint64_t body) {
    if (net_codec::carries_bag(kind)) return false;
    switch (kind) {
        case L::kResUseStandTrade: return false;
        case L::kResUseWorldItem: {
            const uint32_t item = guest::rd<uint32_t>(body + L::kResUseItemBodyOff) & kItemIdMask;
            return !L::kWorldItemHadBefore || !(guest::call_n<1>(c, base + L::kWorldItemHadBefore, {item}, guest::scratch(c, 0x200)) & 1);
        }
        case L::kResUsePartPickup:   // the host's receiver sets the flag for a part a player had placed
        case L::kResUsePullUp:       // the same flag, from the plant's record
        case L::kResUseFlaggedGive:
        case L::kResUseDropPickup: return !(guest::rd<uint32_t>(body + L::kResUseWorldItemFlagsBodyOff) & L::kResUseHadBefore);
        default: return std::find(std::begin(L::kResUseHadBeforeKinds), std::end(L::kResUseHadBeforeKinds), kind) == std::end(L::kResUseHadBeforeKinds);
    }
}

void Batch::gained(unsigned slot, const std::vector<proto::BagSlot>& before, const std::vector<proto::BagSlot>& after, bool counts) {
    const auto had = totals(before);
    for (const auto& [item, n] : totals(after)) {
        const auto it = had.find(item);
        const uint32_t old = it == had.end() ? 0 : it->second;
        if (n > old) gains_.push_back({slot, item, n - old, counts});
    }
}

void Batch::crafted(unsigned slot, uint16_t recipe, uint16_t count) {
    if (recipe && recipe <= L::kRecipeMax && count) crafts_.push_back({slot, recipe, count});
}

void Batch::cooked(unsigned slot, uint8_t recipe, uint16_t times, bool doubled) {
    if (recipe && times) cooks_.push_back({slot, recipe, uint32_t{times} << (doubled ? 1 : 0)});
}

void Batch::traded(unsigned slot, uint16_t creature) {
    if (L::names_actor(creature)) trades_.push_back({slot, creature});
}

void Batch::collected(unsigned slot) {
    for (const uint16_t item : g_pieces) pieces_.push_back({slot, item});
    g_pieces.clear();
}

void Batch::opened(::Ctx* c, uint64_t base, unsigned slot, uint64_t body) {
    if (!L::kItemCategory) return;
    const uint16_t type = guest::rd<uint16_t>(body + L::kResUseObjectTypeBodyOff);
    const std::pair<uint64_t, uint64_t> stacks[] = {{L::kResUseItemBodyOff, L::kResUseCountBodyOff}, {L::kResUseItem2BodyOff, L::kResUseCount2BodyOff}};
    for (const auto& [item_at, count_at] : stacks) {
        const uint16_t item = static_cast<uint16_t>(guest::rd<uint32_t>(body + item_at) & kItemIdMask);
        if (!item || item > L::kItemIdMax || !guest::rd<uint16_t>(body + count_at)) continue;
        const uint8_t category = static_cast<uint8_t>(guest::call_n<1>(c, base + L::kItemCategory, {item}, guest::scratch(c, 0x200)));
        if (category == L::kItemCategoryRecipe || category == L::kItemCategoryRecipeSet || category == L::kItemCategoryHint) {
            lessons_.push_back({slot, item, category});
        } else if (category == L::kItemCategoryPiece) {
            if (type == L::kBallOfPieces) pieces_.push_back({slot, item});   // the game counts a piece only from its own kind of ball
            else NXLOG_W(kTag, "item ball: slot %u: memory piece item %u in a ball of type %u: the game does not count it", slot, unsigned(item), unsigned(type));
        } else if (category == L::kItemCategoryAnyHint) {
            NXLOG_I(kTag, "item ball: slot %u: hint item %u: the player's game picks the habitat and tells it", slot, unsigned(item));
        }
    }
}

void Batch::settle(::Ctx* c, uint64_t base) {
    settle_crafts(c, base);
    settle_cooks(c, base);
    settle_trades(c, base);
    settle_pieces(c, base);
    settle_lessons(c, base);
    if (!L::kItemHistoryMark || !L::kItemAcquireRecipes) return;
    for (const Gain& g : gains_) {
        std::string why;
        const bool ran = actions::act(c, g.slot, 0, "item records", [&] {
            const uint64_t player = acting::acting_body(), sp = guest::scratch(c, 0x200);
            // No notice here: the player's own game shows its pickup message, and a new recipe's notice goes out as a moment.
            guest::call_n<5>(c, base + L::kItemHistoryMark, {player, g.item, 0, g.counts ? 1u : 0u, std::min(g.count, 0xffffu)}, sp);
            guest::call_n<5>(c, base + L::kItemAcquireRecipes, {player, g.item, 0, 0, 0}, sp);
        }, &why);
        NXLOG_I(kTag, "item records: slot %u got item %u x%u (%s): %s", g.slot, g.item, g.count, g.counts ? "newly got" : "had before",
                ran ? "recorded for the world" : why.c_str());
        if (g.counts) story_notices::got(g.slot, g.item);   // as the game: not for an item a player had before
    }
    gains_.clear();
}

// What the visitor's own game does with a memory piece, but for its scene: that one plays on the player's screen.
void Batch::settle_pieces(::Ctx* c, uint64_t base) {
    const uint64_t root = guest::deref(base + L::kSaveRoot);
    const uint64_t events = guest::deref(guest::deref(base + L::kGameState) + L::kStatePieceEvents);
    for (const Piece& p : pieces_) {
        uint32_t piece = 0;
        uint8_t before = 0, after = 0;
        std::string why, taught = "teaches nothing";
        const bool ran = L::kItemPiece && root && actions::act(c, p.slot, 0, "memory piece", [&] {
            const uint64_t sp = guest::scratch(c, 0x200), row = tables::row_or_first(c, base, L::kItemTable, p.item);
            piece = row ? static_cast<uint32_t>(guest::call_n<1>(c, base + L::kItemPiece, {row}, sp)) : 0;
            if (!piece || piece > L::kPieceMax) return;
            const uint64_t mark = root + L::kPieceSeen + piece;
            before = guest::rd<uint8_t>(mark);
            guest::call_n<5>(c, base + L::kItemHistoryMark, {acting::acting_body(), p.item, 0, 1, 1}, sp);
            guest::call_n<3>(c, base + L::kPieceMark, {root + L::kPieceMarkRoot, piece, 1}, sp);
            if (events) guest::call_n<2>(c, base + L::kPieceTold, {events, piece}, sp);
            taught = teach(c, base, root, piece, sp);
            after = guest::rd<uint8_t>(mark);
        }, &why);
        NXLOG_I(kTag, "memory piece: slot %u took item %u = piece %u, collected %u -> %u, %s: %s", p.slot, unsigned(p.item), piece,
                before & 1u, after & 1u, taught.c_str(),
                !ran ? (why.empty() ? "NOT recorded, the save is not up" : why.c_str()) : (after & 1) ? "recorded for the world" : "NOT recorded, no such piece");
    }
    pieces_.clear();
}

// What the visitor's own game does with an opened ball that taught something. It shows the notice itself, so nothing is announced here.
void Batch::settle_lessons(::Ctx* c, uint64_t base) {
    for (const Lesson& l : lessons_) {
        std::string did, why;
        const bool ran = actions::act(c, l.slot, 0, "item ball", [&] {
            const uint64_t sp = guest::scratch(c, 0x200), root = guest::deref(base + L::kSaveRoot);
            const uint64_t row = tables::row_or_first(c, base, L::kItemTable, l.item);
            if (!row || !root) return;
            const auto learn = [&](uint32_t recipe) {
                if (!recipe || recipe > L::kRecipeMax) return;
                const uint64_t flags = root + L::kSaveRecipes + uint64_t{recipe} * L::kRecipeSize + L::kRecipeFlags;
                const bool known = guest::rd<uint8_t>(flags) & L::kRecipeKnown;
                guest::call_n<8>(c, base + L::kRecipeLearn, {acting::acting_body(), recipe, 1, 0, 0, 0, 0, 0}, sp);   // 1: without its notice
                did += " recipe " + std::to_string(recipe) + (known ? " (known)" : (guest::rd<uint8_t>(flags) & L::kRecipeKnown) ? " learned" : " NOT learned");
            };
            if (l.category == L::kItemCategoryRecipe) {
                learn(static_cast<uint32_t>(guest::call_n<1>(c, base + L::kItemRecipe, {row}, sp)) & 0xffffu);
            } else if (l.category == L::kItemCategoryRecipeSet) {
                const uint32_t set = static_cast<uint32_t>(guest::call_n<1>(c, base + L::kItemRecipeSet, {row}, sp)) & 0xffu;
                const uint64_t held = tables::row(c, base, L::kRecipeSetTable, set), list = held ? guest::rd<uint64_t>(held + 8) : 0;
                if (guest::ok(list, L::kRecipeSetSize * 2))
                    for (uint32_t i = 0; i < L::kRecipeSetSize; ++i) learn(guest::rd<uint16_t>(list + i * 2));
            } else {
                const uint32_t hint = static_cast<uint32_t>(guest::call_n<1>(c, base + L::kItemHint, {row}, sp)) & 0xffu;
                const uint64_t held = hint ? tables::row(c, base, L::kHintTable, hint) : 0, at = held ? guest::rd<uint64_t>(held + 8) : 0;
                if (!guest::ok(at, 4)) return;
                const uint32_t habitat = guest::rd<uint16_t>(at), creature = guest::rd<uint16_t>(at + 2);
                if (!habitat || habitat >= L::kHabitatMax) return;
                if (creature && creature <= L::kHintCreatureMax) guest::call_n<1>(c, base + L::kDexSetters[3], {creature}, sp);
                guest::call_n<1>(c, base + L::kHabitatFound, {habitat}, sp);
                if (creature && creature <= L::kHintCreatureMax) guest::call_n<2>(c, base + L::kHintTold, {creature, habitat}, sp);
                did = " hint: habitat " + std::to_string(habitat) + ", creature " + std::to_string(creature);
            }
        }, &why);
        NXLOG_I(kTag, "item ball: slot %u: item %u (kind 0x%x) for the world:%s", l.slot, unsigned(l.item), unsigned(l.category),
                !ran ? (" NOT recorded, " + why).c_str() : did.empty() ? " NOTHING, the item's row is not readable" : did.c_str());
    }
    lessons_.clear();
}

// What the workbench screen's own game does after the items are made: the count, the goals, then the recipe's "made once" mark. The
// goals ask whether this is the first time, so the mark comes last.
void Batch::settle_crafts(::Ctx* c, uint64_t base) {
    const uint64_t root = guest::deref(base + L::kSaveRoot), goals = guest::deref(base + L::kChallengeManager);
    for (const Craft& m : crafts_) {
        bool first = false;
        uint32_t total = 0;
        std::string why;
        const bool ran = root && guest::ok(root + L::kCraftCountSave, 2) && actions::act(c, m.slot, 0, "workbench records", [&] {
            const uint64_t sp = guest::scratch(c, 0x200);
            total = std::min<uint32_t>(guest::rd<uint16_t>(root + L::kCraftCountSave) + m.count, kMostCrafted);
            guest::wr<uint16_t>(root + L::kCraftCountSave, static_cast<uint16_t>(total));
            first = !(guest::call_n<1>(c, base + L::kRecipeCraftedCheck, {m.recipe}, sp) & 1);
            if (goals) guest::call_n<4>(c, base + L::kChallengeCraft, {goals, m.recipe, m.count, first ? 1u : 0u}, sp);
            guest::call_n<2>(c, base + L::kRecipeSetCrafted, {m.recipe, 1}, sp);
        }, &why);
        NXLOG_I(kTag, "workbench: slot %u made recipe %u x%u (first=%d, world total %u, goals %s): %s", m.slot, unsigned(m.recipe),
                unsigned(m.count), first ? 1 : 0, total, goals ? "told" : "not loaded", ran ? "recorded for the world" : why.c_str());
    }
    crafts_.clear();
}

// What the cooking screen's own game does for the challenges once the host has said yes.
void Batch::settle_cooks(::Ctx* c, uint64_t base) {
    const uint64_t goals = guest::deref(base + L::kChallengeManager);
    for (const Cook& m : cooks_) {
        uint32_t dishes = 0;
        std::string why;
        const bool ran = L::kChallengeCooked && goals && actions::act(c, m.slot, 0, "cooking records", [&] {
            const uint64_t row = tables::row_or_first(c, base, L::kCookTable, m.recipe);
            const uint64_t record = row ? guest::deref(row + 8) : 0;
            uint8_t yield = 0;
            if (!record || !guest::read(record + L::kCookYield, yield)) return;
            dishes = yield * m.times;
            guest::call_n<2>(c, base + L::kChallengeCooked, {goals, dishes}, guest::scratch(c, 0x200));
        }, &why);
        NXLOG_I(kTag, "cooking: slot %u cooked recipe %u, %u dish(es): %s", m.slot, unsigned(m.recipe), dishes,
                !goals ? "challenges not loaded" : !ran ? why.c_str() : dishes ? "the challenges are told" : "recipe not found");
    }
    cooks_.clear();
}

// The trade screen tells the story which creature was traded with, but not for a visitor, and every player here is one.
void Batch::settle_trades(::Ctx* c, uint64_t base) {
    const uint64_t story = guest::deref(guest::deref(base + L::kGameState) + L::kContentsScheduler);
    for (const Trade& t : trades_) {
        std::string why;
        const bool ran = L::kCreatureTradedNotice && story && actions::act(c, t.slot, 0, "stand trade", [&] {
            const uint64_t sp = guest::scratch(c, 0x200);
            guest::wr<uint16_t>(sp + 0x10, t.creature);
            guest::call_n<2>(c, base + L::kCreatureTradedNotice, {story, sp + 0x10}, sp);
        }, &why);
        NXLOG_I(kTag, "stand trade: slot %u traded with creature %04x: %s", t.slot, unsigned(t.creature),
                !story ? "story not loaded" : ran ? "the story is told" : why.c_str());
    }
    trades_.clear();
}

}  // namespace nxrt::games::pkp::world::server::item_records
