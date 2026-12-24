// SPDX-License-Identifier: GPL-3.0-or-later
// World server: every player's bag counted together (pkp_world_shared_bags.h).
#include "world/server/pkp_world_shared_bags.h"

#include <algorithm>
#include <array>
#include <map>
#include <mutex>
#include <utility>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_items.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_actions.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::shared_bags {
namespace {

using proto::kTag;
namespace L = layout;

// The instruction after one of the game's bag counts: `count_reg` holds the count to replace; when `item_off >= 0` the item word lies
// at `c->x[item_reg] + item_off`, otherwise it is directly in `c->x[item_reg]`.
struct Site {
    uint64_t at;
    uint8_t count_reg;
    uint8_t item_reg;
    int32_t item_off;
    const char* what;
};
static_assert((L::kFeatherEnoughCounted != 0) == (L::kFeatherFewCounted != 0) &&
                  (L::kFeatherEnoughCounted != 0) == (L::kFeatherTalkCounted != 0) &&
                  (L::kFeatherEnoughCounted != 0) == (L::kFeatherGiveGather != 0),
              "all four feather bag hooks must be set together");
constexpr std::array kSites{
    Site{L::kQuestBagCounted, 0, 31, 0x18, "quest"},
    Site{L::kUniqueBagCounted, 0, 31, V300(0x38, 0x28), "unique request"},
    Site{L::kUniqueSecondCounted, 0, 31, V300(0x38, 0x28), "unique request, second item"},
    Site{L::kGeneralBagCounted, 0, 31, 0x18, "ordinary request"},
    Site{L::kStoryBagCounted, 0, 31, 0x18, "story"},
    Site{L::kStoryStoreBagCounted, 0, 19, 8, "story (bag and stores)"},
    Site{L::kFeatherEnoughCounted, 20, 31, 8, "feather talk (enough)"},
    Site{L::kFeatherFewCounted, 20, 31, 8, "feather talk (too few)"},
    Site{L::kFeatherTalkCounted, 23, 21, -1, "feather talk (scene)"},
    Site{L::kDiplomaCounted, 21, 31, 8, "diploma talk"},
    Site{L::kTeaCounted, 19, 31, 8, "Roserade Tea talk"},
};

uint64_t g_base = 0;
std::mutex g_mu;
std::vector<std::pair<std::string, bag::Contents>> g_in;   // g_mu
// game thread
std::map<std::string, bag::Contents> g_offline;
std::string g_left_last;   // uuid
std::array<uint32_t, items::kIdMask + 1> g_offline_count{};   // per item id, over g_offline
std::map<std::pair<uint64_t, uint32_t>, std::pair<uint32_t, uint32_t>> g_said;   // (site, item) -> the last (own, all) logged

uint32_t held(const bag::Contents& b, uint32_t item) {
    uint32_t n = 0;
    for (const proto::BagSlot& s : b.slots)
        if ((s.item & items::kIdMask) == item) n += s.count;
    return n;
}

void tally(const bag::Contents& b, bool add) {
    for (const proto::BagSlot& s : b.slots) {
        const uint32_t id = s.item & items::kIdMask;
        if (!id || !s.count) continue;
        if (add) g_offline_count[id] += s.count;
        else g_offline_count[id] -= s.count;
    }
}

void put(const std::string& uuid, const bag::Contents& b) {
    if (const auto it = g_offline.find(uuid); it != g_offline.end()) tally(it->second, false);
    g_offline[uuid] = b;
    tally(b, true);
}

void take_in() {
    std::vector<std::pair<std::string, bag::Contents>> in;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        in.swap(g_in);
    }
    if (in.empty()) return;
    for (const auto& [uuid, b] : in)
        if (actions::seat_of(uuid) < 0) put(uuid, b);
    NXLOG_I(kTag, "shared bags: %zu bags of players who are away are counted", g_offline.size());
}

// Up to `n` of `item` out of b; how many came out.
uint32_t take(bag::Contents* b, uint32_t item, uint32_t n) {
    uint32_t got = 0;
    for (proto::BagSlot& s : b->slots) {
        if (got == n) break;
        if ((s.item & items::kIdMask) != item || !s.count) continue;
        const uint32_t k = std::min<uint32_t>(s.count, n - got);
        s.count = static_cast<uint8_t>(s.count - k);
        if (!s.count) s.item &= 0x80000000u;   // as the game empties a slot
        got += k;
    }
    return got;
}

