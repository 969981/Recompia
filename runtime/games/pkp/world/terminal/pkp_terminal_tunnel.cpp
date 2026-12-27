// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: D0 native-visitor tunnel (pkp_terminal_tunnel.h).
#include "world/terminal/pkp_terminal_tunnel.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "ui/pkp_screens.h"
#include "world/client/pkp_world_apply.h"
#include "world/client/pkp_world_own_player.h"
#include "world/client/pkp_world_shared.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_cells.h"
#include "world/shared/pkp_world_ledger.h"
#include "world/shared/pkp_world_msg_policy.h"
#include "world/shared/pkp_world_msg_refusal.h"
#include "world/shared/pkp_world_net_codec.h"
#include "world/shared/pkp_world_placing.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_trace.h"
#include "world/terminal/pkp_terminal_input.h"
#include "world/terminal/pkp_terminal_item_requests.h"
#include "world/terminal/pkp_terminal_reply_wait.h"
#include "world/terminal/pkp_terminal_return_home.h"
#include "world/terminal/pkp_terminal_story_drop.h"
#include "world/terminal/pkp_terminal_story_notices.h"
#include "world/terminal/pkp_terminal_tunnel_session.h"
#include "world/terminal/pkp_terminal_ui_stores.h"
#include "world/terminal/pkp_terminal_wall.h"

// Defined only by the client lift whose Strength pickup and placement waits are gated (client_strength_201.py). A lift
// without the gates cannot link: its native wait would start without the reply deadline below.
extern "C" bool pkp_strength_sender_lift();

namespace nxrt::games::pkp::world::terminal::tunnel {
namespace {

namespace L = layout;
using proto::kTag;

constexpr size_t kMaxOutgoing = 128;
constexpr size_t kMaxIncoming = 128;
// Invariant 7 for Strength: the game's pickup and placement waits are input locks that only the host's reply
// releases. Queuing does not guarantee that reply, so each queued request gets this much monotonic time.
constexpr uint64_t kStrengthReplyDeadlineNs = 10000000000ull;

thread_local bool g_dispatching = false;
// The native send is synchronous. Only this exact pickup may start the game's wait.
thread_local uint64_t g_strength_request = 0;
thread_local bool g_strength_queued = false;

struct Inbound {
    uint64_t wire_seq = 0;
    proto::NativeTunnel msg;
};

struct State {
    uint64_t base = 0;
    std::mutex mu;
    uint32_t session = 0;
    uint32_t snapshot_id = 0;
    uint64_t epoch = 0;
    uint64_t last_epoch = 0;
    uint32_t tx_seq = 0;
    Sent last;   // game thread
    uint32_t rx_seq = 0;
    net_codec::StrengthPickup strength;
    // The queued Strength request's own deadline, kept apart from `strength` (reply matching), which stream renewals and
    // deactivation reset while the game's input lock stays. Cleared only by a dispatched matching reply; a cancel (no
    // native lock) also clears at the next stream. Once expired, every Strength reply is refused.
    struct StrengthWait {
        uint64_t since_ns = 0, epoch = 0;
        uint32_t seq = 0, echo = 0;
        uint16_t part = 0;
        uint8_t mode = 0;
        bool lock = false;      // the game entered its input lock for this request (pickup and placement)
        bool expired = false;
    } strength_wait;
    std::string session_end;    // set at a locked wait's expiry; the session takes it once (take_session_end)
    bool paused = false;
    bool closed = false;
    bool recoverable = false;
    uint64_t taken_epoch = 0;   // the stream this game has started on (take_stream): nothing is sent on a newer one before that
    uint64_t placing_ns = 0;    // game thread: since when the open session waits for this player to be put down. 0: it does not
    std::vector<proto::NativeTunnel> out;
    std::deque<Inbound> in;

    // Game-thread diagnostics & invariant-7 deadlines.
    uint64_t tx_total = 0;
    uint64_t rx_total = 0;
    uint64_t rx_rejected = 0;
    uint64_t drop_unallowed_total = 0;
    uint64_t slot_send_hits = 0;
    std::unordered_map<uint32_t, uint64_t> unallowed_counts;
    std::unordered_map<uint32_t, uint64_t> activations;   // on/off messages sent, by cell: one that grows by itself is a fault

