// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: this player's own character from the first online co-op (pkp_terminal_carry.h).
#include "world/terminal/pkp_terminal_carry.h"

#include <algorithm>
#include <filesystem>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "core/pkp_save_files.h"
#include "core/pkp_save_uuid.h"
#include "core/pkp_settings.h"
#include "nxrt/log.h"
#include "nxrt/notices.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_v2_bag.h"

namespace nxrt::games::pkp::world::terminal::carry {
namespace {

using proto::kTag;
namespace stdfs = std::filesystem;
constexpr double kNoticeSeconds = 20.0;

std::string g_notice;    // told once the player stands in the world
bool g_old_bag = false;  // the server's kWelcomeOldBag

// One line of the launcher's list: group, player, bag file (may be empty) and account folder, separated by tabs.
struct Save {
    std::string group, member, bag, account;
};

std::optional<Save> find(const std::string& group) {
    std::istringstream list(settings::get_str(settings::Key::WorldV2Saves));
    for (std::string line; std::getline(list, line);) {
        std::istringstream in(line);
        Save s;
        if (std::getline(in, s.group, '\t') && std::getline(in, s.member, '\t') && std::getline(in, s.bag, '\t') && std::getline(in, s.account) &&
            s.group == group && proto::valid_v2_id(s.member))
            return s;
    }
    return std::nullopt;
}

// The world's owner has the bag in the save itself already: only what the real one has beyond it is missing.
void take_away(std::vector<proto::BagSlot>* bag, const std::vector<SavedCharacter::Slot>& had) {
    for (const SavedCharacter::Slot& h : had) {
        uint8_t left = h.item & 0x1fff ? h.count : 0;
        for (proto::BagSlot& s : *bag) {
            if (!left) break;
            if (s.item != h.item) continue;
            const uint8_t k = std::min(left, s.count);
            left = static_cast<uint8_t>(left - k);
            s.count = static_cast<uint8_t>(s.count - k);
            if (!s.count) s.item = 0;
        }
    }
}

bool load(const Save& save, bool old_bag, proto::CarryOver* m, std::string* why) {
    const stdfs::path account = save_files::from_u8(save.account);
    stdfs::path commit = account;
    commit += ".commit";
    std::error_code ec;
    if (stdfs::exists(commit, ec)) {
        *why = "its last save was cut off";
        return false;
    }
    SavedCharacter c;
    if (!save_character(account / "G00" / "CMNDAT.BIN", &c, why)) return false;
    if (c.bag.empty() && (old_bag || save.bag.empty())) {
        *why = "the place of the bag in a save of this version is not known";
        return false;
    }
    if (!save.bag.empty()) {
        if (!v2_bag::read(save_files::from_u8(save.bag), &m->bag, why)) return false;
        if (old_bag) take_away(&m->bag, c.bag);
    } else {   // that co-op never wrote a bag of its own for this player: the save's is the real one, and the owner has it
        m->bag.assign(proto::kBagSlots, {});
        for (size_t i = 0; !old_bag && i < c.bag.size() && i < m->bag.size(); ++i)
            if ((c.bag[i].item & 0x1fff) && c.bag[i].count) m->bag[i] = {c.bag[i].item, c.bag[i].count};
    }
    m->member = save.member;
    m->name = std::move(c.name);
    m->look = std::move(c.look);
    m->money = old_bag ? 0 : c.money;
    m->found = old_bag && !bag::used(m->bag) ? proto::CarryOver::None : proto::CarryOver::Yes;
    return true;
}

}  // namespace

proto::CarryOver read(const proto::Welcome& w) {
    proto::CarryOver m;
    g_notice.clear();
    g_old_bag = w.flags & proto::kWelcomeOldBag;
    const std::optional<Save> save = find(w.v2_group);
    if (!save) {
        NXLOG_I(kTag, "carry: this world was made from a save of the first online co-op; this player has no copy of it here");
        return m;
    }
    std::string why;
    if (!load(*save, g_old_bag, &m, &why)) {
        NXLOG_W(kTag, "carry: this player's copy of the old co-op save is not used: %s", why.c_str());
        g_notice = "Your save from the first online co-op could not be read, so nothing was brought over from it. You can play on. It is tried again each time you join.";
        m = {};
        m.found = proto::CarryOver::Unreadable;
        return m;
    }
    NXLOG_I(kTag, "carry: this player's character in the old co-op save: %d stacks%s, %u coins, %s", bag::used(m.bag),
            g_old_bag ? " that its own bag did not have" : "", m.money, m.found == proto::CarryOver::Yes ? "sent" : "nothing to send");
    return m;
}

void on_result(const proto::CarryResult& r) {
    NXLOG_I(kTag, "carry: the server's answer: outcome %u, %u coins above the limit, %u stacks in locked places, still to choose %u",
            static_cast<unsigned>(r.outcome), r.coins_over, r.locked, r.flags);
    switch (r.outcome) {
        case proto::CarryResult::Done:
            g_notice = g_old_bag ? "Your bag in this world came from an older point of your co-op save. The items that were missing have been added now."
                                 : "Your items and coins from the first online co-op are in your bag. Your old save was not changed.";
            if (r.coins_over) g_notice += " " + std::to_string(r.coins_over) + " coins did not fit: you have as many as a player can hold.";
            if (r.locked) g_notice += " " + std::to_string(r.locked) + " stacks show up once the bag is upgraded in this world.";
            break;
        case proto::CarryResult::NoRoom:
            g_notice = "Your items from the first online co-op do not all fit into your bag, so none were brought over. Put things into a box, leave and join again.";
            break;
        case proto::CarryResult::Elsewhere:
            g_notice = "Another player in this world already has the character of your old co-op save, so nothing was brought over.";
            break;
        case proto::CarryResult::Failed:
            g_notice = "Your items from the first online co-op could not be brought over this time. It is tried again when you join the next time.";
            break;
    }
}

void frame(bool placed) {
    if (!placed || g_notice.empty()) return;
    notices::post("pkp.old_coop", g_notice, kNoticeSeconds);
    g_notice.clear();
}

void stop() { g_notice.clear(); }

}  // namespace nxrt::games::pkp::world::terminal::carry
