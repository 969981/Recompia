// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: D0 native-visitor tunnel host (pkp_world_tunnel.h).
#include "world/server/pkp_world_tunnel.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <optional>
#include <unordered_map>

#include "core/pkp_guest.h"
#include "core/pkp_items.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_bodies.h"
#include "world/server/pkp_world_building.h"
#include "world/server/pkp_world_executor.h"
#include "world/server/pkp_world_followers.h"
#include "world/server/pkp_world_item_records.h"
#include "world/server/pkp_world_item_search.h"
#include "world/server/pkp_world_party_sync.h"
#include "world/server/pkp_world_reservations.h"
#include "world/server/pkp_world_room_count.h"
#include "world/server/pkp_world_story_notices.h"
#include "world/server/pkp_world_strength.h"
#include "world/server/pkp_world_talks.h"
#include "world/server/pkp_world_tunnel_admission.h"
#include "world/server/pkp_world_tunnel_session.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_habitats.h"
#include "world/shared/pkp_world_ledger.h"
#include "world/shared/pkp_world_msg_policy.h"
#include "world/shared/pkp_world_msg_refusal.h"
#include "world/shared/pkp_world_net_codec.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_trace.h"

// Provided by the transformed server receiver. A stale lift cannot link the refusal prototype.
extern "C" bool pkp_strength_session_lift();

namespace nxrt::games::pkp::world::server::tunnel {
namespace {

namespace L = layout;
using proto::kTag;

constexpr size_t kMaxIncoming = 256;
constexpr size_t kMaxOutgoing = 256;
// The game's receivers answer "not ready" (the target's area is still loading). Such a request is asked again every frame, with the same
// player's later ones held behind it, and refused after this long, which is well inside the shortest wait of a player's game (5 s).
constexpr uint32_t kResultNotReady = 2;
constexpr uint64_t kNotReadyDeadlineNs = 2000000000ull;

struct Inbound {
    unsigned slot = 0;
    proto::NativeTunnel msg;
    bool pre_refused = false;
    std::string pre_refuse_why;
    uint64_t not_ready_since_ns = 0;   // only after an actual receiver attempt
    uint64_t binding_since_ns = 0;     // waiting for the seat does not consume the first terrain hit
};

struct SeatState {
    bool seated = false;
    bool needs_reset = false;
    uint64_t epoch = 0;
    std::string uuid;
};

struct TunnelScope {
    unsigned slot = 0;
    uint64_t epoch = 0;
    bool active = false;
    net_codec::StrengthPickup strength{};
    uint64_t admitted_request = 0;
    uint32_t seq = 0;   // the tunnel sequence of the request being served
    uint32_t type = 0;
    bool replied = false;   // the game's receiver sent the reply this request waits for
    bool accepted = false;  // and it said yes
    bool tram_refused = false;
    uint32_t tram_refuse_kind = 0;
};
thread_local TunnelScope g_scope{};
thread_local std::vector<Outgoing>* g_stage_out = nullptr;

struct State {
    uint64_t base = 0;
    std::atomic<bool> travelling{false};

    // Lock ordering: publish_mu -> {mu, actions::g_mu}; mu -> the Strength module's seat lock. Never acquired in reverse.
    std::mutex publish_mu;
    std::mutex mu;
    std::array<SeatState, players::kSlots> seats{};
    std::deque<Inbound> in;
    std::vector<Outgoing> out;

