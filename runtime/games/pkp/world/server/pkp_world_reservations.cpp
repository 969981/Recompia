// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: object reservations (pkp_world_reservations.h).
#include "world/server/pkp_world_reservations.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_bodies.h"
#include "world/server/pkp_world_building.h"
#include "world/server/pkp_world_room_count.h"
#include "world/server/pkp_world_story_drop.h"
#include "world/shared/pkp_world_net_codec.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::reservations {
namespace {

namespace L = layout;
using net_codec::ObjectRef;
using proto::kTag;

std::array<std::vector<ObjectRef>, players::kSlots> g_held;
std::atomic<uint32_t> g_leaving{0}, g_moved{0};

void drop(unsigned slot, uint32_t cell, const char* how) {
    const size_t n = std::erase_if(g_held[slot], [&](const ObjectRef& o) { return o.cell == cell; });
    if (n) NXLOG_I(kTag, "reservations: slot %u gave back the object at %08x (%s), still holds %zu", slot, cell, how, g_held[slot].size());
}

void hold(unsigned slot, const ObjectRef& o) {
    std::erase_if(g_held[slot], [&](const ObjectRef& h) { return h.cell == o.cell && h.index == o.index; });
    g_held[slot].push_back(o);
    NXLOG_I(kTag, "reservations: slot %u has the object at %08x (type 0x%x, seat %u), holds %zu", slot, o.cell, o.type, o.index, g_held[slot].size());
}

void give_back(::Ctx* c, uint64_t base, unsigned slot, const ObjectRef& o, const char* why) {
    net_codec::Message msg(c, base, L::kMsgHashGimmickOwner);
    uint32_t res = ~0u;
    if (msg) {
        msg.give_back(o, static_cast<uint8_t>(slot));
        res = msg.receive();
    }
    NXLOG_I(kTag, "reservations: gave back the object at %08x (type 0x%x, seat %u) for slot %u, %s: native result %d", o.cell, o.type, o.index,
            slot, why, static_cast<int>(res));
}

void give_back_all(::Ctx* c, uint64_t base, unsigned slot, const char* why) {
    for (const ObjectRef& o : g_held[slot]) give_back(c, base, slot, o, why);
    g_held[slot].clear();
}

void leave_tram(::Ctx* c, uint64_t base, unsigned slot, const char* why) {
    if (!L::kTramLeave) return;
    const uint64_t gs = guest::deref(base + L::kGameState);
    const uint64_t sub = gs ? guest::deref(gs + L::kTramGameStateOff) : 0;
    if (!sub) return;
    guest::call(c, base + L::kTramLeave, sub + L::kTramMgrOff, slot, 0, 0, 0, guest::scratch(c, 0x200));
    NXLOG_I(kTag, "tram: freed seat for slot %u (%s)", slot, why);
}

void release(::Ctx* c, uint64_t base, unsigned slot, const char* why) {
    give_back_all(c, base, slot, why);
    leave_tram(c, base, slot, why);
    if (doll_call(base) == static_cast<int>(slot)) end_doll_call(base, why);
    if (!L::kRoomMemberLeave || !L::kColliderMemberLeave) return;
    const uint64_t rooms = guest::deref(base + L::kRoomManager), root = guest::deref(base + L::kColliderRoot);
    const uint64_t sp = guest::scratch(c, 0x200);
    uint32_t in = 0;   // the room the player is counted in, for the log
    for (uint32_t room = 1; room <= L::kRoomCountRooms && !in; ++room)
        if (room_count::counted(base, room, slot)) in = room;
    const int before = room_count::inside(base, in);
    if (rooms) guest::call(c, base + L::kRoomMemberLeave, rooms, slot, 0, 0, 0, sp);
    if (in) NXLOG_I(kTag, "rooms: slot %u is taken out of room %u (%s): %d counted there before, %d now", slot, in, why, before, room_count::inside(base, in));
    if (root) guest::call(c, base + L::kColliderMemberLeave, root + L::kColliderTable, slot, 0, 0, 0, sp);
}

}  // namespace

int doll_call(uint64_t base) {
    const uint64_t root = L::kFuwanteReservedOff ? guest::deref(guest::deref(base + L::kCharaManagerRoot)) : 0;
    uint8_t member = 0xff;
    return root && guest::read(root + L::kFuwanteReservedOff, member) && member != 0xff ? member : -1;
}

