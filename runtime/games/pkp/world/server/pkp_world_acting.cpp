// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the acting scope (pkp_world_acting.h).
#include "world/server/pkp_world_acting.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <set>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_language.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_bodies.h"
#include "world/server/pkp_world_player_data.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::acting {
namespace {

using proto::kTag;
namespace L = layout;
constexpr double kSwapLogIntervalS = 2.0;

int g_current_slot = -1;
int g_current_into = -1;
uint64_t g_server_own_body = 0;
uint64_t g_acting_body = 0;        // the acting body of the innermost open scope (0 outside any)
int g_last_log_slot = -1;
int g_last_log_into = -1;
double g_last_log_s = 0.0;
constexpr size_t kMaxLoggedCallers = 256;
std::set<std::pair<uint64_t, int>> g_is_local_callers;   // (caller, slot) whose first is-local answer in a scope was logged
unsigned g_is_local_unlogged = 0;
std::set<std::pair<uint64_t, int>> g_member_callers;     // (caller, slot) whose first member answer in a scope was logged

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

uint64_t slot_ptr(uint64_t pm, unsigned slot) { return pm + L::kManagerPlayer + 8ull * slot; }

bool parse_uuid(const std::string& u, uint8_t out[L::kUserIdSize]) {
    if (u.size() != 2 * L::kUserIdSize) return false;
    for (size_t i = 0; i < L::kUserIdSize; ++i) {
        unsigned v = 0;
        if (std::sscanf(u.c_str() + 2 * i, "%2x", &v) != 1) return false;
        out[i] = static_cast<uint8_t>(v);
    }
    return true;
}

size_t copy_utf8(char* dst, size_t max_bytes, const std::string& src) {
    size_t n = src.size() < max_bytes ? src.size() : max_bytes;
    while (n < src.size() && n && (static_cast<uint8_t>(src[n]) & 0xc0) == 0x80) --n;
    if (n) std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
    return n;
}

// H18: log-only midhook at 0x4dbcbc inside 0x4db9f4 ("Wanna move in here?") where w8 (creature leader actor id)
// is compared with w9 ([PM+0x30]+0x27fe). Proves lane-1 scopes expose the acting player's body at PM+0x30.
int on_move_in_leader_cmp(::Ctx* c, uint64_t, void*) {
    if (g_current_slot < 0) return 0;
    const uint16_t creature_leader = static_cast<uint16_t>(c->x[8] & 0xffff);
    const uint16_t pm0_actor = static_cast<uint16_t>(c->x[9] & 0xffff);
    NXLOG_I(kTag, "acting: move-in follower test 0x4dbcbc (slot %d, lane %d): creature_leader=0x%x vs [PM+0x30]+0x27fe=0x%x -> %s",
            g_current_slot, g_current_into, creature_leader, pm0_actor, creature_leader == pm0_actor ? "MATCH" : "MISMATCH");
    return 0;
}

// The game's own answer of 0x2e3d9c from the fields (layout kIsLocalPlayer).
bool fields_say_local(uint64_t a) {
    const uint32_t mode = guest::rd<uint32_t>(a + L::kPlayerMode);
    return mode == 0 || (mode == 1 && guest::rd<uint8_t>(a + L::kPlayerModeByte) == 1);
}

void log_is_local(::Ctx* c, uint64_t base, uint64_t a, bool answer, bool game) {
    const uint64_t caller = c->x[30] - base;
    if (g_is_local_callers.size() >= kMaxLoggedCallers) {
        ++g_is_local_unlogged;
        return;
    }
    if (!g_is_local_callers.insert({caller, g_current_slot}).second) return;
    NXLOG_I(kTag, "acting: is-local 0x2e3d9c from main+0x%llx (slot %d, lane %d): %s 0x%llx -> %d (the game's fields say %d; %u answers not logged)",
            static_cast<unsigned long long>(caller), g_current_slot, g_current_into, a == g_acting_body ? "acting body" : "server's own body",
            static_cast<unsigned long long>(a), answer ? 1 : 0, game ? 1 : 0, g_is_local_unlogged);
}

uint64_t g_hook_base = 0;

// #1267: offline, "this process's own player" (vt+0x200) is PM slot 0's body by its PM-slot field, which the PM swap does not change, so
// every own-player test failed for players 2-4 inside their scope (the talk's invite 0x657a20 -> 0x658fc0, the leave 0x659588 -> 0x658aa0,
// walk-over pickup 0x3fb9e0, tool eligibility 0x40a6e8, pull-back 0x4e794c and the rest of R2 group E). Inside a scope the acting body is
// the own player and the server's own body is not; outside a scope, and for every other body, the game answers.
int on_is_local(::Ctx* c, uint64_t, void*) {
    if (g_current_slot < 0 || !g_acting_body) return 0;
    const uint64_t a = c->x[0];
    if (a != g_acting_body && a != g_server_own_body) return 0;
    const bool answer = a == g_acting_body;
    log_is_local(c, g_hook_base, a, answer, fields_say_local(a));
    c->x[0] = answer ? 1 : 0;
    return 1;
}

// vt+0x1f8 (actor, w1 pad) calls vt+0x200; it keeps the fields' answer for the two bodies the scope changes, so the position and heading
// getters (pad 0: the save copy when local) and the pad-bound code see each body as the game set it up.
int on_is_local_pad(::Ctx* c, uint64_t, void*) {
    const uint64_t a = c->x[0];
    if (g_current_slot < 0 || !g_acting_body || (a != g_acting_body && a != g_server_own_body)) return 0;
    const uint8_t pad = guest::rd<uint8_t>(a + L::kPlayerModeByte);
    c->x[0] = pad == static_cast<uint8_t>(c->x[1] & 0xff) && fields_say_local(a) ? 1 : 0;
    return 1;
}

// the game knows its own user id and answers it with its own member index, the server's. Inside a scope that id is the acting
// player's, so "Follow me!" in a talk made the creature follow the server's own body, which nobody plays. The acting player's index is what
// the member table says for the same id outside a scope.
int on_member_of_user(::Ctx* c, uint64_t, void*) {
    if (g_current_slot < 0 || !g_acting_body || g_acting_body == g_server_own_body || !guest::ok(c->x[0], L::kUserIdSize)) return 0;
    uint8_t acting[L::kUserIdSize]{};
    if (!parse_uuid(player_data::uuid(static_cast<unsigned>(g_current_slot)), acting) ||
        std::memcmp(reinterpret_cast<const void*>(c->x[0]), acting, sizeof acting) != 0)
        return 0;
    const unsigned member = players::member_index(g_acting_body);
    if (member >= players::kSlots) return 0;
    const uint64_t caller = c->x[30] - g_hook_base;
    if (g_member_callers.size() < kMaxLoggedCallers && g_member_callers.insert({caller, g_current_slot}).second)
        NXLOG_I(kTag, "acting: member of the speaker's user id, asked from main+0x%llx (slot %d, lane %d): %u, not the server's own",
                static_cast<unsigned long long>(caller), g_current_slot, g_current_into, member);
    c->x[0] = member;
    return 1;
}

}  // namespace