// `n` of the item `word` into the bag the game works on now, by the game's own store; how many found no room.
uint32_t store(::Ctx* c, uint64_t body, uint32_t word, uint32_t n) {
    const uint64_t sp = guest::scratch(c), stack = sp + 0x10, result = sp + 0x30;
    uint32_t left = 0;
    while (n) {
        const uint32_t k = std::min<uint32_t>(n, 0xff);   // a stack's count is one byte
        guest::wr<uint64_t>(stack, g_base + L::kItemSlotVtable);
        guest::wr<uint64_t>(stack + items::kSlotPayload, items::with_count(word & 0x7fffffff, k));
        guest::wr<uint64_t>(result, 2);
        guest::wr<uint64_t>(result + 8, 0);
        guest::call_n<8>(c, g_base + L::kBagStore, {0, guest::rd<uint8_t>(body + L::kPlayerModeByte), stack, result, 0, 0, 0, 0xffffffff}, sp);
        left += guest::rd<uint16_t>(result + L::kBagStoreLeft);
        n -= k;
    }
    return left;
}

// What the talker lacks of `need` of the item comes into its bag from the others. All or nothing.
void gather(::Ctx* c, uint32_t item, uint32_t need) {
    const int slot = acting::current_slot();
    bag::Contents talker;
    if (!item || !need) return;
    if (slot < 0 || !bag::read(g_base, &talker)) {
        NXLOG_W(kTag, "shared bags: a hand-in of item 0x%x x%u runs outside every player's scope: nothing is moved", item, need);
        return;
    }
    const std::string who = actions::who_in(static_cast<unsigned>(slot));
    const uint32_t own = held(talker, item);
    if (own >= need) {
        NXLOG_I(kTag, "shared bags: %s hands in item 0x%x x%u from its own bag (%u there)", who.c_str(), item, need, own);
        return;
    }
    const uint32_t missing = need - own, all = count(item);
    if (all < need) {
        NXLOG_W(kTag, "shared bags: %s hands in item 0x%x x%u, all players hold only %u: nothing is moved", who.c_str(), item, need, all);
        return;
    }
    // One word for all of them, the talker's own if it has any: the game removes items that are equal in every part of the word.
    uint32_t word = item;
    for (const proto::BagSlot& s : talker.slots)
        if ((s.item & items::kIdMask) == item && s.count) {
            word = s.item;
            break;
        }
    if (const uint32_t left = store(c, acting::acting_body(), word, missing)) {
        bag::write(g_base, talker);
        NXLOG_W(kTag, "shared bags: %s hands in item 0x%x x%u and has %u; %u of the missing %u find no room in its bag: nothing is moved", who.c_str(),
                item, need, own, left, missing);
        return;
    }
    NXLOG_I(kTag, "shared bags: %s hands in item 0x%x x%u and has %u: %u come from other players", who.c_str(), item, need, own, missing);
    uint32_t todo = missing;
    for (unsigned i = 0; i < players::kSlots && todo; ++i) {
        bag::Contents b;
        if (static_cast<int>(i) == slot || !actions::bag_of(i, &b)) continue;
        const uint32_t got = take(&b, item, todo);
        if (!got) continue;
        todo -= got;
        NXLOG_I(kTag, "shared bags:   %u from %s, who keeps %u", got, actions::who_in(i).c_str(), held(b, item));
        actions::commit_bag(i, b, "given to a request by another player");
    }
    for (auto it = g_offline.begin(); it != g_offline.end() && todo; ++it) {
        bag::Contents b = it->second;
        const uint32_t got = take(&b, item, todo);
        if (!got) continue;
        todo -= got;
        NXLOG_I(kTag, "shared bags:   %u from %.8s, who is away and keeps %u", got, it->first.c_str(), held(b, item));
        put(it->first, b);
        actions::commit_away(it->first, b, "given to a request while away");
    }
}

// Entry of the hand-in's take. Never cuts it: the game's own code goes on with the talker's bag as it then is.
int on_take(::Ctx* c, uint64_t, void*) {
    if (g_base) gather(c, static_cast<uint32_t>(c->x[1]) & items::kIdMask, static_cast<uint32_t>(c->x[2]));
    return 0;
}

