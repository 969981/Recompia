// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: the native host session (pkp_world_tunnel_session.h).
#include "world/server/pkp_world_tunnel_session.h"

#include <array>
#include <atomic>
#include <bit>
#include <cstdio>
#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_session_byte.h"

namespace nxrt::games::pkp::world::server::tunnel_session {
namespace {

namespace L = layout;
using proto::kTag;

struct State {
    uint64_t base = 0;
    std::atomic<bool> active{false};
    std::atomic<uint8_t> seated_mask{0};  // bit i = visitor slot i (0..3) seated
    std::array<uint8_t, L::kAbilityBytes> last_abilities{};
    bool have_abilities = false;
};

State& st() {
    static State s;
    return s;
}

int on_ret1(::Ctx* c, uint64_t, void*) {
    if (!st().active.load(std::memory_order_acquire)) return 0;
    c->x[0] = 1;
    return 1;
}

int on_ret0(::Ctx* c, uint64_t, void*) {
    if (!st().active.load(std::memory_order_acquire)) return 0;
    c->x[0] = 0;
    return 1;
}

int on_member_count(::Ctx* c, uint64_t, void*) {
    State& s = st();
    if (!s.active.load(std::memory_order_acquire)) return 0;
    const uint8_t mask = s.seated_mask.load(std::memory_order_acquire);
    // Native member zero is present even when its body is unoccupied. Count it only once.
    c->x[0] = std::popcount(mask | 1u);
    return 1;
}

// Whether more than one player is online: it decides which of the daily challenges count. This server is a member of the session, not a player.
int on_several_players(::Ctx* c, uint64_t, void*) {
    static std::atomic<int> last{-1};
    State& s = st();
    if (!s.active.load(std::memory_order_acquire)) return 0;
    const int players = std::popcount(s.seated_mask.load(std::memory_order_acquire));
    if (last.exchange(players, std::memory_order_relaxed) != players)
        NXLOG_I(kTag, "challenges: %d players online: the daily challenges for %s count", players, players > 1 ? "several players" : "one player");
    c->x[0] = players > 1 ? 1 : 0;
    return 1;
}

int on_member_connected(::Ctx* c, uint64_t, void*) {
    State& s = st();
    if (!s.active.load(std::memory_order_acquire)) return 0;
    const int8_t slot = static_cast<int8_t>(c->x[1] & 0xffu);
    const uint8_t mask = s.seated_mask.load(std::memory_order_acquire);
    c->x[0] = (slot == 0 || (slot >= 1 && slot <= 3 && (mask & (1u << slot)))) ? 1 : 0;
    return 1;
}

int on_repl_state1(::Ctx* c, uint64_t, void*) {
    State& s = st();
    if (!s.active.load(std::memory_order_acquire)) return 0;
    const int8_t slot = static_cast<int8_t>(c->x[0] & 0xffu);
    const uint8_t mask = s.seated_mask.load(std::memory_order_acquire);
    c->x[0] = (slot == 0 || (slot >= 1 && slot <= 3 && (mask & (1u << slot)))) ? 1 : 0;
    return 1;
}

// Return 0 when KTGL::Session* is null so callers that probe session readiness before dereferencing it cleanly bail out.
int on_ktgl_session_ok(::Ctx* c, uint64_t, void*) {
    if (!st().active.load(std::memory_order_acquire)) return 0;
    if (c->x[0] != 0) return 0;
    c->x[0] = 0;
    return 1;
}

int on_perm_mask_start(::Ctx* c, uint64_t, void*) {
    if (!st().active.load(std::memory_order_acquire)) return 0;
    c->x[3] = 0;
    c->x[4] = 0;
    return 0;
}

int on_perm_mask_pattern(::Ctx* c, uint64_t, void*) {
    if (!st().active.load(std::memory_order_acquire)) return 0;
    c->x[13] = L::kPermHostPattern;
    return 0;
}

// The session bits, with the permission that lies in the same byte left as the game made it.
void write_session(uint64_t gm, unsigned bits) {
    const uint64_t at = gm + L::kStateSession;
    guest::wr<uint8_t>(at, static_cast<uint8_t>(bits | (guest::rd<uint8_t>(at) & L::kSessionKeeps)));
}

// The one permission the pattern does not reach.
int on_perm_mask_done(::Ctx* c, uint64_t, void*) {
    if (!st().active.load(std::memory_order_acquire)) return 0;
    const uint64_t at = c->x[19] + L::kGmMaskWord + L::kPermPhotoContest / 8;
    guest::wr<uint8_t>(at, static_cast<uint8_t>(guest::rd<uint8_t>(at) | 1u << L::kPermPhotoContest % 8));
    return 0;
}

}  // namespace

bool parse_uuid_bytes(const std::string& hex, uint8_t out[L::kUserIdSize]) {
    if (hex.size() != 2 * L::kUserIdSize) return false;
    for (size_t i = 0; i < L::kUserIdSize; ++i) {
        unsigned v = 0;
        if (std::sscanf(hex.c_str() + 2 * i, "%2x", &v) != 1) return false;
        out[i] = static_cast<uint8_t>(v);
    }
    return true;
}

void install(HookSet& hooks, uint64_t base) {
    State& s = st();
    s.base = base;
    s.active.store(false, std::memory_order_release);
    s.seated_mask.store(0, std::memory_order_release);
    hooks.add_entry(base + L::kNetSessionOk, &on_ret1);
    hooks.add_entry(base + L::kNetTick, &on_ret1);
    hooks.add_entry(base + L::kNetSessionAlive, &on_ret1);
    hooks.add_entry(base + L::kNetDropCheck, &on_ret1);
    hooks.add_entry(base + L::kNetOnlineCheck, &on_ret1);
    hooks.add_entry(base + L::kNetSessionError, &on_ret0);
    hooks.add_entry(base + L::kNetMemberCount, &on_member_count);
    hooks.add_entry(base + L::kNetMemberConnected, &on_member_connected);
    hooks.add_entry(base + L::kNetForEachMember, &on_ret0);
    hooks.add_entry(base + L::kNetReplState1, &on_repl_state1);
    hooks.add_entry(base + L::kNetJoinSyncTick, &on_ret0);
    hooks.add_entry(base + L::kNetSessionGuard63c, &on_several_players);
    hooks.add_entry(base + L::kKtglSessionOk, &on_ktgl_session_ok);
    hooks.add_mid(base + L::kPermMaskStart, &on_perm_mask_start);
    hooks.add_mid(base + L::kPermMaskPattern, &on_perm_mask_pattern);
    if (L::kPermMaskDone) hooks.add_mid(base + L::kPermMaskDone, &on_perm_mask_done);
}

bool active() { return st().active.load(std::memory_order_acquire); }

bool activate(::Ctx* c) {
    State& s = st();
    const uint64_t gm = guest::deref(s.base + L::kGameState);
    const uint64_t nm = guest::deref(s.base + L::kNetManager);
    const uint64_t world = guest::deref(s.base + L::kWorld);
    if (!gm || !nm || !world || !guest::ok(gm + L::kStateSession, 1) ||
        !guest::ok(nm + L::kNetOwnIndex, 1) || !guest::ok(nm + L::kSendGateFlag, 1) ||
        !guest::ok(world + L::kWorldRequests, 10))
        return false;

    guest::wr<uint8_t>(nm + L::kNetHostIndex, 0);
    guest::wr<uint8_t>(nm + L::kNetOwnIndex, 0);
    guest::wr<uint8_t>(nm + L::kSendGateFlag, 0);
    guest::wr<uint8_t>(gm + L::kStateSession, static_cast<uint8_t>(L::kSessionOnline | L::kSessionHost));
    s.active.store(true, std::memory_order_release);

    // On 3.0.0, stage-ready skips setting the 14 ability emote flags (ids 117..130) once online; older saves lack them.
    if constexpr (kGameBuild >= 300) {
        const uint64_t root = guest::deref(s.base + L::kSaveRoot);
        if (root && guest::ok(root + L::kEmoteKnown + 117, 14)) {
            unsigned migrated = 0;
            for (uint32_t id = 117; id <= 130; ++id) {
                const uint64_t at = root + L::kEmoteKnown + id;
                const uint8_t b = guest::rd<uint8_t>(at);
                if (!(b & 1)) {
                    guest::wr<uint8_t>(at, static_cast<uint8_t>(b | 1));
                    ++migrated;
                }
            }
            if (migrated) NXLOG_I(kTag, "server tunnel: migrated %u ability emote flags (ids 117..130) for 3.0.0", migrated);
        }
    }

    const uint64_t sp = guest::scratch(c, 0x200);
    guest::call(c, s.base + L::kPermMaskBuild, gm, 1, 1, 0, 0, sp);
    write_session(gm, L::kSessionOnline | L::kSessionHost);
    for (unsigned slot = 0; slot < L::kMemberCount; ++slot)
        guest::call(c, s.base + L::kReqQueueResetHost, world + L::kWorldRequests, slot, 0, 0, 0, sp);

    uint32_t mask_lo = 0;
    guest::read(gm + L::kGmMaskWord, mask_lo);
    const uint8_t sess_bits = guest::rd<uint8_t>(gm + L::kStateSession);
    log_session_byte(s.base, kTag);
    NXLOG_I(kTag, "server tunnel: HOST ACTIVE (mask=0x%08x, above it 0x%02x, session=0x%02x)",
            mask_lo, static_cast<unsigned>(guest::rd<uint8_t>(gm + L::kGmMaskWord + 4)), static_cast<unsigned>(sess_bits));
    return true;
}

bool deactivate(::Ctx* c, bool stage_up, const char* why) {
    State& s = st();
    const bool was = s.active.exchange(false, std::memory_order_acq_rel);
    s.have_abilities = false;
    if (!was) return false;
    if (s.base) {
        const uint64_t gm = guest::deref(s.base + L::kGameState);
        if (gm && guest::ok(gm + L::kStateSession, 1)) {
            write_session(gm, 0);
            if (c && stage_up && L::kPermMaskBuild)
                guest::call(c, s.base + L::kPermMaskBuild, gm, 0, 0, 0, 0, guest::scratch(c));
        }
    }
    NXLOG_I(kTag, "server tunnel: HOST DEACTIVATED (%s)", why);
    return true;
}

void set_seated(unsigned slot, bool seated) {
    if (slot >= L::kMemberCount) return;
    const uint8_t bit = static_cast<uint8_t>(1u << slot);
    if (seated) st().seated_mask.fetch_or(bit, std::memory_order_acq_rel);
    else st().seated_mask.fetch_and(static_cast<uint8_t>(~bit), std::memory_order_acq_rel);
}

void clear_seated() { st().seated_mask.store(0, std::memory_order_release); }

void sync_member(unsigned slot, const std::string& uuid) {
    const uint64_t base = st().base;
    // VisitorIdentity lends row zero to the acting player only for the duration of the request.
    if (slot == 0 || slot >= L::kMemberCount) return;
    const uint64_t r = guest::deref(base + L::kSaveRoot);
    if (!r) return;
    const uint64_t entry = r + L::kMemberTable + uint64_t{slot} * L::kMemberSize;
    if (!guest::ok(entry, L::kMemberSize)) return;
    uint8_t uid[L::kUserIdSize]{};
    if (parse_uuid_bytes(uuid, uid))
        std::memcpy(reinterpret_cast<void*>(entry + L::kMemberUserId), uid, sizeof uid);
    if (L::kMemberAbilityFlags && guest::ok(r + L::kSaveAbilities, L::kAbilityBytes))
        std::memcpy(reinterpret_cast<void*>(entry + L::kMemberAbilityFlags),
                    reinterpret_cast<const void*>(r + L::kSaveAbilities), L::kAbilityBytes);
}

bool abilities_changed() {
    State& s = st();
    const uint64_t r = guest::deref(s.base + L::kSaveRoot);
    if (!r || !guest::ok(r + L::kSaveAbilities, L::kAbilityBytes)) return false;
    std::array<uint8_t, L::kAbilityBytes> cur{};
    std::memcpy(cur.data(), reinterpret_cast<const void*>(r + L::kSaveAbilities), L::kAbilityBytes);
    if (s.have_abilities && cur == s.last_abilities) return false;
    s.last_abilities = cur;
    s.have_abilities = true;
    return true;
}

}  // namespace nxrt::games::pkp::world::server::tunnel_session
