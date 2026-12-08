// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the server's world changes on this client (pkp_world_apply.h).
#include "world/client/pkp_world_apply.h"

#include <cmath>
#include <map>
#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_cells.h"
#include "world/shared/pkp_world_drops.h"

namespace nxrt::games::pkp::world::client::apply {
namespace {

using proto::kTag;
namespace L = layout;

struct ItemIn {
    bool spawn = false;
    uint16_t net = 0;
    proto::ItemLook look;
};

uint64_t g_base = 0;
// shared (g_mu)
std::mutex g_mu;
std::vector<proto::CellRow> g_cells_in;
std::vector<ItemIn> g_items_in;
bool g_record_in = false;
proto::PlayerRecord g_record;
// game thread (g_server_bag also read by the cuts on the game thread)
bool g_applying = false;
std::map<uint16_t, uint64_t> g_net_entry;   // server net slot -> client entry
bool g_have_bag = false;
bag::Contents g_server_bag;
int g_drift = 0;
uint64_t g_frames = 0, g_cells_done = 0, g_cells_same = 0, g_cells_missing = 0, g_reverts = 0;

struct Applying {
    Applying() { g_applying = true; }
    ~Applying() { g_applying = false; }
};

void apply_cells(::Ctx* c, const std::vector<proto::CellRow>& rows) {
    Applying a;
    const uint64_t w = cells::world(g_base);
    for (const proto::CellRow& r : rows) {
        uint16_t before = 0, after = 0;
        uint8_t b2 = 0;
        if (!cells::read(w, r.x, r.y, r.z, &before, &b2)) {
            ++g_cells_missing;
            NXLOG_W(kTag, "apply: cell (%d,%d,%d) is not loaded here: the server's 0x%04x not applied", r.x, r.y, r.z, r.cell);
            continue;
        }
        if (before == r.cell) {
            ++g_cells_same;
            NXLOG_I(kTag, "apply: cell (%d,%d,%d) already 0x%04x", r.x, r.y, r.z, r.cell);
            continue;
        }
        cells::apply(c, g_base, r.x, r.y, r.z, r.cell, &after);
        ++g_cells_done;
        NXLOG_I(kTag, "apply: cell (%d,%d,%d) 0x%04x -> server 0x%04x (b2 %02x): now 0x%04x%s", r.x, r.y, r.z, before, r.cell, r.b2, after,
                after == r.cell ? "" : " (DIFFERS from the server)");
    }
}

uint64_t adopt(const proto::ItemLook& l) {
    for (const drops::Ground& g : drops::list(g_base)) {
        if ((g.item & 0x7fffffff) != (l.item & 0x7fffffff) || g.count != l.count) continue;
        const float dx = g.pos[0] - l.pos[0], dy = g.pos[1] - l.pos[1], dz = g.pos[2] - l.pos[2];
        if (dx * dx + dy * dy + dz * dz > kAdoptUnits * kAdoptUnits) continue;
        bool taken = false;
        for (const auto& [n, e] : g_net_entry) taken |= e == g.entry;
        if (!taken) return g.entry;
    }
    return 0;
}

void apply_items(::Ctx* c, const std::vector<ItemIn>& in) {
    Applying a;
    for (const ItemIn& i : in) {
        auto it = g_net_entry.find(i.net);
        if (!i.spawn) {
            if (it == g_net_entry.end()) {
                NXLOG_I(kTag, "apply: ground item %u despawn: this client has no entry for it", i.net);
                continue;
            }
            const int still = drops::net_of(g_base, it->second);
            drops::remove(c, g_base, it->second);
            NXLOG_I(kTag, "apply: ground item %u removed (client entry 0x%llx, its slot %d)", i.net, static_cast<unsigned long long>(it->second), still);
            g_net_entry.erase(it);
            continue;
        }
        if (it != g_net_entry.end()) {   // the slot holds another item now: the old one goes first
            drops::remove(c, g_base, it->second);
            g_net_entry.erase(it);
        }
        uint64_t e = adopt(i.look);
        const char* how = "adopted (this client's world already had it)";
        if (!e) {
            e = drops::spawn(c, g_base, i.look.item, i.look.count, i.look.pos);
            how = e ? "spawned" : "NOT made (the game's spawn gave no entry)";
        }
        if (e) g_net_entry[i.net] = e;
        NXLOG_I(kTag, "apply: ground item %u (item 0x%x x%u at %.0f %.0f %.0f) %s: client entry 0x%llx", i.net, i.look.item, i.look.count,
                i.look.pos[0], i.look.pos[1], i.look.pos[2], how, static_cast<unsigned long long>(e));
    }
}

void write_record(::Ctx* c, const proto::PlayerRecord& r, const char* why) {
    bag::Contents b;
    b.money = r.money;
    b.slots = r.bag;
    Applying a;
    if (!bag::write(g_base, b)) {
        NXLOG_W(kTag, "apply: the bag record (%s) could not be written (%zu slots, save root %s)", why, r.bag.size(),
                guest::deref(g_base + L::kSaveRoot) ? "up" : "not up");
        return;
    }
    guest::call(c, g_base + L::kItemBarRefresh, 0, 0, 0);
    NXLOG_I(kTag, "apply: bag record written (%s): %d stacks, money %u; item bar refreshed", why, bag::used(r.bag), r.money);
}

bool temp_bag_open() {
    return guest::ok(g_base + L::kItemTempFlag, 1) && guest::rd<uint8_t>(g_base + L::kItemTempFlag) != 0;
}

void check_drift(::Ctx* c) {
    if (!g_have_bag || g_frames % 10) return;
    bag::Contents now;
    if (!bag::read(g_base, &now)) return;
    const bool same = now.money == g_server_bag.money && now.slots == g_server_bag.slots;
    if (same || temp_bag_open() || (now.money == g_server_bag.money && bag::same_items(now.slots, g_server_bag.slots))) {
        g_drift = 0;
        return;
    }
    g_drift += 10;
    if (g_drift < kDriftFrames) return;
    g_drift = 0;
    ++g_reverts;
    NXLOG_I(kTag, "apply: this client's bag drifted from the server's record for %d frames (%d stacks, money %u here; %d, %u there): a local "
                  "change that was not an intent; the record is written again (revert %llu)",
            kDriftFrames, bag::used(now.slots), now.money, bag::used(g_server_bag.slots), g_server_bag.money, static_cast<unsigned long long>(g_reverts));
    proto::PlayerRecord r;
    r.money = g_server_bag.money;
    r.bag = g_server_bag.slots;
    write_record(c, r, "drift reverted");
}

}  // namespace

void start(uint64_t base) {
    g_base = base;
    NXLOG_I(kTag, "apply: up (server cells, ground items and this player's bag record are applied on the game thread)");
}

void stop() {
    std::lock_guard<std::mutex> lk(g_mu);
    NXLOG_I(kTag, "apply: stop: %llu cells applied, %llu already equal, %llu not loaded; %zu ground items mapped; %llu bag reverts",
            static_cast<unsigned long long>(g_cells_done), static_cast<unsigned long long>(g_cells_same),
            static_cast<unsigned long long>(g_cells_missing), g_net_entry.size(), static_cast<unsigned long long>(g_reverts));
    g_cells_in.clear();
    g_items_in.clear();
    g_record_in = false;
    g_net_entry.clear();
    g_have_bag = false;
    g_base = 0;
}

void on_cells(const proto::CellDelta& d) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_cells_in.insert(g_cells_in.end(), d.rows.begin(), d.rows.end());
}