    // Game-thread state & diagnostics.
    uint64_t rx_total = 0;
    uint64_t rx_rejected = 0;
    uint64_t tx_total = 0;
    uint64_t drop_unallowed_total = 0;
    uint64_t slot_send_hits = 0;
    std::unordered_map<uint32_t, uint64_t> unallowed_counts;
};

State& st() {
    static State s;
    return s;
}

// A visitor's request settled (or, on a pre-refused one, already settled where it arrived).
void settle(unsigned slot, const proto::NativeTunnel& pkt, ledger::Outcome outcome, const std::string& why) {
    ledger::Event e;
    e.slot = slot;
    e.type = pkt.type_hash;
    e.epoch = pkt.epoch;
    e.seq = pkt.seq;
    e.bytes = static_cast<int>(pkt.payload.size());
    e.outcome = outcome;
    e.why = why;
    ledger::close(e);
}

// A host message that will not reach any player. Slot 0 of the ledger stands for messages to everyone. No native sender of a host
// message reads the result, so the game always believes these were sent.
void note_unsent(uint32_t hash, uint8_t mode, uint8_t target, const std::string& why, int bytes = -1) {
    ledger::Event e;
    e.slot = mode == 2 && target < players::kSlots ? target : ledger::kUnseated;
    e.c2s = false;
    e.type = hash;
    e.epoch = g_scope.active ? g_scope.epoch : 0;
    e.reply_to = g_scope.active ? g_scope.seq : 0;
    e.bytes = bytes;
    const char* covered = msg_policy::covered_by(hash);
    e.outcome = covered ? ledger::Outcome::CoveredElsewhere : ledger::Outcome::ToldOkDropped;
    e.why = covered ? covered : why;
    ledger::record(e);
}

void note_lost(const Outgoing& o, const char* why) {
    ledger::Event e;
    e.slot = o.target_slot < players::kSlots ? o.target_slot : ledger::kUnseated;
    e.c2s = false;
    e.type = o.type_hash;
    e.epoch = o.epoch;
    e.reply_to = o.reply_to;
    e.bytes = static_cast<int>(o.payload.size());
    e.outcome = ledger::Outcome::Lost;
    e.why = why;
    ledger::record(e);
}

// Under s.mu. slot 0xff: every player's.
void drop_inbound(State& s, unsigned slot, const char* why) {
    std::erase_if(s.in, [&](const Inbound& it) {
        if (slot != 0xff && it.slot != slot) return false;
        if (!it.pre_refused) settle(it.slot, it.msg, ledger::Outcome::Lost, why);
        return true;
    });
}

void drop_outgoing(State& s, const char* why) {
    for (const Outgoing& o : s.out) note_lost(o, why);
    s.out.clear();
}

void queue_outgoing(Outgoing&& o, const char* note) {
    State& s = st();
    const uint32_t hash = o.type_hash;
    const uint8_t mode = o.mode;
    const uint8_t target_slot = o.target_slot;
    const size_t bytes = o.payload.size();
    bool queued = false;
    if (g_stage_out) {
        if (g_stage_out->size() < kMaxOutgoing) {
            g_stage_out->push_back(std::move(o));
            queued = true;
        }
    } else {
        std::lock_guard<std::mutex> lk(s.mu);
        if (s.out.size() < kMaxOutgoing) {
            s.out.push_back(std::move(o));
            queued = true;
        }
    }
    if (!queued) {
        note_lost(o, "server send queue full");   // not moved from: neither branch took it
        NXLOG_W(kTag, "server tunnel: TX queue full for %s (target=%u, %s)",
                net_codec::type_name(hash), static_cast<unsigned>(target_slot), note);
        return;
    }
    const uint64_t tx_n = ++s.tx_total;
    if (tx_n <= 40 || tx_n % 25 == 0) {
        NXLOG_I(kTag, "server tunnel: TX #%llu %s (0x%08x, %zu B, mode=%u, target=%u, %s)",
                static_cast<unsigned long long>(tx_n), net_codec::type_name(hash), hash, bytes,
                static_cast<unsigned>(mode), static_cast<unsigned>(target_slot), note);
    }
    if (target_slot < players::kSlots)
        trace::activity(static_cast<int>(target_slot), "tunnel TX %s bytes=%zu mode=%u (%s)",
                        net_codec::type_name(hash), bytes, static_cast<unsigned>(mode), note);
}

void send_negative_res_use(::Ctx* c, unsigned slot, const proto::NativeTunnel& req, const char* why, bool bound) {
    State& s = st();
    uint16_t req_seq = 0;
    std::vector<uint8_t> resp_payload;
    std::string build_why;
    bag::Contents cur_bag;
    const bool have_bag = bound && actions::bag_of(slot, &cur_bag);
    uint32_t box_cell = 0;
    if (!net_codec::make_negative_res_use(c, s.base, req.type_hash, static_cast<uint8_t>(slot), req.payload, &req_seq, &resp_payload, &build_why,
                                          have_bag ? &cur_bag.slots : nullptr, &box_cell)) {
        NXLOG_W(kTag, "server tunnel: could not build negative ResponseResourceUse for slot=%u (%s): %s",
                slot, why ? why : "refused", build_why.c_str());
        return;
    }
    const uint64_t world = bound && s.base ? guest::deref(s.base + L::kWorld) : 0;
    if (world && guest::ok(world + L::kWorldRequests, 10)) {
        const uint64_t counter = world + L::kWorldRequests + uint64_t{slot} * 2;
        const uint16_t before = guest::rd<uint16_t>(counter);
        guest::wr<uint16_t>(counter, req_seq);
        NXLOG_I(kTag, "server tunnel: negative ResponseResourceUse slot=%u host_q=%u->%u (%s)",
                slot, unsigned(before), unsigned(req_seq), why ? why : "refused");
    } else {
        NXLOG_I(kTag, "server tunnel: negative ResponseResourceUse slot=%u req_seq=%u queue unchanged (%s)",
                slot, unsigned(req_seq), why ? why : "refused");
    }
    Outgoing o;
    o.target_slot = static_cast<uint8_t>(slot);
    o.epoch = req.epoch;
    o.type_hash = req.type_hash == L::kMsgHashReqResUseLarge ? L::kMsgHashRespResUseLarge : L::kMsgHashRespResUse;
    o.mode = 2;
    o.target = static_cast<uint8_t>(slot);
    o.payload = std::move(resp_payload);
    o.reply_to = req.seq;
    o.reply_slot = static_cast<uint8_t>(slot);
    o.accepted = 0;
    queue_outgoing(std::move(o), "negative reply");
    if (bound) reservations::box_refused(c, s.base, slot, box_cell);
}

// The game's own refusal of a request that got no reply, so the player's game unlocks at once instead of at its deadline.
// False: the request says nobody waits for a reply.
bool send_refusal(::Ctx* c, unsigned slot, const proto::NativeTunnel& pkt, const std::string& why, bool bound = true) {
    if (net_codec::is_item_request(pkt.type_hash)) return send_negative_res_use(c, slot, pkt, why.c_str(), bound), true;
    msg_refusal::Reply reply;
    std::string build_why;
    const auto r = msg_refusal::build(c, st().base, pkt.type_hash, pkt.payload, &reply, &build_why);
    if (r == msg_refusal::Result::NotWaited) return false;
    if (r == msg_refusal::Result::Failed) {
        NXLOG_W(kTag, "server tunnel: no refusal could be built for %s slot=%u seq=%u (%s): %s; its player waits for the deadline",
                net_codec::type_name(pkt.type_hash), slot, pkt.seq, why.c_str(), build_why.c_str());
        return true;
    }
    Outgoing o;
    o.target_slot = o.target = o.reply_slot = static_cast<uint8_t>(slot);
    o.epoch = pkt.epoch;
    o.type_hash = reply.type;
    o.mode = 2;
    o.payload = std::move(reply.payload);
    o.reply_to = pkt.seq;
    o.accepted = 0;
    NXLOG_I(kTag, "server tunnel: refusing %s slot=%u seq=%u with the game's own reply: %s", net_codec::type_name(pkt.type_hash), slot, pkt.seq, why.c_str());
    queue_outgoing(std::move(o), "refusal");
    return true;
}

bool is_reply_to(uint32_t reply, uint32_t request) {
    if (net_codec::is_item_request(request)) return net_codec::is_item_reply(reply);
    const uint32_t want = ledger::reply_type(request);
    return want && (reply == want || (request == L::kMsgHashReqGimmick && reply == L::kMsgHashRespGimmickLarge));
}

int on_reliable_send(::Ctx* c, uint64_t, void*) {
    State& s = st();
    if (!tunnel_session::active()) return 0;
    const uint64_t msg = c->x[2];
    const uint8_t mode = static_cast<uint8_t>(c->x[3] & 0xffu);
    const uint8_t target = static_cast<uint8_t>(c->x[4] & 0xffu);
    const uint32_t hash = net_codec::type_hash_of(c, msg);

    if (hash == L::kStrengthResponse) {
        if (!g_scope.active || !g_scope.epoch || mode != 2 || target != g_scope.slot ||
            !g_scope.strength.matches_reply(msg) ||
            (!g_scope.admitted_request && guest::rd<uint8_t>(msg + L::kStrengthReplySuccess))) {
            NXLOG_W(kTag, "server tunnel: refused unmatched Strength reply mode=%u target=%u", mode, target);
            note_unsent(hash, mode, target, "Strength reply without a matching request");
            c->x[0] = 0;
            return 1;
        }
        g_scope.strength.pending = false;
    }
    if (!msg_policy::to_client(hash)) {
        ++s.drop_unallowed_total;
        const uint64_t n = ++s.unallowed_counts[hash];
        if (n <= 10 || n % 100 == 0) {
            NXLOG_I(kTag, "server tunnel: suppressed non-D0 host send %s (0x%08x, mode=%u, target=%u, count=%llu): %s",
                    net_codec::type_name(hash), hash, static_cast<unsigned>(mode), static_cast<unsigned>(target),
                    static_cast<unsigned long long>(n), msg_policy::why_closed(hash).c_str());
        }
        note_unsent(hash, mode, target, mode == 1 ? "type not opened (to the host itself)" : mode == 0 ? "type not opened (to everyone)" : "type not opened");
        c->x[0] = 1;
        return 1;
    }

    if (mode == 1) {  // to host: nothing to send to visitors
        note_unsent(hash, mode, target, "addressed to the host itself");
        c->x[0] = 1;
        return 1;
    }

    uint8_t target_slot = 0xff;
    uint64_t scope_epoch = 0;
    uint8_t send_mode = mode;
    uint8_t send_target = target;
    if (hash == L::kMsgHashTram) {
        const uint32_t kind = guest::ok(msg, L::kTramSize) ? msg_policy::kind_of(hash, msg) : 0xffffffffu;
        if ((kind != 1 && kind != 3) || !g_scope.active || g_scope.type != L::kMsgHashTram || g_scope.slot >= players::kSlots) {
            note_unsent(hash, mode, target, "Tram refusal outside a matching request");
            c->x[0] = 1;
            return 1;
        }
        // The game broadcasts Tram refusals (mode 0); route only to the player who asked.
        send_mode = 2;
        send_target = static_cast<uint8_t>(g_scope.slot);
        target_slot = send_target;
        scope_epoch = g_scope.epoch;
        g_scope.tram_refused = true;
        g_scope.tram_refuse_kind = kind;
    } else if (mode == 2) {
        if (target >= players::kSlots) {
            note_unsent(hash, mode, target, "target " + std::to_string(target) + " is not a visitor");
            c->x[0] = 1;
            return 1;
        }
        target_slot = target;
        if (g_scope.active && g_scope.slot == target) {
            scope_epoch = g_scope.epoch;
        } else {
            // A directed event may outlive its recipient while the network thread drains the queue.
            std::lock_guard<std::mutex> lk(s.mu);
            if (!s.seats[target].seated) {
                c->x[0] = 1;
                return 1;
            }
            scope_epoch = s.seats[target].epoch;
        }
    } else if (mode == 0) {
        target_slot = send_target = 0xff;
    } else {
        note_unsent(hash, mode, target, "unknown send mode " + std::to_string(mode));
        c->x[0] = 1;
        return 1;
    }

    // A kit that is done waits for the player who picked "Put in bag": the game compares this member with its own number (#1650). Sending
    // from here the host's game writes its own number, 0, which is a player's here. So: the asking player, and for the host's own steps
    // a number that is nobody's. The game shows the notice for numbers up to 3 only, so 3 is used while nobody sits there.
    if (hash == L::kMsgHashGimmickParam && guest::ok(msg + L::kGimmickParamValue, 4)) {
        const uint8_t before = guest::rd<uint8_t>(msg + L::kGimmickParamMember);
        uint8_t after = before;
        if (g_scope.active && g_scope.type == L::kMsgHashGimmickOwner && g_scope.slot < players::kSlots) {
            after = static_cast<uint8_t>(g_scope.slot);
        } else if (before == 0) {
            constexpr unsigned kLast = players::kSlots - 1;
            std::lock_guard<std::mutex> lk(s.mu);
            after = s.seats[kLast].seated ? 0xff : kLast;
        }
        if (after != before) guest::wr<uint8_t>(msg + L::kGimmickParamMember, after);
        NXLOG_I(kTag, "server tunnel: SyncGimmickParam cell=%08x state %u member %u -> %u (%s)", guest::rd<uint32_t>(msg + L::kGimmickParamCell),
                guest::rd<uint32_t>(msg + L::kGimmickParamValue), before, after, g_scope.active ? net_codec::type_name(g_scope.type) : "the host's own step");
    }

    Outgoing o;
    o.target_slot = target_slot;
    o.epoch = scope_epoch;
    o.type_hash = hash;
    o.mode = send_mode;
    o.target = send_target;
    std::string why;
    if (!net_codec::serialize(c, s.base, msg, &o.payload, &why)) {
        NXLOG_W(kTag, "server tunnel: serialize failed for host send %s (0x%08x): %s",
                net_codec::type_name(hash), hash, why.c_str());
        note_unsent(hash, mode, target, "serialize failed: " + why);
        c->x[0] = 0;
        return 1;
    }
    if (g_scope.active) {
        o.reply_to = g_scope.seq;
        o.reply_slot = static_cast<uint8_t>(g_scope.slot);
        if (const auto ok = net_codec::reply_accepted(hash, msg)) o.accepted = *ok ? 1 : 0;
    }
    if (g_scope.active && mode == 2 && target == g_scope.slot && is_reply_to(hash, g_scope.type)) {
        g_scope.replied = true;
        g_scope.accepted = o.accepted > 0;
    }
    queue_outgoing(std::move(o), "native host send");
    c->x[0] = 1;
    return 1;
}

int on_slot_send(::Ctx* c, uint64_t, void*) {
    State& s = st();
    if (!tunnel_session::active()) return 0;
    const uint64_t n = ++s.slot_send_hits;
    note_unsent(0, 0, 0xff, "direct slot send suppressed; its type is not read");
    if (n <= 10 || n % 100 == 0)
        NXLOG_I(kTag, "server tunnel: direct slot send suppressed (hit #%llu)", static_cast<unsigned long long>(n));
    c->x[0] = 1;
    return 1;
}

void deactivate_host(::Ctx* c, bool stage_up, const char* why) {
    State& s = st();
    if (c && stage_up && tunnel_session::active()) {
        reservations::release_all(c, s.base, why);
        followers::session_ends(c, why);
    } else {
        reservations::forget_all();
    }
    if (tunnel_session::deactivate(c, stage_up, why))
        NXLOG_I(kTag, "server tunnel: totals rx=%llu rx_rej=%llu tx=%llu suppressed_sends=%llu", static_cast<unsigned long long>(s.rx_total),
                static_cast<unsigned long long>(s.rx_rejected), static_cast<unsigned long long>(s.tx_total),
                static_cast<unsigned long long>(s.drop_unallowed_total));
}

void activate_host(::Ctx* c) {
    State& s = st();
    msg_policy::check(c, s.base, "server");
    msg_refusal::check(c, s.base, "server");
    followers::before_session(c);
    if (!tunnel_session::activate(c)) return;
    std::lock_guard<std::mutex> lk(s.mu);
    for (unsigned slot = 0; slot < players::kSlots; ++slot)
        if (s.seats[slot].seated) s.seats[slot].needs_reset = true;
}

void sync_seated_members(::Ctx* c) {
    State& s = st();
    const uint64_t world = guest::deref(s.base + L::kWorld);
    const bool abilities_changed = tunnel_session::abilities_changed();
    std::array<SeatState, players::kSlots> snap{};
    {
        std::lock_guard<std::mutex> lk(s.mu);
        for (unsigned slot = 0; slot < players::kSlots; ++slot) {
            snap[slot] = s.seats[slot];
            s.seats[slot].needs_reset = false;
        }
    }

    const uint64_t sp = guest::scratch(c, 0x200);
    for (unsigned slot = 0; slot < players::kSlots; ++slot) {
        if (!snap[slot].seated) continue;
        if (snap[slot].needs_reset) {
            if (slot == 0 && (!bodies::applied_body(slot, snap[slot].uuid) || actions::seat_of(snap[slot].uuid) != 0)) {
                // A stage load or seat replacement can precede the native body and bag.
                std::lock_guard<std::mutex> lk(s.mu);
                if (s.seats[slot].epoch == snap[slot].epoch) s.seats[slot].needs_reset = true;
                continue;
            }
            admission::reset_casts(slot, snap[slot].epoch);
            if (world && guest::ok(world + L::kWorldRequests, 10))
                guest::call(c, s.base + L::kReqQueueResetHost, world + L::kWorldRequests, slot, 0, 0, 0, sp);
            tunnel_session::sync_member(slot, snap[slot].uuid);
            bag::Contents cur_bag;
            if (actions::bag_of(slot, &cur_bag)) bag::write_mirror(s.base, slot, cur_bag.slots);
            NXLOG_I(kTag, "server tunnel: synced native host member slot %u (epoch=%llu, req queue reset, mirror & flags synced)",
                    slot, static_cast<unsigned long long>(snap[slot].epoch));
        } else if (abilities_changed) {
            tunnel_session::sync_member(slot, snap[slot].uuid);
        }
    }
}

// A message the game sends from one player to all others: the server's copy accepted it, so the others get the same bytes.
void relay(unsigned from, const proto::NativeTunnel& pkt, const std::vector<uint8_t>& payload) {
    std::array<uint64_t, players::kSlots> to{};
    {
        std::lock_guard<std::mutex> lk(st().mu);
        for (unsigned slot = 0; slot < players::kSlots; ++slot)
            if (slot != from && st().seats[slot].seated) to[slot] = st().seats[slot].epoch;
    }
    for (unsigned slot = 0; slot < players::kSlots; ++slot) {
        if (!to[slot]) continue;
        Outgoing o;
        o.target_slot = o.target = static_cast<uint8_t>(slot);
        o.epoch = to[slot];
        o.type_hash = pkt.type_hash;
        o.mode = 2;
        o.payload = payload;
        queue_outgoing(std::move(o), "relayed");
    }
}

// The game answers a hit on an object somebody uses with a line of its own, but only to its own player, and the one who hit sees the object
// free in their game. So the server sends them that line.
void tell_in_use(unsigned slot, uint32_t cell) {
    proto::Cue cue;
    cue.kind = proto::CueKind::Banner;
    cue.id = L::kLineInUse;
    cue.text = "another player uses the object";
    executor::cue(static_cast<int>(slot), std::move(cue));
    NXLOG_I(kTag, "server tunnel: slot=%u hit the object at %08x, which another player uses: the game's own line goes to them", slot, cell);
}

void dispatch_inbound(::Ctx* c, item_records::Batch* records) {
    State& s = st();
    std::deque<Inbound> batch;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (s.in.empty()) return;
        batch.swap(s.in);
    }

