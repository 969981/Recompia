// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the players' actions (pkp_world_actions.h).
#include "world/server/pkp_world_actions.h"

#include <array>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <optional>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_cells.h"
#include "world/shared/pkp_world_drops.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::actions {
namespace {

using proto::kTag;
namespace L = layout;

struct Queued {
    unsigned slot = 0;
    proto::Intent in;
};
struct Seat {
    std::string who;
    bool pending = false;     // set by seat(), taken by the game thread
    bool has_bag = false;
    bag::Contents bag;
};
struct Watch {
    int x0, x1, y0, y1, z0, z1;
    int frames_left;
};
struct Baseline {
    uint16_t cell = 0;
    uint8_t b2 = 0;
};

uint64_t g_base = 0;
// shared (g_mu)
std::mutex g_mu;
std::deque<Queued> g_in;
std::array<Seat, players::kSlots> g_seat_in{};
std::array<bool, players::kSlots> g_unseat_in{};
Out g_out;
bool g_out_any = false;
std::map<uint16_t, proto::EntitySpawn> g_items_alive;
// game thread
std::array<std::optional<bag::Contents>, players::kSlots> g_bags;
std::array<std::string, players::kSlots> g_who;
std::vector<Watch> g_watches;
std::map<uint32_t, Baseline> g_base_cells;
std::map<uint16_t, drops::Ground> g_items;
uint64_t g_frames = 0, g_intents = 0, g_refused = 0, g_cells_out = 0;
bool g_items_ready = false;

uint32_t cell_key(int x, int y, int z) { return static_cast<uint32_t>(x) | (static_cast<uint32_t>(y) << 11) | (static_cast<uint32_t>(z) << 18); }

std::string who(unsigned slot) { return g_who[slot].empty() ? "slot " + std::to_string(slot) : g_who[slot] + " (slot " + std::to_string(slot) + ")"; }

void emit_bag(unsigned slot, const bag::Contents& b, const std::string& why) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.bags.push_back({slot, b, why});
    g_out_any = true;
}

// The box around a cell: its cells read now are the baseline the watch compares with (an earlier watch's baseline is kept).
void watch(uint64_t w, int x, int y, int z) {
    Watch b{x - kWatchXZ, x + kWatchXZ, y - kWatchDown, y + kWatchUp, z - kWatchXZ, z + kWatchXZ, kWatchFrames};
    for (int yy = b.y0; yy <= b.y1; ++yy)
        for (int zz = b.z0; zz <= b.z1; ++zz)
            for (int xx = b.x0; xx <= b.x1; ++xx) {
                uint16_t cell;
                uint8_t b2;
                if (!cells::read(w, xx, yy, zz, &cell, &b2)) continue;
                g_base_cells.try_emplace(cell_key(xx, yy, zz), Baseline{cell, b2});
            }
    g_watches.push_back(b);
}