VisitorIdentity::VisitorIdentity(uint64_t base, unsigned slot, const std::string& uuid) {
    if (slot != 0) {
        valid_ = true;
        return;
    }
    uint8_t uid[L::kUserIdSize]{};
    const uint64_t root = guest::deref(base + L::kSaveRoot);
    if (!parse_uuid(uuid, uid) || !guest::ok(root, L::kSaveRootSize) || !bodies::applied_body(slot, uuid)) {
        NXLOG_W(kTag, "acting: member zero could not bind the visitor's character");
        return;
    }
    const auto look = bodies::visitor_look(slot);
    const auto pp = player_data::pp_for(uuid);
    root_ = root;
    auto bind = [root](uint64_t offset, auto& saved, const uint8_t* replacement) {
        auto* row = reinterpret_cast<uint8_t*>(root + offset);
        std::memcpy(saved.data(), row, saved.size());
        if (replacement) std::memcpy(row, replacement, saved.size());
    };
    bind(L::kMemberTable + L::kMemberUserId, member_, uid);
    bind(L::kMemberTable + L::kMemberAbilityFlags, flags_, reinterpret_cast<const uint8_t*>(root + L::kSaveAbilities));
    bind(L::kSlotUuids, honey_, uid);
    bind(L::kLookRecords + L::kLookPayload, look_, look.size() == look_.size() ? look.data() : nullptr);
    pp_ = guest::rd<uint16_t>(root + L::kSaveSkills + L::kSkillPP);
    if (pp) guest::wr<uint16_t>(root + L::kSaveSkills + L::kSkillPP, *pp);
    valid_ = true;
}

