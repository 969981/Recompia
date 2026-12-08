// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the cut points (pkp_world_cuts.h).
#include "world/client/pkp_world_cuts.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/client/pkp_world_apply.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_placing.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::client::cuts {
namespace {

using proto::kTag;
namespace L = layout;

uint64_t g_base = 0;
std::mutex g_mu;
std::vector<proto::Intent> g_out;
std::vector<proto::PartRemove> g_removes;   // the placement's part removes waiting for its part add (under g_mu)
uint32_t g_seq = 0;
std::atomic<uint32_t> g_place_item{0};
std::map<uint16_t, double> g_pickup_sent;   // net slot -> when its pickup was last sent (under g_mu)
std::map<uint64_t, uint64_t> g_writer_callers;   // cell writer return address -> calls let through (under g_mu)
std::vector<proto::BagSlot> g_order_sent;   // the last bag order sent (game thread)
uint64_t g_frames = 0;                      // game thread
uint64_t g_cut_break = 0, g_cut_place = 0, g_cut_pickup = 0, g_cut_drop = 0, g_cut_dig = 0, g_cut_orphan = 0;
uint64_t g_cut_part_add = 0, g_cut_part_pickup = 0, g_part_add_other = 0;
int g_ability = -1, g_selected = -1;           // the own player's ability byte and the selected handy slot, logged when they change

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

void queue(proto::Intent in) {
    std::lock_guard<std::mutex> lk(g_mu);
    in.seq = ++g_seq;
    g_out.push_back(std::move(in));
}

int on_break(::Ctx* c, uint64_t, void*) {
    if (!g_base || apply::applying()) return 0;
    proto::Intent in;
    in.type = proto::IntentType::Break;
    for (int k = 0; k < 8; ++k) in.regs[k] = c->x[k];
    for (int k = 0; k < 7; ++k) in.stack[k] = guest::rd<uint64_t>(c->x[31] + 8 * k);
    ++g_cut_break;
    NXLOG_I(kTag, "cuts: break leaf from 0x%llx: w0 %llu cell (%d,%d,%d) x4 0x%llx w5..w7 %llu %llu %llu, stack %llx %llx %llx %llx %llx %llx %llx: "
                  "sent as an intent, not run here (%llu)",
            static_cast<unsigned long long>(c->x[30] - g_base), static_cast<unsigned long long>(c->x[0] & 0xffffffff),
            static_cast<int>(static_cast<int32_t>(c->x[1])), static_cast<int>(static_cast<int32_t>(c->x[2])),
            static_cast<int>(static_cast<int32_t>(c->x[3])), static_cast<unsigned long long>(c->x[4]),
            static_cast<unsigned long long>(c->x[5] & 0xff), static_cast<unsigned long long>(c->x[6] & 0xff),
            static_cast<unsigned long long>(c->x[7] & 0xff), static_cast<unsigned long long>(in.stack[0]), static_cast<unsigned long long>(in.stack[1]),
            static_cast<unsigned long long>(in.stack[2]), static_cast<unsigned long long>(in.stack[3]), static_cast<unsigned long long>(in.stack[4]),
            static_cast<unsigned long long>(in.stack[5]), static_cast<unsigned long long>(in.stack[6]), static_cast<unsigned long long>(g_cut_break));
    queue(std::move(in));
    return 1;   // void: nothing to return
}

int on_place(::Ctx* c, uint64_t, void*) {
    const uint64_t stack = c->x[1];
    g_place_item.store(guest::ok(stack, 0x10) ? guest::rd<uint32_t>(stack + 8) & 0x7fffffff : 0, std::memory_order_relaxed);
    return 0;   // the placement runs; its cell write is cut below
}

int on_cell_writer(::Ctx* c, uint64_t, void*) {
    if (!g_base || apply::applying()) return 0;
    const uint64_t lr = c->x[30];
    if (lr < g_base + L::kPlaceBlock || lr >= g_base + L::kPlaceBlockEnd) {
        uint64_t n;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            n = ++g_writer_callers[lr - g_base];
        }
        if (n <= 3 || n % 100 == 0) {
            // The callers above it (frame records), so an uncut world change names its path (P6d: a Rock Smash swing at a placed
            // storage box removed it here through 0x179324 < 0x17e380 < kPartRemove).
            uint64_t chain[5] = {};
            uint64_t fp = c->x[29];
            for (uint64_t& r : chain) {
                if (!guest::ok(fp, 16)) break;
                r = guest::rd<uint64_t>(fp + 8);
                fp = guest::rd<uint64_t>(fp);
            }
            auto off = [](uint64_t a) { return static_cast<unsigned long long>(a >= g_base ? a - g_base : 0); };
            NXLOG_I(kTag, "cuts: cell writer called from 0x%llx on this client (not a cut point; let through, call %llu from there): (%d,%d,%d) "
                          "block 0x%llx; callers 0x%llx < 0x%llx < 0x%llx < 0x%llx < 0x%llx",
                    static_cast<unsigned long long>(lr - g_base), static_cast<unsigned long long>(n), static_cast<int>(static_cast<int32_t>(c->x[1])),
                    static_cast<int>(static_cast<int32_t>(c->x[2])), static_cast<int>(static_cast<int32_t>(c->x[3])),
                    static_cast<unsigned long long>(c->x[4] & 0xffff), off(chain[0]), off(chain[1]), off(chain[2]), off(chain[3]), off(chain[4]));
        }
        return 0;
    }
    proto::Intent in;
    in.type = proto::IntentType::Place;
    in.cell[0] = static_cast<int16_t>(c->x[1]);
    in.cell[1] = static_cast<int16_t>(c->x[2]);
    in.cell[2] = static_cast<int16_t>(c->x[3]);
    in.block = static_cast<uint16_t>(c->x[4]);
    in.upper = static_cast<uint8_t>(c->x[5]);
    in.flag = static_cast<uint8_t>(c->x[7]);
    if (guest::ok(c->x[6], L::kPlaceRecordBytes)) std::memcpy(in.desc, reinterpret_cast<const void*>(c->x[6]), L::kPlaceRecordBytes);
    in.item = g_place_item.load(std::memory_order_relaxed);
    ++g_cut_place;
    NXLOG_I(kTag, "cuts: placement's cell write at (%d,%d,%d) block 0x%x upper %u flag %u item 0x%x (from 0x%llx): sent as an intent, not run "
                  "here (%llu)",
            in.cell[0], in.cell[1], in.cell[2], in.block, in.upper, in.flag, in.item, static_cast<unsigned long long>(lr - g_base),
            static_cast<unsigned long long>(g_cut_place));
    queue(std::move(in));
    c->x[0] = 0;
    return 1;
}