    std::vector<Outgoing> staged;
    struct StageGuard {
        std::vector<Outgoing>* prev;
        explicit StageGuard(std::vector<Outgoing>* dst) : prev(g_stage_out) { g_stage_out = dst; }
        ~StageGuard() { g_stage_out = prev; }
    } stage_guard(&staged);

    std::array<bool, players::kSlots> slot_loaded{};
    std::array<bool, players::kSlots> slot_dirty{};
    std::array<bool, players::kSlots> slot_waits{};   // an item request was accepted: that player's game waits for the bag that follows
    std::array<bag::Contents, players::kSlots> slot_bags{};
    bool poll_drops = false;
    std::deque<Inbound> later;   // a request the game was not ready for, and what the same player sent after it
    std::array<bool, players::kSlots> held{};
    for (Inbound& item : batch) {
        const unsigned slot = item.slot;
        const proto::NativeTunnel& pkt = item.msg;
        if (slot < held.size() && held[slot]) {
            later.push_back(std::move(item));
            continue;
        }
        bool seat_ok = false, binding = false;
        std::string uuid;
        {
            std::lock_guard<std::mutex> lk(s.mu);
            if (slot < players::kSlots && s.seats[slot].seated && s.seats[slot].epoch == pkt.epoch) {
                // A new connection may have arrived after this frame's member sync.
                binding = slot == 0 && s.seats[slot].needs_reset;
                seat_ok = true;
                uuid = s.seats[slot].uuid;
                // Fenced before the seat lock drops, so an unseat during dispatch cannot free the seat for reuse.
                if (!binding && !item.pre_refused && pkt.type_hash == L::kStrengthRequest) strength::begin_request(slot, pkt.epoch);
            }
        }
        if (binding) {
            // Wait for the native body and bag without ever replying with the old occupant's slots.
            const uint64_t now = qpc::now_ns();
            if (!item.binding_since_ns) item.binding_since_ns = now;
            if (now - item.binding_since_ns < kNotReadyDeadlineNs) {
                // All packets in this stream wait on the same binding, each with its own deadline.
                later.push_back(std::move(item));
            } else {
                ++s.rx_rejected;
                if (!item.pre_refused) settle(slot, pkt, ledger::Outcome::RefusedByGate, "seat binding timed out");
                send_refusal(c, slot, pkt, "seat binding timed out", false);
            }
            continue;
        }
        if (item.pre_refused) {
            // An item refusal advances the native counter. Never advance a replacement seat's queue.
            ++s.rx_rejected;
            if (seat_ok) send_refusal(c, slot, pkt, item.pre_refuse_why);
            continue;
        }
        struct InFlight {
            unsigned slot;
            bool on;
            ~InFlight() { if (on) strength::end_request(slot); }
        } in_flight{slot, seat_ok && pkt.type_hash == L::kStrengthRequest};
        if (!seat_ok || !bodies::ready(slot) || !players::in_slot(s.base, slot)) {
            ++s.rx_rejected;
            NXLOG_W(kTag, "server tunnel: RX slot=%u seq=%u %s dropped (seat not ready or epoch changed)",
                    slot, pkt.seq, net_codec::type_name(pkt.type_hash));
            settle(slot, pkt, ledger::Outcome::RefusedByGate, seat_ok ? "seat body not ready" : "seat gone or stream renewed");
            if (seat_ok) send_refusal(c, slot, pkt, "seat body not ready");
            continue;
        }

        // Sync host bag mirror & ability flags once per slot per batch so rapid back-to-back pickups accumulate cleanly.
        if (!slot_loaded[slot] && actions::bag_of(slot, &slot_bags[slot]))
            slot_loaded[slot] = bag::write_mirror(s.base, slot, slot_bags[slot].slots);
        if (slot == 0 && !slot_loaded[slot]) {
            ++s.rx_rejected;
            settle(slot, pkt, ledger::Outcome::RefusedByGate, "visitor bag unavailable");
            send_refusal(c, slot, pkt, "visitor bag unavailable");
            continue;
        }
        acting::VisitorIdentity identity(s.base, slot, uuid);
        if (!identity.valid()) {
            ++s.rx_rejected;
            settle(slot, pkt, ledger::Outcome::RefusedByGate, "visitor identity unavailable");
            send_refusal(c, slot, pkt, "visitor identity unavailable");
            continue;
        }
        tunnel_session::sync_member(slot, uuid);

        struct ScopeGuard {
            TunnelScope prev;
            ScopeGuard(unsigned sl, uint64_t ep, uint32_t seq, uint32_t type) : prev(g_scope) {
                g_scope = {sl, ep, true};
                g_scope.seq = seq;
                g_scope.type = type;
            }
            ~ScopeGuard() { g_scope = prev; }
        } scope(slot, pkt.epoch, pkt.seq, pkt.type_hash);

        uint32_t sub_info = 0;
        admission::TerrainTarget terrain;
        std::vector<uint8_t> rides;   // a handcar request: the rides before it
        int room_before = -1, left_before = -1;   // a room request: how many were counted in the room, and in the one left for it
        bool room_member = false;                 // and whether this player was
        bool relayed = false;
        std::vector<uint8_t> relay_payload;
        const bool item_request = net_codec::is_item_request(pkt.type_hash);
        uint16_t made_recipe = 0, made_count = 0;   // a workbench order
        uint8_t cook_recipe = 0;                    // a cooking request
        uint16_t cook_times = 0;
        bool cook_double = false;
        uint16_t trade_creature = 0;                // a trade at a creature's stand
        std::optional<item_search::Question> question;
        bool newly_got = true;                      // what this request gets the player counts for "collect" goals
        auto before_recv = [&](uint64_t msg, std::string* why) -> bool {
            const uint32_t kind = pkt.liquid_origin ? 1 : msg_policy::kind_of(pkt.type_hash, msg);
            if (!msg_policy::open(pkt.type_hash, kind)) {
                *why = msg_policy::why_closed(pkt.type_hash, kind);
                return false;
            }
            // The authenticated seat, whatever the client wrote.
            msg_policy::stamp_sender(pkt.type_hash, msg, slot);
            if (pkt.type_hash == L::kStrengthRequest) {
                if (pkt.mode != 1 || pkt.target != 0xff || !pkp_strength_session_lift() ||
                    !g_scope.strength.bind(msg, static_cast<uint8_t>(slot))) {
                    *why = "Strength requires an authenticated request over the native host route";
                    return false;
                }
                if (admission::strength(c, s.base, slot, pkt, g_scope.strength)) g_scope.admitted_request = msg;
                const auto& req = g_scope.strength;
                NXLOG_I(kTag, "server tunnel: Strength op=%u slot=%u seq=%u anchor=%08x dest=%08x echo=%08x part=%u arg=%d revision=%u admitted=%d",
                        req.mode, slot, pkt.seq, req.anchor, req.dest, req.echo, req.part, int(int8_t(req.arg)), pkt.target_revision,
                        int(g_scope.admitted_request != 0));
                return true;
            }
            if (admission::is_terrain(pkt.type_hash)) {
                const bool good = admission::terrain(s.base, slot, pkt, msg, item.not_ready_since_ns != 0, &terrain, why);
                sub_info = terrain.cell.word;
                return good;
            }
            if (pkt.type_hash == L::kCharacterHit)   // for the log: target, attacker
                sub_info = uint32_t{guest::rd<uint16_t>(msg + L::kHitTarget)} << 16 | guest::rd<uint16_t>(msg + L::kHitAttacker);
            if (pkt.type_hash == L::kPartyRequest) return party_sync::admit(c, slot, msg, why);
            if (pkt.type_hash == L::kMsgHashReqArrival) {   // the scene needs the talk line: without it nobody gets the grass
                sub_info = guest::rd<uint8_t>(msg + L::kArrivalReqRow);
                if (sub_info >= L::kArrivalRows) *why = "no such row of shaking grass";
                else if (guest::rd<uint8_t>(msg + L::kArrivalReqTake)) *why = talks::taken();
                NXLOG_I(kTag, "arrival: slot %u asks for shaking grass row %u at cell %08x%s%s", slot, sub_info,
                        guest::rd<uint32_t>(msg + L::kArrivalReqCell), why->empty() ? "" : ": refused, ", why->c_str());
                return why->empty();
            }
            if (pkt.type_hash == L::kMsgHashReqNpcTask) building::job_asked(slot, msg);
            if (pkt.type_hash == L::kMsgHashItemSearch) question.emplace(c, msg, slot, slot_loaded);
            if (msg_policy::relayed(pkt.type_hash)) relayed = net_codec::serialize(c, s.base, msg, &relay_payload, why);
            if (item_request) {
                sub_info = kind;
                const uint64_t body = msg + net_codec::item_fields(pkt.type_hash).body;
                item_records::mark_dropped(s.base, kind, body);
                if (kind == L::kResUseCraft) {
                    made_recipe = guest::rd<uint16_t>(body + L::kResUseCraftRecipeBodyOff);
                    made_count = guest::rd<uint16_t>(body + L::kResUseCraftCountBodyOff);
                }
                if (kind == L::kResUseCook) {
                    cook_recipe = guest::rd<uint8_t>(body + L::kResUseCookRecipeBodyOff);
                    cook_times = guest::rd<uint16_t>(body + L::kResUseCookTimesBodyOff);
                    cook_double = guest::rd<uint32_t>(body + L::kResUseWorldItemFlagsBodyOff) & L::kResUseCookDouble;
                }
                if (kind == L::kResUseStandTrade) trade_creature = guest::rd<uint16_t>(body + L::kResUseTradeActorBodyOff);
                return admission::item(s.base, slot, pkt, msg, slot_loaded[slot] ? &slot_bags[slot] : nullptr, why);
            }
            if (pkt.type_hash == L::kMsgHashReqRoom) {
                sub_info = guest::rd<uint32_t>(msg + L::kRoomReqRoom);
                room_before = room_count::inside(s.base, sub_info);
                left_before = room_count::inside(s.base, guest::rd<uint32_t>(msg + L::kRoomReqLeft));
                room_member = room_count::counted(s.base, sub_info, slot);
                return true;
            }
            if (pkt.type_hash == L::kMsgHashReqPickParts) {
                sub_info = guest::rd<uint32_t>(msg + L::kPickPartsCellOff);
                return true;
            }
            if (pkt.type_hash == L::kMsgHashTram) {
                sub_info = kind;
                if (kind != 0 && kind != 2 && kind != 4) {
                    *why = "invalid client Tram sub-kind";
                    NXLOG_W(kTag, "tram: slot %u seq=%u refused (kind %u): %s", slot, pkt.seq, kind, why->c_str());
                    return false;
                }
                const char* act = kind == 0 ? "start" : kind == 2 ? "board" : "dismount";
                NXLOG_I(kTag, "tram: slot %u seq=%u asked %s (kind %u, cell %08x, tram %u seat %u)", slot, pkt.seq, act, kind,
                        guest::rd<uint32_t>(msg + L::kTramCellOff), unsigned(guest::rd<uint8_t>(msg + L::kTramSlotOff)),
                        unsigned(guest::rd<uint8_t>(msg + L::kTramSeatOff)));
                rides = habitats::handcar_rows(s.base);
                return true;
            }
            return true;
        };

        uint32_t res = 0;
        std::string why;
        auto after_recv = [&](uint64_t msg, uint32_t result) {
            if (item_request) newly_got = item_records::newly_got(c, s.base, sub_info, msg + net_codec::item_fields(pkt.type_hash).body);
            if (item_request && sub_info == L::kResUseBall) {
                NXLOG_I(kTag, "item ball: slot %u seq=%u answered: %s", slot, pkt.seq, g_scope.accepted ? "opened" : "refused by the game");
                if (g_scope.accepted) records->opened(c, s.base, slot, msg + net_codec::item_fields(pkt.type_hash).body);
            }
            if (item_request && sub_info == L::kResUseTalkEnd) {
                NXLOG_I(kTag, "event items: slot %u seq=%u answered: %s", slot, pkt.seq,
                        g_scope.accepted ? "kept" : "refused by the game, bag and items do not add up");
                const uint64_t body = msg + net_codec::item_fields(pkt.type_hash).body;
                if (g_scope.accepted && guest::rd<uint8_t>(body + L::kTalkEndKind) == L::kTalkEndFlower) bodies::flower_taken(slot);
            }
            if (item_request && (sub_info == L::kResUsePrinter || sub_info == L::kResUseMusic)) {
                const uint64_t body = msg + net_codec::item_fields(pkt.type_hash).body;
                const bool full = g_scope.accepted && (guest::rd<uint32_t>(body + L::kResUseItemBodyOff) & items::kIdMask) &&
                                  !guest::rd<uint16_t>(body + L::kResUseCountBodyOff);
                NXLOG_I(kTag, "%s: slot %u seq=%u answered: %s", sub_info == L::kResUsePrinter ? "printer" : "music player", slot, pkt.seq,
                        full ? "no room in the bag, nothing changed" : g_scope.accepted ? "done" : "refused by the game");
            }
            if (item_request && sub_info == L::kResUseWallpaper) {
                const uint64_t body = msg + net_codec::item_fields(pkt.type_hash).body;
                unsigned back = 0;
                for (uint32_t i = 0; g_scope.accepted && i < L::kResUsePaperBack; ++i) back += guest::rd<uint16_t>(body + L::kResUsePaperBackBodyOff + 2 * i) != 0;
                const bool taken = guest::rd<uint32_t>(body + L::kResUseWorldItemFlagsBodyOff) & L::kResUsePaperTaken;
                NXLOG_I(kTag, "wallpaper: slot %u seq=%u answered: %s, %u old papers back", slot, pkt.seq,
                        !g_scope.accepted ? "refused by the game" : taken ? "put up" : "it was there already", back);
            }
            if (item_request && sub_info == L::kResUsePaint)
                NXLOG_I(kTag, "paint: slot %u seq=%u answered: %s", slot, pkt.seq, g_scope.accepted ? "painted" : "refused by the game");
            if (item_request && sub_info == L::kResUseHoney) {
                const uint64_t body = msg + net_codec::item_fields(pkt.type_hash).body;
                NXLOG_I(kTag, "honey: slot %u seq=%u answered: %s (reason %u)", slot, pkt.seq,
                        g_scope.accepted ? "the creatures of that home come" : "refused by the game, no honey taken",
                        unsigned(guest::rd<uint16_t>(body + L::kResUseErrCodeBodyOff)));
            }
            if (item_request && sub_info == L::kResUsePullUp)
                NXLOG_I(kTag, "pull up: slot %u seq=%u answered: %s", slot, pkt.seq, g_scope.accepted ? "pulled up" : "refused by the game");
            if (item_request && sub_info == L::kResUseWorldItem) {
                const uint64_t body = msg + net_codec::item_fields(pkt.type_hash).body;
                const bool fruit = (guest::rd<uint32_t>(body + L::kResUseWorldItemFlagsBodyOff) & L::kResUseWorldItemInList) != 0;
                NXLOG_I(kTag, "%s: slot %u seq=%u answered: %s", fruit ? "fruit" : "covers", slot, pkt.seq, g_scope.accepted ? "picked up" : "refused by the game");
            }
            if (pkt.type_hash == L::kMsgHashReqArrival && guest::rd<uint8_t>(msg + L::kArrivalReqTake)) {
                NXLOG_I(kTag, "arrival: slot %u row %u: %s", slot, sub_info, g_scope.accepted ? "the game gave it" : "the game refused");
                if (g_scope.accepted) talks::meet(slot, static_cast<uint8_t>(sub_info));
            }
            if (pkt.type_hash == L::kMsgHashReqNpcTask) building::job_answered(slot, msg, g_scope.accepted);
            if (pkt.type_hash == L::kMsgHashReqRoom) {
                const uint8_t kind = guest::rd<uint8_t>(msg + L::kRoomReqKind);
                const bool leaves = kind == L::kRoomKindLeave, wrong = room_member != leaves;
                static uint32_t asked = 0;
                if (const uint32_t n = ++asked; wrong || n <= 200 || n % 25 == 0)
                    NXLOG_I(kTag, "rooms: slot %u seq=%u %s room %u: %s, %d counted there before, %d now%s; request %u", slot, pkt.seq,
                            leaves ? "leaves" : kind == L::kRoomKindChange ? "changes to" : "enters", sub_info,
                            g_scope.accepted ? "granted" : "refused by the game", room_before, room_count::inside(s.base, sub_info),
                            !wrong ? "" : leaves ? "; THIS PLAYER WAS NOT COUNTED THERE" : "; this player was counted there already", n);
                if (kind == L::kRoomKindChange) {
                    const uint32_t left = guest::rd<uint32_t>(msg + L::kRoomReqLeft);
                    NXLOG_I(kTag, "rooms: slot %u seq=%u left room %u for it, %d counted there before, %d now", slot, pkt.seq, left, left_before,
                            room_count::inside(s.base, left));
                }
            }
            if (pkt.type_hash == L::kMsgHashTram) {
                if (g_scope.tram_refused)
                    NXLOG_I(kTag, "tram: slot %u seq=%u refused by the game (kind %u -> reply %u)", slot, pkt.seq, sub_info, g_scope.tram_refuse_kind);
                else if (habitats::handcar_rows(s.base) == rides)
                    NXLOG_I(kTag, "tram: slot %u seq=%u changed no ride (kind %u)%s", slot, pkt.seq, sub_info, sub_info == 4 ? ": no ride of this player" : "");
                else
                    NXLOG_I(kTag, "tram: slot %u seq=%u accepted (kind %u)", slot, pkt.seq, sub_info);
            }
            if (const uint8_t move = result ? 0 : terrain.broken_by(s.base, slot, pkt, msg)) story_notices::broke(slot, move, terrain.part);
            if (result && result != kResultNotReady && pkt.type_hash == L::kMsgHashRemoveParts && pkt.cast_serial &&
                reservations::taken_by_other(slot, terrain.cell.word))
                tell_in_use(slot, terrain.cell.word);
            reservations::after_message(c, s.base, slot, pkt.type_hash, msg, ledger::reply_type(pkt.type_hash) ? g_scope.accepted : result == 0);
        };
        auto water = [&](uint64_t msg) { return admission::water(c, s.base, slot, pkt, msg, terrain); };
        const bool ok = net_codec::dispatch(c, s.base, pkt.type_hash, pkt.payload, before_recv, &res, &why, after_recv, water);
        question.reset();
        const bool not_ready = !g_scope.replied && pkt.type_hash != L::kStrengthRequest &&
                               (ok ? res == kResultNotReady : admission::is_terrain(pkt.type_hash) && !terrain.loaded);
        if (not_ready) {
            const uint64_t now = qpc::now_ns();
            if (!item.not_ready_since_ns) {
                item.not_ready_since_ns = now;
                NXLOG_I(kTag, "server tunnel: slot=%u seq=%u %s (sub=0x%x) asked where the server is not ready; asking again for %.1f s", slot, pkt.seq,
                        net_codec::type_name(pkt.type_hash), sub_info, static_cast<double>(kNotReadyDeadlineNs) / 1e9);
            }
            if (now - item.not_ready_since_ns < kNotReadyDeadlineNs) {
                held[slot] = true;
                later.push_back(std::move(item));
                continue;
            }
            NXLOG_W(kTag, "server tunnel: slot=%u seq=%u %s (sub=0x%x) still not ready after %.1f s: refused", slot, pkt.seq,
                    net_codec::type_name(pkt.type_hash), sub_info, static_cast<double>(now - item.not_ready_since_ns) / 1e9);
        }
        terrain.finish(s.base, slot, pkt, ok, res, why);
        const uint64_t rx_n = ++s.rx_total;
        if (!ok) {
            ++s.rx_rejected;
            NXLOG_W(kTag, "server tunnel: RX #%llu slot=%u seq=%u %s (0x%08x, %zu B) refused: %s",
                    static_cast<unsigned long long>(rx_n), slot, pkt.seq, net_codec::type_name(pkt.type_hash),
                    pkt.type_hash, pkt.payload.size(), why.c_str());
            settle(slot, pkt, ledger::Outcome::RefusedByGate, why);
            send_refusal(c, slot, pkt, why);
            continue;
        }
        if (relayed && res == 0) relay(slot, pkt, relay_payload);
        // A type with a native reply stays open until that reply goes out (Server::world_deltas) or its deadline passes.
        if (res) settle(slot, pkt, ledger::Outcome::AnsweredRefused, "native receiver result " + std::to_string(res));
        else if (!ledger::reply_type(pkt.type_hash)) settle(slot, pkt, ledger::Outcome::Handled, "");
        // The receiver ran but did not answer (an item request the host's sequence gate rejected, a receiver that could not act yet).
        if (ledger::reply_type(pkt.type_hash) && !g_scope.replied && !(pkt.type_hash == L::kStrengthRequest && !g_scope.strength.pending) &&
            !send_refusal(c, slot, pkt, "native receiver result " + std::to_string(res) + " without a reply") && !res)
            settle(slot, pkt, ledger::Outcome::Handled, "nobody waits for a reply");

        if (pkt.type_hash == L::kStrengthRequest) {
            const auto& req = g_scope.strength;
            const int owner = strength::after_request(c, s.base, slot, req.mode, req.anchor, req.dest, req.part, g_scope.admitted_request != 0,
                                                      tunnel_session::active());
            NXLOG_I(kTag, "server tunnel: Strength slot=%u seq=%u native=%u reply_observed=%d owner=%d",
                    slot, pkt.seq, res, int(!req.pending), owner);
            continue;
        }
        poll_drops = true;
        if (made_recipe && g_scope.accepted) records->crafted(slot, made_recipe, made_count);
        if (cook_recipe && g_scope.accepted) records->cooked(slot, cook_recipe, cook_times, cook_double);
        if (trade_creature && g_scope.accepted) records->traded(slot, trade_creature);
        records->collected(slot);
        bool bag_changed = false;
        // After a yes the player's game holds a later refusal's bag back until this answer's bag is there (item_requests::mark_record_pending).
        slot_waits[slot] |= g_scope.accepted && (pkt.type_hash == L::kMsgHashReqResUse || pkt.type_hash == L::kMsgHashReqResUseLarge);
        if (slot_loaded[slot]) {
            std::vector<proto::BagSlot> after_slots;
            if (bag::read_mirror(s.base, slot, &after_slots) && after_slots != slot_bags[slot].slots) {
                records->gained(slot, slot_bags[slot].slots, after_slots, newly_got);
                slot_bags[slot].slots = std::move(after_slots);
                slot_dirty[slot] = true;
                bag_changed = true;
            }
        }
        if (rx_n <= 40 || rx_n % 25 == 0) {
            NXLOG_I(kTag, "server tunnel: RX #%llu slot=%u seq=%u %s (sub=0x%x, %zu B) -> native res=%u bag_changed=%d",
                    static_cast<unsigned long long>(rx_n), slot, pkt.seq, net_codec::type_name(pkt.type_hash),
                    sub_info, pkt.payload.size(), res, bag_changed ? 1 : 0);
        }
        trace::activity(static_cast<int>(slot), "tunnel RX seq=%u %s sub=0x%x res=%u bag_changed=%u",
                        pkt.seq, net_codec::type_name(pkt.type_hash), sub_info, res, bag_changed ? 1u : 0u);
    }

