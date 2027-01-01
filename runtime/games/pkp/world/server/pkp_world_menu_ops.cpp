// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the menu operations a player asks for (pkp_world_menu_ops.h).
#include "world/server/pkp_world_menu_ops.h"

#include <array>
#include <cstring>
#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_player_data.h"
#include "world/server/pkp_world_regions.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_container.h"
#include "world/shared/pkp_world_list_marks.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::menu_ops {
namespace {

using proto::kTag;
namespace L = layout;
constexpr uint64_t kStackRoom = 0x10000;   // below the frame the game was interrupted in

struct Waiting {
    Answer answer;
    uint64_t scan = 0;   // the region scans made when the request ran
};
std::vector<Waiting> g_waiting;   // game thread
std::mutex g_mu;
std::vector<Answer> g_ready;      // under g_mu
std::vector<Answer> g_held;       // main thread: taken last tick

void answer(unsigned slot, const proto::Intent& in, bool ok, uint32_t value, const std::string& why) {
    NXLOG_I(kTag, "menu ops: %s %u of %s: %s (%s)", proto::intent_name(in.type), in.seq, player_data::who(slot).c_str(), ok ? "done" : "refused",
            why.c_str());
    g_waiting.push_back({{slot, {in.seq, in.type, ok, value, why}}, regions::scans()});
    regions::scan_soon();   // the player's screen waits for this answer, and the answer waits for the scan
}

// The records an operation can change, to put them back when it fails half way.
class Undo {
public:
    explicit Undo(uint64_t base) : base_(base), root_(guest::deref(base + L::kSaveRoot)) {
        ok_ = root_ && bag::read(base, &bag_);
        for (size_t i = 0; i < kParts.size(); ++i) {
            records_[i].resize(kParts[i].to - kParts[i].from);
            ok_ = ok_ && guest::read(root_ + kParts[i].from, records_[i].data(), records_[i].size());
        }
    }
    bool ok() const { return ok_; }
    const bag::Contents& bag() const { return bag_; }
    // Only the bytes that differ are written. Says what they were, for the log.
    std::string put_back() {
        bag::Contents now;
        bag::read(base_, &now);
        const bool stacks = now.slots != bag_.slots;
        bag::write(base_, bag_);
        size_t bytes = 0;
        std::string at;
        char t[24];
        for (size_t p = 0; p < kParts.size(); ++p) {
            auto* live = reinterpret_cast<uint8_t*>(root_ + kParts[p].from);
            for (size_t i = 0; i < records_[p].size(); ++i) {
                if (live[i] == records_[p][i]) continue;
                if (++bytes <= 12) {
                    std::snprintf(t, sizeof t, " 0x%x", static_cast<unsigned>(kParts[p].from + i));
                    at += t;
                }
                live[i] = records_[p][i];
            }
        }
        return "put back: money " + std::to_string(now.money) + " -> " + std::to_string(bag_.money) + (stacks ? ", the bag" : "") + ", " +
               std::to_string(bytes) + " record bytes" + (at.empty() ? "" : " at save root +" + at);
    }

private:
    struct Part {
        uint32_t from, to;
    };
    static constexpr std::array<Part, 2> kParts{{{L::kMenuRecordFrom, L::kMenuRecordTo}, {L::kStampCard, L::kStampCardEnd}}};
    uint64_t base_, root_;
    std::array<std::vector<uint8_t>, kParts.size()> records_;
    bag::Contents bag_;
    bool ok_ = false;
};

// The acting player's ability points, as the server's game holds them.
int32_t ability_points(uint64_t base) {
    const uint64_t body = players::in_slot(base, 0), root = guest::deref(base + L::kSaveRoot);
    uint32_t index = 0;
    uint16_t pp = 0;
    if (!body || !root || !guest::read(body + L::kPlayerAbilityComp + L::kAbilityPPIndex, index) || index >= players::kSlots) return -1;
    return guest::read(root + L::kSaveSkills + L::kLiveSkillStride * index + L::kSkillPP, pp) ? pp : -1;
}

// In solo the shop screen makes these two calls once the item is handed over: the upgrades (bag size, ability points) are steps of the
// game's story lines, and a hint's habitat becomes a found one. A player's screen leaves them to the server.
std::string take_effect(::Ctx* c, uint64_t base, uint64_t cm, unsigned slot, uint32_t entry, uint64_t sp) {
    const uint64_t bus = guest::deref(guest::deref(base + L::kGameState) + L::kStateEvent), root = guest::deref(base + L::kSaveRoot);
    std::vector<uint8_t> before(L::kStoryLinesBytes), after(L::kStoryLinesBytes);
    guest::read(root + L::kSaveStoryLines, before.data(), before.size());
    const int32_t had = ability_points(base);
    if (bus) guest::call(c, base + L::kShopBought, bus, entry, 0, 0, 0, sp);
    guest::read(root + L::kSaveStoryLines, after.data(), after.size());
    std::string said = bus ? "" : ", NO story bus: an upgrade has no effect";
    char t[80];
    for (uint32_t b = 0; b * L::kStoryLineSize < before.size(); ++b) {
        const uint64_t at = b * L::kStoryLineSize;
        if (!std::memcmp(&before[at], &after[at], L::kStoryLineSize)) continue;
        std::snprintf(t, sizeof t, ", story line %u step %d -> %d", b, before[at + 0xa] | before[at + 0xb] << 8, after[at + 0xa] | after[at + 0xb] << 8);
        said += t;
    }
    const int32_t has = ability_points(base);
    if (had >= 0 && has > had) {
        player_data::grant_pp(slot, static_cast<uint32_t>(has - had));
        said += ", ability points +" + std::to_string(has - had);
    }
    const uint32_t item = static_cast<uint32_t>(guest::call(c, base + L::kShopItemOf, cm, entry, 0, 0, 0, sp));
    if ((guest::call(c, base + L::kItemCategory, item, 0, 0, 0, 0, sp) & 0xff) == L::kItemCategoryHint) {
        const uint32_t habitat = static_cast<uint32_t>(guest::call(c, base + L::kShopHintHabitat, entry, 0, 0, 0, 0, sp)) & 0xffffu;
        guest::call(c, base + L::kHabitatFound, habitat, 0, 0, 0, 0, sp);
        said += ", habitat " + std::to_string(habitat) + " found";
    }
    return said;
}

bool buy(::Ctx* c, uint64_t base, unsigned slot, const proto::Intent& in, std::string* why) {
    const uint32_t entry = in.menu[1], count = in.menu[2];
    const uint64_t cm = guest::deref(base + L::kChallengeManager);
    if (!L::kShopItemOf || !cm || !entry || entry > L::kShopEntryMax || !count) {
        *why = "no such shop entry " + std::to_string(entry) + " x" + std::to_string(count);
        return false;
    }
    const uint64_t sp = guest::scratch(c, kStackRoom);
    Undo undo(base);
    if (!undo.ok()) {
        *why = "the server's records are not readable";
        return false;
    }
    const auto left = [&] { return static_cast<uint32_t>(guest::call(c, base + L::kShopEntryLeft, entry, 0, 0, 0, 0, sp)); };
    const uint32_t before = left();
    // The last argument would make it a visitor's order, put aside in the world. Here it goes into the buyer's bag.
    const bool bought = guest::call_n<4>(c, base + L::kShopBuy, {0, entry, count, 0}, sp) & 1;
    bag::Contents now;
    bag::read(base, &now);
    char t[160];
    std::snprintf(t, sizeof t, "entry %u x%u, money %u -> %u, left %u -> %u", entry, count, undo.bag().money, now.money, before, left());
    *why = t;
    *why += bought ? take_effect(c, base, cm, slot, entry, sp) : "; the game did not hand it over; " + undo.put_back();
    return bought;
}

// The world's stamp card. The stamp screen makes these calls one after the other and a server has no screen, so they are made here in the
// screen's order, for the player who asked. What it asks right before a step is asked again, a no ends it, and all of it happens or none.
// `value`: the game's own reason why a stamp was refused.
bool stamp(::Ctx* c, uint64_t base, const proto::Intent& in, std::string* why, uint32_t* value) {
    const uint64_t root = guest::deref(base + L::kSaveRoot), state = guest::deref(base + L::kGameState);
    std::array<uint8_t, L::kStampCurrentSize> card{}, now{};
    if (!L::kStampPress || !root || !state || !guest::read(root + L::kStampCurrent, card.data(), card.size())) {
        *why = "the server's card is not readable";
        return false;
    }
    const uint64_t rally = state + L::kStampRally, sp = guest::scratch(c, kStackRoom);
    Undo undo(base);
    if (!undo.ok()) {
        *why = "the server's records are not readable";
        return false;
    }
    const auto card_allowed = [&] { return guest::call(c, base + L::kStampCardAllowed, 0, 0, 0, 0, 0, sp) & 1; };
    const auto text = [](const std::array<uint8_t, L::kStampCurrentSize>& s) {
        char t[32];
        std::snprintf(t, sizeof t, "%u %u %u %u %u", s[0], s[1], s[2], s[3], s[4]);
        return std::string(t);
    };
    switch (static_cast<proto::StampAction>(in.menu[0])) {
        case proto::StampAction::Press: {
            guest::wr<uint32_t>(sp + 0x80, 0);
            const bool can = (guest::call(c, base + L::kStampCheck, rally, sp + 0x80, 0, 0, 0, sp) & 1) != 0;
            const uint32_t reason = guest::rd<uint32_t>(sp + 0x80);
            if (!can && reason != 1) {
                *value = reason;
                *why = "the game says no, reason " + std::to_string(*value) + ", card " + text(card);
                return false;
            }
            uint32_t place = 0;
            if (can) {
                // The next empty place on this card: another player may have stamped since this one looked.
                if (!(guest::call(c, base + L::kStampNextPlace, 0, sp + 0x80, 0, 0, 0, sp) & 1)) {
                    *why = "no empty place, card " + text(card);
                    return false;
                }
                place = guest::rd<uint32_t>(sp + 0x80);
            } else {
                // Full card (reason 1): the game's own kStampPress replaces the player's chosen place (0..4).
                // Refuse if the player had not seen a full card (another player filled the last slot since).
                const std::array<uint8_t, L::kStampCurrentSize> seen = {
                    static_cast<uint8_t>(in.menu[1]), static_cast<uint8_t>(in.menu[1] >> 8), static_cast<uint8_t>(in.menu[1] >> 16),
                    static_cast<uint8_t>(in.menu[1] >> 24), static_cast<uint8_t>(in.menu[2])};
                bool seen_full = true;
                for (const uint8_t s : seen) seen_full = seen_full && s >= 1 && s <= L::kStampKinds;
                place = in.menu[3];
                if (!seen_full || place >= L::kStampCurrentSize) {
                    *value = reason;
                    *why = "full card replace refused (seen " + text(seen) + ", place " + std::to_string(place) + "), card " + text(card);
                    return false;
                }
            }
            guest::call(c, base + L::kStampPress, rally, place, 0, 0, 0, sp);
            break;
        }
        case proto::StampAction::Exchange: {
            const uint32_t first = card[0] | card[1] << 8 | card[2] << 16 | uint32_t{card[3]} << 24;
            const uint64_t cm = guest::deref(base + L::kChallengeManager);
            if (!cm || in.menu[1] != first || in.menu[2] != card[4]) {   // two players can exchange the same card at once
                *why = "not the card the player saw: here " + text(card);
                return false;
            }
            if (!card[0] || card[0] > L::kStampKinds || !card_allowed()) {   // the screen's own two questions
                *why = "the game exchanges no such card here: " + text(card);
                return false;
            }
            const uint32_t coins = static_cast<uint32_t>(guest::call(c, base + L::kStampExchangeSum, rally, 0, 0, 0, 0, sp));
            const uint32_t had = static_cast<uint32_t>(guest::call(c, base + L::kMoneyGet, cm, 0, 0, 0, 0, sp));
            guest::call(c, base + L::kMoneySet, cm, had + coins, 0, 0, 0, sp);
            guest::call(c, base + L::kStampNewCard, rally, 0, 0, 0, 0, sp);
            *why = std::to_string(coins) + " coins, money " + std::to_string(had) + " -> " +
                   std::to_string(static_cast<uint32_t>(guest::call(c, base + L::kMoneyGet, cm, 0, 0, 0, 0, sp))) + ", ";
            break;
        }
        case proto::StampAction::NewCard:
            if (guest::rd<uint8_t>(root + L::kStampFlags) & L::kStampWeeks) {
                *why = "the card is still good";
                return false;
            }
            if (!card_allowed()) {
                *why = "the game starts no card here";
                return false;
            }
            guest::call(c, base + L::kStampNewCard, rally, 0, 0, 0, 0, sp);
            break;
        default: *why = "no such action"; return false;
    }
    guest::read(root + L::kStampCurrent, now.data(), now.size());
    *why += "card " + text(card) + " -> " + text(now);
    const auto action = static_cast<proto::StampAction>(in.menu[0]);
    if (action == proto::StampAction::NewCard || now != card) return true;
    if (action == proto::StampAction::Press) {
        // Replacing a full-card slot with today's same stamp kind leaves the 5 bytes equal while still marking the player stamped today (reason 3).
        guest::wr<uint32_t>(sp + 0x80, 0);
        if (!(guest::call(c, base + L::kStampCheck, rally, sp + 0x80, 0, 0, 0, sp) & 1) && guest::rd<uint32_t>(sp + 0x80) == 3) return true;
    }
    *why += "; the game left the card as it was; " + undo.put_back();
    return false;
}

// What the player's screen must show for the request, whatever became of it: a claim's challenge state. 0: nothing, or not known.
uint32_t standing(uint64_t base, const proto::Intent& in) {
    const uint32_t id = in.menu[0];
    const uint64_t root = guest::deref(base + L::kSaveRoot);
    if (in.type != proto::IntentType::Claim || !root || !id || id > L::kChallengeMax) return 0;
    const uint64_t at = root + L::kSaveChallenges + id * L::kChallengeSize;
    return guest::ok(at, 1) ? guest::rd<uint8_t>(at) : 0;
}

// The date the game wrote for a claim; 0/0/0: none.
std::string claim_date(uint64_t base, uint32_t id) {
    const uint64_t root = guest::deref(base + L::kSaveRoot);
    uint16_t d[3] = {};
    if (!root || !L::kChallengeDate) return "unknown";
    guest::read(root + L::kSaveChallenges + id * L::kChallengeSize - L::kChallengeDate, d);
    return std::to_string(d[0]) + "/" + std::to_string(d[1]) + "/" + std::to_string(d[2]);
}

bool claim(::Ctx* c, uint64_t base, const proto::Intent& in, std::string* why) {
    const uint64_t cm = guest::deref(base + L::kChallengeManager);
    const uint32_t before = standing(base, in);
    const std::string which = "challenge " + std::to_string(in.menu[0]);
    if (!cm || before != L::kChallengeDone) {   // the game's claim pays without looking
        *why = which + (before == L::kChallengeClaimed ? " is already claimed" : " has nothing to claim, state " + std::to_string(before));
        return false;
    }
    bag::Contents had, has;
    bag::read(base, &had);
    guest::call(c, base + L::kChallengeClaim, cm, in.menu[0], 0, 0, 0, guest::scratch(c, kStackRoom));
    bag::read(base, &has);
    const uint32_t now = standing(base, in);
    *why = which + ", state " + std::to_string(before) + " -> " + std::to_string(now) + ", money " + std::to_string(had.money) + " -> " +
           std::to_string(has.money) + ", dated " + claim_date(base, in.menu[0]);
    return now == L::kChallengeClaimed;
}

bool take_out(::Ctx* c, uint64_t base, const proto::Intent& in, std::string* why, uint32_t* value) {
    const auto which = static_cast<proto::TakeOut>(in.menu[0] & 0xffu);
    const uint32_t list = in.menu[0] >> 8, index = which == proto::TakeOut::All ? 0 : in.menu[1];
    container::Slice box;
    if (which > proto::TakeOut::Half || list >= std::size(L::kGetItemsBox) ||
        !container::world_slice(c, base, L::kGetItemsBox[list], 0, false, &box)) {
        *why = "no such list or button, " + std::to_string(in.menu[0]);
        return false;
    }
    const proto::BagSlot there = container::filled(box, index);
    char t[160];
    std::snprintf(t, sizeof t, "button %u, list %u, place %u: item word 0x%x x%u", static_cast<unsigned>(which), list, index, there.item, there.count);
    *why = t;
    if (!there.item || (which != proto::TakeOut::All && there.item != in.menu[3])) {   // another player was first
        std::snprintf(t, sizeof t, ", the player saw 0x%x", in.menu[3]);
        *why += t;
        return false;
    }
    const auto pieces = [&] {
        uint32_t n = 0;
        for (const proto::BagSlot& s : container::read(box)) n += s.item & 0x1fffu ? s.count : 0;
        return n;
    };
    const uint32_t before = pieces();
    const uint64_t sp = guest::scratch(c, kStackRoom), result = sp + 0x80, cell = sp + 0x90;
    guest::wr<uint32_t>(result, ~0u);
    guest::wr<uint32_t>(result + 4, 0);
    guest::wr<uint32_t>(cell, in.menu[2]);
    if (which == proto::TakeOut::All) guest::call_n<3>(c, base + L::kGetItemsAll, {0, list, result}, sp);
    else if (which == proto::TakeOut::Stack) guest::call_n<4>(c, base + L::kGetItemsStack, {0, list, index, result}, sp);
    else guest::call_n<6>(c, base + L::kGetItemsPieces, {0, list, index, which == proto::TakeOut::Half, cell, result}, sp);
    const uint32_t outcome = guest::rd<uint32_t>(result), after = pieces();
    std::snprintf(t, sizeof t, ", result %d, pieces in the list %u -> %u", static_cast<int32_t>(outcome), before, after);
    *why += t;
    *value = (outcome & 0xffu) | (guest::rd<uint32_t>(cell) & 0xffu) << 8 | (guest::rd<uint32_t>(result + 4) & 0xffffu) << 16;
    return outcome <= 2;
}

// The tip a player's game unlocked, 0: the mark is something else.
uint32_t unlocked_tip(const proto::Intent& in) {
    const uint32_t at = in.menu[0] - static_cast<uint32_t>(L::kTipSeenBase);
    return (in.menu[1] & in.menu[2] & 1) && at % 2 == 0 && at / 2 <= L::kTipMax ? at / 2 : 0;
}

// Not a plain store: the game's unlock also fills in the topic the tip belongs to and makes that one new again.
void unlock_tip(::Ctx* c, uint64_t base, uint64_t root, unsigned slot, uint32_t id) {
    const uint64_t at = root + L::kTipSeenBase + id * 2ull;
    const unsigned before = guest::rd<uint8_t>(at);
    guest::call(c, base + L::kTipUnlockCall, root + L::kTipUnlockRoot, id, 1);
    NXLOG_I(kTag, "menu ops: %s unlocked tip %u: 0x%x -> 0x%x, for the whole world", player_data::who(slot).c_str(), id, before,
            unsigned(guest::rd<uint8_t>(at)));
}

void mark(::Ctx* c, uint64_t base, unsigned slot, const proto::Intent& in) {
    static uint32_t n = 0;
    const uint64_t root = guest::deref(base + L::kSaveRoot);
    if (const uint32_t tip = unlocked_tip(in); tip && root) return unlock_tip(c, base, root, slot, tip);
    const list_marks::Edit e = list_marks::plan(root, in.menu[0], in.menu[1], in.menu[2]);
    if (!e.mark) {
        NXLOG_W(kTag, "menu ops: mark of %s left out: no list keeps one at save root +0x%x, or the save is not up", player_data::who(slot).c_str(),
                in.menu[0]);
        return;
    }
    std::memcpy(reinterpret_cast<void*>(root + in.menu[0]), &e.after, e.mark->width);
    if (++n <= 40 || n % 100 == 0)
        NXLOG_I(kTag, "menu ops: %s looked at %s: save root +0x%x 0x%x -> 0x%x (%u marks so far)", player_data::who(slot).c_str(), e.mark->name,
                in.menu[0], e.before, e.after, n);
}

}  // namespace