VisitorIdentity::~VisitorIdentity() {
    if (!root_) return;
    auto restore = [this](uint64_t offset, const auto& saved) {
        std::memcpy(reinterpret_cast<void*>(root_ + offset), saved.data(), saved.size());
    };
    restore(L::kMemberTable + L::kMemberUserId, member_);
    restore(L::kMemberTable + L::kMemberAbilityFlags, flags_);
    restore(L::kSlotUuids, honey_);
    restore(L::kLookRecords + L::kLookPayload, look_);
    guest::wr<uint16_t>(root_ + L::kSaveSkills + L::kSkillPP, pp_);
}

void install(HookSet& hooks, uint64_t base) {
    g_hook_base = base;
    g_is_local_callers.clear();
    g_is_local_unlogged = 0;
    g_member_callers.clear();
    hooks.add_mid(base + L::kMoveInLeaderCmp, &on_move_in_leader_cmp);
    hooks.add_entry(base + L::kIsLocalPlayer, &on_is_local);
    hooks.add_entry(base + L::kIsLocalPad, &on_is_local_pad);
    if (L::kMemberOfUserId) hooks.add_entry(base + L::kMemberOfUserId, &on_member_of_user);
    NXLOG_I(kTag, "acting: identity swap active (49 B R+0x%llx + lane-1 PM[0] alias; 0x4dbcbc test hook installed); is-local 0x%llx answers "
                  "for the acting body inside a scope, local-pad 0x%llx keeps the fields' answer",
            static_cast<unsigned long long>(L::kOwnPlayerName), static_cast<unsigned long long>(L::kIsLocalPlayer),
            static_cast<unsigned long long>(L::kIsLocalPad));
}

void stop() {}