    bool bound_locked() const {
        return session != 0 && snapshot_id != 0 && epoch != 0 && !paused && !closed;
    }
    // The server takes no request from a player it is putting down at a new place.
    bool may_send_locked() const { return bound_locked() && epoch == taken_epoch && client::own_player::placed(); }
};

State& st() {
    static State s;
    return s;
}

// One ledger record of a message this client's game tried to send and that got no sequence. told_failed: the game was told so and
// handles it (only RequestResourceUse's sender and the gated Strength pickup do); every other native sender ignores the result.
void note_unsent(State& s, uint32_t hash, bool told_failed, const std::string& why, int bytes = -1) {
    ledger::Event e;
    e.type = hash;
    e.bytes = bytes;
    e.outcome = told_failed ? ledger::Outcome::ToldFailed : ledger::Outcome::ToldOkDropped;
    e.why = why;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        e.epoch = s.epoch;
    }
    ledger::record(e);
}

ledger::Event event_of(const proto::NativeTunnel& pkt, bool c2s, ledger::Outcome outcome, std::string why = {}) {
    ledger::Event e;
    e.c2s = c2s;
    e.type = pkt.type_hash;
    e.epoch = pkt.epoch;
    e.seq = pkt.seq;
    e.reply_to = pkt.reply_to;
    e.bytes = static_cast<int>(pkt.payload.size());
    e.outcome = outcome;
    e.why = std::move(why);
    return e;
}

// Under s.mu: both queues dropped, every message in them and every request still waiting recorded as lost.
void drop_queues(State& s, const char* why, bool inbound = true) {
    for (const proto::NativeTunnel& m : s.out) ledger::record(event_of(m, true, ledger::Outcome::Lost, why));
    s.out.clear();
    if (!inbound) return;
    for (const Inbound& m : s.in) ledger::record(event_of(m.msg, false, ledger::Outcome::Lost, why));
    s.in.clear();
    ledger::abandon(0, 0, why);
}

// What an object asks for with its on/off message, next to what this client holds.
std::string activation_line(uint64_t base, uint64_t msg, uint32_t revision) {
    const proto::CellRow at{guest::rd<uint32_t>(msg + L::kActivateCell)};
    const uint64_t record = placing::part_at(base, at.x(), at.y(), at.z(), true);
    char b[176];
    std::snprintf(b, sizeof b, "cell (%d,%d,%d) part=0x%x wanted=%u here part=0x%x active=%d revision=%u", at.x(), at.y(), at.z(),
                  unsigned(guest::rd<uint16_t>(msg + L::kActivatePart)), unsigned(guest::rd<uint8_t>(msg + L::kActivateDesired)),
                  unsigned(placing::part_id(record)), record ? int(guest::rd<uint32_t>(record + L::kPartActivationWord) >> 31) : -1, revision);
    return b;
}

// A message that will not go out. A request the game waits on gets the game's own refusal next frame; the item and Strength senders read
// the result themselves.
void refuse_send(::Ctx* c, State& s, uint32_t hash, uint64_t msg, const std::string& why, int bytes = -1) {
    const bool reads_result = hash == L::kMsgHashReqResUse || hash == L::kMsgHashReqResUseLarge || (hash == L::kStrengthRequest && msg == g_strength_request);
    const bool answered = !reads_result && reply_wait::refuse(c, hash, msg, why);
    note_unsent(s, hash, reads_result || answered, answered ? why + "; the game gets its own refusal" : why, bytes);
    c->x[0] = reads_result ? 0 : 1;
}

int on_reliable_send(::Ctx* c, uint64_t, void*) {
    State& s = st();
    if (!tunnel_session::active()) return 0;
    const uint64_t msg = c->x[2];
    const uint8_t mode = static_cast<uint8_t>(c->x[3] & 0xffu);
    const uint8_t target = static_cast<uint8_t>(c->x[4] & 0xffu);
    const uint32_t hash = net_codec::type_hash_of(c, msg);
    Outbound& from = outbound();
    uint32_t sub = 0xffffffffu;
    const bool strength = hash == L::kStrengthRequest;
    net_codec::StrengthPickup pickup;
    // The native cancel uses the direct reliable send. Pickup goes through the scoped wait owner.
    const bool allowed = strength ? (mode == 1 && target == 0xff &&
                                     pickup.bind(msg, tunnel_session::member()) &&
                                     (pickup.mode == 2 || msg == g_strength_request))
                                  : may_send(hash, msg, &sub);
    if (!allowed) {
        const uint32_t kind = from.liquid.origin ? 1 : msg_policy::kind_of(hash, msg);
        char reason[112];
        std::snprintf(reason, sizeof reason, "outside its admitted use (sub=0x%x move=%u mode=%u)", sub, unsigned(from.move), unsigned(mode));
        const std::string why_not = msg_policy::to_server(hash) && msg_policy::open(hash, kind) ? std::string(reason) : msg_policy::why_closed(hash, kind);
        ++s.drop_unallowed_total;
        const uint64_t n = ++s.unallowed_counts[hash];
        if (n <= 10 || n % 100 == 0) {
            NXLOG_I(kTag, "terminal tunnel: dropped non-D0 outbound %s (0x%08x, sub=0x%x, mode=%u, target=%u, count=%llu): %s",
                    net_codec::type_name(hash), hash, sub, static_cast<unsigned>(mode), static_cast<unsigned>(target),
                    static_cast<unsigned long long>(n), why_not.c_str());
            if (hash == L::kMsgHashSyncPartsActivate && guest::ok(msg, L::kActivateSize))
                NXLOG_I(kTag, "terminal tunnel: activation not sent (move=%u): %s", unsigned(from.move),
                        activation_line(s.base, msg, client::apply::cell_revision(guest::rd<uint32_t>(msg + L::kActivateCell))).c_str());
        }
        // Native RequestResourceUse sender checks the return value BEFORE incrementing q[0] or locking input:
        // returning 0 keeps the visitor request queue unlocked and aligned with the server.
        refuse_send(c, s, hash, msg, why_not);
        if (net_codec::is_item_request(hash)) item_requests::on_not_sent(c, hash, msg, kind, "closed bag edit");
        return 1;
    }

    const bool item = net_codec::is_item_request(hash);

    uint32_t sel_seq = 0;
    uint32_t cast_ser = 0;
    const bool activation = hash == L::kMsgHashSyncPartsActivate;
    const bool terrain = activation || hash == L::kMsgHashAddParts || hash == L::kMsgHashChangeBlock ||
                         hash == L::kMsgHashRemoveParts || hash == L::kMsgHashReplaceParts;
    // the liquid scope replaces the wheel cast binding for its one ChangeBlock (may_send already required the type).
    const Outbound::Liquid liquid = hash == L::kMsgHashChangeBlock ? from.liquid : Outbound::Liquid{};
    if (terrain && !liquid.origin && !(activation && !from.move)) {   // an object's own on/off message belongs to no cast
        if (!from.selection_seq || !from.cast_serial) {
            NXLOG_W(kTag, "terminal tunnel: refused terrain send outside admitted cast scope");
            note_unsent(s, hash, false, "terrain request outside an admitted cast");
            c->x[0] = 0;
            return 1;
        }
        sel_seq = from.selection_seq;
        cast_ser = from.cast_serial;
    }

    proto::NativeTunnel pkt;
    if (strength) pkt.target_revision = client::apply::cell_revision(pickup.anchor);
    if (terrain) {
        const auto off = activation ? L::kActivateCell : hash == L::kMsgHashRemoveParts ? L::kRemovePartsCell :
                         hash == L::kMsgHashReplaceParts ? L::kReplacePartsCell : L::kChangeBlockCell;
        pkt.target_revision = client::apply::cell_revision(hash == L::kMsgHashAddParts ? sub : guest::rd<uint32_t>(msg + off));
    }
    std::string why;
    if (!net_codec::serialize(c, s.base, msg, &pkt.payload, &why)) {
        NXLOG_W(kTag, "terminal tunnel: serialize failed for %s (0x%08x, sub=0x%x): %s",
                net_codec::type_name(hash), hash, sub, why.c_str());
        refuse_send(c, s, hash, msg, "serialize failed: " + why);
        if (item) item_requests::on_not_sent(c, hash, msg, sub, "bag edit could not be written");
        return 1;
    }

    bool queued = false;
    uint32_t seq_sent = 0;
    uint64_t epoch_sent = 0;
    const size_t payload_bytes = pkt.payload.size();
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (s.may_send_locked() && s.out.size() < kMaxOutgoing &&
            (!strength || (!s.strength.pending && !s.strength_wait.since_ns))) {
            pkt.session = s.session;
            pkt.snapshot_id = s.snapshot_id;
            pkt.epoch = s.epoch;
            pkt.seq = ++s.tx_seq;
            seq_sent = pkt.seq;
            epoch_sent = pkt.epoch;
            pkt.type_hash = hash;
            pkt.mode = mode;
            pkt.target = target;
            pkt.selection_seq = sel_seq;
            pkt.cast_serial = cast_ser;
            pkt.liquid_origin = liquid.origin;
            pkt.liquid_serial = liquid.serial;
            pkt.liquid_hand_state = liquid.hand_state;
            pkt.liquid_hand_item = liquid.hand_item;
            if (strength) {
                s.strength = pickup;
                // Pickup and placement enter the game's native wait only once queued here; cancel never waits.
                // Every queued request, cancel included, gets its reply deadline now (check_strength_wait).
                if (pickup.mode != 2) g_strength_queued = true;
                s.strength_wait = {qpc::now_ns(), s.epoch, pkt.seq, pickup.echo, pickup.part, pickup.mode, pickup.mode != 2, false};
                NXLOG_I(kTag, "terminal tunnel: Strength op=%u seq=%u anchor=%08x dest=%08x echo=%08x part=%u arg=%d revision=%u",
                        pickup.mode, pkt.seq, pickup.anchor, pickup.dest, pickup.echo, pickup.part, int(int8_t(pickup.arg)),
                        pkt.target_revision);
            }
            s.out.push_back(std::move(pkt));
            queued = true;
            if (liquid.origin) {
                from.liquid.queued = true;
                from.liquid.seq = seq_sent;
            }
        }
    }
    if (!queued) {
        NXLOG_W(kTag, "terminal tunnel: TX queue full or unbound for %s (0x%08x, sub=0x%x, liquid=%u serial=%u, placed=%d)",
                net_codec::type_name(hash), hash, sub, unsigned(liquid.origin), liquid.serial, int(client::own_player::placed()));
        refuse_send(c, s, hash, msg, "send queue full, stream not bound, player being placed or a Strength reply still pending",
                    static_cast<int>(payload_bytes));
        if (item) item_requests::on_not_sent(c, hash, msg, sub, "bag edit: queue full or unbound");
        // This game frees its own copy, as it would alone; the server frees its own when the player leaves (reservations).
        if (!client::own_player::placed() && hash == L::kMsgHashGimmickOwner && !guest::rd<uint8_t>(msg + L::kGimmickOwnerTake))
            item_requests::free_here(c, *net_codec::object_of(hash, msg));
        return 1;
    }
    if (hash == L::kMsgHashGimmickOwner && !guest::rd<uint8_t>(msg + L::kGimmickOwnerTake)) item_requests::free_here(c, *net_codec::object_of(hash, msg));
    if (activation) {
        const uint32_t cell = guest::rd<uint32_t>(msg + L::kActivateCell);
        const uint64_t n = ++s.activations[cell];
        if (n <= 30 || n % 50 == 0)
            NXLOG_I(kTag, "terminal tunnel: activation seq=%u cast=%u: %s, number %llu for this cell", seq_sent, cast_ser,
                    activation_line(s.base, msg, client::apply::cell_revision(cell)).c_str(), static_cast<unsigned long long>(n));
    }
    if (item) item_requests::on_queued(hash, msg, sub, epoch_sent, seq_sent);
    else reply_wait::sent(c, hash, msg, epoch_sent, seq_sent);
    const uint64_t tx_n = ++s.tx_total;
    s.last = {tx_n, epoch_sent, seq_sent};
    if (tx_n <= 40 || tx_n % 25 == 0) {
        NXLOG_I(kTag, "terminal tunnel: TX #%llu seq=%u %s (0x%08x, sub=0x%x, sel=%u, cast=%u, %zu B, mode=%u, target=%u)",
                static_cast<unsigned long long>(tx_n), seq_sent, net_codec::type_name(hash), hash, sub,
                sel_seq, cast_ser, payload_bytes, static_cast<unsigned>(mode), static_cast<unsigned>(target));
    }
    trace::activity(trace::client, "tunnel TX seq=%u %s sub=0x%x sel=%u cast=%u mode=%u target=%u liquid=%u serial=%u",
                    seq_sent, net_codec::type_name(hash), sub, sel_seq, cast_ser,
                    static_cast<unsigned>(mode), static_cast<unsigned>(target), unsigned(liquid.origin), liquid.serial);
    c->x[0] = 1;
    return 1;
}