// A button of Rotom's CD menu: the game's own call, on this server's Rotom.
static bool rotom_cd(::Ctx* c, uint64_t base, const proto::Intent& in, std::string* why) {
    const uint32_t op = in.menu[0] & 0xffu, slot = (in.menu[0] >> 8) & 0xffu;
    const uint16_t actor_id = static_cast<uint16_t>(in.menu[0] >> 16);
    if (op < 1 || op > 2 || slot >= 4 || !actor_id || !L::kRotomCdPartOf) {
        *why = "invalid Rotom CD arguments";
        return false;
    }
    const uint64_t sp = guest::scratch(c, 0x200);
    guest::wr<uint16_t>(sp + 0x10, actor_id);
    const uint64_t part = guest::call_n<1>(c, base + L::kRotomCdPartOf, {sp + 0x10}, sp);
    if (!part || !guest::ok(part, 16) || guest::rd<uint16_t>(part + 8) != actor_id) {
        *why = "Rotom actor not found";
        return false;
    }
    if (op == 1) {
        guest::wr<uint32_t>(sp + 0x20, in.menu[1]);
        guest::call_n<3>(c, base + L::kRotomCdSetSlot, {part, slot, sp + 0x20}, sp);
    } else {
        guest::call_n<4>(c, base + L::kRotomCdPlayCd, {part, slot, in.menu[1] & 0xffffu, (in.menu[1] >> 16) & 1u}, sp);
    }
    char t[96];
    std::snprintf(t, sizeof t, "op=%u actor=0x%x slot=%u payload=0x%x", op, actor_id, slot, in.menu[1]);
    *why = t;
    return true;
}

