// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: request admission (pkp_world_tunnel_admission.h).
#include "world/server/pkp_world_tunnel_admission.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <unordered_map>

#include "core/pkp_guest.h"
#include "core/pkp_items.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/server/pkp_world_dirty.h"
#include "world/server/pkp_world_strength.h"
#include "world/shared/pkp_world_cells.h"
#include "world/shared/pkp_world_hits.h"
#include "world/shared/pkp_world_msg_policy.h"
#include "world/shared/pkp_world_placing.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_trace.h"

// Provided only by a server lift whose mover puts the object back when it could not add it at the destination. A lift without
// that cannot link, so a move can never lose the object.
extern "C" bool pkp_strength_place_lift();

namespace nxrt::games::pkp::world::server::admission {
namespace {

namespace L = layout;
using proto::kTag;

// The cells the current swing of each player already changed: one swing never applies to a cell twice.
struct CastGuard {
    uint64_t epoch = 0;
    uint32_t cast = 0;
    std::array<uint32_t, 256> cells{};
    std::array<uint8_t, 256> kinds{};   // per cell: a bit for each kind of request so far, for the log
    size_t count = 0;
};
std::array<CastGuard, players::kSlots> g_casts{};

constexpr uint16_t kPartIdMax = 4095;

// For the log: what became of the cells one Water Gun cast asked the server to wet. The line is written when the player's next cast
// asks, or when this one has been quiet for kWaterQuietNs.
struct WaterCast {
    uint64_t epoch = 0, last_ns = 0;
    uint32_t cast = 0, asked = 0, applied = 0;
    std::map<std::string, uint32_t> refused;   // by reason
};
std::array<WaterCast, players::kSlots> g_water{};
constexpr uint64_t kWaterQuietNs = 2'000'000'000ull;

void log_water(unsigned slot, WaterCast& w) {
    std::string reasons;
    for (const auto& [why, n] : w.refused) reasons += (reasons.empty() ? ": " : "; ") + why + " x" + std::to_string(n);
    NXLOG_I(kTag, "server tunnel: water cast slot=%u cast=%u ended: asked %u, applied %u, refused %u%s", slot, w.cast, w.asked, w.applied,
            w.asked - w.applied, reasons.c_str());
    w = {};
}

void count_water(unsigned slot, const proto::NativeTunnel& pkt, bool applied, const std::string& why) {
    if (slot >= g_water.size() || !pkt.cast_serial) return;
    WaterCast& w = g_water[slot];
    if (w.asked && (w.epoch != pkt.epoch || w.cast != pkt.cast_serial)) log_water(slot, w);
    w.epoch = pkt.epoch;
    w.cast = pkt.cast_serial;
    w.last_ns = qpc::now_ns();
    ++w.asked;
    if (applied) ++w.applied;
    else ++w.refused[why];
}

// A request that water makes: a block to be wet, an object water changes, or an object a swing puts out.
bool asks_water(const proto::NativeTunnel& pkt, uint64_t msg) {
    if (pkt.type_hash == L::kMsgHashReplaceParts) return guest::rd<uint8_t>(msg + L::kReplacePartsWater) == 1;
    if (pkt.type_hash == L::kMsgHashSyncPartsActivate) return pkt.cast_serial && !(guest::rd<uint8_t>(msg + L::kActivateDesired) & 1);
    return pkt.type_hash == L::kMsgHashChangeBlock && !pkt.liquid_origin && !hits::breaks_block(msg) &&
           (guest::rd<uint16_t>(msg + L::kChangeBlockDescriptor + L::kEditDescriptorFlags) & L::kTerrainEditWaterFlag);
}

// Harvest and use-up kinds whose receiver indexes the bag with a slot from the wire.
constexpr uint64_t kTakesBagSlot = 1ull << 0x0d | 1ull << 0x0e | 1ull << 0x17 | 1ull << 0x18 | 1ull << 0x1b | 1ull << 0x20 | 1ull << 0x21 | 1ull << 0x22;

bool refuse(std::string* why, const char* reason) {
    *why = reason;
    return false;
}

// One line per on/off message. A cell whose number grows while nobody touches it is a fault.
void log_activation(unsigned slot, const proto::NativeTunnel& pkt, const TerrainTarget& t, uint16_t part, bool active, const char* outcome) {
    static std::unordered_map<uint32_t, uint64_t> counts;
    const uint64_t n = ++counts[t.cell.word];
    if (n > 30 && n % 50) return;
    NXLOG_I(kTag, "server tunnel: activation slot=%u seq=%u cast=%u cell (%d,%d,%d) part=0x%x wanted=%d: part 0x%x->0x%x active %d->%d, revision sent=%u "
                  "held=%u: %s, number %llu for this cell",
            slot, pkt.seq, pkt.cast_serial, t.cell.x(), t.cell.y(), t.cell.z(), unsigned(t.requested_part), int(t.wanted), unsigned(t.part),
            unsigned(part), int(t.lit), int(active), pkt.target_revision, t.cell.revision, outcome, static_cast<unsigned long long>(n));
}

// The kind of a cell edit for the log of repeats: a block taken away and a block put there are two kinds.
unsigned edit_kind(uint32_t type, uint64_t msg) {
    return type == L::kMsgHashChangeBlock      ? (hits::breaks_block(msg) ? 0 : 1)
           : type == L::kMsgHashAddParts       ? 2
           : type == L::kMsgHashRemoveParts    ? 3
           : type == L::kMsgHashReplaceParts   ? 4
                                               : 5;
}

// How often one swing asks again for a cell, with the same kind of request or another one. Refused today; the counts decide whether the rule stays.
void log_repeat(unsigned slot, const proto::NativeTunnel& pkt, const TerrainTarget& t, unsigned kind, bool same) {
    static constexpr const char* kKinds[] = {"block away", "block put", "part put", "part away", "part change", "on or off"};
    static uint64_t counts[2] = {};
    const uint64_t n = ++counts[same];
    if (n > 100 && n % 25) return;
    NXLOG_I(kTag, "server tunnel: cell asked for again in one swing: %s, %s kind (same %llu, other %llu so far) slot=%u seq=%u cast=%u cell (%d,%d,%d) "
                  "holds block %u part 0x%x, revision sent=%u held=%u",
            kKinds[kind], same ? "same" : "another", static_cast<unsigned long long>(counts[1]), static_cast<unsigned long long>(counts[0]), slot,
            pkt.seq, pkt.cast_serial, t.cell.x(), t.cell.y(), t.cell.z(), unsigned(t.block & L::kBlockIdMax), unsigned(t.part), pkt.target_revision,
            t.cell.revision);
}

bool first_hit(unsigned slot, const proto::NativeTunnel& pkt, const TerrainTarget& t, unsigned kind) {
    const uint32_t cast = pkt.cast_serial, cell = t.cell.word;
    const uint64_t epoch = pkt.epoch;
    CastGuard& g = g_casts[slot];
    if (!cast) return true;
    if (g.epoch != epoch || g.cast != cast) g = {epoch, cast};
    const auto bit = static_cast<uint8_t>(1u << kind);
    for (size_t i = 0; i < g.count; ++i) {
        if (g.cells[i] != cell) continue;
        log_repeat(slot, pkt, t, kind, g.kinds[i] & bit);
        g.kinds[i] |= bit;
        return false;
    }
    if (g.count < g.cells.size()) {
        g.kinds[g.count] = bit;
        g.cells[g.count++] = cell;
    }
    return true;
}

}  // namespace

bool is_terrain(uint32_t type) {
    return type == L::kMsgHashSyncPartsActivate || type == L::kMsgHashAddParts || type == L::kMsgHashRemoveParts || type == L::kMsgHashReplaceParts ||
           type == L::kMsgHashChangeBlock;
}

bool TerrainTarget::observe(uint64_t base, uint32_t word) {
    cell.word = word;
    if (!cells::read(cells::world(base), cell.x(), cell.y(), cell.z(), &block, &before_flags)) return false;
    const auto record = placing::part_at(base, cell.x(), cell.y(), cell.z(), true);
    part = placing::part_id(record);
    lit = record && (guest::rd<uint32_t>(record + L::kPartActivationWord) >> 31);
    cell.revision = dirty::revision(word);
    loaded = true;
    return true;
}

uint8_t TerrainTarget::broken_by(uint64_t base, unsigned slot, const proto::NativeTunnel& pkt, uint64_t msg) const {
    const bool replace = pkt.type_hash == L::kMsgHashReplaceParts;
    if (!loaded || !part || !pkt.cast_serial || (!replace && pkt.type_hash != L::kMsgHashRemoveParts)) return 0;
    if (replace && guest::rd<uint8_t>(msg + L::kReplacePartsWater) == 1) return 0;
    if (placing::part_id(placing::part_at(base, cell.x(), cell.y(), cell.z(), true)) == part) return 0;
    if (!replace) return hits::move(guest::rd<uint8_t>(msg + L::kRemovePartsHit));
    // This message does not name the hit. Besides water only two moves send it. The player may have picked a third since, so that counts as Cut.
    const uint64_t actor = players::in_slot(base, slot);
    uint8_t move = 0;
    return actor && guest::read(actor + L::kPlayerAbility, move) && move == L::kBrickBreakAbility ? move : L::kCutAbility;
}

void TerrainTarget::finish(uint64_t base, unsigned slot, const proto::NativeTunnel& pkt, bool dispatched, uint32_t result,
                           const std::string& why) const {
    const bool activation = pkt.type_hash == L::kMsgHashSyncPartsActivate;
    if (!loaded) {
        if (by_water) count_water(slot, pkt, false, why.empty() ? std::string("target not loaded on the server") : why);
        if (activation) log_activation(slot, pkt, *this, 0, false, "not loaded");
        return;
    }
    uint16_t after = 0;
    uint8_t upper = 0;
    if (!cells::read(cells::world(base), cell.x(), cell.y(), cell.z(), &after, &upper)) {
        if (by_water) count_water(slot, pkt, false, "the cell cannot be read after the request");
        return;
    }
    const auto record = placing::part_at(base, cell.x(), cell.y(), cell.z(), true);
    const auto anchor = placing::part_id(record);
    const bool active = record && (guest::rd<uint32_t>(record + L::kPartActivationWord) >> 31);
    const bool changed = block != after || before_flags != upper || part != anchor || lit != active;
    const bool confirmed = pkt.type_hash == L::kMsgHashAddParts ? (!part && anchor && anchor == requested_part) :
                           activation ? anchor && anchor == requested_part && active == wanted :
                           changed;
    const bool correct = !dispatched || result || !confirmed;
    if (by_water)
        count_water(slot, pkt, !correct,
                    !dispatched ? why : result ? "the game's result " + std::to_string(result) : std::string("no change to the cell"));
    if (changed && dirty::revision(cell.word) == cell.revision) dirty::committed(cell.word);
    if (correct) dirty::correct(slot, pkt.epoch, cell.word);
    if (activation) log_activation(slot, pkt, *this, anchor, active, !dispatched ? "refused, corrected" : correct ? "NOT APPLIED, corrected" : lit == active ? "same" : "applied");
    trace::activity(static_cast<int>(slot),
                    "terrain seq=%u cast=%u cell=%08x dispatched=%d result=%u block=%x->%x part=%x->%x active=%d->%d revision=%u->%u corrected=%d",
                    pkt.seq, pkt.cast_serial, cell.word, dispatched, result, block, after, part, anchor, lit, active,
                    cell.revision, dirty::revision(cell.word), correct);
}

void flush_water_casts() {
    const uint64_t now = qpc::now_ns();
    for (unsigned slot = 0; slot < g_water.size(); ++slot)
        if (WaterCast& w = g_water[slot]; w.asked && now - w.last_ns >= kWaterQuietNs) log_water(slot, w);
}

void reset_casts(unsigned slot, uint64_t epoch) {
    if (slot < g_casts.size()) g_casts[slot] = {epoch};
}

// One check for every request that edits a cell, whatever made it: an ability, one unlocked later, a liquid, or the object itself. The game's
// own receiver decides whether the edit is possible, what it drops and what else happens.
bool terrain(uint64_t base, unsigned slot, const proto::NativeTunnel& pkt, uint64_t msg, bool again, TerrainTarget* target,
             std::string* why) {
    const bool remove = pkt.type_hash == L::kMsgHashRemoveParts;
    const bool activation = pkt.type_hash == L::kMsgHashSyncPartsActivate;
    const bool add = pkt.type_hash == L::kMsgHashAddParts;
    const bool replace = pkt.type_hash == L::kMsgHashReplaceParts;
    uint32_t cell = 0;
    if (add) {
        if (!net_codec::add_parts_cell(msg, &cell)) return refuse(why, "invalid part coordinates");
        target->requested_part = guest::rd<uint16_t>(msg + L::kAddPartsRecord);
    } else {
        cell = guest::rd<uint32_t>(msg + (activation ? L::kActivateCell : replace ? L::kReplacePartsCell : remove ? L::kRemovePartsCell : L::kChangeBlockCell));
    }
    if (activation) {
        target->requested_part = guest::rd<uint16_t>(msg + L::kActivatePart);
        target->wanted = guest::rd<uint8_t>(msg + L::kActivateDesired) & 1;
    }
    target->by_water = asks_water(pkt, msg);
    if (!target->observe(base, cell)) return refuse(why, "target not loaded on the server");
    const uint64_t actor = players::in_slot(base, slot);
    if (!actor || !guest::ok(actor + L::kPlayerActorId, 2)) return refuse(why, "acting player not in the world");

    // One swing changes a cell once. Not for a request asked again: its first try already counted.
    const unsigned kind = edit_kind(pkt.type_hash, msg);
    if (!again && !first_hit(slot, pkt, *target, kind)) return refuse(why, "duplicate cell in one swing");

    const bool changed_since = pkt.target_revision != target->cell.revision;
    if (activation) {
        // A wanted state, not a toggle. A late one that asks for the state the object already has is let through, or a second quick
        // hit on a drum would be lost; a late one that would undo someone else's change is not.
        if (!target->part || target->part != target->requested_part) return refuse(why, "another object, or none, stands there now");
        return !changed_since || target->wanted == target->lit || refuse(why, "late: the object changed since the sender saw it");
    }
    if (add || remove) {
        // The strength of a hit is in the message, not in the server's copy of the player: a meal is known only to the player's own game.
        static uint64_t removals = 0;
        if (remove && (++removals <= 200 || removals % 25 == 0))
            NXLOG_I(kTag, "server tunnel: part removal %llu slot=%u seq=%u cast=%u cell (%d,%d,%d) part=0x%x here 0x%x hit=%u mode=%08x flags=%x member=%08x",
                    static_cast<unsigned long long>(removals), slot, pkt.seq, pkt.cast_serial, target->cell.x(), target->cell.y(), target->cell.z(),
                    unsigned(guest::rd<uint16_t>(msg + L::kRemovePartsPart)), unsigned(target->part), unsigned(guest::rd<uint8_t>(msg + L::kRemovePartsHit)),
                    guest::rd<uint32_t>(msg + L::kRemovePartsMode), guest::rd<uint32_t>(msg + L::kRemovePartsFlags),
                    guest::rd<uint32_t>(msg + L::kRemovePartsMember));
        // The receiver looks the part up in the game's tables without checking its number.
        if (add && (!target->requested_part || target->requested_part > kPartIdMax)) return refuse(why, "part number out of range");
        return !changed_since || refuse(why, "the cell changed since the sender saw it");
    }
    if (replace) {
        // A part that turns into another one, or gives something and stays. The receiver compares the old part itself and asks whether the hit
        // counts, so a late one needs no refusal here. It looks the new part up without checking its number; none is a valid answer.
        const uint16_t old = guest::rd<uint16_t>(msg + L::kReplacePartsOld), becomes = guest::rd<uint16_t>(msg + L::kReplacePartsNew);
        if (becomes > kPartIdMax) return refuse(why, "part number out of range");
        NXLOG_I(kTag, "server tunnel: part change slot=%u seq=%u cast=%u cell (%d,%d,%d) %u->%u gives=%u, part here %u", slot, pkt.seq, pkt.cast_serial,
                target->cell.x(), target->cell.y(), target->cell.z(), unsigned(old), unsigned(becomes),
                unsigned(guest::rd<uint16_t>(msg + L::kReplacePartsDrop)), unsigned(target->part));
        return true;
    }

    const uint64_t desc = msg + L::kChangeBlockDescriptor;
    const uint16_t desired = guest::rd<uint16_t>(msg + L::kChangeBlockDesired), old = guest::rd<uint16_t>(msg + L::kChangeBlockOld);
    const float delay = guest::rd<float>(desc);
    // A break may come with an older revision, or the second of two quick hits would be lost: the receiver compares the old block itself.
    const bool is_break = hits::breaks_block(msg) && !pkt.liquid_origin;
    if (changed_since && !is_break) return refuse(why, "the cell changed since the sender saw it");
    // The receiver does not compare the old block when the new one is water, and would pour it over what someone else just built.
    if (old != (target->block & L::kBlockIdMax)) return refuse(why, "another block stands there now");
    // The receiver indexes the game's tables with the new block, and its timers take the delay as it is.
    if (desired > L::kBlockIdMax || !std::isfinite(delay)) return refuse(why, "block number or delay out of range");
    // Whose change it is: the number the sender's game wrote is its own, not this player's here.
    if (desired && !is_break) guest::wr<uint16_t>(desc + L::kEditDescriptorActor, guest::rd<uint16_t>(actor + L::kPlayerActorId));

    static uint64_t changes = 0;
    if (const uint64_t n = ++changes; n <= 200 || n % 25 == 0)
        NXLOG_I(kTag, "server tunnel: block change %llu slot=%u seq=%u cast=%u liquid=%u cell (%d,%d,%d) %u->%u part=0x%x delay=%.2f flags=%x revision=%u",
                static_cast<unsigned long long>(n), slot, pkt.seq, pkt.cast_serial, unsigned(pkt.liquid_origin), target->cell.x(), target->cell.y(),
                target->cell.z(), unsigned(old), unsigned(desired), unsigned(target->part), static_cast<double>(delay),
                unsigned(guest::rd<uint16_t>(desc + L::kEditDescriptorFlags)), target->cell.revision);
    return true;
}

std::optional<uint32_t> water(::Ctx* c, uint64_t base, unsigned slot, const proto::NativeTunnel& pkt, uint64_t msg, const TerrainTarget& target) {
    if (!L::kTerrainEdit) return std::nullopt;
    const bool own_cell = pkt.type_hash == L::kMsgHashReplaceParts;
    uint64_t desc = 0;   // the change of an object takes none
    if (own_cell) {
        if (guest::rd<uint8_t>(msg + L::kReplacePartsWater) != 1) return std::nullopt;
        const uint16_t old_part = guest::rd<uint16_t>(msg + L::kReplacePartsOld);
        if (!target.part || target.part != old_part) {
            NXLOG_I(kTag, "server tunnel: water ReplaceParts refused slot=%u seq=%u cast=%u cell (%d,%d,%d): target part=0x%x msg old=0x%x",
                    slot, pkt.seq, pkt.cast_serial, target.cell.x(), target.cell.y(), target.cell.z(), unsigned(target.part), unsigned(old_part));
            return std::nullopt;
        }
    } else {
        if (pkt.type_hash != L::kMsgHashChangeBlock || pkt.liquid_origin) return std::nullopt;
        desc = msg + L::kChangeBlockDescriptor;
        // A break carries the same flag, under water with a new block too.
        if (hits::breaks_block(msg) || !(guest::rd<uint16_t>(desc + L::kEditDescriptorFlags) & L::kTerrainEditWaterFlag))
            return std::nullopt;
    }
    const int x = target.cell.x(), y = target.cell.y(), z = target.cell.z();
    const auto above = [&] { return placing::part_id(placing::part_at(base, x, own_cell ? y : y + 1, z, false)); };
    const uint8_t operation = L::kTerrainEditWater;
    const int16_t cell[3] = {static_cast<int16_t>(x), static_cast<int16_t>(y), static_cast<int16_t>(z)};
    const uint16_t before = above();
    const bool done = guest::call(c, base + L::kTerrainEdit, cells::world(base), reinterpret_cast<uint64_t>(&operation), reinterpret_cast<uint64_t>(cell),
                                  desc, 0, guest::scratch(c, 0x400)) & 1;
    const uint16_t after = above();
    static uint64_t edits = 0;
    if (const uint64_t n = ++edits; n <= 200 || before != after || n % 25 == 0)
        NXLOG_I(kTag, "server tunnel: water %llu slot=%u seq=%u cast=%u cell (%d,%d,%d): the game %s, object %s 0x%x->0x%x%s",
                static_cast<unsigned long long>(n), slot, pkt.seq, pkt.cast_serial, x, y, z, done ? "did it" : "left it to the receiver",
                own_cell ? "there" : "above", unsigned(before), unsigned(after), before != after ? " (changed)" : "");
    // It says no before it writes anything, so the receiver still gives its own answer, "not ready here" included.
    return done ? std::optional<uint32_t>(0) : std::nullopt;
}

bool strength(::Ctx* c, uint64_t base, unsigned slot, const proto::NativeTunnel& pkt, const net_codec::StrengthPickup& req) {
    strength::GrantRef grant;
    const bool granted = strength::grant_of(slot, &grant);
    const auto world = cells::world(base);
    const auto actor = players::in_slot(base, slot);
    auto refuse = [&](const char* why) {
        NXLOG_I(kTag, "server tunnel: Strength op=%u slot=%u seq=%u refused: %s", req.mode, slot, pkt.seq, why);
        return false;
    };
    if (!msg_policy::open(L::kStrengthRequest, req.mode)) return refuse(msg_policy::why_closed(L::kStrengthRequest, req.mode).c_str());
    if (!world || !actor || !req.part) return refuse("no world, actor or part");
    if (req.mode >= 3) {
        // The game's receiver decides whether the held object fits at the destination and moves it. A refusal here replies failure
        // without touching anything.
        if (!pkp_strength_place_lift()) return refuse("mover without the put-back");
        const char* why = nullptr;
        return strength::move_permitted(c, base, slot, pkt.epoch, req.anchor, req.part, pkt.target_revision, &why) ||
               refuse(why);
    }
    const int owner = strength::carry_owner(c, base, world, req.anchor, req.part);
    if (req.mode == 2) {
        // A visitor can walk away from the original target while carrying it.
        if (!granted || grant.world != world || grant.actor != actor || grant.anchor != req.anchor || grant.part != req.part)
            return refuse("cancel does not match the original grant");
        return owner == int(slot) || refuse("cancel owner mismatch");
    }
    TerrainTarget source, hit;
    if (granted) return refuse("this seat already holds a grant");
    if (owner != 0xff) return refuse("target already owned or unreadable");
    if (!source.observe(base, req.anchor) || !hit.observe(base, req.echo))
        return refuse("anchor or hit not loaded");
    if (source.part != req.part) return refuse("anchor part changed");
    if (source.cell.revision == UINT32_MAX || source.cell.revision != pkt.target_revision)
        return refuse("stale source revision");
    const auto record = placing::part_at(base, source.cell.x(), source.cell.y(), source.cell.z(), true);
    if (!record || record != placing::part_at(base, hit.cell.x(), hit.cell.y(), hit.cell.z(), false))
        return refuse("clicked cell and anchor differ");
    return true;
}

// The game's receiver indexes the bag with the slot unchecked and takes one item off it whatever stands there. A request sent
// before the player's bag caught up would otherwise turn an empty slot into a full stack.
static bool in_bag(const bag::Contents* bag, uint64_t body, uint64_t item_off, const char* what, std::string* why) {
    const uint8_t bar_slot = guest::rd<uint8_t>(body + L::kResUseBarSlotBodyOff);
    const uint32_t item_id = guest::rd<uint32_t>(body + item_off) & items::kIdMask;
    char buf[160];
    if (!bag || bar_slot >= proto::kBagSlots) {
        std::snprintf(buf, sizeof buf, "%s bag slot out of bounds or bag unavailable", what);
    } else if (item_id < 1u || item_id > L::kItemIdMax) {
        std::snprintf(buf, sizeof buf, "%s item id out of range", what);
    } else {
        const proto::BagSlot held = bag->slots[bar_slot];
        if ((held.item & items::kIdMask) == item_id && held.count != 0) return true;
        std::snprintf(buf, sizeof buf, "%s bag slot %u differs (asked for item 0x%x, the server has 0x%x x%u)", what, unsigned(bar_slot), item_id,
                      held.item & items::kIdMask, unsigned(held.count));
    }
    *why = buf;
    return false;
}

bool item(uint64_t base, unsigned slot, const proto::NativeTunnel& pkt, uint64_t msg, const bag::Contents* bag, std::string* why) {
    const net_codec::ItemFields at_field = net_codec::item_fields(pkt.type_hash);
    const uint16_t kind = guest::rd<uint16_t>(msg + at_field.kind);
    const uint16_t req_seq = guest::rd<uint16_t>(msg + at_field.seq);
    const uint64_t body = msg + at_field.body;
    if (kind == L::kResUsePlace) {
        if (!in_bag(bag, body, L::kResUseItemBodyOff, "place", why)) return false;
    } else if (kind == L::kResUsePaint) {
        const uint32_t item = guest::rd<uint32_t>(body + L::kResUseItem2BodyOff);
        NXLOG_I(kTag, "paint: slot %u at cell %08x, item %u from bag place %u, colour %u (seq=%u)", slot, guest::rd<uint32_t>(body + L::kResUseCellBodyOff),
                item & items::kIdMask, unsigned(guest::rd<uint8_t>(body + L::kResUseBarSlotBodyOff)), item >> L::kResUsePaintColourShift, pkt.seq);
        if (!in_bag(bag, body, L::kResUseItem2BodyOff, "paint", why)) return false;
    } else if (kind == L::kResUseHoney) {
        NXLOG_I(kTag, "honey: slot %u at habitat %u, building %u, item %u from bag place %u (seq=%u)", slot,
                guest::rd<uint32_t>(body + L::kResUseHoneyHabitatBodyOff), guest::rd<uint32_t>(body + L::kResUseHoneyBuildingBodyOff),
                guest::rd<uint32_t>(body + L::kResUseItem2BodyOff) & items::kIdMask, unsigned(guest::rd<uint8_t>(body + L::kResUseBarSlotBodyOff)), pkt.seq);
        // The game's receiver calls the creatures home first and looks into the bag after that.
        if (!in_bag(bag, body, L::kResUseItem2BodyOff, "honey", why)) return false;
    } else if (kind == L::kResUseBagSync) {
        if (!bag) return refuse(why, "bag sync without a server bag");
        float pos[3] = {};
        std::memcpy(pos, reinterpret_cast<const void*>(body + L::kResUseDropPosBodyOff), sizeof pos);
        if (!std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2])) return refuse(why, "bag sync drop position is not a number");
    } else if (kind == L::kResUseWorldItem) {
        const uint32_t row = guest::rd<uint32_t>(body + L::kResUseWorldItemRowBodyOff), flags = guest::rd<uint32_t>(body + L::kResUseWorldItemFlagsBodyOff);
        NXLOG_I(kTag, "%s: slot %u asks for row %u, item 0x%x, flags 0x%x (seq=%u)", flags & L::kResUseWorldItemInList ? "fruit" : "covers", slot, row, guest::rd<uint32_t>(body + L::kResUseItemBodyOff), flags,
                pkt.seq);
        if (!bag) return refuse(why, "pick-up without a server bag");   // it would go and the item be lost
        // Another player was faster, and the sender's game had cleared the row when it wrote the request. The game's receiver compares the row
        // only when an item is named. Otherwise it takes out the row it is told, here another one.
        const uint32_t item_id = guest::rd<uint32_t>(body + L::kResUseItemBodyOff) & items::kIdMask;
        if (!(flags & L::kResUseWorldItemInList) &&
            (item_id < 1u || item_id > L::kItemIdMax || !guest::rd<uint16_t>(body + L::kResUseCountBodyOff)))
            return refuse(why, "the rug or poster was gone before the request was written");
    } else if (kind == L::kResUsePullUp) {
        NXLOG_I(kTag, "pull up: slot %u at cell %08x, item %u x%u (seq=%u)", slot, guest::rd<uint32_t>(body + L::kResUseCellBodyOff),
                guest::rd<uint32_t>(body + L::kResUseItemBodyOff) & items::kIdMask, unsigned(guest::rd<uint16_t>(body + L::kResUseCountBodyOff)), pkt.seq);
        if (!bag) return refuse(why, "pull up without a server bag");   // the plant would go and the item be lost
    } else if (kind == L::kResUseBall) {
        NXLOG_I(kTag, "item ball: slot %u opens type %u at cell %08x: item %u x%u, item %u x%u (seq=%u)", slot,
                unsigned(guest::rd<uint16_t>(body + L::kResUseObjectTypeBodyOff)), guest::rd<uint32_t>(body + L::kResUseCellBodyOff),
                guest::rd<uint32_t>(body + L::kResUseItemBodyOff) & items::kIdMask, unsigned(guest::rd<uint16_t>(body + L::kResUseCountBodyOff)),
                guest::rd<uint32_t>(body + L::kResUseItem2BodyOff) & items::kIdMask, unsigned(guest::rd<uint16_t>(body + L::kResUseCount2BodyOff)), pkt.seq);
        if (!bag) return refuse(why, "item ball without a server bag");   // the ball would go and the item be lost
    } else if (kind == L::kResUsePrinter || kind == L::kResUseMusic) {
        const uint8_t bar_slot = guest::rd<uint8_t>(body + L::kResUseBarSlotBodyOff);
        const bool disc_in = kind == L::kResUseMusic && guest::rd<uint32_t>(body + L::kResUseWorldItemFlagsBodyOff) & L::kResUseDiscIn;
        NXLOG_I(kTag, "%s: slot %u at cell %08x: item %u x%u, %s %u x%u, bag place %u (seq=%u)", kind == L::kResUsePrinter ? "printer" : "music player",
                slot, guest::rd<uint32_t>(body + L::kResUseCellBodyOff), guest::rd<uint32_t>(body + L::kResUseItemBodyOff) & items::kIdMask,
                unsigned(guest::rd<uint16_t>(body + L::kResUseCountBodyOff)), kind == L::kResUsePrinter ? "material" : disc_in ? "puts in" : "puts nothing in",
                guest::rd<uint32_t>(body + L::kResUseItem2BodyOff) & items::kIdMask, unsigned(guest::rd<uint16_t>(body + L::kResUseCount2BodyOff)),
                unsigned(bar_slot), pkt.seq);
        // The game's receiver tries the bag and the object before it changes either.
        if (!bag) return refuse(why, "printer or music player without a server bag");
        if (disc_in && bar_slot >= proto::kBagSlots) return refuse(why, "bag slot out of bounds");
    } else if (kind == L::kResUseWallpaper) {
        NXLOG_I(kTag, "wallpaper: slot %u at cell %08x puts up item %u from bag place %u, surfaces %02x (seq=%u)", slot,
                guest::rd<uint32_t>(body + L::kResUseCellBodyOff), guest::rd<uint32_t>(body + L::kResUseItem2BodyOff) & items::kIdMask,
                unsigned(guest::rd<uint8_t>(body + L::kResUseBarSlotBodyOff)), unsigned(guest::rd<uint16_t>(body + L::kResUseCount2BodyOff)), pkt.seq);
        // The game's receiver tries the bag for the new paper and for those that come back before it changes anything.
        if (!bag) return refuse(why, "wallpaper without a server bag");
        if (guest::rd<uint8_t>(body + L::kResUseBarSlotBodyOff) >= proto::kBagSlots) return refuse(why, "bag slot out of bounds");
    } else if (L::is_furniture(kind)) {
        const uint8_t bar_slot = guest::rd<uint8_t>(body + L::kResUseBarSlotBodyOff);
        NXLOG_I(kTag, "furniture: slot %u, kind 0x%x at cell %08x (type 0x%x): expects item %u x%u, puts item %u x%u from bag place %u, flags 0x%x (seq=%u)",
                slot, unsigned(kind), guest::rd<uint32_t>(body + L::kResUseCellBodyOff), unsigned(guest::rd<uint16_t>(body + L::kResUseObjectTypeBodyOff)),
                guest::rd<uint32_t>(body + L::kResUseItemBodyOff) & items::kIdMask, unsigned(guest::rd<uint16_t>(body + L::kResUseCountBodyOff)),
                guest::rd<uint32_t>(body + L::kResUseItem2BodyOff) & items::kIdMask, unsigned(guest::rd<uint16_t>(body + L::kResUseCount2BodyOff)),
                unsigned(bar_slot), guest::rd<uint32_t>(body + L::kResUseWorldItemFlagsBodyOff), pkt.seq);
        // The game's receiver tries the bag and the object before it changes either.
        if (!bag) return refuse(why, "furniture without a server bag");
        if (kind == L::kResUseStandPut && bar_slot >= proto::kBagSlots && bar_slot != 0xff) return refuse(why, "bag slot out of bounds");
    } else if (net_codec::settles_bag(kind) && !bag) {
        return refuse(why, "box edit, trade or event items without a server bag");   // the game's check would compare it with a stale copy
    } else if (kind == L::kResUseStandTrade) {
        NXLOG_I(kTag, "trade: slot %u asks creature %04x for ware %08x (seq=%u)", slot, guest::rd<uint16_t>(body + L::kResUseTradeActorBodyOff),
                guest::rd<uint32_t>(body + L::kResUseTradeWareBodyOff), pkt.seq);
    } else if (kind == L::kResUseTalkEnd) {
        std::string got;
        for (uint32_t i = 0; i < L::kTalkEndLists; ++i) {
            const uint32_t item = guest::rd<uint32_t>(body + L::kTalkEndGot + i * 4) & items::kIdMask;
            if (item) got += " " + std::to_string(item) + " x" + std::to_string(guest::rd<uint8_t>(body + L::kTalkEndGotCounts + i));
        }
        const uint16_t creature = guest::rd<uint16_t>(body + L::kTalkEndEntry + L::kTalkEndEntryActor);
        NXLOG_I(kTag, "event items: slot %u ended an event of kind %u, creature %04x, and got%s (seq=%u)", slot,
                unsigned(guest::rd<uint8_t>(body + L::kTalkEndKind)), creature, got.empty() ? " nothing" : got.c_str(), pkt.seq);
        // The server runs every talk with a creature itself and has settled what came of it. The game's receiver would also go on to the
        // creature after a refusal, so such a request must not reach it.
        if (L::names_actor(creature)) return refuse(why, "the server runs the talks with creatures");
    } else if (kTakesBagSlot >> kind & 1) {
        const uint8_t bar_slot = guest::rd<uint8_t>(body + L::kResUseBarSlotBodyOff);
        if (bar_slot >= proto::kBagSlots && bar_slot != 0xff) return refuse(why, "bag slot out of bounds");
    }
    // The host's request counter follows the player's when an earlier request timed out. The transport already refused repeats.
    const uint64_t world = guest::deref(base + L::kWorld);
    if (!world || !guest::ok(world + L::kWorldRequests, 10)) return true;
    const uint64_t at = world + L::kWorldRequests + uint64_t{slot} * 2;
    const uint16_t host_q = guest::rd<uint16_t>(at);
    if (req_seq == static_cast<uint16_t>(host_q + 1)) return true;
    guest::wr<uint16_t>(at, static_cast<uint16_t>(req_seq - 1));
    NXLOG_W(kTag, "server tunnel: realigned the item request counter of slot %u from %u for seq=%u (req_seq=%u)", slot, unsigned(host_q), pkt.seq,
            unsigned(req_seq));
    return true;
}

}  // namespace nxrt::games::pkp::world::server::admission