bool enter(uint64_t base, unsigned slot, const bag::Contents& player_bag, Scope* s, std::string* why, unsigned into) {
    *s = Scope{};
    s->slot = slot;
    s->into = into;
    const uint64_t pm = players::manager(base);
    s->own_body = players::in_slot(base, into);
    s->body = players::in_slot(base, slot);
    // An empty PM slot `into` (no player seated there; never slot 0, the server's own body) takes the body as it is: the swap leaves
    // the player's own slot empty for the scope.
    if (!pm || (!s->own_body && into == 0) || !s->body || into >= players::kSlots) {
        *why = !pm ? "no player manager" : !s->own_body ? "no body in PM slot " + std::to_string(into) : "no server body in the player's slot";
        return false;
    }
    const std::string u = player_data::uuid(slot);
    if (slot == 0) {
        s->visitor = std::make_unique<VisitorIdentity>(base, slot, u);
        if (!s->visitor->valid()) {
            *why = "the server body is not bound to this visitor";
            return false;
        }
    }
    if (!bag::read(base, &s->own_bag) || !bag::write(base, player_bag)) {
        s->visitor.reset();
        *why = "the bag could not be swapped in";
        return false;
    }
    for (unsigned i = 0; i < players::kSlots; ++i) s->saved_pm[i] = players::in_slot(base, i);
    if (into == 0) {
        if (slot != 0) {
            guest::wr<uint64_t>(slot_ptr(pm, 0), s->body);
            guest::wr<uint64_t>(slot_ptr(pm, slot), s->saved_pm[0]);
            s->swapped = true;
        }
    } else {
        // H18: lane-1 (and any non-0 `into`) talks read both PM[into] (lane-aware code) and PM[0] (legacy single-player
        // tests such as 0x4db9f4 "Wanna move in here?" and 0x784800 passcode owner via 0x2816b0(0)). Put the acting body
        // in both PM[0] and PM[into], while keeping the server's own body (saved_pm[0]) in a free/vacated slot so
        // 0x281360(PM, &own_id) (used by H17 follower leave) still resolves it.
        std::array<uint64_t, players::kSlots> next = s->saved_pm;
        next[0] = s->body;
        next[into] = s->body;
        if (slot != 0 && slot != into) next[slot] = 0;
        auto place_displaced = [&](uint64_t ptr) {
            if (!ptr || ptr == s->body) return;
            for (unsigned i = 0; i < players::kSlots; ++i)
                if (next[i] == ptr) return;
            if (slot >= 2 && next[slot] == 0) {
                next[slot] = ptr;
                return;
            }
            for (unsigned i = 0; i < players::kSlots; ++i)
                if (i != 0 && i != into && next[i] == 0) {
                    next[i] = ptr;
                    return;
                }
        };
        place_displaced(s->saved_pm[0]);
        place_displaced(s->saved_pm[into]);
        for (unsigned i = 0; i < players::kSlots; ++i) guest::wr<uint64_t>(slot_ptr(pm, i), next[i]);
        s->swapped = true;
    }
    // H18 (PLAN 3.5): swap the 49 B identity block (R + 0x13d3a68: 33 B m_PlayerName + 16 B m_UserID at 0x13d3a89)
    // so 0x2cfc88 (offline arm) and every inline reader of R+0x13d3a89 see the acting player's UUID and name.
    const uint64_t r = guest::deref(base + L::kSaveRoot);
    uint8_t uid[L::kUserIdSize]{};
    if (r && guest::ok(r + L::kOwnPlayerName, L::kOwnIdentityBytes) && parse_uuid(u, uid)) {
        std::memcpy(s->own_identity.data(), reinterpret_cast<const void*>(r + L::kOwnPlayerName), L::kOwnIdentityBytes);
        std::array<uint8_t, L::kOwnIdentityBytes> act{};
        // the join name only (who() is the log label "name uuid8 (slot N)", which NPCs then said); cut at a UTF-8 lead byte
        const std::string name = player_data::name(slot);
        const size_t nlen = copy_utf8(reinterpret_cast<char*>(act.data()), L::kOwnPlayerNameSize - 1, name);
        static int s_identity_logs = 0;
        if (++s_identity_logs <= 8)
            NXLOG_I(kTag, "acting: identity of slot %u in: name '%.*s' (%zu of %zu bytes), uuid %.8s", slot, static_cast<int>(nlen), name.data(), nlen,
                    name.size(), u.c_str());
        std::memcpy(act.data() + L::kOwnPlayerNameSize, uid, L::kUserIdSize);
        std::memcpy(reinterpret_cast<void*>(r + L::kOwnPlayerName), act.data(), L::kOwnIdentityBytes);
        s->identity_swapped = true;

        // Text name tags resolve the own user id via the active language slot of kPlayerNameTable, not kOwnPlayerName.
        const uint32_t lang = language::index(base);
        const uint64_t tbl_at = r + L::kPlayerNameTable + uint64_t{lang} * L::kPlayerNameTableStride;
        if (lang < L::kPlayerNameLangs && guest::ok(tbl_at, L::kPlayerNameTableStride)) {
            std::memcpy(s->own_name_slot.data(), reinterpret_cast<const void*>(tbl_at), L::kPlayerNameTableStride);
            std::array<uint8_t, L::kPlayerNameTableStride> slot_entry{};
            copy_utf8(reinterpret_cast<char*>(slot_entry.data()), L::kPlayerNameRawStride - 1, name);
            std::memcpy(slot_entry.data() + L::kPlayerNameLangOff, &lang, sizeof lang);
            std::memcpy(reinterpret_cast<void*>(tbl_at), slot_entry.data(), L::kPlayerNameTableStride);
            s->name_slot_swapped = true;
            s->name_slot_lang = lang;
        }

        // With kOwnUserId temporarily holding the acting player's UUID, tags that look up the displaced world owner (or another
        // seated player, e.g. who befriended a creature) fall through to kKnownPlayers. Place any missing entries temporarily.
        const uint64_t known_base = r + L::kKnownPlayers;
        if (guest::ok(known_base, uint64_t{L::kKnownPlayerCount} * L::kKnownPlayerStride)) {
            auto add_known = [&](const uint8_t entry_uid[L::kUserIdSize], const std::string& entry_name) {
                if (entry_name.empty() || s->saved_known_count >= s->saved_known.size()) return;
                bool zero = true;
                for (size_t i = 0; i < L::kUserIdSize; ++i)
                    if (entry_uid[i]) {
                        zero = false;
                        break;
                    }
                if (zero || std::memcmp(entry_uid, uid, L::kUserIdSize) == 0) return;
                int free_idx = -1, existing_bad = -1;
                for (uint32_t i = 0; i < L::kKnownPlayerCount; ++i) {
                    const uint64_t at = known_base + uint64_t{i} * L::kKnownPlayerStride;
                    if (std::memcmp(reinterpret_cast<const void*>(at), entry_uid, L::kUserIdSize) == 0) {
                        if (guest::rd<uint8_t>(at + L::kKnownPlayerNameOff) != 0 &&
                            guest::rd<uint32_t>(at + L::kKnownPlayerLangOff) < language::kCount)
                            return;
                        existing_bad = static_cast<int>(i);
                        break;
                    }
                    if (free_idx < 0) {
                        bool empty = true;
                        for (size_t b = 0; b < L::kUserIdSize; ++b)
                            if (guest::rd<uint8_t>(at + b)) {
                                empty = false;
                                break;
                            }
                        if (empty) free_idx = static_cast<int>(i);
                    }
                }
                const uint32_t idx = existing_bad >= 0 ? static_cast<uint32_t>(existing_bad)
                                   : free_idx >= 0     ? static_cast<uint32_t>(free_idx)
                                                       : L::kKnownPlayerCount - 1 - s->saved_known_count;
                const uint64_t at = known_base + uint64_t{idx} * L::kKnownPlayerStride;
                auto& sv = s->saved_known[s->saved_known_count++];
                sv.index = idx;
                std::memcpy(sv.bytes.data(), reinterpret_cast<const void*>(at), L::kKnownPlayerStride);
                std::array<uint8_t, L::kKnownPlayerStride> row{};
                std::memcpy(row.data(), entry_uid, L::kUserIdSize);
                copy_utf8(reinterpret_cast<char*>(row.data() + L::kKnownPlayerNameOff), L::kPlayerNameRawStride - 1, entry_name);
                std::memcpy(row.data() + L::kKnownPlayerLangOff, &lang, sizeof lang);
                std::memcpy(reinterpret_cast<void*>(at), row.data(), L::kKnownPlayerStride);
            };
            const char* displaced_p = reinterpret_cast<const char*>(s->own_identity.data());
            std::string displaced_name(displaced_p, strnlen(displaced_p, L::kOwnPlayerNameSize - 1));
            if (displaced_name.empty() && s->name_slot_swapped) {
                const char* tp = reinterpret_cast<const char*>(s->own_name_slot.data());
                displaced_name.assign(tp, strnlen(tp, L::kPlayerNameRawStride - 1));
            }
            add_known(s->own_identity.data() + L::kOwnPlayerNameSize, displaced_name);
            for (unsigned ps = 0; ps < players::kSlots; ++ps) {
                if (ps == slot || !player_data::seated(ps)) continue;
                uint8_t puid[L::kUserIdSize]{};
                if (parse_uuid(player_data::uuid(ps), puid)) add_known(puid, player_data::name(ps));
            }
        }
    }
    if constexpr (L::kPlayerRoomState != 0) {
        if (r && guest::ok(r + L::kHouseInside, 4) && guest::ok(s->body + L::kPlayerRoomState, L::kPlayerRoomId + 1)) {
            s->saved_house_inside = guest::rd<uint32_t>(r + L::kHouseInside);
            const uint32_t room = guest::rd<uint8_t>(s->body + L::kPlayerRoomState + L::kPlayerRoomId);
            if (room != s->saved_house_inside) {
                guest::wr<uint32_t>(r + L::kHouseInside, room);
                s->house_inside_swapped = true;
            }
        }
    }
    s->prev_slot = g_current_slot;
    s->prev_into = g_current_into;
    s->prev_own = g_server_own_body;
    s->prev_body = g_acting_body;
    g_current_slot = static_cast<int>(slot);
    g_current_into = static_cast<int>(into);
    g_acting_body = s->body;
    if (!g_server_own_body) g_server_own_body = s->saved_pm[0];
    s->ok = true;

    const double t = now_s();
    if (g_last_log_slot != static_cast<int>(slot) || g_last_log_into != static_cast<int>(into) || t - g_last_log_s >= kSwapLogIntervalS) {
        g_last_log_slot = static_cast<int>(slot);
        g_last_log_into = static_cast<int>(into);
        g_last_log_s = t;
        s->logged = true;
        NXLOG_I(kTag, "acting: swap IN  slot=%u lane=%u body=0x%llx (pm_swapped=%d pm0_aliased=%d id49_swapped=%d uuid=%s)",
                slot, into, static_cast<unsigned long long>(s->body), s->swapped ? 1 : 0, into != 0 ? 1 : 0, s->identity_swapped ? 1 : 0,
                u.empty() ? "-" : u.substr(0, 8).c_str());
    }
    return true;
}

