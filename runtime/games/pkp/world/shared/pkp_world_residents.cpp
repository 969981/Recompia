// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: residents through the game's own spawn and removal (pkp_world_residents.h).
#include "world/shared/pkp_world_residents.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::residents {
namespace {

namespace L = layout;
constexpr uint64_t kActorIdKindMask = 0xf000, kActorIdKind2 = 0x2000;

// The stage data the spawn reads (CharacterStatus and AIState): **(main + kCharaStatusRoot), as 0x2c2e80 reads it.
uint64_t stage_data(uint64_t base) {
    const uint64_t s = guest::deref(guest::deref(base + L::kCharaStatusRoot));
    return guest::ok(s, L::kAiState + L::kAiStateSize * L::kCharaCount) && guest::ok(s, L::kCharaStatus + L::kCharaStatusStride * L::kCharaCount)
               ? s
               : 0;
}

uint64_t chara_manager(uint64_t base) {
    const uint64_t cm = guest::deref(guest::deref(base + L::kCharaManagerRoot));
    return guest::ok(cm, 0x100) ? cm + L::kCharaManagerOffset : 0;
}

bool is_resident(uint64_t base, uint64_t a) {
    return guest::ok(a, L::kResidentChara + 4) && guest::rd<uint64_t>(a) == base + L::kResidentVtable &&
           (guest::rd<uint16_t>(a + L::kPlayerActorId) & kActorIdKindMask) == kActorIdKind2;
}

// A resident that stays: what a lookup may hand out.
bool stays(uint64_t base, uint64_t a) { return is_resident(base, a) && !leaving(a); }

uint64_t in_slot(uint64_t manager, uint64_t slot) { return guest::deref(manager + L::kManagerKind2 + 8 * slot); }

std::string number(uint16_t id) {
    char t[8];
    std::snprintf(t, sizeof t, "0x%04x", unsigned(id));
    return t;
}

// The slot of `id` to the front of the free queue, the others keep their order.
bool offer_number(uint64_t base, uint16_t id, std::string* why) {
    const uint64_t m = players::manager(base);
    const unsigned slot = id & 0xfff;
    if (!m || (id & kActorIdKindMask) != kActorIdKind2 || slot >= L::kManagerKind2Count) {
        *why = "the server's number " + number(id) + " is not a creature's";
        return false;
    }
    if (const uint64_t a = in_slot(m, slot)) {
        *why = "number " + number(id) + " belongs to creature " + std::to_string(chara_of(base, a)) + (leaving(a) ? ", which is leaving" : "");
        return false;
    }
    const uint32_t n = guest::rd<uint32_t>(m + L::kFreeSlotCount);
    auto* const q = reinterpret_cast<uint8_t*>(m + L::kFreeSlots);
    auto* const end = q + (n <= L::kManagerKind2Count ? n : 0);
    auto* const at = std::find(q, end, static_cast<uint8_t>(slot));
    if (at == end) {
        *why = "number " + number(id) + " is not among the game's " + std::to_string(n) + " free ones";
        return false;
    }
    std::rotate(q, at, at + 1);
    return true;
}

// The game state's visitor bit set or cleared for one call of the game, and as it was before afterwards.
class VisitorFor {
public:
    VisitorFor(uint64_t base, bool visitor) {
        const uint64_t gm = guest::deref(base + L::kGameState);
        if (!gm || !guest::ok(gm + L::kStateSession, 1)) return;
        const uint8_t now = guest::rd<uint8_t>(gm + L::kStateSession);
        if (((now & L::kSessionVisitor) != 0) == visitor) return;
        at_ = gm + L::kStateSession;
        flip();
    }
    ~VisitorFor() {
        if (at_) flip();
    }
    VisitorFor(const VisitorFor&) = delete;
    VisitorFor& operator=(const VisitorFor&) = delete;

private:
    void flip() const { guest::wr<uint8_t>(at_, static_cast<uint8_t>(guest::rd<uint8_t>(at_) ^ L::kSessionVisitor)); }
    uint64_t at_ = 0;
};

// Why the game's spawn made no creature, as far as its own lists tell: it needs a free number, and no body of the same creature.
std::string refusal(uint64_t base, uint32_t chara) {
    const uint64_t m = players::manager(base);
    uint32_t here = 0;
    for (uint64_t i = 0; m && i < L::kManagerKind2Count; ++i) here += in_slot(m, i) != 0;
    const bool counted = L::kFreeSlotCount && m && guest::ok(m + L::kFreeSlotCount, 4);
    const uint32_t free = counted ? guest::rd<uint32_t>(m + L::kFreeSlotCount) : 0;
    std::string s = "the game's spawn made none: " + std::to_string(here) + " of at most " + std::to_string(L::kManagerKind2Count) + " creatures here, " +
                    (counted ? std::to_string(free) : "unknown") + " free numbers";
    if (any_actor_of(base, chara)) return s + "; this creature's old body has not gone yet";
    return s + (counted && !free ? "; no number is free" : "; the lists show no reason");
}

}  // namespace