int on_slot_send(::Ctx* c, uint64_t, void*) {
    State& s = st();
    if (!tunnel_session::active()) return 0;
    const uint64_t n = ++s.slot_send_hits;
    note_unsent(s, 0, false, "direct slot send suppressed; its type is not read");
    if (n <= 10 || n % 100 == 0)
        NXLOG_I(kTag, "terminal tunnel: direct slot send suppressed (hit #%llu)", static_cast<unsigned long long>(n));
    c->x[0] = 1;
    return 1;
}

void deactivate(::Ctx* c, bool stage_up, const char* why) {
    State& s = st();
    const bool was = tunnel_session::active();
    if (was) reply_wait::finish(c, stage_up, why);
    item_requests::reset();
    if (!was) return;
    {
        std::lock_guard lock(s.mu);
        s.strength = {};
        if (s.strength_wait.since_ns)
            NXLOG_W(kTag, "terminal tunnel: deactivated (%s) with Strength op=%u seq=%u waiting %.3f s (lock=%d expired=%d); its deadline keeps "
                          "running", why, s.strength_wait.mode, s.strength_wait.seq,
                    static_cast<double>(qpc::now_ns() - s.strength_wait.since_ns) / 1e9, int(s.strength_wait.lock),
                    int(s.strength_wait.expired));
    }
    tunnel_session::deactivate(c, stage_up);
    NXLOG_I(kTag, "terminal tunnel: DEACTIVATED (%s; tx=%llu rx=%llu rx_rej=%llu dropped_non_d0=%llu)",
            why, static_cast<unsigned long long>(s.tx_total), static_cast<unsigned long long>(s.rx_total),
            static_cast<unsigned long long>(s.rx_rejected), static_cast<unsigned long long>(s.drop_unallowed_total));
}