int on_pickup(::Ctx* c, uint64_t, void*) {
    if (!g_base || apply::applying()) return 0;
    const uint64_t entry = c->x[1];
    const int net = apply::net_of(entry);
    if (net < 0) {
        if (++g_cut_orphan <= 5 || g_cut_orphan % 200 == 0)
            NXLOG_I(kTag, "cuts: pickup of client entry 0x%llx that the server never sent (from 0x%llx): not taken (%llu)",
                    static_cast<unsigned long long>(entry), static_cast<unsigned long long>(c->x[30] - g_base),
                    static_cast<unsigned long long>(g_cut_orphan));
        return 1;
    }
    const double t = now_s();
    {
        std::lock_guard<std::mutex> lk(g_mu);
        auto it = g_pickup_sent.find(static_cast<uint16_t>(net));
        if (it != g_pickup_sent.end() && t - it->second < kPickupRepeatSeconds) return 1;
        g_pickup_sent[static_cast<uint16_t>(net)] = t;
    }
    const uint64_t el = guest::ok(entry, 8) ? guest::rd<uint64_t>(entry) : 0;
    proto::Intent in;
    in.type = proto::IntentType::Pickup;
    in.net = static_cast<uint16_t>(net);
    in.item = guest::ok(el, L::kDropElemItem + 4) ? guest::rd<uint32_t>(el + L::kDropElemItem) & 0x7fffffff : 0;
    ++g_cut_pickup;
    NXLOG_I(kTag, "cuts: pickup of ground item %d (item 0x%x, auto %llu forced %llu, from 0x%llx): sent as an intent, not taken here (%llu)", net,
            in.item, static_cast<unsigned long long>(c->x[3] & 0xff), static_cast<unsigned long long>(c->x[4] & 0xff),
            static_cast<unsigned long long>(c->x[30] - g_base), static_cast<unsigned long long>(g_cut_pickup));
    queue(std::move(in));
    return 1;
}