void scan_watches(uint64_t w) {
    if (g_watches.empty()) return;
    proto::CellDelta d;
    for (Watch& b : g_watches) {
        for (int yy = b.y0; yy <= b.y1; ++yy)
            for (int zz = b.z0; zz <= b.z1; ++zz)
                for (int xx = b.x0; xx <= b.x1; ++xx) {
                    uint16_t cell;
                    uint8_t b2;
                    if (!cells::read(w, xx, yy, zz, &cell, &b2)) continue;
                    auto it = g_base_cells.find(cell_key(xx, yy, zz));
                    if (it == g_base_cells.end() || (it->second.cell == cell && it->second.b2 == b2)) continue;
                    NXLOG_I(kTag, "actions: cell (%d,%d,%d) 0x%04x b2 %02x -> 0x%04x b2 %02x (block 0x%x -> 0x%x): delta to every client", xx, yy,
                            zz, it->second.cell, it->second.b2, cell, b2, it->second.cell & 0x7ff, cell & 0x7ff);
                    it->second = {cell, b2};
                    d.rows.push_back({static_cast<int16_t>(xx), static_cast<int16_t>(yy), static_cast<int16_t>(zz), cell, b2});
                }
        --b.frames_left;
    }
    std::erase_if(g_watches, [](const Watch& b) { return b.frames_left <= 0; });
    if (g_watches.empty()) g_base_cells.clear();
    if (d.rows.empty()) return;
    g_cells_out += d.rows.size();
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.cells.rows.insert(g_out.cells.rows.end(), d.rows.begin(), d.rows.end());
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

// ---- the acting scope: the player's bag in the game's one bag for the length of one intent ----

struct Scope {
    bool ok = false;
    bag::Contents own;   // the server's own bag, put back at the end
};

Scope enter(unsigned slot) {
    Scope s;
    if (!g_bags[slot] || !bag::read(g_base, &s.own)) return s;
    s.ok = bag::write(g_base, *g_bags[slot]);
    return s;
}

// The player's bag read back (it may have changed) and the server's own restored. True when the player's bag changed.
bool leave(unsigned slot, Scope& s, bag::Contents* after) {
    if (!s.ok) return false;
    bag::read(g_base, after);
    bag::write(g_base, s.own);
    return !(after->money == g_bags[slot]->money && after->slots == g_bags[slot]->slots);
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

void run(::Ctx* c, const Queued& q) {
    const unsigned slot = q.slot;
    const proto::Intent& in = q.in;
    ++g_intents;
    if (!g_bags[slot]) {
        ++g_refused;
        NXLOG_I(kTag, "actions: intent %u %s from %s refused: the player has no bag here yet (not seated or its record not loaded)", in.seq,
                proto::intent_name(in.type), who(slot).c_str());
        return;
    }
    const uint64_t w = cells::world(g_base);
    const uint64_t body = players::in_slot(g_base, 0);
    if (!w || !body) {
        ++g_refused;
        NXLOG_I(kTag, "actions: intent %u %s from %s refused: no stage (world 0x%llx, body 0x%llx)", in.seq, proto::intent_name(in.type),
                who(slot).c_str(), static_cast<unsigned long long>(w), static_cast<unsigned long long>(body));
        return;
    }
    if (in.type == proto::IntentType::BagOrder) {
        if (in.bag.size() != proto::kBagSlots || !bag::same_items(in.bag, g_bags[slot]->slots)) {
            ++g_refused;
            NXLOG_I(kTag, "actions: intent %u bag-order from %s refused: %zu slots, %s the player's record; its record goes back to it", in.seq,
                    who(slot).c_str(), in.bag.size(), in.bag.size() == proto::kBagSlots ? "other items than" : "not a whole bag like");
            emit_bag(slot, *g_bags[slot], "bag order refused");
            return;
        }
        g_bags[slot]->slots = in.bag;
        NXLOG_I(kTag, "actions: intent %u bag-order from %s taken (%s)", in.seq, who(slot).c_str(), bag_line(*g_bags[slot]).c_str());
        emit_bag(slot, *g_bags[slot], "bag rearranged");
        return;
    }
    const uint64_t sp = guest::scratch(c, 0x800);
    std::memset(reinterpret_cast<void*>(sp), 0, 0x200);
    int cx = 0, cy = 0, cz = 0;
    uint16_t before = 0, after_cell = 0;
    uint8_t b2 = 0;
    Scope s = enter(slot);
    if (!s.ok) {
        ++g_refused;
        NXLOG_W(kTag, "actions: intent %u %s from %s refused: the bag could not be swapped in", in.seq, proto::intent_name(in.type), who(slot).c_str());
        return;
    }
    std::string what;
    bool refused = false;
    switch (in.type) {
        case proto::IntentType::Break: {
            cx = static_cast<int>(static_cast<int32_t>(in.regs[1]));
            cy = static_cast<int>(static_cast<int32_t>(in.regs[2]));
            cz = static_cast<int>(static_cast<int32_t>(in.regs[3]));
            cells::read(w, cx, cy, cz, &before, &b2);
            watch(w, cx, cy, cz);
            for (int k = 0; k < 7; ++k) guest::wr<uint64_t>(sp + 8 * k, in.stack[k]);
            guest::call_n<8>(c, g_base + L::kBreakLeaf,
                             {in.regs[0], in.regs[1], in.regs[2], in.regs[3], in.regs[4], in.regs[5], in.regs[6], in.regs[7]}, sp);
            cells::read(w, cx, cy, cz, &after_cell, &b2);
            char t[200];
            std::snprintf(t, sizeof t, "break leaf (w0 %llu, x4 0x%llx, w5..w7 %llu %llu %llu) at (%d,%d,%d): cell 0x%04x -> 0x%04x",
                          static_cast<unsigned long long>(in.regs[0] & 0xffffffff), static_cast<unsigned long long>(in.regs[4]),
                          static_cast<unsigned long long>(in.regs[5] & 0xff), static_cast<unsigned long long>(in.regs[6] & 0xff),
                          static_cast<unsigned long long>(in.regs[7] & 0xff), cx, cy, cz, before, after_cell);
            what = t;
            break;
        }
        case proto::IntentType::Place: {
            cx = in.cell[0];
            cy = in.cell[1];
            cz = in.cell[2];
            const int at = bag::find(g_bags[slot]->slots, in.item);
            cells::read(w, cx, cy, cz, &before, &b2);
            if (at < 0) {
                refused = true;
                char t[160];
                std::snprintf(t, sizeof t, "item 0x%x is not in the player's bag", in.item);
                what = t;
                break;
            }
            watch(w, cx, cy, cz);
            const uint64_t rec = sp + 0x100;
            std::memcpy(reinterpret_cast<void*>(rec), in.desc, sizeof in.desc);
            guest::call_n<8>(c, g_base + L::kCellWriter,
                             {w, static_cast<uint64_t>(cx), static_cast<uint64_t>(cy), static_cast<uint64_t>(cz), in.block, in.upper, rec, in.flag}, sp);
            cells::read(w, cx, cy, cz, &after_cell, &b2);
            char t[200];
            std::snprintf(t, sizeof t, "cell writer at (%d,%d,%d) block 0x%x upper %u flag %u (item 0x%x from bag slot %d): cell 0x%04x -> 0x%04x", cx,
                          cy, cz, in.block, in.upper, in.flag, in.item, at, before, after_cell);
            what = t;
            break;
        }
        case proto::IntentType::Pickup: {
            const uint64_t e = drops::entry_of(g_base, in.net);
            auto it = g_items.find(in.net);
            if (!e || it == g_items.end() || (it->second.item & 0x7fffffff) != (in.item & 0x7fffffff)) {
                refused = true;
                char t[160];
                std::snprintf(t, sizeof t, "ground item %u is %s (the client saw item 0x%x)", in.net, e ? "another item now" : "gone", in.item);
                what = t;
                break;
            }
            guest::call(c, g_base + L::kDropPickup, drops::manager(g_base), e, body, 0, 0, sp);
            char t[200];
            std::snprintf(t, sizeof t, "pickup of ground item %u (item 0x%x x%u): %s", in.net, it->second.item, it->second.count,
                          drops::entry_of(g_base, in.net) ? "still on the ground" : "taken off the ground");
            what = t;
            break;
        }
        case proto::IntentType::Drop: {
            const uint8_t sel = guest::rd<uint8_t>(body + L::kBarSelected);
            guest::wr<uint8_t>(body + L::kBarSelected, in.bar);
            const uint64_t r = guest::call(c, g_base + L::kBagDrop, body, in.count, 0, 0, 0, sp);
            guest::wr<uint8_t>(body + L::kBarSelected, sel);
            char t[200];
            std::snprintf(t, sizeof t, "bag drop of bar slot %u x%u (client item 0x%x): the game says %s", in.bar, in.count, in.item,
                          (r & 1) ? "dropped" : "not dropped");
            what = t;
            break;
        }
        case proto::IntentType::BagOrder: break;
    }
    bag::Contents after;
    bool changed = leave(slot, s, &after);
    if (!refused && in.type == proto::IntentType::Place && (after_cell & 0x7ff) == (in.block & 0x7ff) && (before & 0x7ff) != (in.block & 0x7ff)) {
        const int at = bag::find(after.slots, in.item);
        if (at >= 0) {
            if (--after.slots[at].count == 0) after.slots[at].item = 0;
            changed = true;
            what += ", one taken from bag slot " + std::to_string(at);
        }
    }
    if (refused) {
        ++g_refused;
        NXLOG_I(kTag, "actions: intent %u %s from %s refused: %s", in.seq, proto::intent_name(in.type), who(slot).c_str(), what.c_str());
        return;
    }
    NXLOG_I(kTag, "actions: intent %u %s from %s ran: %s; bag %s", in.seq, proto::intent_name(in.type), who(slot).c_str(), what.c_str(),
            changed ? ("changed: " + bag_diff(*g_bags[slot], after)).c_str() : "unchanged");
    if (!changed) return;
    g_bags[slot] = after;
    emit_bag(slot, after, std::string(proto::intent_name(in.type)) + " " + std::to_string(in.seq));
}

}  // namespace

void start(uint64_t base) {
    g_base = base;
    NXLOG_I(kTag, "actions: up (cell watch %d frames over a box of +-%d x/z, -%d..+%d y; ground items read every %d frames)", kWatchFrames,
            kWatchXZ, kWatchDown, kWatchUp, kItemFrames);
}

void stop() {
    std::lock_guard<std::mutex> lk(g_mu);
    NXLOG_I(kTag, "actions: stop: %llu intents run, %llu refused, %llu cell rows sent", static_cast<unsigned long long>(g_intents),
            static_cast<unsigned long long>(g_refused), static_cast<unsigned long long>(g_cells_out));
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
    std::array<Seat, players::kSlots> seats{};
    std::array<bool, players::kSlots> unseats{};
    {
        std::lock_guard<std::mutex> lk(g_mu);
        seats = g_seat_in;
        unseats = g_unseat_in;
        for (Seat& s : g_seat_in) s.pending = false;
        g_unseat_in = {};
        if (stage_up) work.swap(g_in);
    }
    for (unsigned i = 0; i < players::kSlots; ++i) {
        if (unseats[i]) {
            NXLOG_I(kTag, "actions: %s unseated: its bag is no longer kept here (%s)", who(i).c_str(),
                    g_bags[i] ? bag_line(*g_bags[i]).c_str() : "none");
            g_bags[i].reset();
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
            }
        }
    }
    if (!stage_up) return;
    ++g_frames;
    for (const Queued& q : work) run(c, q);
    scan_watches(cells::world(g_base));
    if (g_frames % kItemFrames == 0) poll_items();
}

}  // namespace nxrt::games::pkp::world::server::actions
