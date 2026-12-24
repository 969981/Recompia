// SPDX-License-Identifier: GPL-3.0-or-later
// contextual liquid uptake and release on the visitor (pkp_terminal_liquid.h).
#include "world/terminal/pkp_terminal_liquid.h"

#include <chrono>
#include <cmath>
#include <cstdint>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_cells.h"
#include "world/shared/pkp_world_placing.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_trace.h"
#include "world/terminal/pkp_terminal_input.h"
#include "world/terminal/pkp_terminal_tunnel.h"
#include "world/terminal/pkp_terminal_wall.h"

extern "C" bool pkp_terminal_applying();

namespace nxrt::games::pkp::world::terminal::liquid {
namespace {

namespace L = layout;

uint64_t g_base = 0;

// One liquid uptake or release writer call, admitted on the visitor so the game's own visitor arm can build its ChangeBlock message.
// The client transform already sends every local commit arm to the native restore for a visitor. The online query, visitor bits and
// send gate are observed, never forced. Nothing is written locally.
struct Capture {
    const ::Ctx* ctx;
    uint64_t lr, writer_fp, descriptor;
    uint16_t desired;
    bool uptake, logged;
    unsigned session, gate;
    uint32_t serial, hand_state;
    uint16_t hand_item;
    bool online_query = false, visitor_check = false;
    uint32_t online_input = 0, session_bits = 0;
    unsigned built = 0, mismatched = 0, sent = 0, unsent = 0;
};
thread_local Capture liquid{};

// Game thread only (the writer and its sender run there).
uint32_t g_serial = 0;

const char* origin_name(bool uptake) { return uptake ? "uptake" : "release"; }

bool liquid_origin(uint64_t lr, bool* uptake) {
    if (!g_base || !L::kLiquidUptakeReturn) return false;
    *uptake = lr == g_base + L::kLiquidUptakeReturn;
    return *uptake || lr == g_base + L::kLiquidReleaseReturn;
}

// How many edits a held ability asks for, at most one line a second: a repeat for a cell whose answer is still on its way is sent and refused.
void count_sends(bool queued) {
    using clock = std::chrono::steady_clock;
    static clock::time_point since{};
    static unsigned sent = 0, unsent = 0;
    ++(queued ? sent : unsent);
    const auto now = clock::now();
    if (now - since < std::chrono::seconds(1)) return;
    trace::activity(trace::client, "liquid edits since the last line: %u queued, %u not queued", sent, unsent);
    since = now;
    sent = unsent = 0;
}

// Sends the built message. Without live terrain the capture stays dry, as before protocol 52.
void send(const ::Ctx* c, uint64_t msg) {
    if (!input::live_terrain_ready()) {
        ++liquid.unsent;
        return;
    }
    auto* mut_c = const_cast<::Ctx*>(c);
    const tunnel::OutboundLiquidScope scope(liquid.uptake ? proto::kLiquidUptake : proto::kLiquidRelease, liquid.serial,
                                            liquid.hand_state, liquid.hand_item);
    const auto result = guest::call(mut_c, g_base + L::kSendToHost, msg, 0, 0, 0, 0, guest::scratch(mut_c, 0x400));
    // Counted from the tunnel's own queue decision, not from the native send's return.
    const bool queued = scope.queued();
    ++(queued ? liquid.sent : liquid.unsent);
    count_sends(queued);
    if (liquid.logged)
        trace::activity(trace::client, "liquid capture %s serial=%u %s (tunnel seq=%u, native send result=%llu)",
                        origin_name(liquid.uptake), liquid.serial,
                        queued ? "queued" : "not queued: the tunnel refused it", scope.seq(),
                        static_cast<unsigned long long>(result));
}

}  // namespace

void install(uint64_t base) { g_base = base; }

// The liquid uptake and release reach the cell writer. Log their inputs before any decision (first 16 per origin, then every 100th)
// with the own hand state, the live cell the request would replace (block id and upper bits, part
// byte) and the own body's reach to it. pkp_liquid_begin decides admission; nothing is written or sent here.
void log_writer(const ::Ctx* c) {
    bool uptake = false;
    if (!liquid_origin(c->x[30], &uptake)) return;
    static uint64_t hits[2] = {};
    const uint64_t n = ++hits[uptake ? 0 : 1];
    if (n > 16 && n % 100) return;
    const uint64_t d = c->x[6];
    const bool desc = guest::ok(d, L::kEditDescriptorSize);
    const uint64_t gm = guest::deref(g_base + L::kGameState);
    const unsigned session = gm && guest::ok(gm + L::kStateSession, 1) ? guest::rd<uint8_t>(gm + L::kStateSession) : 0xffu;
    const uint64_t own = players::in_slot(g_base, 0);
    const auto hand = players::hand(own);
    const int x = int32_t(c->x[1]), y = int32_t(c->x[2]), z = int32_t(c->x[3]);
    uint16_t live = 0;
    uint8_t part = 0;
    const bool cell = cells::read(cells::world(g_base), x, y, z, &live, &part);
    float body[4] = {};
    const float reach2 = own && players::position(own, body) ? placing::reach_distance2(body, x, y, z) : -1.0f;
    trace::activity(trace::client,
        "liquid dry %s cell=%d live=%04x block=%u part=%02x reach=%.1f limit=%.0f", origin_name(uptake), int(cell),
        unsigned(live), unsigned(live & L::kBlockIdMax), unsigned(part), reach2 >= 0.0f ? std::sqrt(reach2) : -1.0f, placing::kReach);
    trace::activity(trace::client,
        "liquid writer %s hit=%llu applying=%d cell=(%d,%d,%d) desired=%u aux=%08x x7=%08x desc=%d delay=%08x flags=%04x fill=%08x "
        "member=%02x session=0x%02x hand=%d state=%u item=%u timer=%u (diagnostic; the liquid capture gate decides)",
        origin_name(uptake), static_cast<unsigned long long>(n), int(pkp_terminal_applying()), x, y, z,
        unsigned(uint32_t(c->x[4])), uint32_t(c->x[5]), uint32_t(c->x[7]), int(desc),
        desc ? guest::rd<uint32_t>(d) : 0u, desc ? unsigned(guest::rd<uint16_t>(d + L::kEditDescriptorFlags)) : 0u,
        desc ? guest::rd<uint32_t>(d + L::kEditDescriptorFill) : 0u,
        desc ? unsigned(guest::rd<uint8_t>(d + L::kEditDescriptorMember)) : 0u, session, int(hand.ok), hand.state,
        unsigned(hand.item), unsigned(hand.timer));
}

bool observe_online(const ::Ctx* c) {
    const auto helper = c->x[29];
    if (liquid.ctx != c || guest::deref(helper) != liquid.writer_fp ||
        guest::deref(helper + 8) != g_base + L::kChangeBlockOnlineReturn)
        return false;
    liquid.online_query = true;  // observe only; the native result stands
    liquid.online_input = uint32_t(c->x[0]);
    return true;
}

bool observe_visitor(const ::Ctx* c) {
    if (liquid.ctx != c || c->x[29] != liquid.writer_fp) return false;
    liquid.visitor_check = true;  // observe only; the native session bits stand
    liquid.session_bits = uint32_t(c->x[8]) & 0xffu;
    return true;
}

// While a liquid writer call is admitted, every send on this context stops here. The message the native visitor arm built is logged
// from the message itself. Only a message from the admitted writer frame may go to the server.
bool capture(const ::Ctx* c) {
    if (liquid.ctx != c) return false;
    const auto fp = c->x[29], msg = c->x[0];
    const bool frame = fp == liquid.writer_fp && guest::deref(fp + 8) == liquid.lr && c->x[L::kWriterDescriptorReg] == liquid.descriptor &&
                       uint32_t(c->x[L::kWriterDesiredReg]) == liquid.desired && c->x[30] == g_base + L::kChangeBlockSendDone &&
                       msg == fp - L::kChangeBlockMessage && guest::ok(msg, L::kChangeBlockAux + 1);
    if (!frame) {
        ++liquid.mismatched;
        trace::activity(trace::client, "liquid capture %s sender frame mismatch: not sent", origin_name(liquid.uptake));
        return true;
    }
    ++liquid.built;
    if (liquid.logged) {
        const auto d = msg + L::kChangeBlockDescriptor;
        trace::activity(trace::client,
            "liquid capture %s serial=%u built ChangeBlock cell=%08x old=%u desired=%u part=%u aux=%u member=%02x flag14=%02x "
            "descriptor=%08x/%08x/%08x/%08x/%08x/%04x",
            origin_name(liquid.uptake), liquid.serial, guest::rd<uint32_t>(msg + L::kChangeBlockCell),
            unsigned(guest::rd<uint16_t>(msg + L::kChangeBlockOld)), unsigned(guest::rd<uint16_t>(msg + L::kChangeBlockDesired)),
            unsigned(guest::rd<uint16_t>(msg + L::kChangeBlockPart)), unsigned(guest::rd<uint8_t>(msg + L::kChangeBlockAux)),
            unsigned(guest::rd<uint8_t>(msg + L::kChangeBlockMember)), unsigned(guest::rd<uint8_t>(msg + L::kChangeBlockFlag14)),
            guest::rd<uint32_t>(d), guest::rd<uint32_t>(d + 4), guest::rd<uint32_t>(d + 8), guest::rd<uint32_t>(d + 12),
            guest::rd<uint32_t>(d + 16), unsigned(guest::rd<uint16_t>(d + L::kEditDescriptorSize - 2)));
    }
    if (liquid.built == 1) send(c, msg);
    return true;
}


// Called by the client transform only for a visitor writer call that pkp_break_writer refused; ended from a scoped guard on every
// return of the writer. Admit the two liquid origins in an online visitor session with an active tunnel and no other writer scope; what
// they ask for is the game's business. Per origin: first 32 calls logged, then every 100th.
static bool begin(const ::Ctx* c) {
    bool uptake = false;
    if (!liquid_origin(c->x[30], &uptake)) return false;
    const uint64_t base = g_base;
    static uint64_t hits[2] = {};
    const uint64_t n = ++hits[uptake ? 0 : 1];
    const bool logged = n <= 32 || n % 100 == 0;
    const uint64_t d = c->x[6];
    const bool desc = guest::ok(d, L::kEditDescriptorSize);
    const uint64_t gm = guest::deref(base + L::kGameState);
    const unsigned session = gm && guest::ok(gm + L::kStateSession, 1) ? guest::rd<uint8_t>(gm + L::kStateSession) : 0xffu;
    // The native online query is session bit 0 and kStateOwnBag bit 0 clear; both are logged, neither is forced.
    const unsigned own_bag = gm && guest::ok(gm + L::kStateOwnBag, 1) ? guest::rd<uint8_t>(gm + L::kStateOwnBag) : 0xffu;
    const uint64_t gate_root = guest::deref(guest::deref(base + L::kOwnMemberIndexRef));
    const unsigned gate = gate_root && guest::ok(gate_root + L::kSendGateFlag, 1) ? guest::rd<uint8_t>(gate_root + L::kSendGateFlag) : 0xffu;
    const uint32_t desired = uint32_t(c->x[4]);
    constexpr unsigned kRole = L::kSessionOnline | L::kSessionHost | L::kSessionVisitor;
    const char* why =
        pkp_terminal_applying()                         ? "apply in progress"
        : liquid.ctx                                    ? "nested liquid writer"
        : wall::writer_scope_active()                   ? "another writer scope is active"
        : !wall::break_roles_ready()                    ? "writer roles not verified"
        : !tunnel::active()                             ? "no active tunnel"
        : session == 0xffu || (session & kRole) != (L::kSessionOnline | L::kSessionVisitor) ? "session is not an online visitor"
        : !desc                                         ? "descriptor unreadable"
                                                        : nullptr;
    if (why) {
        if (logged)
            trace::activity(trace::client,
                            "liquid capture %s refused hit=%llu: %s (session=0x%02x own_bag=0x%02x gate=0x%02x; the writer returns unchanged)",
                            origin_name(uptake), static_cast<unsigned long long>(n), why, session, own_bag, gate);
        return false;
    }
    if (!++g_serial) g_serial = 1;
    const auto hand = players::hand(players::in_slot(base, 0));
    liquid = {c, c->x[30], c->x[31] - L::kChangeBlockWriterFrame, d, uint16_t(desired), uptake, logged, session, gate,
              g_serial, hand.state, hand.item};
    if (logged)
        trace::activity(trace::client,
                        "liquid capture %s begin hit=%llu serial=%u cell=(%d,%d,%d) desired=%u aux=%08x session=0x%02x own_bag=0x%02x "
                        "gate=0x%02x hand=%d state=%u item=%u",
                        origin_name(uptake), static_cast<unsigned long long>(n), g_serial, int32_t(c->x[1]),
                        int32_t(c->x[2]), int32_t(c->x[3]), unsigned(desired), uint32_t(c->x[5]), session, own_bag, gate,
                        int(hand.ok), hand.state, unsigned(hand.item));
    return true;
}

// Names the last native stage the admitted call reached. Without a build, the online query result, the visitor bits or the send gate
// (bit 0 set with descriptor bit 12 clear) sent the visitor arm to the native restore.
static void end(const ::Ctx* c) {
    if (liquid.ctx != c) return;
    const char* stage = liquid.built                    ? (liquid.sent ? "message built, sent" : "message built, not sent")
                        : liquid.mismatched             ? "sender frame mismatch, not sent"
                        : liquid.visitor_check          ? ((liquid.session_bits & L::kSessionVisitor) ? "visitor bits passed, no build (send gate)"
                                                                                                     : "visitor bit clear, no build")
                        : liquid.online_query           ? "online query reached, visitor check not reached"
                                                        : "returned before the online query";
    if (liquid.logged)
        trace::activity(trace::client,
                        "liquid capture %s end serial=%u: %s online_query=%d input=%08x visitor_check=%d bits=%02x gate=0x%02x built=%u "
                        "mismatched=%u sent=%u unsent=%u",
                        origin_name(liquid.uptake), liquid.serial, stage, int(liquid.online_query), liquid.online_input,
                        int(liquid.visitor_check), liquid.session_bits, liquid.gate, liquid.built, liquid.mismatched, liquid.sent,
                        liquid.unsent);
    liquid = {};
}

}  // namespace nxrt::games::pkp::world::terminal::liquid

extern "C" bool pkp_liquid_begin(const ::Ctx* c) { return nxrt::games::pkp::world::terminal::liquid::begin(c); }
extern "C" void pkp_liquid_end(const ::Ctx* c) { nxrt::games::pkp::world::terminal::liquid::end(c); }