bool leaving(uint64_t actor) {
    return guest::ok(actor + L::kActorRemovedStateOff, 1) && guest::rd<uint8_t>(actor + L::kActorRemovedStateOff) == L::kActorRemoving;
}

std::vector<uint8_t> record(uint64_t base, uint32_t chara) {
    const uint64_t s = stage_data(base);
    if (!s || chara >= L::kCharaCount) return {};
    std::vector<uint8_t> r(kRecordBytes);
    std::memcpy(r.data(), reinterpret_cast<const void*>(s + L::kCharaStatus + chara * L::kCharaStatusStride), L::kCharaStatusStride);
    const uint64_t ai = s + L::kAiState + chara * L::kAiStateSize;
    r[0x30] = guest::rd<uint8_t>(ai + L::kAiStateKind);
    r[0x31] = guest::rd<uint8_t>(ai + L::kAiStateRoster);
    return r;
}

proto::Activity activity(uint64_t base, uint32_t chara) {
    const uint64_t s = stage_data(base);
    if (!s || chara >= L::kCharaCount) return {};
    const uint64_t ai = s + L::kAiState + chara * L::kAiStateSize;
    return {guest::rd<uint8_t>(ai + L::kAiStateKind), guest::rd<uint8_t>(ai + L::kAiStateMode)};
}

uint64_t actor_of(uint64_t base, uint32_t chara) {
    const uint64_t m = players::manager(base);
    if (!m) return 0;
    for (uint64_t i = 0; i < L::kManagerKind2Count; ++i) {
        const uint64_t a = guest::deref(m + L::kManagerKind2 + 8 * i);
        if (stays(base, a) && guest::rd<uint32_t>(a + L::kResidentChara) == chara) return a;
    }
    return 0;
}

uint64_t actor_by_id(uint64_t base, uint16_t id) {
    const uint64_t m = players::manager(base);
    if (!m || (id & kActorIdKindMask) != kActorIdKind2) return 0;
    for (uint64_t i = 0; i < L::kManagerKind2Count; ++i) {
        const uint64_t a = guest::deref(m + L::kManagerKind2 + 8 * i);
        if (stays(base, a) && guest::rd<uint16_t>(a + L::kPlayerActorId) == id) return a;
    }
    return 0;
}

uint64_t slot_holder(uint64_t base, uint16_t id) {
    const uint64_t m = players::manager(base);
    const unsigned slot = id & 0xfff;
    return m && (id & kActorIdKindMask) == kActorIdKind2 && slot < L::kManagerKind2Count ? in_slot(m, slot) : 0;
}

uint64_t any_actor_of(uint64_t base, uint32_t chara) {
    const uint64_t m = players::manager(base);
    for (uint64_t i = 0; m && i < L::kManagerKind2Count; ++i) {
        const uint64_t a = in_slot(m, i);
        if (is_resident(base, a) && guest::rd<uint32_t>(a + L::kResidentChara) == chara) return a;
    }
    return 0;
}

std::string check_free_numbers(uint64_t base) {
    const uint64_t m = players::manager(base);
    if (!L::kFreeSlotCount || !m || !guest::ok(m + L::kFreeSlotCount, 4 + L::kManagerKind2Count)) return "the game's creature list is not there";
    const uint32_t n = guest::rd<uint32_t>(m + L::kFreeSlotCount);
    if (n > L::kManagerKind2Count) return "it holds " + std::to_string(n) + " numbers";
    std::array<bool, L::kManagerKind2Count> seen{};
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t slot = guest::rd<uint8_t>(m + L::kFreeSlots + i);
        if (slot >= L::kManagerKind2Count) return "entry " + std::to_string(i) + " is " + std::to_string(slot);
        if (seen[slot]) return "slot " + std::to_string(slot) + " is in it twice";
        if (in_slot(m, slot)) return "slot " + std::to_string(slot) + " is in it and has a creature";
        seen[slot] = true;
    }
    uint32_t held = 0;
    for (uint64_t i = 0; i < L::kManagerKind2Count; ++i) held += in_slot(m, i) != 0;
    if (n + held != L::kManagerKind2Count) return std::to_string(n) + " free and " + std::to_string(held) + " in use";
    return {};
}

