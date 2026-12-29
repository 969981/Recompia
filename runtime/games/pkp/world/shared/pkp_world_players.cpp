// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the game's player manager (pkp_world_players.h).
#include "world/shared/pkp_world_players.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_trip.h"

namespace nxrt::games::pkp::world::players {
namespace {

using proto::kTag;
namespace L = layout;

bool live(uint64_t ch) { return guest::ok(ch, L::kPlayerObjectSize) && guest::ok(guest::rd<uint64_t>(ch), L::kPlayerVfLocal + 8); }

// reset_plan: the game's sixth argument, which also clears a creature's walking plan in the save.
void warp(::Ctx* c, uint64_t base, uint64_t ch, const float* pos, bool reset_plan = true) {
    const uint64_t sp = guest::scratch(c);
    guest::wr<uint64_t>(sp, 0);       // the stack argument (u8 0)
    guest::wr<uint64_t>(sp + 8, 0);   // and the second one 3.0.0 reads (u8 0)
    std::memcpy(reinterpret_cast<void*>(sp + 0x10), pos, 16);
    guest::call_n<8>(c, base + L::kWarpPlayer, {ch, sp + 0x10, 0, 1, 1, reset_plan ? 1u : 0u, 0, 0}, sp);
}

// Before a body is deleted at the frame step. The creatures' path searches still run then and ask every body; the game deletes a player only
// after it has stopped them. A second stop in the same frame, the game's own, finds the thread idle and goes straight on.
void stop_path_searches(::Ctx* c, uint64_t base, unsigned pm_slot) {
    if constexpr (L::kPathSearchStop == 0) return;
    const uint64_t searches = guest::deref(base + L::kPathSearches);
    if (!searches) return;
    const unsigned left = guest::ok(searches + L::kPathSearchesLeft, 2) ? guest::rd<uint16_t>(searches + L::kPathSearchesLeft) : 0;
    guest::call(c, base + L::kPathSearchStop, searches);
    NXLOG_I(kTag, "players: path searches stopped before the body in PM slot %u goes (%u were not done)", pm_slot, left);
}

constexpr float kLeftBehind = 100.f;      // a stride is ~8 units a frame
constexpr float kLeftBehindUp = 300.f;    // the middle of a body is up to ~100 above its feet
// The last warp of each actor. It shows in the body only at the body's next physics step, and a body still loading has none: the same
// place is asked for again after kCatchUpRetry calls, not every frame.
struct CatchUp {
    float to[3];
    unsigned calls;
};
constexpr unsigned kCatchUpRetry = 60;
std::unordered_map<uint64_t, CatchUp> g_catch_up;
uint64_t g_catch_ups = 0;

bool close_to(const float a[3], const float b[3]) {
    const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
    return dx * dx + dz * dz <= kLeftBehind * kLeftBehind && std::fabs(dy) <= kLeftBehindUp;
}

// The game moves a player from another console to the place that console told it. Ours comes from our own messages, so the same place is
// told here; without it the game puts the body back at 0 0 0 every frame.
void tell_place(uint64_t player, const float pos[3], const float* heading) {
    if constexpr (L::kToldPlace == 0) return;
    const uint64_t told = player + L::kToldPlace;
    if (!guest::ok(told, L::kToldHeadingNext + 4) || guest::rd<uint16_t>(told + L::kToldId) != guest::rd<uint16_t>(player + L::kPlayerActorId)) return;
    std::memcpy(reinterpret_cast<void*>(told + L::kToldNow), pos, 12);
    std::memcpy(reinterpret_cast<void*>(told + L::kToldNext), pos, 12);
    if (!heading) return;
    guest::wr<float>(told + L::kToldHeadingNow, *heading);
    guest::wr<float>(told + L::kToldHeadingNext, *heading);
}

bool local(::Ctx* c, uint64_t ch) { return (guest::call(c, guest::rd<uint64_t>(guest::rd<uint64_t>(ch) + L::kPlayerVfLocal), ch) & 1) != 0; }

}  // namespace

uint64_t manager(uint64_t base) {
    const uint64_t m = guest::deref(base + L::kPlayerManager);
    return guest::ok(m, L::kManagerIdCount + 4) && guest::ok(guest::deref(m + L::kManagerPool), 0x100) ? m : 0;
}

uint64_t in_slot(uint64_t base, unsigned pm_slot) {
    const uint64_t m = manager(base);
    if (!m || pm_slot >= kSlots) return 0;
    const uint64_t ch = guest::deref(m + L::kManagerPlayer + 8 * pm_slot);
    return live(ch) ? ch : 0;
}

Hand hand(uint64_t player) {
    Hand h;
    if (!player || !L::kPlayerHandState || !guest::ok(player + L::kPlayerHandState, 4) || !guest::ok(player + L::kPlayerHandItem, 3))
        return h;
    h.ok = true;
    h.state = guest::rd<uint32_t>(player + L::kPlayerHandState);
    h.item = guest::rd<uint16_t>(player + L::kPlayerHandItem);
    h.timer = guest::rd<uint8_t>(player + L::kPlayerHandTimer);
    return h;
}

std::optional<uint16_t> primary_pp(::Ctx* c, uint64_t base, unsigned slot, uint64_t actor,
                                   std::optional<uint16_t> restore) {
    if (!L::kSetAbilityPP || !base || !actor || slot >= kSlots || in_slot(base, slot) != actor) return std::nullopt;
    const auto gm = guest::deref(base + L::kGameState), root = guest::deref(base + L::kSaveRoot);
    const auto component = actor + L::kPlayerAbilityComp;
    uint32_t mode, index;
    if (!gm || !root || !guest::read(gm + L::kPPWorldMode, mode) || mode ||
        !guest::read(component + L::kAbilityPPIndex, index) || index != slot) return std::nullopt;
    const auto field = root + L::kSaveSkills + L::kLiveSkillStride * index + L::kSkillPP;
    if (!guest::ok(field, sizeof(uint16_t))) return std::nullopt;
    if (restore) {
        if (!c || !fn_lookup(base + L::kSetAbilityPP)) return std::nullopt;
        guest::call(c, base + L::kSetAbilityPP, component, *restore);
    }
    return guest::rd<uint16_t>(field);
}

bool world_up(uint64_t base) {
    const uint64_t m = manager(base);
    if (!m || !in_slot(base, 0)) return false;
    for (uint64_t i = 0; i < L::kManagerKind2Count; ++i)
        if (guest::deref(m + L::kManagerKind2 + 8 * i)) return true;
    // An area with no residents (P7 run s1: stage 12, creature census 0/64) has an empty kind-2 table for good: up once its loader
    // has finished the entry.
    const uint32_t ld = trip::loader_state();
    return ld != 0xffffffffu && ld >= L::kLoaderSettled;
}

bool position(uint64_t player, float out[4]) {
    if (!live(player)) return false;
    std::memcpy(out, reinterpret_cast<const void*>(player + L::kPosition), 16);
    return true;
}

unsigned member_index(uint64_t player) { return live(player) ? guest::rd<uint8_t>(player + L::kPlayerMemberIndex) : 0xffu; }

uint64_t spawn_remote(::Ctx* c, uint64_t base, unsigned pm_slot, unsigned member, const float at[4], const std::vector<uint8_t>& lk) {
    const uint64_t m = manager(base);
    if (!m || pm_slot == 0 || pm_slot >= kSlots) return 0;
    const uint64_t ch = guest::call(c, base + L::kSpawnPlayer, m, pm_slot, member, 0, 0);
    if (!live(ch)) {
        NXLOG_W(kTag, "players: the game made no player in PM slot %u (member %u): 0x%llx", pm_slot, member, static_cast<unsigned long long>(ch));
        return 0;
    }
    const uint16_t init = guest::rd<uint16_t>(ch + L::kPlayerInitMode);
    guest::wr<uint16_t>(ch + L::kPlayerInitMode, 0);   // 0x91 for a player made once the stage is up: never drawn (G0.1-RUNTIME)
    const bool own = local(c, ch);
    bool given = false;
    if (!own) {
        given = lk.size() == L::kLookBytes && set_look(c, base, ch, lk);
        if (!given) {   // no look for this player (yet): the game's random one (G0.1-RUNTIME 3)
            guest::call(c, base + L::kLookLoad, ch + L::kPlayerLook, 1);
            guest::call(c, base + L::kLookApply, ch + L::kPlayerLook);
        }
    }
    if (!own) tell_place(ch, at, nullptr);
    warp(c, base, ch, at);
    float p[4] = {};
    position(ch, p);
    NXLOG_I(kTag, "players: PM slot %u made for member %u: 0x%llx id 0x%x, init mode 0x%x -> 0, %s, at %.1f %.1f %.1f; id count %d", pm_slot, member,
            static_cast<unsigned long long>(ch), guest::rd<uint16_t>(ch + L::kPlayerActorId), init,
            own ? "LOCAL (unexpected; no look built)" : given ? "the player's own look" : "random look",
            p[0], p[1], p[2], guest::rd<int32_t>(m + L::kManagerIdCount));
    return ch;
}

bool catch_up(::Ctx* c, uint64_t base, uint64_t actor, const float pos[3]) {
    if (!guest::ok(actor + L::kPlayerBody, 8)) return false;
    const uint64_t body = guest::rd<uint64_t>(actor + L::kPlayerBody);
    if (!guest::ok(body, L::kBodyFlags + 2)) return false;
    float at[3];
    std::memcpy(at, reinterpret_cast<const void*>(body + L::kBodySettled), sizeof at);
    const auto last = g_catch_up.find(actor);
    if (close_to(at, pos)) {
        if (last != g_catch_up.end()) g_catch_up.erase(last);
        return false;
    }
    if (last != g_catch_up.end() && close_to(last->second.to, pos) && ++last->second.calls < kCatchUpRetry) return false;
    g_catch_up[actor] = {{pos[0], pos[1], pos[2]}, 0};
    const float p[4] = {pos[0], pos[1], pos[2], 1.f};
    float stood[4] = {}, after[4] = {}, settled[3] = {};
    position(actor, stood);
    warp(c, base, actor, p, false);
    if (++g_catch_ups <= 50 || g_catch_ups % 500 == 0) {
        position(actor, after);
        std::memcpy(settled, reinterpret_cast<const void*>(body + L::kBodySettled), sizeof settled);
        NXLOG_I(kTag, "players: actor 0x%04x's body was left at %.0f %.0f %.0f: warped to %.0f %.0f %.0f (%llu so far); the actor stood at %.0f %.0f %.0f, "
                "right after the warp at %.0f %.0f %.0f with its body at %.0f %.0f %.0f",
                guest::rd<uint16_t>(actor + L::kPlayerActorId), at[0], at[1], at[2], pos[0], pos[1], pos[2],
                static_cast<unsigned long long>(g_catch_ups), stood[0], stood[1], stood[2], after[0], after[1], after[2],
                settled[0], settled[1], settled[2]);
    }
    return true;
}

void set_transform(::Ctx* c, uint64_t base, uint64_t player, const float pos[3], float heading) {
    if (!live(player)) return;
    tell_place(player, pos, &heading);
    catch_up(c, base, player, pos);
    const uint64_t sp = guest::scratch(c);
    std::memcpy(reinterpret_cast<void*>(sp + 0x10), pos, 12);
    guest::wr<float>(sp + 0x1c, 1.f);
    guest::call(c, base + L::kPlayerSetPosition, player, sp + 0x10, 1, 0, 0, sp);
    guest::call_nf<1, 1>(c, guest::rd<uint64_t>(guest::rd<uint64_t>(player) + L::kActorSetHeading), {player}, {heading}, nullptr, sp);
}

void warp_to(::Ctx* c, uint64_t base, uint64_t player, const float pos[3]) {
    if (!live(player)) return;
    const float p[4] = {pos[0], pos[1], pos[2], 1.f};
    warp(c, base, player, p);
}

void warp_creature(::Ctx* c, uint64_t base, uint64_t actor, const float pos[3]) {
    const float p[4] = {pos[0], pos[1], pos[2], 1.f};
    warp(c, base, actor, p, false);
}

void set_heading(::Ctx* c, uint64_t player, float heading) {
    if (!live(player)) return;
    guest::call_nf<1, 1>(c, guest::rd<uint64_t>(guest::rd<uint64_t>(player) + L::kActorSetHeading), {player}, {heading}, nullptr, guest::scratch(c));
}

void set_step(::Ctx* c, uint64_t base, uint64_t player, const float step[3]) {
    if (!live(player) || !guest::ok(guest::rd<uint64_t>(player + L::kPlayerBody), L::kBodyFlags + 2)) return;
    const uint64_t sp = guest::scratch(c);
    std::memcpy(reinterpret_cast<void*>(sp + 0x10), step, 12);
    guest::wr<float>(sp + 0x1c, 0.f);
    guest::call(c, base + L::kSetMovementStep, player, sp + 0x10, 0, 0, 0, sp);
}

bool airborne(uint64_t player) {
    if (!live(player)) return false;
    const uint64_t body = guest::rd<uint64_t>(player + L::kPlayerBody);
    return guest::ok(body, L::kBodyFlags + 2) && (guest::rd<uint16_t>(body + L::kBodyFlags) & L::kBodyAirborne) != 0;
}

bool standing_idle(uint64_t player) {
    return live(player) && guest::ok(player + L::kPlayerIdleFlag, 1) && guest::rd<uint8_t>(player + L::kPlayerIdleFlag) != 0;
}

void set_standing_idle(uint64_t player, bool idle) {
    if (live(player) && guest::ok(player + L::kPlayerIdleFlag, 1)) guest::wr<uint8_t>(player + L::kPlayerIdleFlag, idle ? 1 : 0);
}

uint8_t emote(uint64_t player) {
    if constexpr (L::kPlayerEmote == 0) return 0;
    return live(player) && guest::ok(player + L::kPlayerEmote, 1) ? guest::rd<uint8_t>(player + L::kPlayerEmote) : 0;
}

uint8_t emote(::Ctx* c, uint64_t base, uint64_t player) {
    if constexpr (L::kPlayerGetEmote == 0) return 0;
    if (!c || !base || !live(player)) return 0;
    return static_cast<uint8_t>(guest::call(c, base + L::kPlayerGetEmote, player) & 0xffu);
}

void set_emote(uint64_t player, uint8_t id) {
    if constexpr (L::kPlayerEmote != 0) {
        if (live(player) && guest::ok(player + L::kPlayerEmote, 1)) guest::wr<uint8_t>(player + L::kPlayerEmote, id);
    }
}

std::vector<uint8_t> look(uint64_t base, uint64_t player) {
    const uint64_t r = guest::deref(base + L::kSaveRoot);
    if (!live(player) || !guest::ok(r, L::kLookRecords + kSlots * L::kLookRecordSize)) return {};
    const uint32_t idx = guest::rd<uint32_t>(player + L::kPlayerLook + L::kLookIndex);
    if (idx >= kSlots) return {};
    const uint8_t* p = reinterpret_cast<const uint8_t*>(r + L::kLookRecords + idx * L::kLookRecordSize + L::kLookPayload);
    return std::vector<uint8_t>(p, p + L::kLookBytes);
}

bool dressed(const std::vector<uint8_t>& lk) {
    if (lk.size() != L::kLookBytes) return false;
    const auto first = lk.begin() + L::kLookStyles;
    return std::any_of(first, first + L::kLookStyleCount, [](uint8_t style) { return style != 0; });
}

std::vector<uint8_t> look_from_201(const std::vector<uint8_t>& old) {
    std::vector<uint8_t> now(L::kLookBytes);
    if (old.size() != L::kLookBytes201 || now.size() == old.size()) return {};
    // The game's reader takes every value by its name and leaves the places and stains 2.0.1a does not know at 0.
    std::copy_n(old.begin(), L::kLookColors201, now.begin());
    std::copy(old.begin() + L::kLookColors201, old.end(), now.begin() + L::kLookColors);
    // Two of the old hats are worn on the face now: the first moves there, the second is a hat with a face piece and stays a hat too.
    constexpr uint8_t kHatToFace = 7, kHatWithFace = 0x20;
    if (now[L::kLookHat] == kHatToFace) {
        now[L::kLookHat] = 0;
        now[L::kLookFace] = 1;
    } else if (now[L::kLookHat] == kHatWithFace) {
        now[L::kLookFace] = 2;
    }
    return now;
}

bool set_look(::Ctx* c, uint64_t base, uint64_t player, const std::vector<uint8_t>& lk) {
    const uint64_t r = guest::deref(base + L::kSaveRoot);
    if (!live(player) || lk.size() != L::kLookBytes || !guest::ok(r, L::kLookRecords + kSlots * L::kLookRecordSize)) return false;
    const uint32_t idx = guest::rd<uint32_t>(player + L::kPlayerLook + L::kLookIndex);
    if (idx >= kSlots) {
        NXLOG_W(kTag, "players: look of 0x%llx not set: its record index is %u", static_cast<unsigned long long>(player), idx);
        return false;
    }
    std::memcpy(reinterpret_cast<void*>(r + L::kLookRecords + idx * L::kLookRecordSize + L::kLookPayload), lk.data(), lk.size());
    guest::call(c, base + L::kLookLoad, player + L::kPlayerLook, 0);
    guest::call(c, base + L::kLookApply, player + L::kPlayerLook);
    return true;
}

void remove(::Ctx* c, uint64_t base, unsigned pm_slot) {
    const uint64_t m = manager(base);
    if (!m || pm_slot == 0 || pm_slot >= kSlots) return;
    const uint64_t ch = in_slot(base, pm_slot);
    if (!ch) {
        NXLOG_I(kTag, "players: PM slot %u is empty already (nothing to remove)", pm_slot);
        return;
    }
    const uint16_t id = guest::rd<uint16_t>(ch + L::kPlayerActorId);
    stop_path_searches(c, base, pm_slot);
    guest::call(c, base + L::kDeletePlayer, m, pm_slot);
    NXLOG_I(kTag, "players: PM slot %u (id 0x%x) removed; slot now 0x%llx, id count %d", pm_slot, id,
            static_cast<unsigned long long>(guest::deref(m + L::kManagerPlayer + 8 * pm_slot)), guest::rd<int32_t>(m + L::kManagerIdCount));
}

bool remake_own(::Ctx* c, uint64_t base, unsigned member) {
    const uint64_t m = manager(base);
    const uint64_t old = in_slot(base, 0);
    if (!m || !old) {
        NXLOG_W(kTag, "players: no own player to give member index %u", member);
        return false;
    }
    float p[4] = {};
    position(old, p);
    const unsigned was = member_index(old);
    stop_path_searches(c, base, 0);
    guest::call(c, base + L::kDeletePlayer, m, 0);
    const uint64_t ch = guest::call(c, base + L::kSpawnPlayer, m, 0, member, 1, 0);
    if (!live(ch)) {
        NXLOG_E(kTag, "players: own player deleted (member %u) but the game made none with member %u: 0x%llx", was, member,
                static_cast<unsigned long long>(ch));
        return false;
    }
    warp(c, base, ch, p);
    float q[4] = {};
    position(ch, q);
    NXLOG_I(kTag, "players: own player (PM slot 0) member %u -> %u: 0x%llx id 0x%x, local %d, init mode 0x%x, back at %.1f %.1f %.1f", was, member,
            static_cast<unsigned long long>(ch), guest::rd<uint16_t>(ch + L::kPlayerActorId), local(c, ch) ? 1 : 0, guest::rd<uint16_t>(ch + L::kPlayerInitMode),
            q[0], q[1], q[2]);
    return true;
}

}  // namespace nxrt::games::pkp::world::players