    if (!later.empty()) {
        std::lock_guard<std::mutex> lk(s.mu);
        // A player who left while this batch ran had the rest of the queue dropped; these are refused by the seat check next frame.
        s.in.insert(s.in.begin(), std::make_move_iterator(later.begin()), std::make_move_iterator(later.end()));
    }

    // Atomically publish staged native replies, coalesced bag records, and ground-item deltas so the main thread
    // always drains a consistent commit point and sends ResponseResourceUse strictly before PlayerRecord/EntityDespawn.
    std::lock_guard<std::mutex> pub_lk(s.publish_mu);
    if (!staged.empty()) {
        std::lock_guard<std::mutex> lk(s.mu);
        for (Outgoing& o : staged) {
            if (s.out.size() < kMaxOutgoing) s.out.push_back(std::move(o));
            else note_lost(o, "server send queue full");
        }
    }
    for (unsigned slot = 0; slot < players::kSlots; ++slot) {
        bag::Contents same;
        if (slot_dirty[slot]) actions::commit_bag(slot, slot_bags[slot], "native tunnel");
        else if (slot_waits[slot] && actions::bag_of(slot, &same)) actions::commit_bag(slot, same, "native tunnel, nothing changed");
    }
    if (poll_drops) actions::poll_items_now();
}

}  // namespace

