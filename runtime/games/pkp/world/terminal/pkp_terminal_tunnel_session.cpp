// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: the native visitor session (pkp_terminal_tunnel_session.h).
#include "world/terminal/pkp_terminal_tunnel_session.h"

#include <atomic>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_session_byte.h"

namespace nxrt::games::pkp::world::terminal::tunnel_session {
namespace {

namespace L = layout;
using proto::kTag;

constexpr uint64_t kActivateWaitLogNs = 5000000000ull;    // invariant 7: log if activation waits past 5 s

struct State {
    uint64_t base = 0;
    std::atomic<bool> active{false};
    std::atomic<uint8_t> member{0xff};
    uint64_t wait_activate_start_ns = 0;
    uint64_t wait_activate_logged_ns = 0;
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

// The visitor session has two endpoints. Its host index must differ from self even when this visitor
// occupies member 0. Only the tunnel talks to the server. Player IDs and visitor permissions stay unchanged.
constexpr uint8_t host_index(uint8_t own) { return own == 0 ? 1 : 0; }

int on_member_count(::Ctx* c, uint64_t, void*) {
    if (!st().active.load(std::memory_order_acquire)) return 0;
    c->x[0] = 2;  // server + self
    return 1;
}

int on_member_connected(::Ctx* c, uint64_t, void*) {
    State& s = st();
    if (!s.active.load(std::memory_order_acquire)) return 0;
    const int8_t slot = static_cast<int8_t>(c->x[1] & 0xffu);
    const uint8_t own = s.member.load(std::memory_order_acquire);
    c->x[0] = (slot == host_index(own) || slot == own) ? 1 : 0;
    return 1;
}

int on_repl_state1(::Ctx* c, uint64_t, void*) {
    State& s = st();
    if (!s.active.load(std::memory_order_acquire)) return 0;
    const int8_t slot = static_cast<int8_t>(c->x[0] & 0xffu);
    const uint8_t own = s.member.load(std::memory_order_acquire);
    c->x[0] = (slot == host_index(own) || slot == own) ? 1 : 0;
    return 1;
}

thread_local int t_member_lookups = 0;

// Every caller of kKtglSessionOk dereferences the KTGL::Session* in x0 when it returns 1; return 0 on null. Except in a MemberLookup.
int on_ktgl_session_ok(::Ctx* c, uint64_t, void*) {
    if (!st().active.load(std::memory_order_acquire)) return 0;
    if (t_member_lookups) {
        c->x[0] = 1;
        return 1;
    }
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
    c->x[13] = L::kPermVisitorPattern;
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

int on_ability_flag_visitor(::Ctx* c, uint64_t, void*) {
    if (!st().active.load(std::memory_order_acquire)) return 0;
    // Clear bit 2 of GM+0x90 copy in w8 so member==0xff reads own R+kSaveAbilities directly.
    c->x[8] &= ~uint64_t{L::kSessionVisitor};
    return 0;
}

// The story's accessory of a creature: this player's flags are the world's, so the save is read as at home. The game draws it by itself then.
int on_story_hat_visitor(::Ctx* c, uint64_t, void*) {
    if (st().active.load(std::memory_order_acquire)) c->x[8] &= ~uint64_t{L::kSessionVisitor};
    return 0;
}

int on_menu_online_test(::Ctx* c, uint64_t, void*) {
    if (!st().active.load(std::memory_order_acquire)) return 0;
    c->x[0] = 1;
    NXLOG_I(kTag, "terminal tunnel: the pause menu opens with its online badge");
    return 0;
}

// Online the game asks the host's member record which add-on content the world may use (the gate to such an area among others). The dedicated
// server has no player and no record, and its world runs the same game files: this player's own content stands in its record.
void fill_host_add_ons(::Ctx* c, uint8_t host) {
    const uint64_t base = st().base, root = guest::deref(base + L::kSaveRoot), owned = guest::deref(base + L::kAddOns);
    const uint64_t bits = root + L::kMemberTable + uint64_t{host} * L::kMemberSize + L::kMemberAddOns;
    if (!L::kAddOnOwned || !root || !owned || !guest::ok(bits, 2)) return;
    uint16_t own = 0;
    const uint64_t sp = guest::scratch(c);
    for (uint32_t part = 1; part <= L::kAddOnLast; ++part)
        if (guest::call(c, base + L::kAddOnOwned, owned, part, 0, 0, 0, sp) & 0xffffffffu) own |= static_cast<uint16_t>(1u << part);
    guest::wr<uint16_t>(bits, own);
    NXLOG_I(kTag, "terminal tunnel: add-on parts of this world: 0x%04x", own);
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    State& s = st();
    s.base = base;
    s.active.store(false, std::memory_order_release);
    s.member.store(0xff, std::memory_order_release);
    hooks.add_entry(base + L::kNetSessionOk, &on_ret1);
    hooks.add_entry(base + L::kNetTick, &on_ret1);
    hooks.add_entry(base + L::kNetSessionAlive, &on_ret1);
    hooks.add_entry(base + L::kNetDropCheck, &on_ret1);
    hooks.add_entry(base + L::kNetOnlineCheck, &on_ret1);
    hooks.add_entry(base + L::kNetSessionError, &on_ret0);
    hooks.add_entry(base + L::kNetMemberCount, &on_member_count);
    hooks.add_entry(base + L::kNetMemberConnected, &on_member_connected);
    hooks.add_entry(base + L::kNetReplState1, &on_repl_state1);
    hooks.add_entry(base + L::kNetJoinSyncTick, &on_ret0);
    hooks.add_entry(base + L::kKtglSessionOk, &on_ktgl_session_ok);
    hooks.add_mid(base + L::kPermMaskStart, &on_perm_mask_start);
    hooks.add_mid(base + L::kPermMaskPattern, &on_perm_mask_pattern);
    if (L::kPermMaskDone) hooks.add_mid(base + L::kPermMaskDone, &on_perm_mask_done);
    hooks.add_mid(base + L::kAbilityFlagVisitorCheck, &on_ability_flag_visitor);
    if (L::kStoryHatVisitorCheck) hooks.add_mid(base + L::kStoryHatVisitorCheck, &on_story_hat_visitor);
    if (L::kMenuOnlineTest) hooks.add_mid(base + L::kMenuOnlineTest, &on_menu_online_test);
}

bool activate(::Ctx* c, uint8_t member) {
    State& s = st();
    const uint64_t gm = guest::deref(s.base + L::kGameState);
    const uint64_t nm = guest::deref(s.base + L::kNetManager);
    const uint64_t world = guest::deref(s.base + L::kWorld);
    if (!gm || !nm || !world || !guest::ok(gm + L::kStateSession, 1) ||
        !guest::ok(nm + L::kNetOwnIndex, 1) || !guest::ok(nm + L::kSendGateFlag, 1) ||
        !guest::ok(world + L::kWorldRequests, 10)) {
        const uint64_t now = qpc::now_ns();
        if (!s.wait_activate_start_ns) s.wait_activate_start_ns = now;
        if (now - s.wait_activate_start_ns >= kActivateWaitLogNs &&
            (!s.wait_activate_logged_ns || now - s.wait_activate_logged_ns >= kActivateWaitLogNs)) {
            s.wait_activate_logged_ns = now;
            NXLOG_W(kTag, "terminal tunnel: waiting %.1f s for GM/NM/World globals before visitor activation (gm=%d nm=%d world=%d)",
                    static_cast<double>(now - s.wait_activate_start_ns) / 1e9, gm != 0, nm != 0, world != 0);
        }
        return false;
    }
    s.wait_activate_start_ns = 0;
    s.wait_activate_logged_ns = 0;

    const uint8_t host = host_index(member);
    guest::wr<uint8_t>(nm + L::kNetHostIndex, host);
    guest::wr<uint8_t>(nm + L::kNetOwnIndex, member);
    guest::wr<uint8_t>(nm + L::kSendGateFlag, 0);
    guest::wr<uint8_t>(gm + L::kStateSession, static_cast<uint8_t>(L::kSessionOnline | L::kSessionVisitor));
    s.member.store(member, std::memory_order_release);
    s.active.store(true, std::memory_order_release);

    const uint64_t sp = guest::scratch(c, 0x200);
    guest::call(c, s.base + L::kPermMaskBuild, gm, 1, 0, 0, 0, sp);
    // The game's own pattern for a town differs from kPermVisitorPattern in three: these two, and the story, which a town has not in solo either.
    const uint32_t built = guest::rd<uint32_t>(gm + L::kGmMaskWord);
    guest::wr<uint32_t>(gm + L::kGmMaskWord, (built | 1u << L::kPermSaveMenu) & ~(1u << L::kPermOrders));
    write_session(gm, L::kSessionOnline | L::kSessionVisitor);
    guest::call(c, s.base + L::kReqQueueResetVisitor, world + L::kWorldRequests, 0, 0, 0, 0, sp);

    fill_host_add_ons(c, host);

    uint32_t mask_lo = 0;
    guest::read(gm + L::kGmMaskWord, mask_lo);
    log_session_byte(s.base, kTag);
    uint32_t world_kind = ~0u;
    guest::read(gm + L::kStateWorldKind, world_kind);
    NXLOG_I(kTag, "terminal tunnel: visitor session set (member=%u host index=%u mask=0x%08x, above it 0x%02x, session_bits=0x%02x, world kind %u)",
            unsigned(member), unsigned(host), mask_lo,
            static_cast<unsigned>(guest::rd<uint8_t>(gm + L::kGmMaskWord + 4)),
            static_cast<unsigned>(guest::rd<uint8_t>(gm + L::kStateSession)), world_kind);
    return true;
}

void reset_requests(::Ctx* c) {
    const State& s = st();
    const uint64_t world = guest::deref(s.base + L::kWorld);
    if (!active() || !world || !guest::ok(world + L::kWorldRequests, 10)) return;
    guest::call(c, s.base + L::kReqQueueResetVisitor, world + L::kWorldRequests, 0, 0, 0, 0, guest::scratch(c, 0x200));
}

void deactivate(::Ctx* c, bool stage_up) {
    State& s = st();
    s.member.store(0xff, std::memory_order_release);
    s.wait_activate_start_ns = 0;
    if (!s.active.exchange(false, std::memory_order_acq_rel) || !s.base) return;
    const uint64_t gm = guest::deref(s.base + L::kGameState);
    if (!gm || !guest::ok(gm + L::kStateSession, 1)) return;
    write_session(gm, 0);
    if (c && stage_up && L::kPermMaskBuild) guest::call(c, s.base + L::kPermMaskBuild, gm, 0, 0, 0, 0, guest::scratch(c));
}

MemberLookup::MemberLookup() { ++t_member_lookups; }
MemberLookup::~MemberLookup() { --t_member_lookups; }

bool active() { return st().active.load(std::memory_order_acquire); }
uint8_t member() { return st().member.load(std::memory_order_acquire); }

}  // namespace nxrt::games::pkp::world::terminal::tunnel_session
