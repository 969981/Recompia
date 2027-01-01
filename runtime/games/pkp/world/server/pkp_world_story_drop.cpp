// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the story's materials drop (pkp_world_story_drop.h).
#include "world/server/pkp_world_story_drop.h"

#include <string>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_tables.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_story_players.h"
#include "world/shared/pkp_world_container.h"

namespace nxrt::games::pkp::world::server::story_drop {
namespace {

namespace L = layout;
using proto::kTag;

uint64_t g_base = 0;
bool g_confirmed = false;   // the game's close runs for a player who confirmed

int on_confirmed(::Ctx* c, uint64_t, void*) {
    if (g_confirmed) c->x[0] = 1;   // the server has no screen to ask
    return 0;
}

// One step wants a photo. The player picks it from the album, which is the player's own, and the player's game lets nobody confirm without.
int on_photo_picked(::Ctx* c, uint64_t, void*) {
    if (!g_confirmed) return 0;
    c->x[0] = 1;
    NXLOG_I(kTag, "story drop: the step wants a photo; the player's game looked at it");
    return 1;
}

bool drop_slice(::Ctx* c, uint64_t g, container::Slice* out) {
    const uint64_t sp = guest::scratch(c, 0x400), id = sp + 0x200;
    guest::wr<uint16_t>(id, 0);
    guest::call_n<6>(c, g_base + L::kContainerIdAt,
                     {L::kDropType, guest::rd<uint16_t>(g + L::kGimmickKey), guest::rd<uint16_t>(g + L::kGimmickKey + 2),
                      guest::rd<uint16_t>(g + L::kGimmickKey + 4), id + 8, id}, sp);
    return container::world_slice(c, g_base, L::kDropType, guest::rd<uint16_t>(id), false, out);
}

std::string materials(::Ctx* c, uint64_t g) {
    container::Slice slice;
    if (!drop_slice(c, g, &slice)) return " unknown";
    std::string s;
    for (const proto::BagSlot& b : container::read(slice))
        if (b.count) s += " " + std::to_string(b.item & 0x1fff) + " x" + std::to_string(b.count);
    return s.empty() ? " none" : s;
}

uint64_t object_at(::Ctx* c, uint32_t cell) {
    const uint64_t sp = guest::scratch(c, 0x400), objects = guest::deref(g_base + L::kPlacedObjects);
    const uint64_t g = objects ? guest::call(c, g_base + L::kPlacedObjectAt, objects, cell & 0xfffu, (cell >> 12) & 0xffu, cell >> 20, 0, sp) : 0;
    return guest::ok(g, L::kDropTimer + 4) && guest::rd<uint64_t>(g) == g_base + L::kDropClass ? g : 0;
}

// Empties a slot that holds a material of another step. The game's own close empties all three slots when a step is done; something
// left behind blocks every step that wants three materials, as nothing can be taken out again (#1638). Only an item the game's table
// names as a material of a category this step does not ask for goes: an unknown item, or a table that cannot be read, stays.
void clear_stale(::Ctx* c, uint64_t g, unsigned slot, const char* when) {
    const unsigned step = guest::rd<uint8_t>(g + L::kDropStage);
    if (!step) return;
    const uint64_t stage_row = tables::row(c, g_base, L::kDropStagesTable, step);
    const uint64_t stage_data = stage_row && guest::ok(stage_row + 8, 8) ? guest::rd<uint64_t>(stage_row + 8) : 0;
    if (!guest::ok(stage_data, 11)) return;
    uint32_t cats = 0;
    for (int k = 0; k < 3; ++k) {
        const uint8_t cat = guest::rd<uint8_t>(stage_data + 8 + k);
        if (cat >= 1 && cat <= 31) cats |= 1u << cat;
    }
    container::Slice slice;
    if (!drop_slice(c, g, &slice)) return;
    std::vector<proto::BagSlot> slots = container::read(slice);
    bool changed = false;
    for (size_t i = 0; i < slots.size(); ++i) {
        const uint32_t item_id = slots[i].item & 0x1fffu;
        if (!slots[i].count || !item_id) continue;
        bool known = false, needed = false;
        for (uint32_t r = 0; r < 101 && !needed; ++r) {
            const uint64_t item_row = tables::row(c, g_base, L::kDropItemsTable, r);
            const uint64_t item_data = item_row && guest::ok(item_row + 8, 8) ? guest::rd<uint64_t>(item_row + 8) : 0;
            if (!guest::ok(item_data, 3)) continue;
            const uint8_t cat = guest::rd<uint8_t>(item_data + 2);
            if (cat < 1 || cat > 31 || guest::rd<uint16_t>(item_data) != item_id) continue;
            known = true;
            needed = ((cats >> cat) & 1u) != 0;
        }
        if (!known || needed) continue;
        NXLOG_W(kTag, "story drop: cleared stale slot %zu (item %u x%u) not needed by step %u (slot %u, %s)", i, item_id,
                unsigned(slots[i].count), step, slot, when);
        slots[i].item &= 0x80000000u;
        slots[i].count = 0;
        changed = true;
    }
    if (changed) container::write(slice, slots);
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    g_confirmed = false;
    if (!L::kDropClose) return;
    hooks.add_mid(base + L::kDropConfirmed, &on_confirmed);
    hooks.add_entry(base + L::kDropTest, &on_photo_picked);
}

void stop() { g_base = 0; }

void granted(::Ctx* c, unsigned slot, uint32_t cell) {
    if (!g_base || !L::kDropClose) return;
    const uint64_t g = object_at(c, cell);
    if (!g) return;
    clear_stale(c, g, slot, "granted");
}

void box_closed(::Ctx* c, unsigned slot, uint64_t body) {
    if (!g_base || !L::kDropClose || guest::rd<uint16_t>(body + L::kResUseObjectTypeBodyOff) != L::kDropKind) return;
    const uint32_t cell = guest::rd<uint32_t>(body + L::kResUseCellBodyOff);
    const bool confirmed = guest::rd<uint8_t>(body + L::kResUseBoxStateBodyOff) != 0;
    const uint64_t sp = guest::scratch(c, 0x400), g = object_at(c, cell);
    if (!g) {
        NXLOG_W(kTag, "story drop: slot %u closed the one at %08x, but it is not here: the materials stay in it, the step stays", slot, cell);
        return;
    }
    const std::string before = materials(c, g);
    const unsigned step = guest::rd<uint8_t>(g + L::kDropStage);
    if (confirmed) {
        g_confirmed = true;
        guest::call(c, g_base + L::kDropClose, g, 0, 0, 0, 0, sp);
        g_confirmed = false;
    }
    clear_stale(c, g, slot, confirmed ? "confirmed close" : "unconfirmed close");
    const unsigned now = guest::rd<uint8_t>(g + L::kDropStage);
    if (now != step) story_players::involved(slot, "handed in the materials the story waited for");
    NXLOG_I(kTag, "story drop: slot %u closed the one at %08x, %s: materials%s ->%s, step %u -> %u%s", slot, cell, confirmed ? "handed in" : "not confirmed",
            before.c_str(), materials(c, g).c_str(), step, now, confirmed && now == step ? " (the game found something missing)" : "");
}

}  // namespace nxrt::games::pkp::world::server::story_drop
