// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the server's world changes on this client (pkp_world_apply.h).
#include "world/client/pkp_world_apply.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <map>
#include <mutex>
#include <unordered_map>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_items.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_trace.h"
#include "ui/pkp_screens.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_cells.h"
#include "world/shared/pkp_world_drops.h"
#include "world/shared/pkp_world_placing.h"

namespace nxrt::games::pkp::world::client::apply {
namespace {

using proto::kTag;
namespace L = layout;

struct ItemIn {
    bool spawn = false;
    uint16_t net = 0;
    uint8_t taker = drops::kNobody;   // a removal: the player it flies to, this one or another
    proto::ItemLook look;
};

struct Event {
    enum class Kind : uint8_t { Cells, Item, PruneItems, Record };
    uint64_t wire_seq = 0;
    Kind kind = Kind::Cells;
    std::vector<proto::CellRow> cells;
    ItemIn item;
    proto::PlayerRecord record;
};

uint64_t g_base = 0;
// shared (g_mu)
std::mutex g_mu;
std::deque<Event> g_events;
bool g_clear_items = false;   // P7: an area travel began: the ground item map goes at the stage change
bool g_stream_ready = false;  // first stream-end marker received for the current area
// game thread
std::map<uint32_t, uint32_t> g_cell_revisions;
// Object states that came before the object they are for was made here; the last one per cell.
constexpr uint32_t kObjectWaitFrames = 600;
struct ObjectWait {
    std::vector<uint8_t> state;
    uint32_t frames = 0;
};
std::map<uint32_t, ObjectWait> g_object_waits;
// Rows whose part the game refused for now; the last one per cell. Tried often at first, then once a second.
constexpr uint32_t kRefusedOftenFrames = 600, kRefusedFrames = 18000;
struct Refused {
    proto::CellRow row;
    uint32_t frames = 0, tries = 1;
};
std::map<uint32_t, Refused> g_refused;
// Cells that a part standing elsewhere fills: the game fills them when it places that part, so they wait for it.
constexpr uint32_t kFillFrames = kRefusedFrames;
struct Fill {
    uint32_t revision = 0, frames = 0;
};
std::map<uint32_t, Fill> g_fills;

const char* why_refused(::Ctx* c, const proto::CellRow& r) {
    if (r.bytes.size() < L::kCellRecordSize) return "a short record";
    const uint16_t part = static_cast<uint16_t>(r.bytes[0xa] | (r.bytes[0xb] << 8));
    return placing::why_not(c, g_base, part, r.x(), r.y(), r.z(), r.bytes[L::kCellRecordFacing]);
}
std::map<uint16_t, uint64_t> g_net_entry;   // server net slot -> client entry
bool g_have_bag = false;
bag::Contents g_server_bag;
std::vector<proto::BagSlot> g_edited_bag;   // take_edited_bag()
uint32_t g_server_version = 0;
uint64_t g_cells_done = 0, g_cells_same = 0, g_cells_missing = 0;
uint64_t g_record_applies = 0;
uint64_t g_break_popin_logs = 0;
bool g_online_bag = false;
bool g_hold_online = false;
bool g_bag_online_deferred = false;

void log_break_popin(int16_t cx, int16_t cy, int16_t cz) {
    if constexpr (L::kBlockPopInTick == 0) return;
    const uint64_t n = ++g_break_popin_logs;
    if (n > 20 && (n % 50) != 0) return;
    const uint64_t rroot = guest::deref(guest::deref(g_base + L::kGotRenderRoot));
    if (!rroot) return;
    const uint64_t mgr = rroot + L::kBlockPopInMgrOff;
    uint32_t active = 0, matched = 0;
    for (uint32_t i = 0; i < L::kBlockPopInSlotCount; ++i) {
        const uint64_t slot = mgr + L::kBlockPopInSlotsOff + uint64_t{i} * L::kBlockPopInSlotStride;
        if (!guest::ok(slot, L::kBlockPopInSlotStride)) break;
        const uint8_t mode = guest::rd<uint8_t>(slot + L::kBlockPopInSlotModeOff);
        if (mode > L::kBlockPopInActiveModeMax) continue;
        ++active;
        const int16_t sx = guest::rd<int16_t>(slot + L::kBlockPopInSlotCellOff);
        const int16_t sy = guest::rd<int16_t>(slot + L::kBlockPopInSlotCellOff + 2);
        const int16_t sz = guest::rd<int16_t>(slot + L::kBlockPopInSlotCellOff + 4);
        if (sx == cx && sy == cy && sz == cz) {
            ++matched;
            const uint16_t blk = guest::rd<uint16_t>(slot + L::kBlockPopInSlotBlockOff);
            const float dur = guest::rd<float>(slot + L::kBlockPopInSlotDurOff);
            NXLOG_I(kTag, "apply: break (%d,%d,%d) popin MATCH slot[%u] mode=%u cell=(%d,%d,%d) block=0x%04x dur=%.3f",
                    cx, cy, cz, i, mode, sx, sy, sz, blk, static_cast<double>(dur));
        }
    }
    NXLOG_I(kTag, "apply: break (%d,%d,%d) popin active=%u matched=%u (log #%llu)",
            cx, cy, cz, active, matched, static_cast<unsigned long long>(n));
}

void apply_object(::Ctx* c, const proto::CellRow& r) {
    g_object_waits.erase(r.word);
    if (r.object.size() < 3) return;
    const bool ok = cells::apply_object(c, g_base, r.word, r.object);
    if (!ok) g_object_waits[r.word] = {r.object, 0};
    constexpr char hex[] = "0123456789abcdef";
    std::string head;
    for (size_t i = 2; i < r.object.size() && i < 18; ++i) {
        head += hex[r.object[i] >> 4];
        head += hex[r.object[i] & 15];
    }
    NXLOG_I(kTag, "apply: object state (%d,%d,%d) type 0x%x: %zu bytes, head=%s, %s", r.x(), r.y(), r.z(), r.object[0] | (r.object[1] << 8),
            r.object.size() - 2, head.c_str(), ok ? "read by the object" : "no such object here yet: waiting for it");
}

// again: rows the game refused before. False when it refused one of them once more (or its cell is not loaded).
bool apply_cells(::Ctx* c, const std::vector<proto::CellRow>& rows, bool again = false) {
    const uint64_t w = cells::world(g_base);
    bool taken = true;
    size_t fills = 0;
    for (const proto::CellRow& r : rows) {
        if (r.revision < cell_revision(r.word)) continue;
        if (!again) {
            g_refused.erase(r.word);
            g_fills.erase(r.word);
        }
        uint16_t before = 0, after = 0;
        uint8_t b2 = 0, b2_after = 0;
        if (!cells::read(w, r.x(), r.y(), r.z(), &before, &b2)) {
            taken = false;
            if (again) continue;
            ++g_cells_missing;
            NXLOG_W(kTag, "apply: cell (%d,%d,%d) is not loaded here: the server's record (flags %u, %zu bytes) not applied", r.x(), r.y(), r.z(),
                    r.flags, r.bytes.size());
            continue;
        }
        // The record's +8 u16 block, +0xa u16 the anchored part (0: none), +0xc upper bits (pkp_world_cells.h).
        const bool has_rec = (r.flags & cells::kFlagRecord) != 0 && r.bytes.size() >= 0xe;
        const uint16_t sblock = has_rec ? static_cast<uint16_t>(r.bytes[8] | (r.bytes[9] << 8)) : 0;
        const uint16_t spart = has_rec ? static_cast<uint16_t>(r.bytes[0xa] | (r.bytes[0xb] << 8)) : 0;
        const uint8_t supper = has_rec ? static_cast<uint8_t>(r.bytes[0xc] & 0x1fu) : 0;
        const size_t act_off = (r.flags & cells::kFlagRecord) ? layout::kCellRecordSize : 0;
        const bool has_act = (r.flags & cells::kFlagActivation) != 0 && act_off + 3 <= r.bytes.size();
        const uint16_t act_part = has_act ? static_cast<uint16_t>(r.bytes[act_off] | (r.bytes[act_off + 1] << 8)) : 0;
        const int act_expected = has_act ? static_cast<int>(r.bytes[act_off + 2]) : -1;

        const uint16_t before_block = before & 0x7ffu;
        const uint8_t before_upper = static_cast<uint8_t>(before >> 11);
        const uint64_t rec_before = placing::part_at(g_base, r.x(), r.y(), r.z(), true);
        const uint16_t part_before = placing::part_id(rec_before);
        const int act_before = rec_before ? static_cast<int>(guest::rd<uint32_t>(rec_before + layout::kPartActivationWord) >> 31) : -1;

        trace::event(trace::client, "cell apply begin (%d,%d,%d)", r.x(), r.y(), r.z());
        uint8_t deferred = 0;
        const bool applied = cells::apply(c, g_base, r.word, r.flags, r.bytes, &after, &deferred);
        const bool read_back = cells::read(w, r.x(), r.y(), r.z(), &after, &b2_after);
        if (deferred) g_object_waits.erase(r.word);   // its object comes with the part
        else apply_object(c, r);
        trace::event(trace::client, "cell apply end (%d,%d,%d) applied=%u deferred=%u read=%u state=%04x/%02x->%04x/%02x",
                     r.x(), r.y(), r.z(), applied, deferred, read_back, before, b2, after, b2_after);

        const uint16_t after_block = after & 0x7ffu;
        const uint8_t after_upper = static_cast<uint8_t>(after >> 11);
        const uint64_t rec_after = placing::part_at(g_base, r.x(), r.y(), r.z(), true);
        const uint16_t part_after = placing::part_id(rec_after);
        const int act_after = rec_after ? static_cast<int>(guest::rd<uint32_t>(rec_after + layout::kPartActivationWord) >> 31) : -1;

        if (deferred && again) {
            taken = false;
            continue;
        }
        if (r.flags & cells::kFlagActivation) {
            trace::activity(trace::client, "activation (%d,%d,%d) part=%x->%x expected=%d active=%d applied=%u deferred=%u",
                            r.x(), r.y(), r.z(), has_act ? act_part : spart, part_after, act_expected, act_after, applied, deferred);
        }

        if (deferred != 0) {
            NXLOG_W(kTag, "apply: cell (%d,%d,%d) deferred=%u (flags %u, block 0x%x->0x%x expected 0x%x, upper 0x%x->0x%x expected 0x%x, part 0x%x->0x%x expected 0x%x): %s; kept and tried again",
                    r.x(), r.y(), r.z(), deferred, r.flags, before_block, after_block, sblock & 0x7ffu,
                    before_upper, after_upper, supper, part_before, part_after, spart, why_refused(c, r));
            g_refused[r.word] = {r, 0, 1};
            ++g_cells_done;
            continue;
        }
        if (has_rec && spart == 0 && (sblock & 0x7ffu) == L::kBlockOfPart && read_back && after_block == 0) {
            g_fills[r.word] = {r.revision, 0};
            ++fills;
            ++g_cells_done;
            continue;
        }

        const bool block_mismatch = has_rec && (!read_back || after_block != (sblock & 0x7ffu));
        const bool upper_mismatch = has_rec && (!read_back || after_upper != supper);
        const bool part_present_mismatch = has_rec && spart != 0 && (!rec_after || part_after != spart);
        const bool part_absent_mismatch = has_rec && spart == 0 && rec_after != 0;
        const bool act_mismatch = has_act && act_part != 0 && (!rec_after || part_after != act_part || act_after != act_expected);
        const bool any_mismatch = block_mismatch || upper_mismatch || part_present_mismatch || part_absent_mismatch || act_mismatch;

        if (applied && read_back && has_rec && !deferred && !any_mismatch && r.revision)
            g_cell_revisions[r.word] = r.revision;

        if (block_mismatch) {
            NXLOG_W(kTag, "apply: cell (%d,%d,%d) readback MISMATCH block: before=0x%x expected=0x%x after=0x%x (flags=%u deferred=%u)",
                    r.x(), r.y(), r.z(), before_block, sblock & 0x7ffu, after_block, r.flags, deferred);
        }
        if (upper_mismatch) {
            NXLOG_W(kTag, "apply: cell (%d,%d,%d) readback MISMATCH upper: before=0x%x expected=0x%x after=0x%x (flags=%u deferred=%u)",
                    r.x(), r.y(), r.z(), before_upper, supper, after_upper, r.flags, deferred);
        }
        if (part_present_mismatch) {
            NXLOG_W(kTag, "apply: cell (%d,%d,%d) readback MISMATCH part present: before=0x%x expected=0x%x after=0x%x (flags=%u deferred=%u)",
                    r.x(), r.y(), r.z(), part_before, spart, part_after, r.flags, deferred);
        }
        if (part_absent_mismatch) {
            NXLOG_W(kTag, "apply: cell (%d,%d,%d) readback MISMATCH part absent: before=0x%x expected=0x0 after=0x%x (flags=%u deferred=%u)",
                    r.x(), r.y(), r.z(), part_before, part_after, r.flags, deferred);
        }
        if (act_mismatch) {
            NXLOG_W(kTag, "apply: cell (%d,%d,%d) readback MISMATCH activation: before=part 0x%x active %d, expected=part 0x%x active %d, after=part 0x%x active %d (flags=%u deferred=%u)",
                    r.x(), r.y(), r.z(), part_before, act_before, act_part, act_expected, part_after, act_after, r.flags, deferred);
        }

        const bool same = after == before && b2 == b2_after && part_before == part_after && act_before == act_after;
        if (same) ++g_cells_same;
        else ++g_cells_done;
        if (same && !any_mismatch && deferred == 0 && g_cells_same > 64 && g_cells_same % 500) continue;   // a joiner's replay is mostly cells it already has
        NXLOG_I(kTag, "apply: cell (%d,%d,%d) 0x%04x b2 %02x, server block 0x%x part 0x%x (flags %u, deferred %u): now 0x%04x b2 %02x%s", r.x(), r.y(), r.z(),
                before, b2, sblock, spart, r.flags, deferred, after, b2_after,
                block_mismatch ? " (block DIFFERS from the server)" : "");
        if (before_block != 0 && after_block == 0)
            log_break_popin(static_cast<int16_t>(r.x()), static_cast<int16_t>(r.y()), static_cast<int16_t>(r.z()));
    }
    if (fills)
        NXLOG_I(kTag, "apply: %zu cells of %zu are filled by a part that stands elsewhere and is not here yet: waiting for it (%zu refused parts kept)",
                fills, rows.size(), g_refused.size());
    return taken;
}

void refused_frame(::Ctx* c) {
    for (auto it = g_refused.begin(); it != g_refused.end();) {
        Refused& f = it->second;
        const uint32_t n = f.frames++;
        const bool now = n < kRefusedOftenFrames ? n % 10 == 0 : n % 60 == 0;   // n 0: right after the rows it came with
        const bool taken = now && (++f.tries, apply_cells(c, {f.row}, true));
        if (n == kRefusedOftenFrames && !taken)
            NXLOG_W(kTag, "apply: cell (%d,%d,%d) still refused after %u tries: %s", f.row.x(), f.row.y(), f.row.z(), f.tries, why_refused(c, f.row));
        if (!taken && f.frames < kRefusedFrames) {
            ++it;
            continue;
        }
        if (taken)
            NXLOG_I(kTag, "apply: cell (%d,%d,%d) taken at try %u, %u frames after it was refused", f.row.x(), f.row.y(), f.row.z(), f.tries, n);
        else
            NXLOG_W(kTag, "apply: cell (%d,%d,%d) given up after %u tries: %s; it comes with the next area load", f.row.x(), f.row.y(), f.row.z(),
                    f.tries, why_refused(c, f.row));
        it = g_refused.erase(it);
    }
}

void fill_frame() {
    const uint64_t w = cells::world(g_base);
    size_t filled = 0, given_up = 0;
    uint32_t last = 0;
    for (auto it = g_fills.begin(); it != g_fills.end();) {
        const uint32_t word = it->first;
        const int x = static_cast<int>(word & 0xfff), y = static_cast<int>((word >> 12) & 0xff), z = static_cast<int>(word >> 20);
        uint16_t cell = 0;
        uint8_t b2 = 0;
        const bool ok = it->second.frames++ % 10 == 0 && cells::read(w, x, y, z, &cell, &b2) && (cell & 0x7ffu) == L::kBlockOfPart;
        if (!ok && it->second.frames < kFillFrames) {
            ++it;
            continue;
        }
        if (ok) {
            if (it->second.revision) g_cell_revisions[word] = it->second.revision;
            ++filled;
        } else {
            ++given_up;
            last = word;
        }
        it = g_fills.erase(it);
    }
    if (filled) NXLOG_I(kTag, "apply: %zu cells filled by their part (%zu still waiting)", filled, g_fills.size());
    if (given_up)
        NXLOG_W(kTag, "apply: %zu cells given up: no part came to fill them, the last (%u,%u,%u)", given_up, last & 0xfff, (last >> 12) & 0xff, last >> 20);
}

uint64_t adopt(uint16_t net, const proto::ItemLook& l) {
    const uint64_t at_slot = drops::entry_of(g_base, net);
    if (!at_slot) return 0;
    for (const auto& [n, e] : g_net_entry)
        if (e == at_slot) return 0;
    for (const drops::Ground& g : drops::list(g_base)) {
        if (g.entry != at_slot) continue;
        if ((g.item & 0x7fffffff) != (l.item & 0x7fffffff) || g.count != l.count) return 0;
        const float dx = g.pos[0] - l.pos[0], dy = g.pos[1] - l.pos[1], dz = g.pos[2] - l.pos[2];
        if (dx * dx + dy * dy + dz * dz > kAdoptUnits * kAdoptUnits) return 0;
        if (l.serial && L::kDropEntrySerial != 0) guest::wr<uint32_t>(at_slot + L::kDropEntrySerial, l.serial);
        return at_slot;
    }
    return 0;
}

// The server says where an item lies that this client already has: its own fall normally ended in the same place. False: not that item.
bool settle(::Ctx* c, uint16_t net, uint64_t entry, const proto::ItemLook& l) {
    drops::Ground g;
    if (l.live || !drops::read(g_base, net, &g) || g.entry != entry || g.item != (l.item & 0x7fffffff) || g.count != l.count || g.serial != l.serial) return false;
    const float dx = g.pos[0] - l.pos[0], dy = g.pos[1] - l.pos[1], dz = g.pos[2] - l.pos[2];
    const bool off = dx * dx + dy * dy + dz * dz > drops::kRestUnits * drops::kRestUnits;
    if (off) drops::move(c, g_base, entry, l.pos);
    NXLOG_I(kTag, "apply: ground item %u lies at %.0f %.0f %.0f on the server, at %.0f %.0f %.0f here: %s", net, l.pos[0], l.pos[1], l.pos[2], g.pos[0],
            g.pos[1], g.pos[2], off ? "moved to the server's place" : "kept");
    return true;
}

void apply_items(::Ctx* c, const std::vector<ItemIn>& in) {
    for (const ItemIn& i : in) {
        trace::event(trace::client, "item apply begin net=%u spawn=%u item=%x", i.net, i.spawn, i.spawn ? i.look.item : 0);
        auto it = g_net_entry.find(i.net);
        if (!i.spawn) {
            if (it == g_net_entry.end()) {
                trace::event(trace::client, "item absent net=%u", i.net);
                NXLOG_I(kTag, "apply: ground item %u despawn: this client has no entry for it", i.net);
                continue;
            }
            const int still = drops::net_of(g_base, it->second);
            if (drops::entry_of(g_base, i.net) == it->second) {
                const uint32_t flights = drops::flights(g_base);
                const bool taken = i.taker != drops::kNobody && drops::taken(c, g_base, i.net, i.taker);
                if (!taken) drops::remove(c, g_base, it->second);
                NXLOG_I(kTag, "apply: ground item %u removed (client entry 0x%llx, its slot %d, taker %u%s%s)", i.net,
                        static_cast<unsigned long long>(it->second), still, i.taker, taken ? ": handed to the game's own event" : "",
                        !taken ? "" : drops::flights(g_base) != flights ? ", it flies" : ", NO flight");
            } else {
                NXLOG_I(kTag, "apply: ground item %u already removed locally (entry 0x%llx)", i.net, static_cast<unsigned long long>(it->second));
            }
            trace::event(trace::client, "item removed net=%u", i.net);
            g_net_entry.erase(it);
            continue;
        }
        if (it != g_net_entry.end() && settle(c, i.net, it->second, i.look)) continue;
        if (it != g_net_entry.end()) {   // the slot holds another item now: the old one goes first
            if (drops::entry_of(g_base, i.net) == it->second) drops::remove(c, g_base, it->second);
            g_net_entry.erase(it);
        }
        uint64_t e = i.look.live ? 0 : adopt(i.net, i.look);
        const char* how = "adopted (exact slot + serial synced)";
        if (!e) {
            e = drops::spawn_at(c, g_base, i.net, i.look.item, i.look.count, i.look.pos, i.look.fling, i.look.serial);
            how = e ? "spawned at exact slot" : "NOT made (the game's spawn gave no entry)";
        }
        if (e) g_net_entry[i.net] = e;
        if (i.look.live)
            trace::activity(trace::client, "live drop net=%u serial=%u motion=(%.2f,%.2f,%.2f) %s", i.net, i.look.serial,
                            i.look.fling[0], i.look.fling[1], i.look.fling[2], how);
        trace::event(trace::client, "item apply end net=%u mapped=%u", i.net, e != 0);
        NXLOG_I(kTag, "apply: ground item %u (item 0x%x x%u serial=%u at %.0f %.0f %.0f) %s: client entry 0x%llx", i.net, i.look.item, i.look.count,
                i.look.serial, i.look.pos[0], i.look.pos[1], i.look.pos[2], how, static_cast<unsigned long long>(e));
    }
}

void prune_items(::Ctx* c) {
    size_t removed = 0;
    for (const drops::Ground& g : drops::list(g_base)) {
        const auto it = g_net_entry.find(g.net);
        if (it != g_net_entry.end() && it->second == g.entry) continue;
        drops::remove(c, g_base, g.entry);
        ++removed;
        NXLOG_I(kTag, "apply: ground item %u (item 0x%x x%u serial=%u at %.0f %.0f %.0f) not on the server at stream start: removed",
                g.net, g.item, g.count, g.serial, g.pos[0], g.pos[1], g.pos[2]);
    }
    if (removed) NXLOG_I(kTag, "apply: pruned %zu local ground item(s) absent from the server's initial list", removed);
}

void write_record(::Ctx* c, const proto::PlayerRecord& r, const char* why) {
    bag::Contents b;
    b.money = r.money;
    b.slots = r.bag;
    if (!bag::write(g_base, b)) {
        NXLOG_W(kTag, "apply: the bag record (%s) could not be written (%zu slots, save root %s)", why, r.bag.size(),
                guest::deref(g_base + L::kSaveRoot) ? "up" : "not up");
        return;
    }
    // While native visitor tunnel is active and plain 0x8d Bag is open (including with a drop confirm dialog above it),
    // do not clobber unsent local working-bag edits/drops in kBagOnline; close will reconcile via kind 0x1d or flush_deferred_bag.
    if (g_online_bag && (g_hold_online || screens::plain_bag_open(g_base))) {
        g_bag_online_deferred = true;
        NXLOG_I(kTag, "apply: bag record (%s): %d stacks, money %u; deferred online bag overwrite while the Bag is open or a box edit is on its way",
                why, bag::used(r.bag), r.money);
        return;
    }
    g_bag_online_deferred = false;
    bag::write_online(g_base, r.bag);
    guest::call(c, g_base + L::kItemBarRefresh, 0, 0, 0);
    const screens::Top top = screens::top(g_base, 0);
    if (top.kind == screens::Kind::Bag && top.screen) {
        guest::call(c, g_base + L::kContainerScreenRefresh, top.screen);
    }
    NXLOG_I(kTag, "apply: bag record written (%s): %d stacks, money %u; item bar refreshed%s", why, bag::used(r.bag), r.money,
            (top.kind == screens::Kind::Bag && top.screen) ? " + 0x8d grid refreshed" : "");
}

}  // namespace

uint32_t cell_revision(uint32_t word) {
    const auto it = g_cell_revisions.find(word);
    return it == g_cell_revisions.end() ? 0 : it->second;
}

void start(uint64_t base) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_base = base;
    g_stream_ready = false;
    NXLOG_I(kTag, "apply: up (server cells, ground items and this player's bag record are applied on the game thread)");
}