bool present(uint64_t base, std::map<uint32_t, uint16_t>* out) {
    const uint64_t m = players::manager(base);
    if (!m) return false;
    out->clear();
    for (uint64_t i = 0; i < L::kManagerKind2Count; ++i) {
        const uint64_t a = guest::deref(m + L::kManagerKind2 + 8 * i);
        if (stays(base, a)) (*out)[guest::rd<uint32_t>(a + L::kResidentChara)] = guest::rd<uint16_t>(a + L::kPlayerActorId);
    }
    return true;
}

uint32_t chara_of(uint64_t base, uint64_t actor) {
    return is_resident(base, actor) ? guest::rd<uint32_t>(actor + L::kResidentChara) : L::kCharaCount;
}

size_t redraw_worn(uint64_t base, uint32_t from, uint32_t to) {
    const uint64_t m = L::kWornSize ? players::manager(base) : 0;
    size_t marked = 0;
    for (uint64_t i = 0; m && i < L::kManagerKind2Count; ++i) {
        const uint64_t a = in_slot(m, i);
        if (!stays(base, a)) continue;
        const uint64_t looks = a + L::kLooksPart;
        if (guest::rd<uint16_t>(looks + L::kLooksActor) != guest::rd<uint16_t>(a + L::kPlayerActorId)) continue;   // not set up yet: it draws itself then
        const uint32_t row = guest::rd<uint32_t>(looks + L::kLooksChara);
        if (row >= L::kCharaCount || ((row < from || row >= to) && row < L::kWornStandIns)) continue;
        guest::wr<uint8_t>(looks + L::kLooksRedraw, 1);
        ++marked;
    }
    return marked;
}

std::string worn_text(uint64_t base, uint64_t actor) {
    const uint32_t chara = L::kWornSize && actor ? chara_of(base, actor) : L::kCharaCount;
    const uint64_t root = guest::deref(base + L::kSaveRoot);
    if (chara >= L::kCharaCount || !root) return {};
    char t[32];
    const auto row = [&](const char* name, uint64_t at) {
        std::string s = name;
        std::array<uint8_t, 0x20> b{};
        if (!guest::read(root + at + uint64_t{chara} * L::kWornSize, b)) return s + " unreadable";
        for (unsigned i = 0; i < 8; ++i) {
            const unsigned what = b[8 + 2 * i], colour = b[9 + 2 * i], flag = b[0x18 + i];
            if (!what && !colour && !flag) continue;
            std::snprintf(t, sizeof t, " %u:%u/%u/%u", i, what, colour, flag);
            s += t;
        }
        return s;
    };
    std::string s = row("wears", L::kWorn) + row("; host copy", L::kWornHostCopy) + "; model";
    std::array<uint32_t, (L::kLooksPending - L::kLooksAttached) / 4> on{};
    if (!guest::read(actor + L::kLooksPart + L::kLooksAttached, on)) return s + " unreadable";
    for (const uint32_t v : on) {
        std::snprintf(t, sizeof t, " %x", v);
        s += t;
    }
    return s;
}

LooksRefresh refresh_looks(::Ctx* c, uint64_t base, uint32_t from, uint32_t to) {
    LooksRefresh out;
    if constexpr (L::kLooksRefresh != 0 && L::kWornSize != 0) {
        const uint64_t m = c ? players::manager(base) : 0;
        for (uint64_t i = 0; m && i < L::kManagerKind2Count; ++i) {
            const uint64_t a = in_slot(m, i);
            if (!stays(base, a)) continue;
            const uint64_t looks = a + L::kLooksPart;
            if (guest::rd<uint16_t>(looks + L::kLooksActor) != guest::rd<uint16_t>(a + L::kPlayerActorId)) continue;
            const uint32_t row = guest::rd<uint32_t>(looks + L::kLooksChara);
            if (row >= L::kCharaCount || row < from || row >= to) continue;
            guest::call(c, base + L::kLooksRefresh, looks);
            out.attached = guest::rd<uint8_t>(looks + L::kLooksAttached);
            out.pending = guest::rd<uint8_t>(looks + L::kLooksPending);
            out.remove = guest::rd<uint8_t>(looks + L::kLooksRemove);
            ++out.count;
        }
    }
    return out;
}

