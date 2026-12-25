// SPDX-License-Identifier: GPL-3.0-or-later
// Message policy (pkp_world_msg_policy.h).
#include "world/shared/pkp_world_msg_policy.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <iterator>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_port.h"
#include "nxrt/log.h"
#include "nxrt/text.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_ledger.h"
#include "world/shared/pkp_world_net_codec.h"

namespace nxrt::games::pkp::world::msg_policy {
namespace {

namespace L = layout;
using proto::kTag;

constexpr uint64_t kinds(std::initializer_list<unsigned> list) {
    uint64_t m = 0;
    for (unsigned k : list) m |= 1ull << k;
    return m;
}

// Picking up, placing, the 3D printer, the music player, wallpaper, painting, pulling up a plant, opening an item ball, items an event gave, honey at a home, harvesting, boxes and kits, using things up, whole-bag moves. The rest below,
// by reason.
constexpr uint64_t kItemKinds = kinds({0x00, 0x01, L::kResUsePrinter, L::kResUseMusic, L::kResUsePullUp, 0x05, L::kResUseWallpaper, L::kResUseBall, L::kResUsePaint, L::kResUseHoney, L::kResUseTalkEnd, 0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x13, 0x14, 0x15,
                                       0x16, 0x17, 0x18, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f, 0x20, 0x21, 0x22});
// Furniture that holds an item, new in 3.0.0. The item itself travels in the object's own state, with its cell.
constexpr uint64_t kFurnitureKinds = L::kFurnitureAnswers[0] ? kinds({L::kResUseFurniture, 0x25, L::kResUseStandPut, L::kResUseStandTake}) : 0;
constexpr uint64_t kLargeItemKinds = kinds({L::kResUsePcBox, L::kResUseBigBox, L::kResUseBagSync});
constexpr const char* kItemWhy = "0a ends an event without items and nobody waits for it, 0b with a creature's storage is the server's, 12 belongs to "
                                 "Cloud Island, 23 does nothing in the game and nothing sends it";

constexpr const char* kPutDown = "the server's cells already show where a carried object went";
constexpr const char* kSession = "runs the game's own session, which co-op's join, travel and seats replace";
constexpr const char* kReplication = "co-op's own cell, field and entity streams carry this";
constexpr const char* kCreature = "names a creature by a number that can mean another creature on the other machine";
constexpr const char* kCreates = "brings a creature in or away, which co-op's entity stream already does";
constexpr const char* kEvents = "its result reaches players only through the game's event messages, which are not carried";
constexpr const char* kNew = "new in 3.0.0 and not opened yet";
constexpr const char* kScene = "only a scene's own script asks for this, and the server runs the scenes itself";
constexpr const char* kLocalHost = "starts a window, vote or scene for the host's own player, which a dedicated server does not have";

constexpr Row kRows[] = {
    // World and items, asked by a player.
    {0x22303793u, kToServer, kinds({0, 1}), Sender::Member, L::kChangeBlockMember},
    {0x0fe9e5c5u, kToServer, kAllKinds},
    {0x3491c412u, kToServer, kAllKinds, Sender::Member, L::kRemovePartsMember},
    {0x35ea05e4u, kToServer, kAllKinds, Sender::Member, L::kReplacePartsMember},
    {0x321302e2u, kToServer, kinds({0, 1})},
    {0x1aaea0f0u, kToServer, kItemKinds | kFurnitureKinds, Sender::Actor, L::kResUseActorOff, kItemWhy},
    {0x0a5c53beu, kToServer, kLargeItemKinds, Sender::Actor, L::kResUseLargeActorOff, kItemWhy},
    {0x307afb2eu, kToClient, kAllKinds},
    {0x015060acu, kToClient, kAllKinds},
    {0x0527a4f2u, kToServer, kAllKinds, Sender::Member, L::kPickPartsMemberOff},
    {0x10f5ba44u, kToClient, kAllKinds},
    {0x013d777eu, kToServer, kAllKinds},
    // Strength: take hold, let go, and the four moves of the held object.
    {0x05fe4ac1u, kToServer, kinds({1, 2, 3, 4, 5, 6}), Sender::Member, L::kStrengthMember},
    {0x2fd0381fu, kToClient, kAllKinds},
    {0x192527fdu, kToServer, 0, Sender::None, 0, kPutDown},
    {0x30d8728fu, kToServer, kAllKinds},
    // Reservations. What a leaving player still holds is given back by world/server/pkp_world_reservations.
    {L::kMsgHashReqGimmick, kToServer, kAllKinds, Sender::Member, L::kGimmickReqMember},
    {L::kMsgHashRespGimmick, kToClient, kAllKinds},
    {L::kMsgHashRespGimmickLarge, kToClient, kAllKinds},
    {L::kMsgHashGimmickOwner, kToServer, kAllKinds, Sender::Member, L::kGimmickOwnerMember},
    {L::kMsgHashGimmickParam, kBoth, kAllKinds, Sender::None, 0, "", true},
    {L::kMsgHashReqRoom, kToServer, kAllKinds, Sender::Member, L::kRoomReqMember},
    {L::kMsgHashRespRoom, kToClient, kAllKinds},
    {L::kMsgHashReqCollider, kToServer, kAllKinds, Sender::Member, L::kColliderReqMember},
    {L::kMsgHashRespCollider, kToClient, kAllKinds},
    // Who meets the creature in the shaking grass. The scene itself is the server's (world/server/pkp_world_talks).
    {L::kMsgHashReqArrival, kToServer, kAllKinds, Sender::Member, L::kArrivalReqMember},
    {L::kMsgHashRespArrival, kToClient, kAllKinds},
    {0x3e4cc540u, kToServer, 0, Sender::None, 0, "the action it reserves for has no opened message, so the reservation would never end"},
    {0x027ede6au, kToClient, 0, Sender::None, 0, "answers a closed request"},
    // Shown by the server.
    {0x264d2cb8u, kToClient, kAllKinds},
    {0x08ff7071u, kToClient, kAllKinds},
    {0x22222ec4u, kToClient, kAllKinds},
    // Creatures.
    {0x21bc1f0fu, kToServer, 0, Sender::None, 0, kCreature},
    {0x06eea045u, kToClient, 0, Sender::None, 0, kCreature},
    {0x0d7382ebu, kBoth, 0, Sender::None, 0, kCreature},
    // A building job. The creatures it names have the same numbers here as in the player's game (world/client/pkp_world_replica compares them).
    {L::kMsgHashReqNpcTask, kToServer, kAllKinds, Sender::Member, L::kNpcTaskMember},
    {L::kMsgHashRespNpcTask, kToClient, kAllKinds},
    {L::kPartyRequest, kToServer, kAllKinds, Sender::Actor, L::kPartyReqLeader},
    {0x1f976858u, kToServer, 0, Sender::None, 0, kCreature},
    {0x35398f1du, kToServer, 0, Sender::None, 0, kCreature},
    {0x3d34246eu, kToClient, 0, Sender::None, 0, kCreature},
    {0x3f07bfc2u, kToClient, 0, Sender::None, 0, kCreates, false, "the entity stream's despawn removes the creature on every client"},
    {0x2791b850u, kToServer, 0, Sender::None, 0, kCreates},
    {0x1c7a4a84u, kToServer, 0, Sender::None, 0, kCreates},
    {0x31f59fe3u, kToServer, 0, Sender::None, 0, kCreates},
    {0x10008621u, kToServer, 0, Sender::None, 0, kCreates},
    {0x2866a2c7u, kToServer, 0, Sender::None, 0, kCreates},
    {0x31039cafu, kBoth, 0, Sender::None, 0, kCreature},
    {0x3e91ab29u, kToClient, 0, Sender::None, 0, kCreature},
    // A hit or a splash. It names its attacker, which need not be the player. Only the game that owns the target acts on it: the server for a
    // creature, and for another player that player's own game.
    {L::kCharacterHit, kBoth, kAllKinds, Sender::None, 0, "", true},
    // Dowsing: names the dowsing creature by actor id (matching across machines); the server drives its AI and the entity stream replicates it.
    {0x280705adu, kToServer, kAllKinds},
    // A player hit a buried relic. No hit breaks such a block: the server's own game marks it, removes it and gives the find.
    {0x2757f94du, kToServer, kAllKinds},
    {0x215f781cu, kToServer, 0, Sender::None, 0, kEvents},
    {0x3cadfa7bu, kToServer, 0, Sender::None, 0, "co-op's ability credit already counts this, and the game would count a shared hand-in once per player"},
    {L::kMsgHashPhotoSlotInfo, kBoth, L::kPhotoSlotRows ? kAllKinds : 0, Sender::Member, L::kPhotoSlotInfoMember, L::kPhotoSlotRows ? "" : kEvents},
    {L::kMsgHashPhotoSlotImage, kBoth, L::kPhotoSlotRows ? kAllKinds : 0, Sender::Member, L::kPhotoSlotImageMember, L::kPhotoSlotRows ? "" : kEvents},
    // Player to player.
    {L::kMsgHashBreakBlock, kBoth, kAllKinds, Sender::None, 0, "", true},   // the game that ran the break showed it there already
    {L::kMsgHashOperationDirection, kBoth, kAllKinds, Sender::None, 0, "", true},   // an effect at a cell: whichever game ran it showed it there already
    {L::kMsgHashTram, kBoth, L::kTramWrite ? kinds({0, 1, 2, 3, 4}) : 0, Sender::Actor, L::kTramActorOff, L::kTramWrite ? "" : kLocalHost},
    {0x0baffe68u, kBoth, 0, Sender::None, 0, kLocalHost},
    {0x0be746cfu, kBoth, 0, Sender::None, 0, kLocalHost},
    {0x1f4b2424u, kBoth, 0, Sender::None, 0, kLocalHost},
    {0x26ac0588u, kBoth, 0, Sender::None, 0, kLocalHost},
    // The session and the four replications.
    {0x2893b02fu, kNone, 0, Sender::None, 0, kSession},
    {0x31014c74u, kNone, 0, Sender::None, 0, kSession},
    {0x23ac0282u, kNone, 0, Sender::None, 0, kSession},
    {0x0656f887u, kNone, 0, Sender::None, 0, kSession},
    {0x0db7bfa4u, kNone, 0, Sender::None, 0, kSession},
    {0x04a0827au, kNone, 0, Sender::None, 0, kSession},
    {0x13a557e9u, kNone, 0, Sender::None, 0, kSession},
    {0x05ffc44du, kNone, 0, Sender::None, 0, kSession},
    {0x2f46ffe3u, kNone, 0, Sender::None, 0, kReplication},
    {0x12164dcbu, kNone, 0, Sender::None, 0, kReplication},
    {0x3e1413d4u, kNone, 0, Sender::None, 0, kReplication},
    {0x27239ccau, kNone, 0, Sender::None, 0, kReplication},
    // Only game 3.0.0 has these (layout::kNetMessagesNewIn300).
    {0x2de9e555u, kToServer, 0, Sender::None, 0, kScene},
    {L::kMsgHashContestPhoto, kToServer, kAllKinds, Sender::Member, L::kContestPhotoMember},
    {0x0a3a9dbbu, kToServer, kAllKinds, Sender::Member, L::kItemSearchMember},   // where is this item? The game's host looks and answers
    {0x1b6121e1u, kToClient, kAllKinds},
};
static_assert(std::size(kRows) == std::size(L::kNetMessageNames), "every message of the game has one policy row");
constexpr size_t kCount = std::size(kRows) - (kGameBuild == 201 ? L::kNetMessagesNewIn300 : 0);

// What the switches leave of each row's kinds.
std::array<std::atomic<uint64_t>, kCount>& masks() {
    static std::array<std::atomic<uint64_t>, kCount> m;
    static const bool ready = [] {
        for (auto& v : m) v.store(kAllKinds, std::memory_order_relaxed);
        return true;
    }();
    (void)ready;
    return m;
}

size_t index_of(uint32_t type) {
    size_t i = 0;
    while (i < kCount && kRows[i].type != type) ++i;
    return i;
}

// The part of co-op a request belongs to: as long as that part is not ported to this version, the request is closed.
constexpr Part part_of(uint32_t type) {
    switch (type) {
        case L::kMsgHashReqResUse:
        case L::kMsgHashReqResUseLarge:
        case L::kMsgHashReqPickParts: return Part::Items;
        case L::kStrengthRequest: return Part::Abilities;
        case L::kMsgHashReqArrival: return Part::Talks;
        case L::kMsgHashReqNpcTask: return Part::Buildings;
        case L::kPartyRequest: return Part::Follow;
        default: return Part::Base;
    }
}

uint64_t open_kinds(size_t i) { return i < kCount && ported(part_of(kRows[i].type)) ? kRows[i].kinds & masks()[i].load(std::memory_order_acquire) : 0; }

// A request whose reply is closed is closed too: the asking game would only ever wait for its deadline.
void close_unanswerable(const char* side) {
    for (size_t i = 0; i < kCount; ++i) {
        const uint32_t reply = open_kinds(i) ? ledger::reply_type(kRows[i].type) : 0;
        if (!reply || open_kinds(index_of(reply))) continue;
        masks()[i].store(0, std::memory_order_release);
        NXLOG_W(kTag, "%s message policy: %s closed, its reply %s is closed", side, ledger::type_name(kRows[i].type), ledger::type_name(reply));
    }
}

std::string kind_list(uint64_t mask) {
    if (mask == kAllKinds) return "all";
    std::string s;
    for (unsigned k = 0; k < 64; ++k) {
        if (!(mask >> k & 1)) continue;
        char b[8];
        std::snprintf(b, sizeof b, "%s%02x", s.empty() ? "" : ",", k);
        s += b;
    }
    return s;
}

}  // namespace

const Row* find(uint32_t type) {
    const size_t i = index_of(type);
    return i < kCount ? &kRows[i] : nullptr;
}

bool to_server(uint32_t type) {
    const size_t i = index_of(type);
    return open_kinds(i) && (kRows[i].direction & kToServer);
}

bool to_client(uint32_t type) {
    const size_t i = index_of(type);
    return open_kinds(i) && (kRows[i].direction & kToClient);
}

bool relayed(uint32_t type) {
    const Row* r = find(type);
    return r && r->relay && to_client(type);
}

bool open(uint32_t type, uint32_t kind) { return kind < 64 && (open_kinds(index_of(type)) >> kind & 1); }

uint32_t kind_of(uint32_t type, uint64_t msg) {
    if (type == L::kMsgHashReqResUse || type == L::kMsgHashRespResUse) return guest::rd<uint16_t>(msg + L::kResUseKindOff);
    if (type == L::kMsgHashReqResUseLarge || type == L::kMsgHashRespResUseLarge) return guest::rd<uint16_t>(msg + L::kResUseLargeKindOff);
    if (type == L::kMsgHashSyncPartsActivate) return guest::rd<uint8_t>(msg + L::kActivateDesired);
    if (type == L::kStrengthRequest) return guest::rd<uint8_t>(msg + L::kStrengthMode);
    if (type == L::kMsgHashTram) return guest::rd<uint32_t>(msg + L::kTramKindOff);
    return 0;
}

const char* covered_by(uint32_t type) {
    const Row* r = find(type);
    return r && !r->kinds ? r->covered : nullptr;
}

std::string why_closed(uint32_t type, uint32_t kind) {
    const size_t i = index_of(type);
    if (i >= kCount) return "not a message of this game";
    const bool open_by_table = kind < 64 && (kRows[i].kinds >> kind & 1);
    std::string s;
    if (kind) {   // first: the ledger cuts a long reason
        char b[24];
        std::snprintf(b, sizeof b, "kind 0x%02x: ", kind);
        s = b;
    }
    return s + (!open_by_table ? kRows[i].why : !ported(part_of(type)) ? "not ported to this version of the game yet" : open(type, kind) ? "sent the wrong way" : "switched off on this server");
}

void configure(const std::string& closed_messages) {
    for (auto& m : masks()) m.store(kAllKinds, std::memory_order_release);
    size_t from = 0;
    while (from <= closed_messages.size()) {
        size_t to = closed_messages.find(',', from);
        if (to == std::string::npos) to = closed_messages.size();
        const std::string item = text::trim(closed_messages.substr(from, to - from));
        from = to + 1;
        if (item.empty()) continue;
        const size_t colon = item.find(':');
        const std::string name = text::lower(text::trim(item.substr(0, colon)));
        size_t i = 0;
        while (i < kCount && text::lower(ledger::type_name(kRows[i].type)) != name) ++i;
        unsigned long kind = 0;
        bool good = i < kCount;
        if (good && colon != std::string::npos) {
            const std::string k = text::trim(item.substr(colon + 1));
            char* end = nullptr;
            kind = std::strtoul(k.c_str(), &end, 16);
            good = !k.empty() && !*end && kind < 64;
        }
        if (!good) {
            NXLOG_W(kTag, "message policy: closed_messages entry '%s' is not a message name (or name:kind)", item.c_str());
            continue;
        }
        if (colon == std::string::npos) masks()[i].store(0, std::memory_order_release);
        else masks()[i].fetch_and(~(1ull << kind), std::memory_order_acq_rel);
        NXLOG_I(kTag, "message policy: %s switched off in the server configuration", item.c_str());
    }
    close_unanswerable("server");
}

std::vector<Closed> closed_here() {
    std::vector<Closed> r;
    for (size_t i = 0; i < kCount; ++i)
        if (open_kinds(i) != kRows[i].kinds) r.push_back({kRows[i].type, open_kinds(i)});
    return r;
}

void apply(const std::vector<Closed>& closed) {
    for (auto& m : masks()) m.store(kAllKinds, std::memory_order_release);
    for (const Closed& c : closed) {
        const size_t i = index_of(c.type);
        if (i >= kCount) continue;
        masks()[i].store(c.kinds, std::memory_order_release);
        NXLOG_I(kTag, "message policy: the server has %s switched off (kinds still open: %s)", ledger::type_name(c.type),
                c.kinds ? kind_list(open_kinds(i)).c_str() : "none");
    }
}

void check(::Ctx* c, uint64_t base, const char* side) {
    int good = 0, bad = 0;
    for (size_t i = 0; i < kCount; ++i) {
        if (!open_kinds(i)) continue;
        std::string why;
        if (net_codec::check_type(c, base, kRows[i].type, &why)) {
            ++good;
            continue;
        }
        ++bad;
        masks()[i].store(0, std::memory_order_release);
        NXLOG_W(kTag, "%s tunnel: message %s closed, it failed its codec check: %s", side, ledger::type_name(kRows[i].type), why.c_str());
    }
    close_unanswerable(side);
    NXLOG_I(kTag, "%s tunnel: message codec check: %d open types good, %d failed", side, good, bad);
}

void report(const char* side) {
    int open_types = 0;
    for (size_t i = 0; i < kCount; ++i) {
        const uint64_t now = open_kinds(i);
        if (!now) continue;
        ++open_types;
        const char* way = kRows[i].direction == kToServer ? "to server" : kRows[i].direction == kToClient ? "to client" : "both ways";
        const bool partly = *kRows[i].why != 0;
        NXLOG_I(kTag, "%s message policy: open %s, %s, kinds %s%s%s", side, ledger::type_name(kRows[i].type), way, kind_list(now).c_str(),
                partly ? "; other kinds closed: " : "", kRows[i].why);
    }
    for (size_t i = 0; i < kCount; ++i)
        if (!open_kinds(i))
            NXLOG_I(kTag, "%s message policy: closed %s: %s", side, ledger::type_name(kRows[i].type), why_closed(kRows[i].type).c_str());
    NXLOG_I(kTag, "%s message policy: %d of %zu types open", side, open_types, kCount);
}

void stamp_sender(uint32_t type, uint64_t msg, unsigned slot) {
    const Row* r = find(type);
    if (!r || slot < 1 || slot > 3) return;
    if (r->sender == Sender::Member) guest::wr<uint8_t>(msg + r->sender_off, static_cast<uint8_t>(slot));
    if (r->sender == Sender::Actor) guest::wr<uint16_t>(msg + r->sender_off, static_cast<uint16_t>(0x1000u | (slot + 1)));
}

}  // namespace nxrt::games::pkp::world::msg_policy