// The items in every bag, the acting player's first, then the players who are here, then those who are away.
std::vector<uint32_t> all_items() {
    take_in();
    std::vector<uint32_t> ids;
    const auto add = [&ids](const bag::Contents& b) {
        for (const proto::BagSlot& s : b.slots) {
            const uint32_t id = s.item & items::kIdMask;
            if (id && s.count && std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
        }
    };
    const int acting = acting::current_slot();
    bag::Contents b;
    if (acting >= 0 && bag::read(g_base, &b)) add(b);
    for (unsigned i = 0; i < players::kSlots; ++i)
        if (static_cast<int>(i) != acting && actions::bag_of(i, &b)) add(b);
    for (const auto& [uuid, away] : g_offline) add(away);
    return ids;
}

constexpr uint32_t kNoKind = 0;   // the test itself says it all
// The game's count of a kind of item, over every bag: its own test says what belongs to the kind.
int count_kind(::Ctx* c, uint32_t kind) {
    if (!g_base || !c->x[1]) return 0;
    const uint64_t test = c->x[1];
    uint32_t all = 0;
    for (const uint32_t id : all_items())
        if (guest::call(c, test, id, kind) & 1) all += count(id);
    all = std::min<uint32_t>(all, 0xffff);
    c->x[0] = all;
    auto& said = g_said[{test, kind}];
    if (said != std::pair{0u, all}) {
        said = {0, all};
        NXLOG_I(kTag, "shared bags: a request or the story asks for items of kind %u: all players hold %u (acting slot %d)", kind, all,
                acting::current_slot());
    }
    return 1;
}
int on_kind_counted(::Ctx* c, uint64_t, void*) { return count_kind(c, static_cast<uint32_t>(c->x[2]) & 0xff); }
int on_shown_counted(::Ctx* c, uint64_t, void*) { return count_kind(c, kNoKind); }

// The request for different music discs: the discs in every bag join the game's own set of those it has seen, by its own insert.
int on_discs_counted(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    const uint64_t sp = c->x[31];
    uint32_t discs = 0;
    for (const uint32_t id : all_items()) {
        const uint64_t record = items::record(c, g_base, id);
        const uint8_t disc = record && guest::ok(record + L::kItemDisc, 1) ? guest::rd<uint8_t>(record + L::kItemDisc) : 0;
        if (!disc || disc > L::kDiscMax) continue;
        guest::wr<uint8_t>(sp + L::kDiscByte, disc);
        guest::call(c, g_base + L::kDiscInsert, sp + L::kDiscSet, sp + L::kDiscByte);
        ++discs;
    }
    auto& said = g_said[{L::kDiscsCounted, 0}];
    if (said != std::pair{0u, discs}) {
        said = {0, discs};
        NXLOG_I(kTag, "shared bags: a request asks for different music discs: all players hold %u kinds of disc item (acting slot %d)",
                discs, acting::current_slot());
    }
    return 0;
}

// A hand-in of one item of a kind. The game chooses it from the talker's bag; when that has none, one comes in from another player first.
struct KindTake {
    uint64_t at, test;
    bool named;   // it also names an item, which goes first
};
constexpr std::array kKindTakes{
    KindTake{L::kKindTakeA, L::kKindTestA, true},
    KindTake{L::kKindTakeB, L::kKindTestB, false},
};
int on_kind_take(::Ctx* c, uint64_t, void* user) {
    if (!g_base) return 0;
    const KindTake& t = *static_cast<const KindTake*>(user);
    const uint32_t named = t.named ? static_cast<uint32_t>(c->x[1]) & items::kIdMask : 0;
    const uint32_t kind = static_cast<uint32_t>(c->x[t.named ? 2 : 1]) & 0xff;
    uint32_t item = named && count(named) ? named : 0;
    bag::Contents talker;
    const bool read = acting::current_slot() >= 0 && bag::read(g_base, &talker);
    for (const uint32_t id : all_items()) {
        if (!(guest::call(c, g_base + t.test, id, kind) & 1)) continue;
        if (read && held(talker, id)) return 0;   // the game finds it itself
        if (!item) item = id;
    }
    NXLOG_I(kTag, "shared bags: a hand-in of kind %u: item 0x%x is chosen from all bags", kind, item);
    gather(c, item, 1);
    return 0;
}

int on_counted(::Ctx* c, uint64_t, void* user) {
    const Site& s = *static_cast<const Site*>(user);
    uint32_t word = 0;
    if (!g_base) return 0;
    if (s.item_off >= 0) {
        if (!guest::read(c->x[s.item_reg] + static_cast<uint32_t>(s.item_off), word)) return 0;
    } else {
        word = static_cast<uint32_t>(c->x[s.item_reg]);
    }
    const uint32_t item = word & items::kIdMask, own = static_cast<uint32_t>(c->x[s.count_reg]) & 0xffff;
    if (!item) return 0;
    const uint32_t all = std::min<uint32_t>(count(item), 0xffff);
    c->x[s.count_reg] = all;
    auto& said = g_said[{s.at, item}];
    if (said != std::pair{own, all}) {
        said = {own, all};
        NXLOG_I(kTag, "shared bags: %s asks for item 0x%x: the game's one bag has %u, all players hold %u (%u of them with players who are away; "
                      "acting slot %d)", s.what, item, own, all, g_offline_count[item], acting::current_slot());
    }
    return 0;
}

// Feather hand-in: before the game queues the give scene, move missing feathers into the talker's bag.
// gather() restores the register context, so w9 (item) and w10 (needed) stay intact for the game's own call.
int on_feather_give(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    const uint32_t item = static_cast<uint32_t>(c->x[9]) & items::kIdMask;
    const uint32_t need = static_cast<uint32_t>(c->x[10]);
    if (!item || !need) return 0;
    gather(c, item, need);
    bag::Contents b;
    if (acting::current_slot() >= 0 && bag::read(g_base, &b)) {
        const uint32_t own = held(b, item);
        if (own < need)
            NXLOG_W(kTag, "shared bags: feather hand-in item 0x%x x%u continues with only %u in the talker's bag", item, need, own);
    }
    return 0;
}

// A creature's offer to swap items, right after the game counted one bag: the count over all bags takes its place.
int on_swap_offered(::Ctx* c, uint64_t, void*) {
    const uint32_t item = static_cast<uint32_t>(c->x[24]) & items::kIdMask;
    if (!g_base || !item) return 0;
    const uint32_t own = static_cast<uint32_t>(c->x[8]) & 0xffff, all = std::min<uint32_t>(count(item), 0xffff);
    c->x[8] = all;
    NXLOG_I(kTag, "shared bags: a creature swaps item 0x%x and wants %u for one: the game's one bag has %u, all players hold %u (acting slot %d)", item,
            static_cast<uint32_t>(c->x[23]), own, all, acting::current_slot());
    return 0;
}

// The swap itself: the game compares what it needs with the one bag and then takes it from there. What is missing comes in first; the
// compare then sees the bag as it is, so without enough items, or without room for them, the game says itself that there are too few.
int on_swap_counted(::Ctx* c, uint64_t, void*) {
    const uint32_t item = static_cast<uint32_t>(c->x[25]) & items::kIdMask, need = static_cast<uint32_t>(c->x[8]);
    bag::Contents b;
    if (!g_base || !item) return 0;
    gather(c, item, need);
    if (acting::current_slot() < 0 || !bag::read(g_base, &b)) return 0;
    const uint32_t own = std::min<uint32_t>(held(b, item), 0xffff);
    NXLOG_I(kTag, "shared bags: a creature swaps item 0x%x and takes %u: the bag had %u and has %u now", item, need,
            static_cast<uint32_t>(c->x[27]) & 0xffff, own);
    c->x[27] = own;
    return 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    size_t installed = 0;
    for (const Site& s : kSites) {
        if (!s.at) continue;
        hooks.add_mid(base + s.at, &on_counted, const_cast<Site*>(&s));
        ++installed;
    }
    hooks.add_entry(base + L::kRequestTake, &on_take);
    if (L::kFeatherGiveGather) hooks.add_mid(base + L::kFeatherGiveGather, &on_feather_give);
    for (const uint64_t at : {L::kKindCountA, L::kKindCountB}) hooks.add_entry(base + at, &on_kind_counted);
    if (L::kShownCount) hooks.add_entry(base + L::kShownCount, &on_shown_counted);
    if (L::kDiscsCounted) hooks.add_mid(base + L::kDiscsCounted, &on_discs_counted);
    if (L::kSwapOffered) hooks.add_mid(base + L::kSwapOffered, &on_swap_offered);
    if (L::kSwapCounted) hooks.add_mid(base + L::kSwapCounted, &on_swap_counted);
    for (const KindTake& t : kKindTakes) hooks.add_entry(base + t.at, &on_kind_take, const_cast<KindTake*>(&t));
    NXLOG_I(kTag, "shared bags: up, %zu of the game's bag counts answer for every player", installed);
}

void stop() {
    std::lock_guard<std::mutex> lk(g_mu);
    g_base = 0;
    g_in.clear();
    g_offline.clear();
    g_left_last.clear();
    g_offline_count = {};
    g_said.clear();
}

void offline(const std::string& uuid, const bag::Contents& b) {
    if (uuid.empty() || b.slots.size() != proto::kBagSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_in.emplace_back(uuid, b);
}

void park(const std::string& uuid, const bag::Contents& b) {
    take_in();
    if (uuid.empty()) return;
    put(uuid, b);
    g_left_last = uuid;
}

bool store_all(::Ctx* c, const std::vector<proto::BagSlot>& in, std::vector<proto::BagSlot>* with) {
    bag::Contents before, after;
    if (acting::current_slot() < 0 || !bag::read(g_base, &before)) return false;
    uint32_t left = 0;
    for (const proto::BagSlot& s : in)
        if ((s.item & items::kIdMask) && s.count && !left) left = store(c, acting::acting_body(), s.item, s.count);
    const bool all = !left && bag::read(g_base, &after);
    if (all) *with = std::move(after.slots);
    bag::write(g_base, before);
    return all;
}

std::optional<bag::Contents> claim(const std::string& uuid) {
    take_in();
    const auto it = g_offline.find(uuid);
    if (it == g_offline.end()) return std::nullopt;
    bag::Contents b = std::move(it->second);
    tally(b, false);
    g_offline.erase(it);
    return b;
}

bool give_into(const std::function<void()>& fn, std::string* whose) {
    take_in();
    bag::Contents own, before, after;
    int slot = -1;
    for (unsigned i = 0; i < players::kSlots && slot < 0; ++i)
        if (actions::bag_of(i, &before)) slot = static_cast<int>(i);
    std::string uuid;
    if (slot < 0) {
        auto it = g_offline.find(g_left_last);
        if (it == g_offline.end()) it = g_offline.begin();
        if (it == g_offline.end()) return false;
        uuid = it->first;
        before = it->second;
    }
    if (!g_base || !bag::read(g_base, &own) || !bag::write(g_base, before)) return false;
    fn();
    const bool read = bag::read(g_base, &after), back = bag::write(g_base, own);
    *whose = slot >= 0 ? actions::who_in(static_cast<unsigned>(slot)) : uuid.substr(0, 8) + ", who is away";
    if (!read || !back) NXLOG_E(kTag, "shared bags: a gift for %s: bag read %d, the server's own put back %d", whose->c_str(), read ? 1 : 0, back ? 1 : 0);
    if (!read) return true;
    if (slot >= 0) {
        actions::commit_bag(static_cast<unsigned>(slot), after, "given while no player could take it");
    } else {
        put(uuid, after);
        actions::commit_away(uuid, after, "given while no player could take it");
    }
    return true;
}

uint32_t count(uint32_t item) {
    take_in();
    item &= items::kIdMask;
    uint32_t n = g_offline_count[item];
    for (unsigned slot = 0; slot < players::kSlots; ++slot) {
        bag::Contents b;
        // Inside a player's scope the game works on that player's bag itself: pkp_world_actions has it only after the scope.
        const bool live = acting::current_slot() == static_cast<int>(slot);
        if (live ? bag::read(g_base, &b) : actions::bag_of(slot, &b)) n += held(b, item);
    }
    return n;
}

const std::map<std::string, bag::Contents>& away() {
    take_in();
    return g_offline;
}

}  // namespace nxrt::games::pkp::world::server::shared_bags