uint64_t pointed_place(::Ctx* c, uint64_t base, uint16_t id) {
    const uint64_t a = actor_by_id(base, id);
    if (!a) return 0;
    const uint64_t vt = guest::rd<uint64_t>(a);
    if (!(guest::call(c, guest::rd<uint64_t>(vt + L::kActorIsResident), a) & 1)) return 0;
    const uint64_t part = guest::call(c, guest::rd<uint64_t>(vt + L::kPointPart), a);
    return part && guest::ok(part + L::kPointPlace, kPlaceBytes) ? part + L::kPointPlace : 0;
}

uint64_t photo_pose(::Ctx* c, uint64_t actor) {
    if (!L::kPhotoPose || !guest::ok(actor, 8)) return 0;
    const uint64_t vt = guest::rd<uint64_t>(actor);
    if (!(guest::call(c, guest::rd<uint64_t>(vt + L::kActorIsResident), actor) & 1)) return 0;
    const uint64_t part = guest::call(c, guest::rd<uint64_t>(vt + L::kPointPart), actor);
    const uint64_t pose = part + L::kPhotoPose;
    if (!part || !guest::ok(pose, L::kPhotoPoseSubject + 1)) return 0;
    const uint16_t id = guest::rd<uint16_t>(actor + L::kPlayerActorId), has = guest::rd<uint16_t>(pose + L::kPhotoPoseActor);
    if (has != id) {   // not set up yet
        static uint32_t skipped = 0;   // game thread
        if (++skipped <= 20 || skipped % 5000 == 0)
            NXLOG_I(proto::kTag, "residents: creature 0x%04x has no photo pose yet (its place names 0x%04x, time #%u)", id, has, skipped);
        return 0;
    }
    return pose + L::kPhotoPoseSubject;
}

uint64_t photo_partner(uint64_t pose) {
    if (!pose) return 0;
    const uint64_t record = pose - L::kPhotoPoseSubject, partner = record - L::kPhotoPose + L::kPhotoPartner;
    if (!guest::ok(partner, L::kPhotoPartnerId + 2)) return 0;
    return guest::rd<uint16_t>(partner + L::kPhotoPartnerActor) == guest::rd<uint16_t>(record + L::kPhotoPoseActor) ? partner + L::kPhotoPartnerId : 0;
}

uint64_t work_pose(::Ctx* c, uint64_t actor) {
    if (!L::kWorkPose || !guest::ok(actor, 8)) return 0;
    const uint64_t vt = guest::rd<uint64_t>(actor);
    if (!(guest::call(c, guest::rd<uint64_t>(vt + L::kActorIsResident), actor) & 1)) return 0;
    const uint64_t part = guest::call(c, guest::rd<uint64_t>(vt + L::kPointPart), actor), pose = part + L::kWorkPose;
    if (!part || !guest::ok(pose, L::kWorkPoseKind + 1)) return 0;
    return guest::rd<uint16_t>(pose + L::kWorkPoseActor) == guest::rd<uint16_t>(actor + L::kPlayerActorId) ? pose + L::kWorkPoseKind : 0;
}

uint64_t talk_part(::Ctx* c, uint64_t actor) {
    if (!guest::ok(actor, 8)) return 0;
    const uint64_t vt = guest::rd<uint64_t>(actor);
    if (!(guest::call(c, guest::rd<uint64_t>(vt + L::kActorIsResident), actor) & 1)) return 0;
    const uint64_t own = guest::call(c, guest::rd<uint64_t>(vt + L::kFollowPart), actor), part = own + L::kTalkPart;
    if (!own || !guest::ok(part, L::kTalkBubbles + 4 + L::kTalkBubbleMax * L::kTalkBubbleSize)) return 0;
    return guest::rd<uint16_t>(part + L::kTalkPartActor) == guest::rd<uint16_t>(actor + L::kPlayerActorId) ? part : 0;
}