void stop() {
    std::lock_guard<std::mutex> lk(g_mu);
    NXLOG_I(kTag, "apply: stop: %llu cells applied, %llu already equal, %llu not loaded; %zu ground items mapped",
            static_cast<unsigned long long>(g_cells_done), static_cast<unsigned long long>(g_cells_same),
            static_cast<unsigned long long>(g_cells_missing), g_net_entry.size());
    g_events.clear();
    g_stream_ready = false;
    g_cell_revisions.clear();
    g_object_waits.clear();
    g_refused.clear();
    g_fills.clear();
    g_net_entry.clear();
    g_have_bag = false;
    g_record_applies = 0;
    g_break_popin_logs = 0;
    g_online_bag = false;
    g_bag_online_deferred = false;
    g_base = 0;
}

void on_cells(const proto::CellDelta& d, uint64_t wire_seq) {
    if (d.rows.empty()) return;
    Event ev;
    ev.wire_seq = wire_seq;
    ev.kind = Event::Kind::Cells;
    ev.cells = d.rows;
    std::lock_guard<std::mutex> lk(g_mu);
    g_events.push_back(std::move(ev));
}

void on_item_spawn(const proto::EntitySpawn& s, uint64_t wire_seq) {
    ItemIn i;
    i.spawn = true;
    i.net = s.key;
    trace::event(trace::client, "received item spawn net=%u", i.net);
    if (!proto::decode_look(s.look, &i.look)) {
        NXLOG_W(kTag, "apply: ground item %u spawn with a look of %zu bytes: dropped", s.key, s.look.size());
        return;
    }
    Event ev;
    ev.wire_seq = wire_seq;
    ev.kind = Event::Kind::Item;
    ev.item = std::move(i);
    std::lock_guard<std::mutex> lk(g_mu);
    g_events.push_back(std::move(ev));
}

