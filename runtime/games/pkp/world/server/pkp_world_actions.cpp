// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the players' actions (pkp_world_actions.h).
#include "world/server/pkp_world_actions.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <optional>

#include "core/pkp_guest.h"
#include "core/pkp_items.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_building.h"
#include "world/server/pkp_world_menu_ops.h"
#include "world/server/pkp_world_player_data.h"
#include "world/server/pkp_world_requests.h"
#include "world/shared/pkp_world_cells.h"
#include "world/shared/pkp_world_drops.h"
#include "world/shared/pkp_world_placing.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::server::actions {
namespace {

using proto::kTag;
namespace L = layout;

struct Queued {
    unsigned slot = 0;
    proto::Intent in;
};
struct CellEdit {
    int x, y, z;
    uint16_t block;
};
struct Placement {
    uint32_t chara;
    unsigned slot;
    float heading;
    unsigned frames = 0;   // game frames it was held so far
};
std::vector<Placement> g_held;   // game thread: placements held for kPlaceHoldFrames
struct Gift {
    unsigned slot;
    uint32_t item;
    uint8_t count;
};
struct Seat {
    std::string who;
    bool pending = false;     // set by seat(), taken by the game thread
    bool has_bag = false;
    bag::Contents bag;
};

uint64_t g_base = 0;
// shared (g_mu)
std::mutex g_mu;
std::deque<Queued> g_in;
std::vector<CellEdit> g_edits_in;
std::vector<Placement> g_places_in;
std::vector<Gift> g_gifts_in;
std::array<Seat, players::kSlots> g_seat_in{};
std::array<bool, players::kSlots> g_unseat_in{};
Out g_out;
bool g_out_any = false;
std::map<uint16_t, proto::EntitySpawn> g_items_alive;
// game thread
std::array<std::optional<bag::Contents>, players::kSlots> g_bags;
std::array<std::string, players::kSlots> g_who;
std::array<std::string, players::kSlots> g_broke;   // per slot: what its last Break / BreakPart removed, until its BreakDrop ("": none)
std::map<uint16_t, drops::Ground> g_items;
uint64_t g_frames = 0, g_intents = 0, g_refused = 0;
bool g_items_ready = false;
bool g_acting = false;   // inside act()'s scope
std::array<std::atomic<uint32_t>, players::kSlots> g_version{};   // per slot: the record version (bumped by emit_bag; read by the join)

std::string who(unsigned slot) { return g_who[slot].empty() ? "slot " + std::to_string(slot) : g_who[slot] + " (slot " + std::to_string(slot) + ")"; }

// Every change of a player's record bumps its version (P6c: an Outcome names the version it started from).
void emit_bag(unsigned slot, const bag::Contents& b, const std::string& why) {
    const uint32_t v = g_version[slot].fetch_add(1, std::memory_order_relaxed) + 1;
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.bags.push_back({slot, b, why, v});
    g_out_any = true;
}

// The intent not run: logged, a Refusal to the player and its record again (the client's bag shows the server's).
void refuse(unsigned slot, const proto::Intent& in, const std::string& why) {
    ++g_refused;
    NXLOG_I(kTag, "actions: intent %u %s from %s refused: %s", in.seq, proto::intent_name(in.type), who(slot).c_str(), why.c_str());
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.refusals.push_back({slot, proto::Refusal{in.seq, in.type, why}});
    if (g_bags[slot])
        g_out.bags.push_back({slot, *g_bags[slot], "refused " + std::string(proto::intent_name(in.type)), g_version[slot].load(std::memory_order_relaxed)});
    g_out_any = true;
}

proto::EntitySpawn item_spawn(const drops::Ground& g) {
    proto::EntitySpawn s;
    s.kind = proto::EntityKind::Item;
    s.key = g.net;
    proto::ItemLook l;
    l.item = g.item;
    l.count = g.count;
    std::memcpy(l.pos, g.pos, sizeof l.pos);
    s.look = proto::encode_look(l);
    return s;
}

void poll_items() {
    std::map<uint16_t, drops::Ground> now;
    for (const drops::Ground& g : drops::list(g_base)) now[g.net] = g;
    std::vector<proto::EntitySpawn> sp;
    std::vector<proto::EntityDespawn> de;
    for (const auto& [net, g] : g_items) {
        auto it = now.find(net);
        if (it != now.end() && it->second.item == g.item && it->second.count == g.count) continue;
        de.push_back({proto::EntityKind::Item, net});
        if (g_items_ready)
            NXLOG_I(kTag, "actions: ground item %u (item 0x%x x%u at %.0f %.0f %.0f) gone: despawn to every client", net, g.item, g.count, g.pos[0],
                    g.pos[1], g.pos[2]);
    }
    for (const auto& [net, g] : now) {
        auto it = g_items.find(net);
        if (it != g_items.end() && it->second.item == g.item && it->second.count == g.count) continue;
        sp.push_back(item_spawn(g));
        if (g_items_ready)
            NXLOG_I(kTag, "actions: ground item %u appeared (item 0x%x x%u at %.0f %.0f %.0f): spawn to every client", net, g.item, g.count, g.pos[0],
                    g.pos[1], g.pos[2]);
    }
    if (!g_items_ready) NXLOG_I(kTag, "actions: %zu ground items on the server's stage at the first read", now.size());
    g_items_ready = true;
    g_items = std::move(now);
    if (sp.empty() && de.empty()) return;
    std::lock_guard<std::mutex> lk(g_mu);
    for (const proto::EntityDespawn& d : de) g_items_alive.erase(d.key);
    for (const proto::EntitySpawn& s : sp) g_items_alive[s.key] = s;
    g_out.item_despawns.insert(g_out.item_despawns.end(), de.begin(), de.end());
    g_out.item_spawns.insert(g_out.item_spawns.end(), sp.begin(), sp.end());
    g_out_any = true;
}

std::string bag_line(const bag::Contents& b) {
    return std::to_string(bag::used(b.slots)) + " stacks, money " + std::to_string(b.money);
}

// The slots (and money) that differ between two bags: "slot 3 0x40a x10 -> 0x40a x9" ...
std::string bag_diff(const bag::Contents& a, const bag::Contents& b) {
    std::string s;
    char t[96];
    if (a.money != b.money) {
        std::snprintf(t, sizeof t, "money %u -> %u", a.money, b.money);
        s = t;
    }
    for (size_t i = 0; i < a.slots.size() && i < b.slots.size(); ++i) {
        if (a.slots[i] == b.slots[i]) continue;
        std::snprintf(t, sizeof t, "%sslot %zu 0x%x x%u -> 0x%x x%u", s.empty() ? "" : ", ", i, a.slots[i].item, a.slots[i].count, b.slots[i].item,
                      b.slots[i].count);
        s += t;
    }
    return s.empty() ? "no slot differs" : s;
}

// Every stack of a bag with what it places (the run scripts pick a block item and a part item from this line).
void log_bag_kinds(::Ctx* c, unsigned slot, const bag::Contents& b) {
    std::string s;
    char t[96];
    for (size_t i = 0; i < b.slots.size(); ++i) {
        const proto::BagSlot& st = b.slots[i];
        if (!(st.item & items::kIdMask) || !st.count) continue;
        const uint64_t rec = items::record(c, g_base, st.item & items::kIdMask);
        const uint8_t kind = rec && guest::ok(rec + L::kItemKindByte, 1) ? guest::rd<uint8_t>(rec + L::kItemKindByte) : 0;
        const uint16_t id = rec && guest::ok(rec + L::kItemBlockId, 2) ? guest::rd<uint16_t>(rec + L::kItemBlockId) : 0;
        if (kind == L::kItemKindPart)
            std::snprintf(t, sizeof t, " [%zu] 0x%x x%u kind 2 part 0x%x (its item 0x%x)", i, st.item, st.count, id,
                          placing::part_item(c, g_base, id));
        else std::snprintf(t, sizeof t, " [%zu] 0x%x x%u kind %u id 0x%x", i, st.item, st.count, kind, id);
        s += t;
    }
    NXLOG_I(kTag, "actions: %s bag stacks:%s", who(slot).c_str(), s.empty() ? " none" : s.c_str());
}

// The first slot holding the item id (any variant), -1 for none.
int find_id(const std::vector<proto::BagSlot>& s, uint32_t id) {
    for (size_t i = 0; i < s.size(); ++i)
        if ((s[i].item & items::kIdMask) == (id & items::kIdMask) && s[i].count) return static_cast<int>(i);
    return -1;
}

void take_one(bag::Contents& b, int at) {
    if (--b.slots[at].count == 0) b.slots[at].item = 0;
}

uint64_t scheduler() {
    const uint64_t game = guest::rd<uint64_t>(g_base + L::kGameState);
    return guest::ok(game, L::kContentsScheduler + 8) ? guest::rd<uint64_t>(game + L::kContentsScheduler) : 0;
}

// An AddPart's item word: the part's item with the record's variant bytes (as the game's refund builds it).
uint32_t part_word(uint32_t item, const uint8_t* rec) {
    return (item & items::kIdMask) | (uint32_t{rec[0xe]} << 13) | (uint32_t{rec[0xf] & 0x1fu} << 21) | (uint32_t{rec[0x10] & 0x1fu} << 26);
}

void run(::Ctx* c, const Queued& q) {
    const unsigned slot = q.slot;
    const proto::Intent& in = q.in;
    ++g_intents;
    if (!g_bags[slot]) return refuse(slot, in, "the player has no bag here yet (not seated or its record not loaded)");
    const uint64_t w = cells::world(g_base);
    if (!w) return refuse(slot, in, "no stage on the server");
    if (in.type == proto::IntentType::BagOrder) {
        if (in.bag.size() != proto::kBagSlots || !bag::same_items(in.bag, g_bags[slot]->slots))
            return refuse(slot, in, in.bag.size() == proto::kBagSlots ? "the bag order holds other items than the player's record" :
                                                                         "the bag order is not a whole bag");
        g_bags[slot]->slots = in.bag;
        NXLOG_I(kTag, "actions: intent %u bag-order from %s taken (%s)", in.seq, who(slot).c_str(), bag_line(*g_bags[slot]).c_str());
        emit_bag(slot, *g_bags[slot], "bag rearranged");
        return;
    }
    if (in.type == proto::IntentType::Outcome) {
        // P6c owner call (LOCAL-REVIEW 2): own-bag logic (crafting) runs on the client; its outcome is only this player's bag and money.
        // Refused when the record changed since the version the client started from (another change landed first: the record goes
        // back and the client's bag follows it); else taken as sent (prototype: no recipe or material check; logged with the diff).
        const bool stamp = in.menu[0] == static_cast<uint32_t>(proto::OutcomeKind::StampRally);
        const char* kind = in.menu[0] == static_cast<uint32_t>(proto::OutcomeKind::Craft) ? "crafting" : stamp ? "stamp rally" : "unknown kind";
        const uint32_t cur = g_version[slot].load(std::memory_order_relaxed);
        if (in.menu[2] != cur) {
            char t_refuse[200];
            std::snprintf(t_refuse, sizeof t_refuse, "the %s outcome started from record version %u, the record is at %u (changed since)", kind, in.menu[2],
                          cur);
            return refuse(slot, in, t_refuse);
        }
        if (in.bag.size() != proto::kBagSlots) return refuse(slot, in, "the outcome's bag is not a whole bag");
        if (stamp) {   // the player's own card: kept per player (sent back in its PlayerData), never the world's
            if (in.blob.size() != L::kStampCardEnd - L::kStampCard) return refuse(slot, in, "the stamp card is not a whole card");
            player_data::set_stamp(slot, in.blob);
            NXLOG_I(kTag, "actions: intent %u stamp card of %s taken: card byte %u, flags 0x%02x; coins %u -> %u", in.seq, who(slot).c_str(), in.blob[0],
                    in.blob[0xa1], g_bags[slot]->money, in.menu[1]);
        }
        bag::Contents now = *g_bags[slot];
        now.slots = in.bag;
        now.money = in.menu[1];
        NXLOG_I(kTag, "actions: intent %u outcome %u (%s) from %s, record version %u: the client's result taken as the record: %s", in.seq, in.menu[0], kind,
                who(slot).c_str(), cur, bag_diff(*g_bags[slot], now).c_str());
        g_bags[slot] = now;
        emit_bag(slot, now, std::string(kind) + " outcome " + std::to_string(in.seq));
        return;
    }
    // Checks and lookups before the scope (they call the guest on the current stack, so before the scratch area is filled).
    const std::vector<proto::BagSlot>& bag_now = g_bags[slot]->slots;
    char t[240];
    int at = -1;
    uint16_t part = 0;
    uint32_t pword = 0;
    uint64_t prec = 0;
    if (in.type == proto::IntentType::Break || in.type == proto::IntentType::BreakPart) g_broke[slot].clear();   // set again when it removes
    if (in.type == proto::IntentType::Place) {
        const placing::ItemPlaces ip = placing::item_places(c, g_base, in.item);
        if (ip.kind != L::kItemKindBlock) {
            std::snprintf(t, sizeof t, "item 0x%x places no block (its kind is %u)", in.item, ip.kind);
            return refuse(slot, in, t);
        }
        if ((in.block & 0x7ff) != (ip.block & 0x7ff)) {
            if (!placing::natural(g_base, ip.block)) {
                std::snprintf(t, sizeof t, "item 0x%x places block 0x%x, not 0x%x", in.item, ip.block, in.block & 0x7ff);
                return refuse(slot, in, t);
            }
            NXLOG_I(kTag, "actions: intent %u place: item 0x%x's block 0x%x is natural; the placement stored variant 0x%x (taken)", in.seq, in.item,
                    ip.block, in.block & 0x7ff);
        }
        at = bag::find(bag_now, in.item);
        if (at < 0) {
            std::snprintf(t, sizeof t, "item 0x%x is not in the player's bag", in.item);
            return refuse(slot, in, t);
        }
    } else if (in.type == proto::IntentType::AddPart) {
        part = static_cast<uint16_t>(in.part_rec[0] | (in.part_rec[1] << 8));
        const uint32_t item = placing::part_item(c, g_base, part);
        if (!item) {
            std::snprintf(t, sizeof t, "part 0x%x has no item", part);
            return refuse(slot, in, t);
        }
        pword = part_word(item, in.part_rec);
        at = bag::find(bag_now, pword);
        if (at < 0) at = find_id(bag_now, item);
        if (at < 0) {
            std::snprintf(t, sizeof t, "part 0x%x needs item 0x%x (word 0x%x), not in the player's bag", part, item, pword);
            return refuse(slot, in, t);
        }
    } else if (in.type == proto::IntentType::PickUpPart) {
        prec = placing::part_at(g_base, in.cell[0], in.cell[1], in.cell[2], true);
        if (!prec || placing::part_id(prec) != in.block) {
            std::snprintf(t, sizeof t, "no part 0x%x anchored at (%d,%d,%d) (there: 0x%x)", in.block, in.cell[0], in.cell[1], in.cell[2],
                          placing::part_id(prec));
            return refuse(slot, in, t);
        }
    } else if (in.type == proto::IntentType::BreakPart) {
        // The client hit a part at this cell; one the server does not have there (gone already, another player's hit first) is refused.
        prec = placing::part_at(g_base, static_cast<int>(static_cast<int32_t>(in.regs[1])), static_cast<int>(in.regs[2] & 0xff),
                                static_cast<int>(static_cast<int32_t>(in.regs[3])), false);
        if (!prec) {
            std::snprintf(t, sizeof t, "no placed part covers (%d,%d,%d) on the server", static_cast<int>(static_cast<int32_t>(in.regs[1])),
                          static_cast<int>(in.regs[2] & 0xff), static_cast<int>(static_cast<int32_t>(in.regs[3])));
            return refuse(slot, in, t);
        }
    } else if (in.type == proto::IntentType::BreakDrop) {
        // The tool's drop of what it broke follows that player's Break / BreakPart; with none that removed something here (refused, or
        // the block / part stayed) it is refused too, so nothing the server did not break drops an item.
        const std::string broke = std::move(g_broke[slot]);
        g_broke[slot].clear();
        const uint32_t word = static_cast<uint32_t>(in.slot[8] | (in.slot[9] << 8) | (in.slot[10] << 16) | (in.slot[11] << 24));
        if (broke.empty()) {
            std::snprintf(t, sizeof t, "item 0x%x: no break of this player removed anything on the server before it", word);
            return refuse(slot, in, t);
        }
        NXLOG_I(kTag, "actions: intent %u break-drop from %s: item word 0x%x x%u after its break of %s at (%.1f, %.1f, %.1f)", in.seq,
                who(slot).c_str(), word, in.slot[0xc], broke.c_str(), in.at[0], in.at[1], in.at[2]);
    } else if (in.type == proto::IntentType::Pickup) {
        auto it = g_items.find(in.net);
        if (!drops::entry_of(g_base, in.net) || it == g_items.end() || (it->second.item & 0x7fffffff) != (in.item & 0x7fffffff)) {
            std::snprintf(t, sizeof t, "ground item %u is %s (the client saw item 0x%x)", in.net,
                          drops::entry_of(g_base, in.net) ? "another item now" : "gone", in.item);
            return refuse(slot, in, t);
        }
    }
    acting::Scope s;
    std::string why;
    if (!acting::enter(g_base, slot, *g_bags[slot], &s, &why)) return refuse(slot, in, "the acting scope could not be made: " + why);
    requests::check_in_scope(c, who(slot).c_str());   // P6c: general requests met by this player's bag
    const uint64_t sp = guest::scratch(c, 0x800);
    std::memset(reinterpret_cast<void*>(sp), 0, 0x200);
    int cx = 0, cy = 0, cz = 0;
    uint16_t before = 0, after_cell = 0;
    uint8_t b2 = 0;
    bool placed = false;
    bool menu_ok = true;
    std::string what, menu_why;
    switch (in.type) {
        case proto::IntentType::Break: {
            cx = static_cast<int>(static_cast<int32_t>(in.regs[1]));
            cy = static_cast<int>(static_cast<int32_t>(in.regs[2]));
            cz = static_cast<int>(static_cast<int32_t>(in.regs[3]));
            cells::read(w, cx, cy, cz, &before, &b2);
            for (int k = 0; k < 7; ++k) guest::wr<uint64_t>(sp + 8 * k, in.stack[k]);
            guest::call_n<8>(c, g_base + L::kBreakLeaf,
                             {in.regs[0], in.regs[1], in.regs[2], in.regs[3], in.regs[4], in.regs[5], in.regs[6], in.regs[7]}, sp);
            cells::read(w, cx, cy, cz, &after_cell, &b2);
            if (after_cell != before) {   // P6e: the tool hit's drop of the block's item follows (BreakDrop)
                char b[48];
                std::snprintf(b, sizeof b, "block 0x%04x at (%d,%d,%d)", before, cx, cy, cz);
                g_broke[slot] = b;
            }
            std::snprintf(t, sizeof t, "break leaf (w0 %llu, x4 0x%llx, w5..w7 %llu %llu %llu) at (%d,%d,%d): cell 0x%04x -> 0x%04x",
                          static_cast<unsigned long long>(in.regs[0] & 0xffffffff), static_cast<unsigned long long>(in.regs[4]),
                          static_cast<unsigned long long>(in.regs[5] & 0xff), static_cast<unsigned long long>(in.regs[6] & 0xff),
                          static_cast<unsigned long long>(in.regs[7] & 0xff), cx, cy, cz, before, after_cell);
            what = t;
            break;
        }
        case proto::IntentType::BreakPart: {
            // P6e: the game's own part break, as the client's swing called it, in this player's scope: the part goes, its drop and (for a
            // container) its contents land where the game puts them; cells, ground items and the shared storage reach every client
            // through the usual deltas.
            cx = static_cast<int>(static_cast<int32_t>(in.regs[1]));
            cy = static_cast<int>(in.regs[2] & 0xff);
            cz = static_cast<int>(static_cast<int32_t>(in.regs[3]));
            cells::read(w, cx, cy, cz, &before, &b2);
            const uint16_t part_was = placing::part_id(prec);
            for (int k = 0; k < 7; ++k) guest::wr<uint64_t>(sp + 8 * k, in.stack[k]);
            // x5: the client's tool record, copied into the scratch area (its pointer named the client's own stack)
            const uint64_t tool = in.has_tool ? sp + 0x100 : 0;
            if (tool) std::memcpy(reinterpret_cast<void*>(tool), in.tool, L::kBreakPartTool);
            guest::call_n<8>(c, g_base + L::kBreakPartLeaf, {in.regs[0], in.regs[1], in.regs[2], in.regs[3], 0, tool, in.regs[6], in.regs[7]}, sp);
            cells::read(w, cx, cy, cz, &after_cell, &b2);
            const uint64_t now = placing::part_at(g_base, cx, cy, cz, false);
            const bool gone = !now || now != prec;
            if (gone) {
                char b[48];
                std::snprintf(b, sizeof b, "part 0x%x at (%d,%d,%d)", part_was, cx, cy, cz);
                g_broke[slot] = b;
            }
            std::snprintf(t, sizeof t, "part break leaf (w0 %llu, tool record %s +4 0x%08x, w6 %llu, w7 %llu) at (%d,%d,%d): part 0x%x (record 0x%llx) "
                          "-> 0x%x%s, cell 0x%04x -> 0x%04x",
                          static_cast<unsigned long long>(in.regs[0] & 0xffffffff), tool ? "sent" : "none",
                          tool ? guest::rd<uint32_t>(tool + 4) : 0, static_cast<unsigned long long>(in.regs[6] & 0xff),
                          static_cast<unsigned long long>(in.regs[7] & 0xff), cx, cy, cz, part_was, static_cast<unsigned long long>(prec),
                          placing::part_id(now), gone ? " (gone: its drop may follow)" : " (STAYED: its drop will be refused)", before, after_cell);
            what = t;
            break;
        }
        case proto::IntentType::BreakDrop: {
            // P6e: the tool hit's drop of what this player just broke (the block's or the part's item), through the game's own function
            // with the client's slot and position; the ground item reaches every client through the item poll.
            const uint64_t mgr = drops::manager(g_base);
            const uint64_t islot = sp + 0x100, pos = sp + 0x120;
            std::memcpy(reinterpret_cast<void*>(islot), in.slot, sizeof in.slot);
            guest::wr<uint64_t>(islot, g_base + L::kItemSlotVtable);
            for (int k = 0; k < 3; ++k) guest::wr<float>(pos + 4 * k, in.at[k]);
            guest::wr<uint64_t>(sp, in.stack[0]);
            float s0 = 0;
            std::memcpy(&s0, &in.regs[4], sizeof s0);
            const size_t items_before = drops::list(g_base).size();
            if (mgr)
                guest::call_nf<8, 1>(c, g_base + L::kBreakDrop, {mgr, islot, pos, in.regs[3] & 0xffffffff, 0, in.regs[5] & 0xffffffff,
                                                                 in.regs[6] & 0xffffffff, 0},
                                     {s0}, nullptr, sp);
            std::snprintf(t, sizeof t, "the tool's break drop (item word 0x%x x%u) at (%.1f, %.1f, %.1f), s0 %.3f: %s; ground items %zu -> %zu",
                          guest::rd<uint32_t>(islot + 8), in.slot[0xc], in.at[0], in.at[1], in.at[2], s0,
                          mgr ? "ran" : "NOT run (no drop manager)", items_before, drops::list(g_base).size());
            what = t;
            break;
        }
        case proto::IntentType::Place: {
            cx = in.cell[0];
            cy = in.cell[1];
            cz = in.cell[2];
            cells::read(w, cx, cy, cz, &before, &b2);
            const uint64_t rec = sp + 0x100;
            std::memcpy(reinterpret_cast<void*>(rec), in.desc, sizeof in.desc);
            guest::call_n<8>(c, g_base + L::kCellWriter,
                             {w, static_cast<uint64_t>(cx), static_cast<uint64_t>(cy), static_cast<uint64_t>(cz), in.block, in.upper, rec, in.flag}, sp);
            cells::read(w, cx, cy, cz, &after_cell, &b2);
            placed = (after_cell & 0x7ff) == (in.block & 0x7ff) && (before & 0x7ff) != (in.block & 0x7ff);
            std::snprintf(t, sizeof t, "cell writer at (%d,%d,%d) block 0x%x upper %u flag %u (item 0x%x, bag slot %d): cell 0x%04x -> 0x%04x", cx, cy,
                          cz, in.block, in.upper, in.flag, in.item, at, before, after_cell);
            what = t;
            break;
        }
        case proto::IntentType::AddPart: {
            // The placement's part removes first (the replaceable parts in the footprint), as the client's game ran them.
            std::string removed;
            for (const proto::PartRemove& m : in.removes) {
                const uint16_t was = placing::part_id(placing::part_at(g_base, m.cell[0], m.cell[1], m.cell[2], false));
                std::memcpy(reinterpret_cast<void*>(sp), m.stack, sizeof m.stack);
                guest::call_n<8>(c, g_base + L::kPartRemove,
                                 {w, static_cast<uint64_t>(static_cast<uint16_t>(m.cell[0])), static_cast<uint64_t>(static_cast<uint16_t>(m.cell[1])),
                                  static_cast<uint64_t>(static_cast<uint16_t>(m.cell[2])), m.regs[0], m.regs[1], m.regs[2], m.regs[3]},
                                 sp);
                const uint16_t now = placing::part_id(placing::part_at(g_base, m.cell[0], m.cell[1], m.cell[2], false));
                char r[80];
                std::snprintf(r, sizeof r, "%s(%d,%d,%d) part 0x%x -> 0x%x", removed.empty() ? "" : ", ", m.cell[0], m.cell[1], m.cell[2], was, now);
                removed += r;
            }
            std::memset(reinterpret_cast<void*>(sp), 0, 0x200);
            const uint64_t rec = sp + 0x100, desc = sp + 0x140, out = sp + 0x1a0, outpos = sp + 0x1b0;
            std::memcpy(reinterpret_cast<void*>(rec), in.part_rec, sizeof in.part_rec);
            if (in.has_desc) std::memcpy(reinterpret_cast<void*>(desc), in.part_desc, sizeof in.part_desc);
            guest::wr<uint64_t>(sp, 0);   // [sp]: the u8 stack argument
            const uint64_t r = guest::call_n<8>(c, g_base + L::kPartAdd, {w, rec, out, in.has_desc ? desc : 0, 0, 0, 0, outpos}, sp);
            placed = (r & 1) != 0;
            const uint16_t x = guest::rd<uint16_t>(rec + 2), y = guest::rd<uint16_t>(rec + 4), z = guest::rd<uint16_t>(rec + 6);
            const uint8_t dir = guest::rd<uint8_t>(rec + 0xa);
            cx = x;
            cy = y;
            cz = z;
            uint64_t notice = 0;
            if (placed) {
                const uint64_t sc = scheduler();
                if (sc) notice = guest::call_n<6>(c, g_base + L::kPlacedNotice, {sc, part, x, y, z, dir}, sp);
            }
            const uint64_t now = placing::part_at(g_base, x, y, z, true);
            std::snprintf(t, sizeof t, "part add 0x%x at (%u,%u,%u) dir %u desc %s (item word 0x%x, bag slot %d): %s, part there now 0x%x "
                          "(record 0x%llx); placed notice %llu",
                          part, x, y, z, dir, in.has_desc ? "the client's" : "default", pword, at, placed ? "placed" : "NOT placed",
                          placing::part_id(now), static_cast<unsigned long long>(now), static_cast<unsigned long long>(notice & 0xff));
            what = t;
            if (!in.removes.empty()) what += "; part removes first: " + removed;
            break;
        }
        case proto::IntentType::PickUpPart: {
            cx = in.cell[0];
            cy = in.cell[1];
            cz = in.cell[2];
            const uint64_t r = guest::call(c, g_base + L::kPartPickUp, prec, 0, 0, 0, 0, sp);
            const uint64_t now = placing::part_at(g_base, cx, cy, cz, true);
            std::snprintf(t, sizeof t, "placed-part pick-up of 0x%x at (%d,%d,%d) (record 0x%llx, lane 0 = the acting body): returned %llu, "
                          "part there now 0x%x (record 0x%llx)",
                          in.block, cx, cy, cz, static_cast<unsigned long long>(prec), static_cast<unsigned long long>(r & 0xff),
                          placing::part_id(now), static_cast<unsigned long long>(now));
            what = t;
            break;
        }
        case proto::IntentType::Pickup: {
            const uint64_t e = drops::entry_of(g_base, in.net);
            const drops::Ground g = g_items[in.net];
            guest::call(c, g_base + L::kDropPickup, drops::manager(g_base), e, s.body, 0, 0, sp);
            std::snprintf(t, sizeof t, "pickup of ground item %u (item 0x%x x%u at %.0f %.0f %.0f) by the body 0x%llx: %s", in.net, g.item, g.count,
                          g.pos[0], g.pos[1], g.pos[2], static_cast<unsigned long long>(s.body),
                          drops::entry_of(g_base, in.net) ? "still on the ground" : "taken off the ground");
            what = t;
            break;
        }
        case proto::IntentType::Drop: {
            float at_pos[4] = {};
            players::position(s.body, at_pos);
            // The drop takes the slot under the pad-0 cursor (save root + kSelectedSlot; the body's pad byte is 0): the client's
            // cursor goes there for the call and the server's comes back.
            const uint64_t root = guest::deref(g_base + L::kSaveRoot);
            const bool cur_ok = root && guest::ok(root + L::kSelectedSlot, 2) && in.bar < proto::kBagSlots;
            const uint16_t own_cursor = cur_ok ? guest::rd<uint16_t>(root + L::kSelectedSlot) : 0;
            if (cur_ok) guest::wr<uint16_t>(root + L::kSelectedSlot, in.bar);
            const uint64_t slot_at = root ? guest::call(c, g_base + L::kBarSlotOf, root + L::kSaveCommon,
                                                        guest::rd<uint8_t>(s.body + L::kPlayerModeByte), 0, 0, 0, sp) : 0;
            const uint32_t item_at = guest::ok(slot_at, 0x10) ? guest::rd<uint32_t>(slot_at + 8) & 0x7fffffff : 0;
            const uint64_t r = cur_ok ? guest::call(c, g_base + L::kBagDrop, s.body, in.count, 0, 0, 0, sp) : 0;
            if (cur_ok) guest::wr<uint16_t>(root + L::kSelectedSlot, own_cursor);
            std::snprintf(t, sizeof t, "bag drop of bag slot %u x%u (client item 0x%x, the record's slot holds 0x%x%s) by the body 0x%llx at %.0f %.0f "
                          "%.0f: the game says %s", in.bar, in.count, in.item, item_at, item_at == in.item ? "" : " MISMATCH",
                          static_cast<unsigned long long>(s.body), at_pos[0], at_pos[1], at_pos[2],
                          !cur_ok ? "not run (no cursor or slot out of range)" : (r & 1) ? "dropped" : "not dropped");
            what = t;
            break;
        }
        case proto::IntentType::Buy:
        case proto::IntentType::Claim:
        case proto::IntentType::Container:   // P6a: the menu operations (pkp_world_menu_ops.h)
            menu_ok = menu_ops::run(c, g_base, slot, in, &what, &menu_why);
            break;
        case proto::IntentType::BuildKit:    // H6: building kits (pkp_world_building.h)
            menu_ok = building::run(c, g_base, slot, in, &what, &menu_why);
            break;
        case proto::IntentType::BagOrder:
        case proto::IntentType::Outcome:       // both taken above, before the scope
        case proto::IntentType::Talk: break;   // talks go to pkp_world_talks.h, never here
        case proto::IntentType::Follow: break; // follow calls go to pkp_world_followers.h, never here
    }
    bag::Contents after;
    acting::leave(g_base, s, &after);
    bool changed = !(after.money == g_bags[slot]->money && after.slots == g_bags[slot]->slots);
    if (!menu_ok) {
        if (changed) {   // a refused operation that still moved the bag: the record follows the game
            NXLOG_W(kTag, "actions: refused intent %u %s still changed %s's bag: %s", in.seq, proto::intent_name(in.type), who(slot).c_str(),
                    bag_diff(*g_bags[slot], after).c_str());
            g_bags[slot] = after;
        }
        return refuse(slot, in, menu_why);
    }
    if (placed && (in.type == proto::IntentType::Place || in.type == proto::IntentType::AddPart)) {
        // The game's place cores take nothing from the bag (the player's placement 0x593120 does, around them): one of the item here.
        int k = in.type == proto::IntentType::Place ? bag::find(after.slots, in.item) : bag::find(after.slots, pword);
        if (k < 0 && in.type == proto::IntentType::AddPart) k = find_id(after.slots, pword);
        if (k >= 0 && !changed) {
            take_one(after, k);
            changed = true;
            what += ", one taken from bag slot " + std::to_string(k);
        }
    }
    if ((in.type == proto::IntentType::Place || in.type == proto::IntentType::AddPart) && !placed) {
        g_bags[slot] = after;
        return refuse(slot, in, "the game did not place it: " + what);
    }
    NXLOG_I(kTag, "actions: intent %u %s from %s ran (acting body 0x%llx%s): %s; bag %s", in.seq, proto::intent_name(in.type), who(slot).c_str(),
            static_cast<unsigned long long>(s.body), s.swapped ? ", swapped into PM slot 0" : ", the server's own", what.c_str(),
            changed ? ("changed: " + bag_diff(*g_bags[slot], after)).c_str() : "unchanged");
    if (!changed) return;
    g_bags[slot] = after;
    emit_bag(slot, after, std::string(proto::intent_name(in.type)) + " " + std::to_string(in.seq));
}

// The cell writer's record as the game's own cell apply fills it for a plain block (0x20eda0): +0 f32 -1, +0xe u16 9, +0x10 u32 0xff,
// +0x14 u16 0xff.
void run_edit(::Ctx* c, const CellEdit& e) {
    const uint64_t w = cells::world(g_base);
    uint16_t before = 0, after = 0;
    uint8_t b2 = 0;
    if (!cells::read(w, e.x, e.y, e.z, &before, &b2)) {
        NXLOG_I(kTag, "actions: operator cell edit at (%d,%d,%d): the cell is not loaded on the server", e.x, e.y, e.z);
        return;
    }
    const uint64_t sp = guest::scratch(c, 0x400);
    const uint64_t rec = sp + 0x100;
    std::memset(reinterpret_cast<void*>(rec), 0, 0x20);
    guest::wr<float>(rec, -1.0f);
    guest::wr<uint16_t>(rec + 0xe, 9);
    guest::wr<uint32_t>(rec + 0x10, 0xff);
    guest::wr<uint16_t>(rec + 0x14, 0xff);
    guest::call_n<8>(c, g_base + L::kCellWriter,
                     {w, static_cast<uint64_t>(e.x), static_cast<uint64_t>(e.y), static_cast<uint64_t>(e.z), e.block, 0, rec, 0}, sp);
    cells::read(w, e.x, e.y, e.z, &after, &b2);
    NXLOG_I(kTag, "actions: operator cell edit at (%d,%d,%d) block 0x%x through the cell writer: cell 0x%04x -> 0x%04x", e.x, e.y, e.z, e.block,
            before, after);
}

// The resident in front of the body (heading = atan2(x, z): ahead is (sin h, cos h)), turned to face it.
bool run_place(::Ctx* c, const Placement& p) {
    const uint64_t a = residents::actor_of(g_base, p.chara);
    const uint64_t body = players::in_slot(g_base, p.slot);
    float at[4] = {};
    if (!a || !players::position(body, at)) {
        NXLOG_I(kTag, "actions: operator places resident %u in front of slot %u: %s", p.chara, p.slot, !a ? "no such resident alive" : "no body there");
        return false;
    }
    const float h = p.heading;
    const uint64_t sp = guest::scratch(c);
    const float to[4] = {at[0] + kPlaceAhead * std::sin(h), at[1], at[2] + kPlaceAhead * std::cos(h), 1.f};
    std::memcpy(reinterpret_cast<void*>(sp + 0x10), to, sizeof to);
    guest::call(c, guest::rd<uint64_t>(guest::rd<uint64_t>(a) + L::kActorSetPosition), a, sp + 0x10, 1, 0, 0, sp);
    const float face = h + 3.14159265f;
    guest::call_nf<1, 1>(c, guest::rd<uint64_t>(guest::rd<uint64_t>(a) + L::kActorSetHeading), {a}, {face}, nullptr, sp);
    if (p.frames) return true;   // held: placed again quietly
    float now[4] = {};
    std::memcpy(now, reinterpret_cast<const void*>(a + L::kPosition), sizeof now);
    NXLOG_I(kTag, "actions: operator placed resident %u (actor 0x%llx, id 0x%x) %.0f units ahead of slot %u's body at %.0f %.0f %.0f heading %.2f: "
                  "now at %.0f %.0f %.0f; held there %u frames",
            p.chara, static_cast<unsigned long long>(a), guest::rd<uint16_t>(a + L::kPlayerActorId), kPlaceAhead, p.slot, at[0], at[1], at[2], h,
            now[0], now[1], now[2], kPlaceHoldFrames);
    return true;
}

void run_gift(::Ctx* c, const Gift& g) {
    if (!g_bags[g.slot]) {
        NXLOG_I(kTag, "actions: operator gift of item 0x%x x%u to slot %u: no player with a bag there", g.item, g.count, g.slot);
        return;
    }
    bag::Contents b = *g_bags[g.slot];
    int at = bag::find(b.slots, g.item);
    if (at >= 0 && b.slots[at].count + g.count > 255) at = -1;
    if (at < 0) {
        for (size_t i = 0; i < b.slots.size(); ++i)
            if (!b.slots[i].count) {
                at = static_cast<int>(i);
                break;
            }
        if (at < 0) {
            NXLOG_I(kTag, "actions: operator gift of item 0x%x x%u to %s: its bag is full", g.item, g.count, who(g.slot).c_str());
            return;
        }
        b.slots[at].item = (b.slots[at].item & 0x80000000u) | g.item;
        b.slots[at].count = 0;
    }
    b.slots[at].count = static_cast<uint8_t>(b.slots[at].count + g.count);
    NXLOG_I(kTag, "actions: operator gift: item 0x%x x%u into %s's bag slot %d (now x%u)", g.item, g.count, who(g.slot).c_str(), at, b.slots[at].count);
    g_bags[g.slot] = b;
    emit_bag(g.slot, b, "operator gift");
    log_bag_kinds(c, g.slot, b);   // what the gift places (a part's id for the rig's placepart)
}

}  // namespace