proto::TalkOffers offers(uint64_t part) {
    proto::TalkOffers out;
    const uint32_t n = std::min(guest::rd<uint32_t>(part + L::kTalkBubbles), L::kTalkBubbleMax);
    for (uint32_t i = 0; i < n; ++i) {
        const uint64_t entry = part + L::kTalkBubbles + 4 + i * L::kTalkBubbleSize;
        if (const uint16_t talk = guest::rd<uint16_t>(entry + 2)) out.add({talk, guest::rd<int8_t>(entry + L::kTalkOfferKind)});
    }
    return out;
}

std::string offers_text(const proto::TalkOffers& o) {
    std::string s;
    for (uint8_t i = 0; i < o.n; ++i) s += (i ? " " : "") + std::to_string(o.at[i].talk);
    return s;
}

bool offers_talk(uint64_t part, uint16_t talk) {
    const uint32_t n = std::min(guest::rd<uint32_t>(part + L::kTalkBubbles), L::kTalkBubbleMax);
    for (uint32_t i = 0; i < n; ++i)
        if (guest::rd<uint16_t>(part + L::kTalkBubbles + 4 + i * L::kTalkBubbleSize + 2) == talk) return true;
    return false;
}

uint64_t spawn(::Ctx* c, uint64_t base, uint32_t chara, const std::vector<uint8_t>& rec, uint16_t id, std::string* why) {
    const uint64_t s = stage_data(base), cm = chara_manager(base);
    if (!s || !cm) {
        *why = "the stage data or the character manager is not there";
        return 0;
    }
    if (chara < L::kSpawnCharaBias || chara >= L::kCharaCount || rec.size() != kRecordBytes) {
        *why = "chara " + std::to_string(chara) + " or a record of " + std::to_string(rec.size()) + " bytes";
        return 0;
    }
    if (const uint64_t a = actor_of(base, chara)) {
        const uint16_t has = guest::rd<uint16_t>(a + L::kPlayerActorId);
        if (!id || has == id) return a;
        *why = "it is already here under number " + number(has) + ", the server's is " + number(id);
        return 0;
    }
    std::memcpy(reinterpret_cast<void*>(s + L::kCharaStatus + chara * L::kCharaStatusStride), rec.data(), L::kCharaStatusStride);
    const uint64_t ai = s + L::kAiState + chara * L::kAiStateSize;
    guest::wr<uint8_t>(ai + L::kAiStateKind, rec[0x30]);
    guest::wr<uint8_t>(ai + L::kAiStateRoster, rec[0x31]);
    if (!rec[0x30]) {
        *why = "the server's record has AIState kind 0 (the game refuses that spawn)";
        return 0;
    }
    if (id && !offer_number(base, id, why)) return 0;
    // SPIKE-ONLY (D0): kSpawnResident refuses when GM+kStateSession has kSessionVisitor set; temporarily clear it
    // around the server-driven replica spawn and restore immediately so late resident spawns succeed on native
    // visitors. Deferred removal: remove once the resident domain migrates to the native tunnel.
    uint64_t a = 0;
    {
        const VisitorFor role(base, false);
        a = guest::call_n<8>(c, base + L::kSpawnResident, {cm, chara - L::kSpawnCharaBias, 0, 1, L::kSpawnNoAction, 0, 0, 0});
    }
    if (!is_resident(base, a)) {
        *why = a ? "the game's spawn gave back something that is no creature" : refusal(base, chara);
        return 0;
    }
    return a;
}

bool remove(::Ctx* c, uint64_t base, uint64_t actor, std::string* why, uint64_t* ret_out) {
    const uint64_t cm = chara_manager(base);
    if (!cm || !is_resident(base, actor)) {
        *why = cm ? "not a resident actor" : "no character manager";
        return false;
    }
    // At a join and after a trip creatures are made again before this client's visitor session is open. The game would then remove them as
    // the owner of the world and end their building work.
    const VisitorFor role(base, true);
    const uint64_t ret = guest::call(c, base + L::kRemoveResident, cm, actor, L::kRemoveKeepsRecords, L::kRemoveAtOnce);
    if (ret_out) *ret_out = ret;
    return true;
}

bool remove_for_good(::Ctx* c, uint64_t base, uint64_t actor) {
    const uint64_t cm = chara_manager(base);
    if (!cm || !is_resident(base, actor)) return false;
    const VisitorFor role(base, false);
    guest::call(c, base + L::kRemoveResident, cm, actor, L::kRemoveForgets, 0);
    return true;
}

}  // namespace nxrt::games::pkp::world::residents