// The game starts on the server's present stream: the bag in use is the server's again.
void take_stream(::Ctx* c) {
    State& s = st();
    const uint64_t sp = guest::scratch(c, 0x200);

    // Sync visitor online working bag from the authoritative offline bag copy in memory (zero client disk save).
    bag::Contents cur;
    if (bag::read(s.base, &cur)) {
        wall::TunnelResponseScope resp_scope;
        bag::write_online(s.base, cur.slots);
        guest::call(c, s.base + L::kItemBarRefresh, 0, 0, 0, 0, 0, sp);
    }

    uint32_t sess = 0, snap = 0;
    uint64_t ep = 0;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        s.taken_epoch = s.epoch;
        sess = s.session;
        snap = s.snapshot_id;
        ep = s.epoch;
    }
    NXLOG_I(kTag, "terminal tunnel: ACTIVE as native visitor seat=%u (session=%08x snapshot=%u epoch=%llu bag_stacks=%d)",
            static_cast<unsigned>(tunnel_session::member()), sess, snap, static_cast<unsigned long long>(ep),
            bag::used(cur.slots));
}

void activate(::Ctx* c, uint8_t member) {
    State& s = st();
    msg_policy::check(c, s.base, "terminal");
    msg_refusal::check(c, s.base, "terminal");
    if (tunnel_session::activate(c, member)) take_stream(c);
}

// The server renewed the stream of an open session (it puts the player down elsewhere, or took it back after a silence) and forgot what this
// game had asked. The game forgets it too, in the order of deactivate(): first its refusals, then the request numbers and the bag start again.
void renew(::Ctx* c) {
    NXLOG_I(kTag, "terminal tunnel: the server renewed the stream: the session stays open, what the game had asked is refused");
    reply_wait::finish(c, true, "stream renewed");
    item_requests::reset();
    tunnel_session::reset_requests(c);
    take_stream(c);
}

// The session stays open while the server puts the player down elsewhere in the area, as the game's own visitor stays in its session.
void note_placing(bool placed) {
    State& s = st();
    if (placed == (s.placing_ns == 0)) return;
    if (!placed) {
        s.placing_ns = qpc::now_ns();
        NXLOG_I(kTag, "terminal tunnel: the player is being put down: the session stays open, its requests are refused until then");
        return;
    }
    NXLOG_I(kTag, "terminal tunnel: the player was put down after %.2f s: requests go out again", static_cast<double>(qpc::now_ns() - s.placing_ns) / 1e9);
    s.placing_ns = 0;
}

// Game thread, every frame whatever the stage or seat. There is no native exit for the game's Strength input lock other
// than the host's reply (no fabricated reply, no hand-run release): an expired pickup or placement ends the session through
// the client's existing end path, and the server's member departure releases any ownership the visitor still holds.
void check_strength_wait() {
    State& s = st();
    std::lock_guard lock(s.mu);
    State::StrengthWait& w = s.strength_wait;
    if (!w.since_ns || w.expired) return;
    const uint64_t now = qpc::now_ns();
    if (now - w.since_ns < kStrengthReplyDeadlineNs) return;
    w.expired = true;
    s.strength = {};
    const double waited_s = static_cast<double>(now - w.since_ns) / 1e9;
    char why[200];
    std::snprintf(why, sizeof why, "no Strength reply for op %u seq %u within %.0f s", w.mode, w.seq,
                  static_cast<double>(kStrengthReplyDeadlineNs) / 1e9);
    NXLOG_W(kTag, "terminal tunnel: Strength op=%u seq=%u epoch=%llu (now %llu) echo=%08x part=%u reply deadline expired after %.1f s "
                  "(active=%d bound=%d lock=%d): %s",
            w.mode, w.seq, static_cast<unsigned long long>(w.epoch), static_cast<unsigned long long>(s.epoch), w.echo, w.part, waited_s,
            int(tunnel_session::active()), int(s.bound_locked()), int(w.lock),
            w.lock ? "the game's input lock has no other exit; ending the session"
                   : "cancel has no native lock; Strength stays closed until the stream renews");
    if (w.lock) s.session_end = why;
}

struct DispatchGuard {
    bool prev;
    DispatchGuard() : prev(g_dispatching) { g_dispatching = true; }
    ~DispatchGuard() { g_dispatching = prev; }
};