// Snapshot Stage "Remove all items from the stage": runs the game's own clear worker on the server's stage object.
static bool stage_clear(::Ctx* c, uint64_t base, const proto::Intent& in, std::string* why) {
    if constexpr (!L::kStageClear) {
        *why = "unsupported";
        return false;
    }
    const uint64_t objects = guest::deref(base + L::kPlacedObjects);
    const uint64_t sp = guest::scratch(c, 0x200);
    const uint64_t obj = objects ? guest::call(c, base + L::kPlacedObjectAt, objects, in.menu[0], in.menu[1], in.menu[2], 0, sp) : 0;
    if (!obj || !guest::ok(obj + L::kStageClearFlags, 2)) {
        *why = "snapshot stage not found";
        return false;
    }
    const uint16_t was = guest::rd<uint16_t>(obj + L::kStageClearFlags);
    guest::wr<uint16_t>(obj + L::kStageClearFlags, static_cast<uint16_t>((was & ~0x40u) | 0x20u));
    guest::call(c, base + L::kStageClear, obj, 0, 0, 0, 0, sp);
    guest::wr<uint16_t>(obj + L::kStageClearFlags, static_cast<uint16_t>(was & ~0x60u));
    char t[64];
    std::snprintf(t, sizeof t, "cell=(%d,%d,%d)", static_cast<int>(in.menu[0]), static_cast<int>(in.menu[1]), static_cast<int>(in.menu[2]));
    *why = t;
    return true;
}