void give(unsigned slot, uint32_t item, uint8_t count) {
    if (slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_gifts_in.push_back({slot, item, count});
}

void edit_cell(int x, int y, int z, uint16_t block) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_edits_in.push_back({x, y, z, block});
}

void place_resident(uint32_t chara, unsigned slot, float heading) {
    if (slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_places_in.push_back({chara, slot, heading});
}

uint32_t record_version(unsigned slot) { return slot < players::kSlots ? g_version[slot].load(std::memory_order_relaxed) : 0; }

bool act(::Ctx* c, unsigned slot, unsigned into, const char* what, const std::function<void()>& fn, std::string* why) {
    (void)c;
    if (g_acting) {
        fn();
        return true;
    }
    if (slot >= players::kSlots || !g_bags[slot]) {
        *why = "the player has no bag here (not seated or its record not loaded)";
        return false;
    }
    acting::Scope s;
    if (!acting::enter(g_base, slot, *g_bags[slot], &s, why, into)) return false;
    g_acting = true;
    requests::check_in_scope(c, who(slot).c_str());   // P6c: a talk tick sees the general requests as this player's bag meets them
    fn();
    g_acting = false;
    bag::Contents after;
    acting::leave(g_base, s, &after);
    if (after.money == g_bags[slot]->money && after.slots == g_bags[slot]->slots) return true;
    NXLOG_I(kTag, "actions: %s in %s's scope (body 0x%llx in PM slot %u) changed its bag: %s", what, who(slot).c_str(),
            static_cast<unsigned long long>(s.body), into, bag_diff(*g_bags[slot], after).c_str());
    g_bags[slot] = after;
    emit_bag(slot, after, what);
    return true;
}

void start(uint64_t base) {
    g_base = base;
    NXLOG_I(kTag, "actions: up (intents run in the acting scope; ground items read every %d frames)", kItemFrames);
}

void stop() {
    std::lock_guard<std::mutex> lk(g_mu);
    NXLOG_I(kTag, "actions: stop: %llu intents run, %llu refused", static_cast<unsigned long long>(g_intents),
            static_cast<unsigned long long>(g_refused));
    g_in.clear();
    g_out = Out{};
    g_out_any = false;
    g_items_alive.clear();
    g_base = 0;
}

void seat(unsigned pm_slot, const std::string& who_, bool has_bag, const bag::Contents& b) {
    if (pm_slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_seat_in[pm_slot] = {who_, true, has_bag, b};
    g_unseat_in[pm_slot] = false;
}

void unseat(unsigned pm_slot) {
    if (pm_slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_unseat_in[pm_slot] = true;
    g_seat_in[pm_slot].pending = false;
}

void push(unsigned pm_slot, const proto::Intent& in) {
    if (pm_slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_in.push_back({pm_slot, in});
}

bool take(Out* out) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_out_any) return false;
    *out = std::move(g_out);
    g_out = Out{};
    g_out_any = false;
    return true;
}

std::vector<proto::EntitySpawn> current_items() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<proto::EntitySpawn> v;
    for (const auto& [k, s] : g_items_alive) v.push_back(s);
    return v;
}

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base) return;
    std::deque<Queued> work;
    std::vector<CellEdit> edits;
    std::vector<Placement> places;
    std::vector<Gift> gifts;
    std::array<Seat, players::kSlots> seats{};
    std::array<bool, players::kSlots> unseats{};
    {
        std::lock_guard<std::mutex> lk(g_mu);
        seats = g_seat_in;
        unseats = g_unseat_in;
        for (Seat& s : g_seat_in) s.pending = false;
        g_unseat_in = {};
        if (stage_up) {
            work.swap(g_in);
            edits.swap(g_edits_in);
            places.swap(g_places_in);
            gifts.swap(g_gifts_in);
        }
    }
    for (unsigned i = 0; i < players::kSlots; ++i) {
        if (unseats[i]) {
            NXLOG_I(kTag, "actions: %s unseated: its bag is no longer kept here (%s)", who(i).c_str(),
                    g_bags[i] ? bag_line(*g_bags[i]).c_str() : "none");
            g_bags[i].reset();
            g_broke[i].clear();
        }
        if (!seats[i].pending) continue;
        g_who[i] = seats[i].who;
        if (seats[i].has_bag) {
            g_bags[i] = seats[i].bag;
            NXLOG_I(kTag, "actions: %s seated with the bag of its record (%s)", who(i).c_str(), bag_line(seats[i].bag).c_str());
        } else {
            bag::Contents starter;
            if (bag::read(g_base, &starter)) {
                g_bags[i] = starter;
                NXLOG_I(kTag, "actions: %s has no bag record yet: it starts with a copy of the world's own bag (%s)", who(i).c_str(),
                        bag_line(starter).c_str());
                emit_bag(i, starter, "starter bag (a copy of the world's own)");
            } else {   // the save root is not up yet: asked again next frame
                std::lock_guard<std::mutex> lk(g_mu);
                if (!g_seat_in[i].pending && !g_unseat_in[i]) g_seat_in[i] = seats[i];
                continue;
            }
        }
        log_bag_kinds(c, i, *g_bags[i]);
    }
    if (!stage_up) return;
    ++g_frames;
    for (const Queued& q : work) run(c, q);
    for (const CellEdit& e : edits) run_edit(c, e);
    for (const Gift& g : gifts) run_gift(c, g);
    for (const Placement& p : places) {
        for (auto it = g_held.begin(); it != g_held.end();) it = it->chara == p.chara ? g_held.erase(it) : it + 1;
        if (run_place(c, p)) g_held.push_back(p);
    }
    for (auto it = g_held.begin(); it != g_held.end();) {
        // A talk's resident walks off while the player turns and presses (P5a: A ~4.5 s after the placement): it stays put a while.
        if (++it->frames >= kPlaceHoldFrames || !run_place(c, *it)) {
            if (it->frames >= kPlaceHoldFrames) NXLOG_I(kTag, "actions: resident %u is no longer held in front of slot %u", it->chara, it->slot);
            it = g_held.erase(it);
        } else ++it;
    }
    if (g_frames % kItemFrames == 0) poll_items();
    if (g_frames % menu_ops::kResetFrames == 0) menu_ops::reset_check(g_base);
}

bool bag_of(unsigned slot, bag::Contents* out) {
    if (slot >= players::kSlots || !g_bags[slot]) return false;
    *out = *g_bags[slot];
    return true;
}

bool commit_bag(unsigned slot, const bag::Contents& b, const char* why) {
    if (slot >= players::kSlots || !g_bags[slot]) return false;
    *g_bags[slot] = b;
    emit_bag(slot, b, why ? why : "server commit");
    return true;
}

}  // namespace nxrt::games::pkp::world::server::actions