// A refusal this client built itself (pkp_terminal_reply_wait): the same receiver, no stream sequence.
bool deliver_refusal(::Ctx* c, uint32_t type, const std::vector<uint8_t>& payload, uint64_t epoch, uint32_t seq, std::string* why) {
    const DispatchGuard guard;
    wall::TunnelResponseScope resp_scope;
    return net_codec::dispatch(c, st().base, type, payload, nullptr, nullptr, why, nullptr,
                               [&](uint64_t) -> std::optional<uint32_t> {
                                   if (type == L::kMsgHashRespRoom && return_home::entry_answered(st().base, epoch, seq, return_home::EntryAnswer::None))
                                       return 0;
                                   return std::nullopt;
                               });
}

// The host reserved an object for a request this game already gave up on. Nobody here will use it, so it goes straight back.
void give_back_late(::Ctx* c, const proto::NativeTunnel& pkt) {
    if (pkt.type_hash != L::kMsgHashRespGimmick && pkt.type_hash != L::kMsgHashRespGimmickLarge) return;
    const net_codec::Message reply(c, st().base, pkt.type_hash);
    net_codec::Message back(c, st().base, L::kMsgHashGimmickOwner);
    std::string why;
    if (!reply || !back || !net_codec::read_fields(c, st().base, pkt.type_hash, reply.ptr(), pkt.payload, &why)) return;
    if (!net_codec::reply_accepted(pkt.type_hash, reply.ptr()).value_or(false)) return;
    const auto object = net_codec::object_of(pkt.type_hash, reply.ptr());
    back.give_back(*object, tunnel_session::member());
    guest::call(c, st().base + L::kNetReliableSend, 0, 0, back.ptr(), 1, 0xff, guest::scratch(c, 0x200));
    NXLOG_W(kTag, "terminal tunnel: the object at %08x was reserved after its deadline; given back", object->cell);
}

// Replies whose receiver only touches the player's own bag. Every other one puts the server's answer about the world on this machine.
bool own_bag_only(uint32_t type, uint32_t item_kind) {
    if (net_codec::is_item_reply(type))
        return item_kind == L::kResUsePartPickup || item_kind == L::kResUsePlace || item_kind == L::kResUseDropPickup || item_kind == L::kResUseBagSync;
    return type == L::kMsgHashRespPickParts || type == L::kStrengthResponse || type == L::kMsgHashNotice;
}

// The record number of the creature an ownership answer names, found as its receiver finds it (layout::kOwnershipResponse). kCharaCount: none.
uint32_t answered_chara(::Ctx* c, uint64_t base, uint64_t msg, uint32_t* second) {
    if constexpr (L::kCreatureDataChara == 0) return L::kCharaCount;
    const uint64_t pm = players::manager(base);
    const uint64_t body = pm ? guest::call(c, base + L::kActorFind, pm, msg + L::kOwnershipCreature, 0, 0, 0, guest::scratch(c)) : 0;
    const uint64_t vt = body ? guest::deref(body) : 0;
    const uint64_t has = vt ? guest::deref(vt + L::kActorVtHasCreatureData) : 0, get = vt ? guest::deref(vt + L::kActorVtCreatureData) : 0;
    if (!has || !get || !(guest::call(c, has, body, 0, 0, 0, 0, guest::scratch(c)) & 1)) return L::kCharaCount;
    const uint64_t data = guest::call(c, get, body, 0, 0, 0, 0, guest::scratch(c));
    uint32_t chara = L::kCharaCount;
    if (!data || !guest::read(data + L::kCreatureDataChara, chara)) return L::kCharaCount;
    guest::read(data + L::kCreatureDataSecond, *second);
    return std::min(chara, L::kCharaCount);
}