void on_item_despawn(uint16_t net, uint8_t taker, uint64_t wire_seq) {
    ItemIn i;
    i.net = net;
    i.taker = taker;
    trace::event(trace::client, "received item despawn net=%u", net);
    Event ev;
    ev.wire_seq = wire_seq;
    ev.kind = Event::Kind::Item;
    ev.item = std::move(i);
    std::lock_guard<std::mutex> lk(g_mu);
    g_events.push_back(std::move(ev));
}

void on_stream_ready(uint64_t wire_seq) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_stream_ready) return;
    g_stream_ready = true;
    Event ev;
    ev.wire_seq = wire_seq;
    ev.kind = Event::Kind::PruneItems;
    g_events.push_back(std::move(ev));
}

void on_record(const proto::PlayerRecord& r, uint64_t wire_seq) {
    Event ev;
    ev.wire_seq = wire_seq;
    ev.kind = Event::Kind::Record;
    ev.record = r;
    std::lock_guard<std::mutex> lk(g_mu);
    g_events.push_back(std::move(ev));
}

void on_travel() {
    std::lock_guard<std::mutex> lk(g_mu);
    size_t dropped_cells = 0, dropped_items = 0;
    for (const Event& ev : g_events) {
        if (ev.kind == Event::Kind::Cells) dropped_cells += ev.cells.size();
        else if (ev.kind == Event::Kind::Item) ++dropped_items;
    }
    std::erase_if(g_events, [](const Event& ev) { return ev.kind != Event::Kind::Record; });
    NXLOG_I(kTag, "apply: area travel: %zu queued cells and %zu queued ground item changes of the old area dropped; ground item map cleared at "
                  "the stage change", dropped_cells, dropped_items);
    g_clear_items = true;
    g_stream_ready = false;
}