// The game's mover asks whether it moves an object for a player's Strength: only then does it put the object back when it could
// not add it at the destination.
extern "C" bool pkp_strength_moving() {
    return g_scope.active && g_scope.strength.pending && g_scope.admitted_request && g_scope.strength.mode >= 3;
}

extern "C" void pkp_strength_put_back(bool placed) {
    const auto& req = g_scope.strength;
    if (placed)
        NXLOG_W(kTag, "server strength: PUT BACK op=%u slot=%u part=%u: no room at %08x after it was taken away, back at %08x", req.mode,
                g_scope.slot, req.part, req.dest, req.anchor);
    else
        NXLOG_E(kTag, "server strength: OBJECT LOST op=%u slot=%u part=%u: neither %08x nor its old place %08x took it", req.mode,
                g_scope.slot, req.part, req.dest, req.anchor);
}

extern "C" bool pkp_strength_admitted(uint64_t request) {
    return request && g_scope.active && g_scope.strength.pending && g_scope.admitted_request == request;
}

void install(HookSet& hooks, uint64_t base) {
    State& s = st();
    s.base = base;
    s.travelling.store(false, std::memory_order_release);
    if (!base || !L::kNetReliableSend) {
        NXLOG_I(kTag, "server tunnel: disabled (unmapped game version)");
        return;
    }
    hooks.add_entry(base + L::kNetReliableSend, &on_reliable_send);
    hooks.add_entry(base + L::kNetSlotSend, &on_slot_send);
    tunnel_session::install(hooks, base);
    NXLOG_I(kTag, "server tunnel: installed (D0 native-host tunnel hooks armed; activates on stage up)");
}