bool dispatch_one(::Ctx* c, const proto::NativeTunnel& pkt) {
    State& s = st();
    uint32_t sess = 0, snap = 0, prev_rx = 0;
    uint64_t ep = 0;
    bool stream_ok = false, seq_ok = false;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        sess = s.session;
        snap = s.snapshot_id;
        ep = s.epoch;
        stream_ok = s.bound_locked() && pkt.session == sess && pkt.snapshot_id == snap && pkt.epoch == ep;
        prev_rx = s.rx_seq;
        if (stream_ok && pkt.seq > s.rx_seq && msg_policy::to_client(pkt.type_hash)) {
            s.rx_seq = pkt.seq;
            seq_ok = true;
        }
    }
    if (!stream_ok) {
        ++s.rx_rejected;
        ledger::record(event_of(pkt, false, ledger::Outcome::RefusedByGate, "stale stream"));
        NXLOG_W(kTag, "terminal tunnel: RX %s seq=%u rejected (stale stream: got %08x/%u/%llu want %08x/%u/%llu)",
                net_codec::type_name(pkt.type_hash), pkt.seq, pkt.session, pkt.snapshot_id,
                static_cast<unsigned long long>(pkt.epoch), sess, snap, static_cast<unsigned long long>(ep));
        return false;
    }
    if (!msg_policy::to_client(pkt.type_hash)) {
        ++s.rx_rejected;
        ledger::record(event_of(pkt, false, ledger::Outcome::UnknownType, "type not opened"));
        NXLOG_W(kTag, "terminal tunnel: RX non-D0 type 0x%08x (%s) seq=%u rejected",
                pkt.type_hash, net_codec::type_name(pkt.type_hash), pkt.seq);
        return false;
    }
    if (!seq_ok) {
        ++s.rx_rejected;
        ledger::record(event_of(pkt, false, ledger::Outcome::RefusedByGate, "duplicate or old sequence"));
        NXLOG_W(kTag, "terminal tunnel: RX %s seq=%u rejected (duplicate/old <= %u)",
                net_codec::type_name(pkt.type_hash), pkt.seq, prev_rx);
        return false;
    }

    if (!reply_wait::arrived(pkt.type_hash, pkt.epoch, pkt.reply_to)) {
        ++s.rx_rejected;
        ledger::record(event_of(pkt, false, ledger::Outcome::RefusedByGate, "the game already got its refusal for this request"));
        give_back_late(c, pkt);
        return false;
    }

    const DispatchGuard guard;
    item_requests::Reply item;
    bool strength_matched = false;
    std::optional<bool> accepted;
    const bool item_reply = net_codec::is_item_reply(pkt.type_hash);
    std::optional<wall::OwnerScope> owner;
    std::optional<story_notices::Grant> grant;   // the object this player asked for: the receiver may run its use
    std::optional<cells::ReceiveGate> gate;   // as in the game's own receive pump: what a receiver applies is not sent back
    client::shared::ComfortKept comfort;   // the record an ownership answer's receiver rewrites, as the field stream left it
    uint32_t second = ~0u;                 // the other number that receiver writes by
    uint8_t carried[12] = {};              // and how much that answer carries (layout::kOwnershipPlaces)
    auto before_recv = [&](uint64_t msg, std::string* why) -> bool {
        accepted = net_codec::reply_accepted(pkt.type_hash, msg);
        if ((pkt.type_hash == L::kMsgHashRespGimmick || pkt.type_hash == L::kMsgHashRespGimmickLarge) && accepted.value_or(false)) {
            const net_codec::ObjectRef object = *net_codec::object_of(pkt.type_hash, msg);
            item_requests::note_granted(object);
            story_drop::granted(object);
            grant.emplace(object.cell);
        }
        if (pkt.type_hash == L::kStrengthResponse) {
            std::lock_guard lock(s.mu);
            if (s.strength_wait.expired) {
                *why = "Strength reply after its deadline (the session is ending or Strength stays closed until the stream renews)";
                return false;
            }
            if (!s.bound_locked() || pkt.epoch != s.epoch || pkt.mode != 2 ||
                pkt.target != tunnel_session::member() || !s.strength.matches_reply(msg)) {
                *why = "unmatched Strength reply";
                return false;
            }
            NXLOG_I(kTag, "terminal tunnel: Strength reply op=%u success=%u echo=%08x after %.3f s (wait seq=%u)", s.strength.mode,
                    guest::rd<uint8_t>(msg + L::kStrengthReplySuccess), s.strength.echo,
                    s.strength_wait.since_ns ? static_cast<double>(qpc::now_ns() - s.strength_wait.since_ns) / 1e9 : 0.0,
                    s.strength_wait.seq);
            s.strength = {};
            strength_matched = true;
            return true;
        }
        if (item_reply && !item_requests::prepare(pkt.type_hash, msg, pkt.epoch, pkt.reply_to, &item, why)) return false;
        if (!own_bag_only(pkt.type_hash, item.kind)) {
            owner.emplace();
            gate.emplace(s.base);
        }
        // Bridge (#1539). The receiver rewrites the named creature's comfort record in the visitor's copy from the answer, which carries at
        // most ten entries of each kind, for all four desires together. The record comes from the field stream, which never sends unchanged
        // bytes again, so a shorter or older copy would stay. The receiver also does work this player needs, so it is not skipped: the
        // stream's bytes are kept here and put back after it.
        if (pkt.type_hash == L::kOwnershipResponse) {
            const uint32_t chara = answered_chara(c, s.base, msg, &second);
            if (chara < L::kCharaCount) {
                comfort = client::shared::keep_comfort(chara);
                guest::read(msg + L::kOwnershipPlaces, carried, sizeof carried);
            } else {
                NXLOG_I(kTag, "terminal tunnel: ownership answer seq=%u names no creature with a record here: nothing kept", pkt.seq);
            }
        }
        return true;
    };

    uint32_t res = 0;
    std::string why;
    bool ok = false;
    {
        // Narrow TunnelResponseScope: allows ONLY the client-owned online working bag + hotbar cursor, re-arms all pages
        // immediately on entry and exit. own_bag_only says which receivers that is enough for.
        wall::TunnelResponseScope resp_scope;
        ok = net_codec::dispatch(c, s.base, pkt.type_hash, pkt.payload, before_recv, &res, &why, nullptr,
                                 [&](uint64_t) -> std::optional<uint32_t> {
                                     using return_home::EntryAnswer;
                                     if (pkt.type_hash == L::kMsgHashRespRoom &&
                                         return_home::entry_answered(s.base, pkt.epoch, pkt.reply_to,
                                                                     accepted.value_or(false) ? EntryAnswer::Granted : EntryAnswer::Refused))
                                         return 0;
                                     return std::nullopt;
                                 });
        if (ok && item_reply) guest::call(c, s.base + L::kItemBarRefresh, 0, 0, 0, 0, 0, guest::scratch(c, 0x200));
        if (!comfort.bytes.empty()) {
            const client::shared::ComfortChange d = client::shared::put_back_comfort(comfort);
            static uint32_t answers = 0;
            if (const uint32_t n = ++answers; d.bytes || n <= 100 || n % 100 == 0)
                NXLOG_I(kTag, "terminal tunnel: ownership answer seq=%u creature %u (second number %d%s) carries Exist %u+%u+%u+%u, Use %u+%u+%u+%u, "
                              "third list %u+%u+%u+%u: its receiver changed %zu bytes of creature %u's record in the visitor's copy (first +0x%x)%s, "
                              "answer %u",
                        pkt.seq, comfort.chara, int(second), second == comfort.chara ? "" : ", ANOTHER ONE", unsigned(carried[0]),
                        unsigned(carried[1]), unsigned(carried[2]), unsigned(carried[3]), unsigned(carried[4]), unsigned(carried[5]),
                        unsigned(carried[6]), unsigned(carried[7]), unsigned(carried[8]), unsigned(carried[9]), unsigned(carried[10]),
                        unsigned(carried[11]), d.bytes, comfort.chara, d.offset, d.bytes ? ", the field stream's put back" : "", n);
        }
        grant.reset();
        gate.reset();
        owner.reset();
    }
    // A reply that did not reach the game leaves its request open: the game was never answered.
    if (ok) ledger::answered(event_of(pkt, false, ledger::Outcome::Handled, res ? "native receiver result " + std::to_string(res) : ""), accepted);
    else ledger::record(event_of(pkt, false, ledger::Outcome::RefusedByGate, "not given to the game: " + why));

    if (pkt.type_hash == L::kStrengthResponse) {
        NXLOG_I(kTag, "terminal tunnel: Strength response seq=%u dispatched=%d native=%u why=%s", pkt.seq, int(ok), res, why.c_str());
        // Only the game's own reply handler ran the native exit; a matched reply that did not dispatch leaves the wait armed.
        if (strength_matched) {
            std::lock_guard lock(s.mu);
            if (ok) s.strength_wait = {};
            else NXLOG_W(kTag, "terminal tunnel: matched Strength reply did not dispatch; its deadline keeps running");
        }
    }
    if (item_reply) item_requests::after(c, &item, ok);
    const uint64_t rx_n = ++s.rx_total;
    if (!ok) {
        NXLOG_W(kTag, "terminal tunnel: RX #%llu seq=%u %s (0x%08x, %zu B, resp_seq=%u, q0=%u, q1=%u, q4=0x%x) skipped: %s",
                static_cast<unsigned long long>(rx_n), pkt.seq, net_codec::type_name(pkt.type_hash),
                pkt.type_hash, pkt.payload.size(), static_cast<unsigned>(item.seq),
                static_cast<unsigned>(item.q0_before), static_cast<unsigned>(item.q1_before), static_cast<unsigned>(item.q4_before),
                why.c_str());
        return false;
    }
    if (rx_n <= 40 || rx_n % 25 == 0) {
        NXLOG_I(kTag, "terminal tunnel: RX #%llu seq=%u %s (0x%08x, %zu B, resp_seq=%u, q=%u/%u->%u/%u) -> native res=%u",
                static_cast<unsigned long long>(rx_n), pkt.seq, net_codec::type_name(pkt.type_hash),
                pkt.type_hash, pkt.payload.size(), static_cast<unsigned>(item.seq),
                static_cast<unsigned>(item.q0_before), static_cast<unsigned>(item.q1_before),
                static_cast<unsigned>(item.q0_after), static_cast<unsigned>(item.q1_after), res);
    }
    trace::activity(trace::client, "tunnel RX seq=%u %s bytes=%zu resp_seq=%u q=%u/%u->%u/%u res=%u",
                    pkt.seq, net_codec::type_name(pkt.type_hash), pkt.payload.size(), static_cast<unsigned>(item.seq),
                    static_cast<unsigned>(item.q0_before), static_cast<unsigned>(item.q1_before),
                    static_cast<unsigned>(item.q0_after), static_cast<unsigned>(item.q1_after), res);
    return true;
}

}  // namespace