int on_bag_drop(::Ctx* c, uint64_t, void*) {
    if (!g_base || apply::applying()) return 0;
    const uint64_t player = c->x[0];
    proto::Intent in;
    in.type = proto::IntentType::Drop;
    in.bar = guest::ok(player + L::kBarSelected, 1) ? guest::rd<uint8_t>(player + L::kBarSelected) : 0;
    in.count = static_cast<uint8_t>(c->x[1]);
    const uint64_t r = guest::deref(g_base + L::kSaveRoot);
    const uint64_t slot = r ? guest::call(c, g_base + L::kBarSlotOf, r + L::kSaveCommon, in.bar, 0, 0, 0, guest::scratch(c)) : 0;
    in.item = guest::ok(slot, 0x10) ? guest::rd<uint32_t>(slot + 8) & 0x7fffffff : 0;
    ++g_cut_drop;
    NXLOG_I(kTag, "cuts: bag drop of bar slot %u (item 0x%x) x%u: sent as an intent, not dropped here (%llu)", in.bar, in.item, in.count,
            static_cast<unsigned long long>(g_cut_drop));
    queue(std::move(in));
    c->x[0] = 0;   // "not dropped"
    return 1;
}

// The part add from the player's placement (return address kPartAddFromPlace): the record and descriptor are sent; it does not run
// here and says "not placed" (the placement then takes nothing from the local bag; the server's cells and bag record bring the part).
int on_part_add(::Ctx* c, uint64_t, void*) {
    if (!g_base || apply::applying()) return 0;
    const uint64_t lr = c->x[30] - g_base;
    if (lr != L::kPartAddFromPlace) {
        if (++g_part_add_other <= 5 || g_part_add_other % 100 == 0)
            NXLOG_I(kTag, "cuts: part add from 0x%llx on this client (not the player's placement; let through, %llu)",
                    static_cast<unsigned long long>(lr), static_cast<unsigned long long>(g_part_add_other));
        return 0;
    }
    if (!guest::ok(c->x[1], L::kPartRecBytes)) return 0;
    proto::Intent in;
    in.type = proto::IntentType::AddPart;
    std::memcpy(in.part_rec, reinterpret_cast<const void*>(c->x[1]), sizeof in.part_rec);
    in.has_desc = c->x[3] && guest::ok(c->x[3], L::kPartDescBytes);
    if (in.has_desc) std::memcpy(in.part_desc, reinterpret_cast<const void*>(c->x[3]), sizeof in.part_desc);
    in.item = g_place_item.load(std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        in.removes.swap(g_removes);
    }
    ++g_cut_part_add;
    NXLOG_I(kTag, "cuts: part add 0x%x at (%u,%u,%u) dir %u from the player's placement (item 0x%x, %zu part removes before it): sent as an "
                  "intent, not placed here (%llu)",
            in.part_rec[0] | (in.part_rec[1] << 8), in.part_rec[2] | (in.part_rec[3] << 8), in.part_rec[4] | (in.part_rec[5] << 8),
            in.part_rec[6] | (in.part_rec[7] << 8), in.part_rec[0xa], in.item, in.removes.size(), static_cast<unsigned long long>(g_cut_part_add));
    queue(std::move(in));
    if (guest::ok(c->x[2], 1)) guest::wr<uint8_t>(c->x[2], 0);
    c->x[0] = 0;
    return 1;
}