bool handles(proto::IntentType t) {
    return t == proto::IntentType::Buy || t == proto::IntentType::Claim || t == proto::IntentType::Stamp ||
           t == proto::IntentType::Mark || t == proto::IntentType::TakeOut || t == proto::IntentType::RotomCd ||
           t == proto::IntentType::StageClear;
}

void run(::Ctx* c, uint64_t base, unsigned slot, const proto::Intent& in) {
    if (in.type == proto::IntentType::Mark) return mark(c, base, slot, in);
    std::string why, scope;
    bool ok = false;
    uint32_t value = 0;
    const auto body = [&] {
        ok = in.type == proto::IntentType::Claim      ? claim(c, base, in, &why)
             : in.type == proto::IntentType::Stamp    ? stamp(c, base, in, &why, &value)
             : in.type == proto::IntentType::TakeOut  ? take_out(c, base, in, &why, &value)
             : in.type == proto::IntentType::RotomCd  ? rotom_cd(c, base, in, &why)
             : in.type == proto::IntentType::StageClear ? stage_clear(c, base, in, &why)
                                                      : buy(c, base, slot, in, &why);
    };
    if (!actions::act(c, slot, 0, proto::intent_name(in.type), body, &scope)) why = scope;
    answer(slot, in, ok, in.type == proto::IntentType::Claim ? standing(base, in) : value, why);
}

void refuse(::Ctx* c, uint64_t base, unsigned slot, const proto::Intent& in, const std::string& why) {
    if (in.type == proto::IntentType::Mark) return mark(c, base, slot, in);
    answer(slot, in, false, standing(base, in), why);
}

void game_frame(bool stage_up) {
    if (g_waiting.empty()) return;
    std::lock_guard<std::mutex> lk(g_mu);
    std::erase_if(g_waiting, [&](Waiting& w) {
        if (stage_up && regions::scans() == w.scan) return false;   // without a stage there are no scans to wait for
        g_ready.push_back(std::move(w.answer));
        return true;
    });
}

// A bag or a delta made just before an answer can still miss this tick's sends: the answer goes one tick later.
std::vector<Answer> take() {
    std::vector<Answer> now = std::move(g_held);
    std::lock_guard<std::mutex> lk(g_mu);
    g_held = std::move(g_ready);
    g_ready.clear();
    return now;
}

void stop() {
    g_waiting.clear();
    g_held.clear();
    std::lock_guard<std::mutex> lk(g_mu);
    g_ready.clear();
}

}  // namespace nxrt::games::pkp::world::server::menu_ops