extern "C" bool pkp_strength_ready() {
    State& s = st();
    if (!tunnel_session::active() || !input::live_terrain_ready() || !msg_policy::open(L::kStrengthRequest, 1)) return false;
    std::lock_guard lock(s.mu);
    return s.may_send_locked() && s.out.size() < kMaxOutgoing && !s.strength.pending && !s.strength_wait.since_ns;
}

extern "C" void pkp_strength_begin(uint64_t msg) {
    g_strength_request = msg;
    g_strength_queued = false;
}

extern "C" bool pkp_strength_sent() {
    g_strength_request = 0;
    if (!g_strength_queued) NXLOG_W(kTag, "terminal tunnel: Strength request not queued, leaving before the native wait");
    return g_strength_queued;
}

void install(HookSet& hooks, uint64_t base) {
    State& s = st();
    s.base = base;
    if (!base || !L::kNetReliableSend) {
        NXLOG_I(kTag, "terminal tunnel: disabled (unmapped game version)");
        return;
    }
    hooks.add_entry(base + L::kNetReliableSend, &on_reliable_send);
    hooks.add_entry(base + L::kNetSlotSend, &on_slot_send);
    tunnel_session::install(hooks, base);
    item_requests::install(hooks, base);
    reply_wait::install(base, &deliver_refusal);
    NXLOG_I(kTag, "terminal tunnel: installed (D0 native-visitor tunnel hooks armed; activates on placement; gated Strength lift=%d, "
                  "reply deadline %.0f s)", int(pkp_strength_sender_lift()), static_cast<double>(kStrengthReplyDeadlineNs) / 1e9);
}

void stop() {
    State& s = st();
    deactivate(nullptr, false, "stop");
    ui_stores::clear_tutorial_history();
    std::lock_guard<std::mutex> lk(s.mu);
    drop_queues(s, "client stopped");
    s.session = s.snapshot_id = 0;
    s.epoch = s.last_epoch = 0;
    s.tx_seq = s.rx_seq = 0;
    s.paused = s.closed = s.recoverable = false;
    s.strength = {};
    s.strength_wait = {};
    s.session_end.clear();
    s.base = 0;
}

void bind(uint32_t session, uint32_t snapshot_id) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!session || !snapshot_id || s.session) {
        s.closed = true;
        s.recoverable = true;
        drop_queues(s, "stream bind refused", false);
        return;
    }
    s.session = session;
    s.snapshot_id = snapshot_id;
}