void on_item_spawn(const proto::EntitySpawn& s) {
    ItemIn i;
    i.spawn = true;
    i.net = s.key;
    if (!proto::decode_look(s.look, &i.look)) {
        NXLOG_W(kTag, "apply: ground item %u spawn with a look of %zu bytes: dropped", s.key, s.look.size());
        return;
    }
    std::lock_guard<std::mutex> lk(g_mu);
    g_items_in.push_back(i);
}

void on_item_despawn(uint16_t net) {
    ItemIn i;
    i.net = net;
    std::lock_guard<std::mutex> lk(g_mu);
    g_items_in.push_back(i);
}

void on_record(const proto::PlayerRecord& r) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_record = r;
    g_record_in = true;
}

void game_frame(::Ctx* c, bool stage_up, bool logic_off) {
    if (!g_base || !stage_up || !logic_off) return;   // applied once the client's own logic is off (the replica's rule)
    ++g_frames;
    std::vector<proto::CellRow> cells_in;
    std::vector<ItemIn> items_in;
    bool rec = false;
    proto::PlayerRecord r;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        cells_in.swap(g_cells_in);
        items_in.swap(g_items_in);
        if (g_record_in) {
            r = g_record;
            rec = true;
            g_record_in = false;
        }
    }
    if (!cells_in.empty()) apply_cells(c, cells_in);
    if (!items_in.empty()) apply_items(c, items_in);
    if (rec) {
        if (r.bag.size() != proto::kBagSlots) {
            NXLOG_W(kTag, "apply: a bag record of %zu slots (not %zu): dropped", r.bag.size(), proto::kBagSlots);
        } else {
            g_server_bag.money = r.money;
            g_server_bag.slots = r.bag;
            g_have_bag = true;
            g_drift = 0;
            write_record(c, r, "from the server");
        }
    }
    check_drift(c);
}

bool applying() { return g_applying; }

int net_of(uint64_t client_entry) {
    for (const auto& [n, e] : g_net_entry)
        if (e == client_entry) return n;
    return -1;
}

bool server_bag(std::vector<proto::BagSlot>* out) {
    if (!g_have_bag) return false;
    *out = g_server_bag.slots;
    return true;
}

}  // namespace nxrt::games::pkp::world::client::apply