void handle_stage_down(bool stage_up) {
    if (!g_base) return;
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_clear_items && !stage_up) {   // the area load removed every ground item entry: the old area's map would name freed ones
        NXLOG_I(kTag, "apply: the stage is down: %zu ground item entries of the old area forgotten", g_net_entry.size());
        g_net_entry.clear();
        g_cell_revisions.clear();
        g_object_waits.clear();
        g_refused.clear();
        g_fills.clear();
        g_clear_items = false;
    }
}

uint64_t peek_wire_seq() {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_events.empty()) return 0;
    return g_events.front().wire_seq ? g_events.front().wire_seq : 1;
}

bool step_one(::Ctx* c, bool stage_up, bool logic_off) {
    if (!g_base || !stage_up || !logic_off) return false;
    Event ev;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_events.empty()) return false;
        ev = std::move(g_events.front());
        g_events.pop_front();
    }
    switch (ev.kind) {
        case Event::Kind::Cells:
            if (!ev.cells.empty()) apply_cells(c, ev.cells);
            break;
        case Event::Kind::Item: {
            std::vector<ItemIn> one{ev.item};
            apply_items(c, one);
            break;
        }
        case Event::Kind::PruneItems:
            prune_items(c);
            break;
        case Event::Kind::Record: {
            const proto::PlayerRecord& r = ev.record;
            if (r.bag.size() != proto::kBagSlots) {
                NXLOG_W(kTag, "apply: a bag record of %zu slots (not %zu): dropped", r.bag.size(), proto::kBagSlots);
            } else {
                g_server_bag.money = r.money;
                g_server_bag.slots = r.bag;
                g_server_version = r.version;
                g_have_bag = true;
                ++g_record_applies;
                write_record(c, r, "from the server");
            }
            break;
        }
    }
    return true;
}