void on_stream(const proto::AbilityStream& stream) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    const bool reopen = s.closed && s.recoverable;
    if (stream.epoch <= s.last_epoch || (s.session && stream.session != s.session) ||
        (!reopen && !s.paused && s.snapshot_id && stream.snapshot_id != s.snapshot_id)) {
        return;
    }
    s.strength = {};
    if (s.strength_wait.since_ns) {
        // The old stream's reply is refused from here on (epoch). A cancel has no native lock and ends with its stream; a
        // locked pickup or placement keeps its deadline, which ends the session if nothing else releases the lock.
        NXLOG_W(kTag, "terminal tunnel: stream %llu -> %llu with Strength op=%u seq=%u pending %.3f s (lock=%d expired=%d): %s",
                static_cast<unsigned long long>(s.epoch), static_cast<unsigned long long>(stream.epoch), s.strength_wait.mode,
                s.strength_wait.seq, static_cast<double>(qpc::now_ns() - s.strength_wait.since_ns) / 1e9, int(s.strength_wait.lock),
                int(s.strength_wait.expired), s.strength_wait.lock ? "deadline keeps running" : "cancel wait ends with its stream");
        if (!s.strength_wait.lock) s.strength_wait = {};
    }
    drop_queues(s, "stream renewed");
    s.last_epoch = stream.epoch;
    s.epoch = stream.epoch;
    s.tx_seq = 0;
    s.rx_seq = 0;
    if (reopen) {
        s.snapshot_id = stream.snapshot_id;
        s.paused = false;
        s.closed = s.recoverable = false;
    }
}

void pause() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.paused = true;
    s.epoch = 0;
    s.tx_seq = s.rx_seq = 0;
    drop_queues(s, "stream paused");
}

void resume(uint32_t snapshot_id) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (snapshot_id) {
        if (!s.paused || snapshot_id <= s.snapshot_id) {
            s.closed = true;
            s.recoverable = true;
            drop_queues(s, "stream resume refused", false);
            return;
        }
        s.snapshot_id = snapshot_id;
    }
    s.paused = false;
    s.tx_seq = s.rx_seq = 0;
    drop_queues(s, "stream resumed");
}

void close() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.closed = true;
    s.recoverable = true;
    s.epoch = 0;
    drop_queues(s, "stream closed");
}

void leave_stream() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.closed = true;
    s.recoverable = false;
    s.epoch = 0;
    drop_queues(s, "session left");
}

void on_incoming(proto::NativeTunnel msg, uint64_t wire_seq) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (s.in.size() >= kMaxIncoming) {
        NXLOG_W(kTag, "terminal tunnel: RX queue full (%zu): dropping seq=%u %s",
                s.in.size(), msg.seq, net_codec::type_name(msg.type_hash));
        ledger::record(event_of(msg, false, ledger::Outcome::Lost, "receive queue full"));
        return;
    }
    s.in.push_back({wire_seq, std::move(msg)});
}

std::vector<proto::NativeTunnel> take_outgoing() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    std::vector<proto::NativeTunnel> r;
    r.swap(s.out);
    return r;
}

void note_link(const proto::NativeTunnel& msg, bool sent) {
    if (!sent) return ledger::record(event_of(msg, true, ledger::Outcome::Lost, "the link refused it"));
    if (ledger::reply_type(msg.type_hash)) ledger::open(event_of(msg, true, ledger::Outcome::Asked));
    else ledger::record(event_of(msg, true, ledger::Outcome::Sent));
}

void sync_state(::Ctx* c, bool stage_up, int member) {
    State& s = st();
    if (!s.base || !L::kNetReliableSend) return;

    bool bound = false, renewed = false;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        bound = s.bound_locked();
        renewed = s.epoch != s.taken_epoch;
    }
    const bool valid_seat = member >= 1 && member <= 3;
    const uint64_t own = stage_up ? players::in_slot(s.base, 0) : 0;
    const bool placed = client::own_player::placed();
    const bool want = stage_up && bound && valid_seat && (placed || tunnel_session::active()) &&
                      own != 0 && players::member_index(own) == static_cast<unsigned>(member);

    if (!want) {
        if (tunnel_session::active())
            deactivate(c, stage_up, !stage_up ? "stage down" : !bound ? "stream unbound/paused" : "seat changed");
        s.placing_ns = 0;
        return;
    }

    if (!tunnel_session::active()) {
        activate(c, static_cast<uint8_t>(member));
        return;
    }
    if (renewed) renew(c);
    note_placing(placed);
}

uint64_t peek_wire_seq() {
    State& s = st();
    if (!tunnel_session::active()) return 0;
    std::lock_guard<std::mutex> lk(s.mu);
    if (s.in.empty()) return 0;
    return s.in.front().wire_seq ? s.in.front().wire_seq : 1;
}

bool step_one(::Ctx* c) {
    State& s = st();
    if (!s.base || !tunnel_session::active()) return false;
    Inbound item;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (s.in.empty()) return false;
        item = std::move(s.in.front());
        s.in.pop_front();
    }
    dispatch_one(c, item.msg);
    return true;
}

void check_deadline(::Ctx* c) {
    State& s = st();
    check_strength_wait();   // after this frame's replies, so one that arrived during a hitch still counts
    if (!s.base || !tunnel_session::active()) return;
    item_requests::check_deadline(c);
    uint64_t epoch = 0;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        epoch = s.epoch;
    }
    reply_wait::frame(c, epoch);
}

bool take_session_end(std::string* why) {
    State& s = st();
    std::lock_guard lock(s.mu);
    if (s.session_end.empty()) return false;
    *why = std::move(s.session_end);
    s.session_end.clear();
    return true;
}

bool active() { return tunnel_session::active(); }
bool can_send() {
    State& s = st();
    if (!s.base || !tunnel_session::active()) return false;
    std::lock_guard<std::mutex> lk(s.mu);
    return s.may_send_locked() && s.out.size() < kMaxOutgoing;
}
Sent last_sent() { return st().last; }
bool dispatching() { return g_dispatching; }

}  // namespace nxrt::games::pkp::world::terminal::tunnel