void stop() {
    State& s = st();
    deactivate_host(nullptr, false, "stop");
    tunnel_session::clear_seated();
    s.travelling.store(false, std::memory_order_release);
    std::lock_guard<std::mutex> lk(s.mu);
    for (SeatState& seat : s.seats) seat = SeatState{};
    for (unsigned i = 0; i < players::kSlots; ++i) admission::reset_casts(i, 0);
    drop_inbound(s, 0xff, "server stopped");
    drop_outgoing(s, "server stopped");
    s.base = 0;
}

void seat(unsigned slot, uint64_t epoch, const std::string& uuid, bool put_down) {
    if (slot >= players::kSlots || !epoch) return;
    State& s = st();
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (s.seats[slot].seated && put_down) reservations::moved(slot);
        s.seats[slot] = {true, true, epoch, uuid};
        strength::on_seat(slot);
        drop_inbound(s, slot, "stream renewed before the game thread took it");
    }
    tunnel_session::set_seated(slot, true);
}

void unseat(unsigned slot, bool departed) {
    if (slot >= players::kSlots) return;
    State& s = st();
    tunnel_session::set_seated(slot, false);
    std::lock_guard<std::mutex> lk(s.mu);
    s.seats[slot] = SeatState{};
    strength::on_unseat(slot, departed);
    reservations::leaving(slot);
    drop_inbound(s, slot, "player left before the game thread took it");
}