void leave(uint64_t base, Scope& s, bag::Contents* after) {
    if (!s.ok) return;
    g_current_slot = s.prev_slot;
    g_current_into = s.prev_into;
    g_server_own_body = s.prev_own;
    g_acting_body = s.prev_body;
    if (s.identity_swapped || s.name_slot_swapped || s.saved_known_count || s.house_inside_swapped) {
        const uint64_t r = guest::deref(base + L::kSaveRoot);
        if (r) {
            if (s.house_inside_swapped && guest::ok(r + L::kHouseInside, 4))
                guest::wr<uint32_t>(r + L::kHouseInside, s.saved_house_inside);
            if (s.saved_known_count && guest::ok(r + L::kKnownPlayers, uint64_t{L::kKnownPlayerCount} * L::kKnownPlayerStride)) {
                for (uint32_t k = s.saved_known_count; k > 0; --k) {
                    const auto& sv = s.saved_known[k - 1];
                    std::memcpy(reinterpret_cast<void*>(r + L::kKnownPlayers + uint64_t{sv.index} * L::kKnownPlayerStride),
                                sv.bytes.data(), L::kKnownPlayerStride);
                }
            }
            if (s.name_slot_swapped) {
                const uint64_t tbl_at = r + L::kPlayerNameTable + uint64_t{s.name_slot_lang} * L::kPlayerNameTableStride;
                if (guest::ok(tbl_at, L::kPlayerNameTableStride))
                    std::memcpy(reinterpret_cast<void*>(tbl_at), s.own_name_slot.data(), L::kPlayerNameTableStride);
            }
            if (s.identity_swapped && guest::ok(r + L::kOwnPlayerName, L::kOwnIdentityBytes))
                std::memcpy(reinterpret_cast<void*>(r + L::kOwnPlayerName), s.own_identity.data(), L::kOwnIdentityBytes);
        }
    }
    s.visitor.reset();
    bag::read(base, after);
    bag::write(base, s.own_bag);
    if (s.swapped) {
        const uint64_t pm = players::manager(base);
        for (unsigned i = 0; i < players::kSlots; ++i) guest::wr<uint64_t>(slot_ptr(pm, i), s.saved_pm[i]);
    }
    if (s.logged) {
        NXLOG_I(kTag, "acting: swap OUT slot=%u lane=%u (pm_restored=%d id49_restored=%d)",
                s.slot, s.into, s.swapped ? 1 : 0, s.identity_swapped ? 1 : 0);
    }
    s.ok = false;
}

int current_slot() { return g_current_slot; }
int current_into() { return g_current_into; }
uint64_t server_own_body(uint64_t base) { return g_server_own_body ? g_server_own_body : players::in_slot(base, 0); }
uint64_t acting_body() { return g_acting_body; }

}  // namespace nxrt::games::pkp::world::server::acting