void game_frame(::Ctx* c, bool stage_up, bool logic_off) {
    handle_stage_down(stage_up);
    while (step_one(c, stage_up, logic_off)) {}
}

bool cells_refused() { return !g_refused.empty(); }

void object_frame(::Ctx* c) {
    refused_frame(c);
    fill_frame();
    for (auto it = g_object_waits.begin(); it != g_object_waits.end();) {
        const uint32_t word = it->first;
        const bool ok = it->second.frames % 10 == 9 && cells::apply_object(c, g_base, word, it->second.state);
        if (!ok && ++it->second.frames < kObjectWaitFrames) {
            ++it;
            continue;
        }
        NXLOG_I(kTag, "apply: object state (%u,%u,%u) type 0x%x %s after %u frames", word & 0xfff, (word >> 12) & 0xff, word >> 20,
                it->second.state[0] | (it->second.state[1] << 8), ok ? "read by the object" : "given up: no such object came", it->second.frames);
        it = g_object_waits.erase(it);
    }
}

void set_online_bag(bool on) { g_online_bag = on; }

void hold_online_bag(bool on) { g_hold_online = on; }
bool online_bag_held() { return g_hold_online; }

std::vector<proto::BagSlot> take_edited_bag() { return std::exchange(g_edited_bag, {}); }