// The part remove the player's placement runs on the replaceable parts in the new part's footprint (kPartRemoveFromPlace): not run
// here; its arguments ride the placement's part add intent, and the server runs the removes before the add.
int on_part_remove(::Ctx* c, uint64_t, void*) {
    if (!g_base || apply::applying() || c->x[30] - g_base != L::kPartRemoveFromPlace) return 0;
    proto::PartRemove m;
    for (int k = 0; k < 3; ++k) m.cell[k] = static_cast<int16_t>(c->x[1 + k]);
    for (int k = 0; k < 4; ++k) m.regs[k] = c->x[4 + k];
    if (guest::ok(c->x[31], sizeof m.stack)) std::memcpy(m.stack, reinterpret_cast<const void*>(c->x[31]), sizeof m.stack);
    size_t n;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_removes.size() < proto::kMaxRemoves) g_removes.push_back(m);
        n = g_removes.size();
    }
    NXLOG_I(kTag, "cuts: part remove at (%d,%d,%d) w4 %llu from the player's placement: not run here, kept for the part add intent (%zu kept)",
            m.cell[0], m.cell[1], m.cell[2], static_cast<unsigned long long>(m.regs[0] & 0xffffffff), n);
    c->x[0] = 0;
    return 1;
}

// The placed-part pick-up: its anchor cell and part id are sent; it does not run here.
int on_part_pickup(::Ctx* c, uint64_t, void*) {
    if (!g_base || apply::applying()) return 0;
    const uint64_t rec = c->x[0];
    proto::Intent in;
    in.type = proto::IntentType::PickUpPart;
    in.block = placing::part_id(guest::ok(rec, 0x10) ? rec : 0);
    if (!in.block || !placing::part_anchor(c, g_base, rec, in.cell)) return 0;
    ++g_cut_part_pickup;
    NXLOG_I(kTag, "cuts: placed-part pick-up of 0x%x anchored at (%d,%d,%d) (lane %llu, from 0x%llx): sent as an intent, not run here (%llu)",
            in.block, in.cell[0], in.cell[1], in.cell[2], static_cast<unsigned long long>(c->x[1] & 0xff),
            static_cast<unsigned long long>(c->x[30] - g_base), static_cast<unsigned long long>(g_cut_part_pickup));
    queue(std::move(in));
    c->x[0] = 0;
    return 1;
}

// The player's placement (button path evidence): logged, run.
int on_player_place(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_removes.empty())
            NXLOG_I(kTag, "cuts: %zu part removes of an earlier placement had no part add after them: dropped", g_removes.size());
        g_removes.clear();
    }
    g_place_item.store(0, std::memory_order_relaxed);   // a block place sets it below; a part add has none (the server reads its part's item)
    NXLOG_I(kTag, "cuts: the player's placement 0x593120 runs (x0 0x%llx, w1 0x%llx, from 0x%llx)", static_cast<unsigned long long>(c->x[0]),
            static_cast<unsigned long long>(c->x[1] & 0xffffffff), static_cast<unsigned long long>(c->x[30] - g_base));
    return 0;
}

