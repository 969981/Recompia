// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the item search looks into every bag (pkp_world_item_search.h).
#include "world/server/pkp_world_item_search.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_items.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_records.h"
#include "world/server/pkp_world_shared_bags.h"
#include "world/server/pkp_world_tunnel_session.h"

namespace nxrt::games::pkp::world::server::item_search {
namespace {

using proto::kTag;
namespace L = layout;

constexpr uint64_t kTableBytes = 2 * L::kAwayRows * L::kAwayRowSize;

uint64_t g_base = 0;
// Game thread: the question being answered.
bool g_asking = false;
unsigned g_slot = 0;
std::vector<std::string> g_away;   // who stands in each row of the table

// One row: whose bag, then its slots. The two arrays of the table have the same rows.
void write_row(uint64_t row, const uint8_t id[L::kUserIdSize], const bag::Contents& b) {
    std::memcpy(reinterpret_cast<void*>(row), id, L::kUserIdSize);
    for (size_t i = 0; i < b.slots.size(); ++i) {
        const uint64_t slot = row + L::kAwayRowBag + i * items::kSlotSize + items::kSlotPayload;
        guest::wr<uint32_t>(slot, b.slots[i].count ? b.slots[i].item : 0);
        guest::wr<uint8_t>(slot + 4, b.slots[i].count);
    }
}

// The answer is filled in and not sent yet; c->x[31] is the message. For an item with a player who is away the game tells its host who has
// it, and a visitor only that some visitor of the host has it. Here every player is a visitor, so every player gets the host's answer.
// Its name goes along: the asking game would look for it in its own save, which knows nobody here.
int on_answer(::Ctx* c, uint64_t, void*) {
    const uint64_t msg = c->x[31];
    if (!g_base || !guest::ok(msg, L::kSearchReplyLang + 4)) return 0;
    const int found = static_cast<int8_t>(guest::rd<uint8_t>(msg + L::kSearchReplyFound));
    const unsigned where = guest::rd<uint16_t>(msg + L::kSearchReplyIndex), item = guest::rd<uint16_t>(msg + L::kSearchReplyItem);
    std::string name;
    if (g_asking && (found == L::kSearchFoundAway || found == L::kSearchFoundAwayAsked) && where < g_away.size()) {
        name = records::name_of(g_away[where]);
        size_t n = std::min<size_t>(name.size(), L::kMemberNameBytes - 1);
        while (n && n < name.size() && (static_cast<uint8_t>(name[n]) & 0xc0) == 0x80) --n;   // no half letter
        name.resize(n);
        char out[L::kMemberNameBytes] = {};
        std::memcpy(out, name.data(), n);
        std::memcpy(reinterpret_cast<void*>(msg + L::kSearchReplyName), out, sizeof out);
        guest::wr<uint8_t>(msg + L::kSearchReplyFound, static_cast<uint8_t>(L::kSearchFoundAway));
    }
    NXLOG_I(kTag, "item search: slot %u asked for item 0x%x: the game found %d (1 a player here, 2 or 3 a player who is away, -1 nowhere), number %u%s%s%s", g_slot,
            item, found, where, name.empty() ? "" : ", held by '", name.c_str(), name.empty() ? "" : "'");
    if (!g_asking) NXLOG_W(kTag, "item search: this answer was made outside a player's question: bags of players who are away were not looked at");
    return 0;
}

}  // namespace

Question::Question(::Ctx* c, uint64_t msg, unsigned slot, const std::array<bool, players::kSlots>& current) {
    if (!g_base) return;
    const uint32_t item = guest::rd<uint16_t>(msg + L::kItemSearchItem) & items::kIdMask;
    unsigned refreshed = 0;
    for (unsigned i = 1; i < players::kSlots; ++i) {
        bag::Contents b;
        if (!current[i] && actions::bag_of(i, &b) && bag::write_mirror(g_base, i, b.slots)) ++refreshed;
    }
    // The server's own body is no player: what its bag still holds from the imported save belongs to nobody.
    own_ = bag::read(g_base, &own_bag_);
    if (own_) {
        bag::Contents none = own_bag_;
        for (proto::BagSlot& s : none.slots) s = {};
        bag::write(g_base, none);
    }
    own_online_ = bag::read_online(g_base, &own_online_bag_);
    if (own_online_) bag::write_online(g_base, std::vector<proto::BagSlot>(proto::kBagSlots));

    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    const uint64_t table = root + ((guest::call(c, g_base + L::kCloudIsland, 0) & 1) ? L::kAwayBagsCloud : L::kAwayBags);
    if (!root || !guest::ok(table + L::kAwaySaved, L::kAwayLive + L::kAwayRows * L::kAwayRowSize)) {
        NXLOG_W(kTag, "item search: the game's table of players who are away is not there: slot %u's question skips them", slot);
    } else {
        table_ = table;
        kept_.resize(kTableBytes + 4);
        const size_t half = kTableBytes / 2;
        std::memcpy(kept_.data(), reinterpret_cast<const void*>(table + L::kAwaySaved), half);
        std::memcpy(kept_.data() + half, reinterpret_cast<const void*>(table + L::kAwayLive), half);
        std::memcpy(kept_.data() + 2 * half, reinterpret_cast<const void*>(table + L::kAwayCount), 4);
        g_away.clear();
        for (const auto& [uuid, b] : shared_bags::away()) {
            // Only who has the item, so ten rows are enough for any number of players: the game stops at the first one anyway.
            const auto has = [item](const proto::BagSlot& s) { return s.count && (s.item & items::kIdMask) == item; };
            uint8_t id[L::kUserIdSize];
            if (!std::any_of(b.slots.begin(), b.slots.end(), has) || !tunnel_session::parse_uuid_bytes(uuid, id)) continue;
            if (g_away.size() == L::kAwayRows) break;
            for (const uint64_t rows : {L::kAwaySaved, L::kAwayLive}) write_row(table + rows + g_away.size() * L::kAwayRowSize, id, b);
            g_away.push_back(uuid);
        }
        guest::wr<uint32_t>(table + L::kAwayCount, static_cast<uint32_t>(g_away.size()));
    }
    g_asking = true;
    g_slot = slot;
    NXLOG_I(kTag, "item search: slot %u asks for item 0x%x; %u bags of players here brought up to date, %zu of %zu players who are away have it", slot, item,
            refreshed, g_away.size(), shared_bags::away().size());
}

Question::~Question() {
    if (own_) bag::write(g_base, own_bag_);
    if (own_online_) bag::write_online(g_base, own_online_bag_);
    if (table_) {
        const size_t half = kTableBytes / 2;
        std::memcpy(reinterpret_cast<void*>(table_ + L::kAwaySaved), kept_.data(), half);
        std::memcpy(reinterpret_cast<void*>(table_ + L::kAwayLive), kept_.data() + half, half);
        std::memcpy(reinterpret_cast<void*>(table_ + L::kAwayCount), kept_.data() + 2 * half, 4);
    }
    if (g_asking) {
        g_asking = false;
        g_away.clear();
    }
}

void install(HookSet& hooks, uint64_t base) {
    if (!L::kSearchAnswer) return;   // only 3.0.0 can search
    g_base = base;
    hooks.add_mid(base + L::kSearchAnswer, &on_answer);
}

void stop() {
    g_base = 0;
    g_away.clear();
}

}  // namespace nxrt::games::pkp::world::server::item_search