bool restore_online_bag(::Ctx* c, const char* why) {
    if (!g_base || !g_have_bag || g_server_bag.slots.size() != proto::kBagSlots) return false;
    std::vector<proto::BagSlot> live;
    const bool differs = bag::read_online(g_base, &live) && live != g_server_bag.slots;
    if (!bag::write_online(g_base, g_server_bag.slots)) return false;
    if (differs) g_edited_bag = std::move(live);
    g_bag_online_deferred = false;
    if (c) guest::call(c, g_base + L::kItemBarRefresh, 0, 0, 0, 0, 0, guest::scratch(c, 0x200));
    NXLOG_I(kTag, "apply: restored online bag (%s): %d stacks", why ? why : "restore", bag::used(g_server_bag.slots));
    return true;
}

bool has_deferred_bag() { return g_bag_online_deferred; }

uint64_t record_apply_count() { return g_record_applies; }

void flush_deferred_bag(::Ctx* c) {
    if (g_hold_online || !g_bag_online_deferred || !g_have_bag || !g_base || screens::plain_bag_open(g_base)) return;
    // Wait until any in-flight RequestResourceUse (such as kind 0x1d emitted on Bag 0x8d close) has been answered.
    const uint64_t world = guest::deref(g_base + L::kWorld);
    if (world && guest::ok(world + L::kWorldRequests, 4)) {
        const uint16_t q0 = guest::rd<uint16_t>(world + L::kWorldRequests);
        const uint16_t q1 = guest::rd<uint16_t>(world + L::kWorldRequests + 2);
        if (q0 != q1) return;
    }
    restore_online_bag(c, "deferred record after bag close");
}

int net_of(uint64_t client_entry) {
    for (const auto& [n, e] : g_net_entry)
        if (e == client_entry) return n;
    return -1;
}

bool server_bag(std::vector<proto::BagSlot>* out, uint32_t* version) {
    if (!g_have_bag) return false;
    *out = g_server_bag.slots;
    if (version) *version = g_server_version;
    return true;
}

bool server_money(uint32_t* out) {
    if (!g_have_bag) return false;
    *out = g_server_bag.money;
    return true;
}

}  // namespace nxrt::games::pkp::world::client::apply