void set_travel(bool travelling) {
    State& s = st();
    s.travelling.store(travelling, std::memory_order_release);
    if (travelling) {
        std::lock_guard<std::mutex> lk(s.mu);
        drop_inbound(s, 0xff, "area travel");
        drop_outgoing(s, "area travel");
    }
}

bool push_incoming(unsigned slot, proto::NativeTunnel msg, std::string* why) {
    if (slot >= players::kSlots) {
        if (why) *why = "invalid visitor slot";
        return false;
    }
    if (!msg_policy::to_server(msg.type_hash)) {
        if (why) *why = msg_policy::why_closed(msg.type_hash);
        return false;
    }
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (s.in.size() >= kMaxIncoming) {
        if (why) *why = "server tunnel queue full";
        return false;
    }
    s.in.push_back({slot, std::move(msg)});
    return true;
}

void push_refused(unsigned slot, proto::NativeTunnel msg, const std::string& why) {
    if (slot >= players::kSlots || !msg.epoch) return;
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (s.in.size() >= kMaxIncoming) return;   // the player's own deadline answers it
    s.in.push_back({slot, std::move(msg), true, why});
}

std::vector<Outgoing> take_outgoing() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    std::vector<Outgoing> r;
    r.swap(s.out);
    return r;
}

void drain_with_actions(actions::Out* actions_out, bool* has_actions, std::vector<Outgoing>* tunnel_out) {
    State& s = st();
    std::lock_guard<std::mutex> pub_lk(s.publish_mu);
    *has_actions = actions::take(actions_out);
    std::lock_guard<std::mutex> lk(s.mu);
    tunnel_out->swap(s.out);
}

void game_frame(::Ctx* c, bool stage_up) {
    State& s = st();
    if (!s.base || !L::kNetReliableSend) return;
    admission::flush_water_casts();
    const bool want = stage_up && !s.travelling.load(std::memory_order_acquire);
    if (!want) {
        if (tunnel_session::active())
            deactivate_host(c, stage_up, !stage_up ? "stage down" : "area travel");
        return;
    }
    if (!tunnel_session::active()) {
        activate_host(c);
        if (!tunnel_session::active()) return;
    }
    reservations::settle(c, s.base);
    sync_seated_members(c);
    item_records::Batch records;
    dispatch_inbound(c, &records);
    records.settle(c, s.base);
}

bool active() { return tunnel_session::active(); }

}  // namespace nxrt::games::pkp::world::server::tunnel