void end_doll_call(uint64_t base, const char* why) {
    const int member = doll_call(base);
    if (member < 0) return;
    guest::wr<uint8_t>(guest::deref(guest::deref(base + L::kCharaManagerRoot)) + L::kFuwanteReservedOff, 0xff);
    NXLOG_I(kTag, "reservations: ended the held Drifloon call of member %d (%s)", member, why);
}

void box_refused(::Ctx* c, uint64_t base, unsigned slot, uint32_t cell) {
    if (!cell || slot >= players::kSlots) return;
    for (const ObjectRef& o : g_held[slot])
        if (o.cell == cell) give_back(c, base, slot, o, "its request for it was refused");
    drop(slot, cell, "request refused");
    building::closing_refused(c, base, slot, cell);
}

void after_message(::Ctx* c, uint64_t base, unsigned slot, uint32_t type, uint64_t msg, bool accepted) {
    if (slot >= players::kSlots || (!accepted && !net_codec::is_item_request(type))) return;
    if (net_codec::is_item_request(type)) {
        // A closing box gives its object back inside the game's own handler.
        const net_codec::ItemFields f = net_codec::item_fields(type);
        const uint32_t kind = guest::rd<uint16_t>(msg + f.kind);
        const uint32_t cell = guest::rd<uint32_t>(msg + f.body + L::kResUseCellBodyOff);
        if (accepted && L::is_furniture(kind) && kind == L::kResUseStandTake &&
            guest::rd<uint32_t>(msg + f.body + L::kResUseWorldItemFlagsBodyOff) & L::kResUseStandLeave)
            return drop(slot, cell, "left its stand");   // the game's own handler ended the reservation
        if (!net_codec::ends_reservation(kind)) return;
        if (!accepted) return box_refused(c, base, slot, cell);
        const bool box = net_codec::carries_bag(kind);
        drop(slot, cell, box ? "box closed" : "used");
        if (!box) return;
        building::closing_accepted(cell);
        story_drop::box_closed(c, slot, msg + f.body);
        return;
    }
    if (type != L::kMsgHashReqGimmick && type != L::kMsgHashGimmickOwner) return;
    const auto o = net_codec::object_of(type, msg);
    if (type == L::kMsgHashGimmickOwner && !guest::rd<uint8_t>(msg + L::kGimmickOwnerTake)) drop(slot, o->cell, "asked by its player");
    else hold(slot, *o);
    if (type == L::kMsgHashReqGimmick) {
        building::granted(base, slot, o->cell);
        if (o->type == L::kDropKind) story_drop::granted(c, slot, o->cell);
    }
}

bool taken_by_other(unsigned slot, uint32_t cell) {
    for (unsigned i = 0; i < players::kSlots; ++i)
        if (i != slot && std::any_of(g_held[i].begin(), g_held[i].end(), [&](const ObjectRef& o) { return o.cell == cell; })) return true;
    return false;
}

void leaving(unsigned slot) {
    if (slot < players::kSlots) g_leaving.fetch_or(1u << slot, std::memory_order_acq_rel);
}

void moved(unsigned slot) {
    if (slot < players::kSlots) g_moved.fetch_or(1u << slot, std::memory_order_acq_rel);
}

void settle(::Ctx* c, uint64_t base) {
    const uint32_t left = g_leaving.exchange(0, std::memory_order_acq_rel), put = g_moved.exchange(0, std::memory_order_acq_rel);
    for (unsigned slot = 0; (left | put) && slot < players::kSlots; ++slot) {
        if (left >> slot & 1) release(c, base, slot, "its player left");
        else if (put >> slot & 1) {
            give_back_all(c, base, slot, "its player was put down elsewhere");
            leave_tram(c, base, slot, "its player was put down elsewhere");
        }
    }
}

void release_all(::Ctx* c, uint64_t base, const char* why) {
    const uint32_t leaving = g_leaving.exchange(0, std::memory_order_acq_rel);
    g_moved.store(0, std::memory_order_release);
    // An idle server body has no visitor reservations to release.
    const bool include_zero = bodies::slot0_seated() || (leaving & 1u) || !g_held[0].empty();
    for (unsigned slot = include_zero ? 0 : 1; slot < players::kSlots; ++slot) release(c, base, slot, why);
}

void forget_all() {
    for (auto& h : g_held) h.clear();
    g_leaving.store(0, std::memory_order_release);
    g_moved.store(0, std::memory_order_release);
}

}  // namespace nxrt::games::pkp::world::server::reservations