int on_dig_reward(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    if (++g_cut_dig <= 5 || g_cut_dig % 100 == 0)
        NXLOG_I(kTag, "cuts: dig-spot reward skipped on this client (from 0x%llx, %llu)", static_cast<unsigned long long>(c->x[30] - g_base),
                static_cast<unsigned long long>(g_cut_dig));
    c->x[0] = 0;
    return 1;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    hooks.add_entry(base + L::kBreakLeaf, &on_break);
    hooks.add_entry(base + L::kPlaceBlock, &on_place);
    hooks.add_entry(base + L::kCellWriter, &on_cell_writer);
    hooks.add_entry(base + L::kDropPickup, &on_pickup);
    hooks.add_entry(base + L::kBagDrop, &on_bag_drop);
    hooks.add_entry(base + L::kDigSpotReward, &on_dig_reward);
    hooks.add_entry(base + L::kPartAdd, &on_part_add);
    hooks.add_entry(base + L::kPartRemove, &on_part_remove);
    hooks.add_entry(base + L::kPartPickUp, &on_part_pickup);
    hooks.add_entry(base + L::kPlayerPlace, &on_player_place);
    NXLOG_I(kTag, "cuts: break, place, part add, part pick-up, pickup, bag drop and dig reward are cut on this client (intents to the server)");
}

void remove() {
    std::lock_guard<std::mutex> lk(g_mu);
    NXLOG_I(kTag, "cuts: off: %llu breaks, %llu places, %llu part adds, %llu part pick-ups, %llu pickups, %llu drops cut; %llu dig rewards "
                  "skipped; %llu orphan pickups; cell writer callers let through: %zu",
            static_cast<unsigned long long>(g_cut_break), static_cast<unsigned long long>(g_cut_place),
            static_cast<unsigned long long>(g_cut_part_add), static_cast<unsigned long long>(g_cut_part_pickup),
            static_cast<unsigned long long>(g_cut_pickup),
            static_cast<unsigned long long>(g_cut_drop), static_cast<unsigned long long>(g_cut_dig), static_cast<unsigned long long>(g_cut_orphan),
            g_writer_callers.size());
    for (const auto& [lr, n] : g_writer_callers) NXLOG_I(kTag, "cuts:   cell writer caller 0x%llx: %llu calls", static_cast<unsigned long long>(lr),
                                                         static_cast<unsigned long long>(n));
    g_out.clear();
    g_removes.clear();
    g_pickup_sent.clear();
    g_writer_callers.clear();
    g_order_sent.clear();
    g_base = 0;
}

void game_frame(::Ctx*, bool stage_up, bool logic_off) {
    if (!g_base || !stage_up || !logic_off) return;
    if (const uint64_t me = players::in_slot(g_base, 0); me && guest::ok(me + L::kPlayerAbility, 1)) {
        const int ab = guest::rd<uint8_t>(me + L::kPlayerAbility);
        const uint64_t r = guest::deref(g_base + L::kSaveRoot);
        const int sel = r && guest::ok(r + L::kSelectedSlot, 2) ? guest::rd<uint16_t>(r + L::kSelectedSlot) : -1;
        if (ab != g_ability || sel != g_selected)
            NXLOG_I(kTag, "cuts: own player's ability %d -> %d, selected handy slot %d -> %d (button path evidence)", g_ability, ab, g_selected, sel);
        g_ability = ab;
        g_selected = sel;
    }
    if (++g_frames % 15) return;
    std::vector<proto::BagSlot> rec;
    bag::Contents now;
    if (!apply::server_bag(&rec) || !bag::read(g_base, &now)) return;
    if (now.slots == rec || now.slots == g_order_sent || !bag::same_items(now.slots, rec)) return;
    if (guest::ok(g_base + L::kItemTempFlag, 1) && guest::rd<uint8_t>(g_base + L::kItemTempFlag)) return;   // an item held: not settled
    proto::Intent in;
    in.type = proto::IntentType::BagOrder;
    in.bag = now.slots;
    g_order_sent = now.slots;
    NXLOG_I(kTag, "cuts: the bag holds the server record's items in another order (%d stacks): sent as a bag order", bag::used(now.slots));
    queue(std::move(in));
}

std::vector<proto::Intent> take() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<proto::Intent> v;
    v.swap(g_out);
    return v;
}

}  // namespace nxrt::games::pkp::world::client::cuts
