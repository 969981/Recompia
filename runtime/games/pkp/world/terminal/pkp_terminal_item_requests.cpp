// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: the visitor's item requests (pkp_terminal_item_requests.h).
#include "world/terminal/pkp_terminal_item_requests.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_items.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "ui/pkp_screens.h"
#include "world/client/pkp_world_apply.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_anim.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_players.h"
#include "world/terminal/pkp_terminal_box.h"
#include "world/terminal/pkp_terminal_tunnel.h"
#include "world/terminal/pkp_terminal_tunnel_session.h"
#include "world/terminal/pkp_terminal_wall.h"

namespace nxrt::games::pkp::world::terminal::item_requests {
namespace {

namespace L = layout;
using proto::kTag;

constexpr uint64_t kReqQueueDeadlineNs = 5000000000ull;      // invariant 7: the game's own request queue waits this long at most
constexpr uint64_t kBoxCloseDeadlineNs = 5000000000ull;      // from a changed box closing to the request that says so
constexpr uint64_t kPendingRecordDeadlineNs = 5000000000ull;  // and this long for the server's bag after an accepted reply

// One request on the wire. seq 0: none.
struct Sent {
    uint64_t epoch = 0;
    uint32_t seq = 0;
    bool operator==(const Sent&) const = default;
};

// One that ran into the deadline, and how many reservations the host had given this player by then.
struct Expired {
    Sent sent;
    uint32_t grants = 0;
};

struct State {
    uint64_t base = 0;
    Sent sent;                          // the last one, the only one the game can wait for
    std::array<Expired, 8> expired{};   // those that ran into the deadline: the game gives their number to its next request
    size_t expired_at = 0;
    uint32_t sent_kind = 0xffffu;       // and its kind, for the log
    std::vector<uint8_t> refusable;     // the last one's body, if its receiver has to hear of a no: that needs the object
    uint64_t req_wait_start_ns = 0;
    uint16_t req_wait_q0 = 0;
    bool was_plain_bag_open = false;
    bool bag_locally_edited = false;
    bool bag_sync_in_flight = false;
    bool box_edited = false;            // and nothing sent for it yet
    uint64_t box_closed_ns = 0;
    net_codec::ObjectRef granted;       // the last object the host reserved for this player
    uint32_t grants = 0;                // how many so far
    bool event_unanswered = false;      // at the last frame an event waited with no request on its way
    bool return_box = false;            // the request that ends that reservation never reached the host: give it back at the next frame
    bool awaiting_record = false;
    uint64_t awaiting_record_base = 0;
    uint64_t awaiting_record_since_ns = 0;
    bool deferred_restore_pending = false;
    std::string deferred_restore_why;
    uint32_t unsent_kind = 0;           // for the log
    uint64_t unsent_ns = 0;
};

std::atomic<bool> g_edits_bag{false};   // for the wall
std::atomic<uint32_t> g_granted_cell{0};

State& st() {
    static State s;
    return s;
}

void clear_pending_record() {
    State& s = st();
    s.awaiting_record = false;
    s.awaiting_record_since_ns = 0;
    s.deferred_restore_pending = false;
    s.deferred_restore_why.clear();
}

void mark_record_pending() {
    State& s = st();
    s.awaiting_record = true;
    s.awaiting_record_base = world::client::apply::record_apply_count();
    s.awaiting_record_since_ns = qpc::now_ns();
    s.deferred_restore_pending = false;
    s.deferred_restore_why.clear();
}

void run_restore_now(::Ctx* c, const char* why) {
    wall::TunnelResponseScope resp_scope;
    if (!world::client::apply::restore_online_bag(c, why)) {
        NXLOG_W(kTag, "terminal tunnel: online-bag restore (%s) had no authoritative server bag yet",
                why ? why : "restore");
    }
}

void sync_pending_record(::Ctx* c) {
    State& s = st();
    if (!s.awaiting_record) return;
    if (world::client::apply::record_apply_count() != s.awaiting_record_base) {
        clear_pending_record();
        return;
    }
    const uint64_t now = qpc::now_ns();
    if (s.awaiting_record_since_ns && now - s.awaiting_record_since_ns >= kPendingRecordDeadlineNs) {
        const double waited_s = static_cast<double>(now - s.awaiting_record_since_ns) / 1e9;
        const bool do_restore = s.deferred_restore_pending;
        std::string why = std::move(s.deferred_restore_why);
        clear_pending_record();
        NXLOG_W(kTag, "terminal tunnel: pending PlayerRecord deadline (%.1f s) expired (deferred_restore=%d, why=%s)",
                waited_s, do_restore ? 1 : 0, do_restore ? why.c_str() : "none");
        if (do_restore && c) run_restore_now(c, why.c_str());
    }
}

// The server did not accept an edit: its bag again, and with a box open or just closed the box's contents too.
void restore_bag_once(::Ctx* c, const char* why) {
    State& s = st();
    box::restore(why);
    if (s.awaiting_record && world::client::apply::record_apply_count() != s.awaiting_record_base) {
        clear_pending_record();
    }
    if (s.awaiting_record) {
        s.deferred_restore_pending = true;
        s.deferred_restore_why = why ? why : "deferred restore";
        NXLOG_I(kTag, "terminal tunnel: deferred online-bag restore (%s): authoritative PlayerRecord is pending (deadline 5.0 s)",
                s.deferred_restore_why.c_str());
        return;
    }
    run_restore_now(c, why);
}

// A box whose close the host never heard of: the game's own give-back message, which also frees it here (free_here).
void return_box(::Ctx* c) {
    State& s = st();
    s.return_box = false;
    if (!s.granted.cell) return;
    net_codec::Message back(c, s.base, L::kMsgHashGimmickOwner);
    if (back) {
        back.give_back(s.granted, tunnel_session::member());
        guest::call(c, s.base + L::kNetReliableSend, 0, 0, back.ptr(), 1, 0xff, guest::scratch(c, 0x200));
    }
}

// The runners of this player's own events, by what `test` finds.
template <class Test>
bool any_event(Test test) {
    const uint64_t runners = st().base ? guest::deref(st().base + L::kEventRunners) : 0;
    if (!runners || !guest::ok(runners, 2 * L::kRunnerSize)) return false;
    for (uint64_t r = runners; r < runners + 2 * L::kRunnerSize; r += L::kRunnerSize) {
        const bool idle = guest::rd<uint32_t>(r + L::kRunnerNow) >= L::kRunnerIdleFrom && guest::rd<uint32_t>(r + L::kRunnerNext) >= L::kRunnerIdleFrom;
        if (!idle && test(r)) return true;
    }
    return false;
}

bool event_runs() { return any_event([](uint64_t) { return true; }); }
bool event_waits() { return any_event([](uint64_t r) { return guest::rd<uint8_t>(r + L::kRunnerAnswerWait) != 0; }); }

// An event that gave or took items holds the player until its request is answered, also when the game could not send it. This gives it
// the game's own refusal: the server's bag, and what it took from the world stands there again. body: the request's, 0 when it was never made.
void refuse_event(::Ctx* c, uint64_t body, const char* why) {
    State& s = st();
    const net_codec::Message msg(c, s.base, L::kMsgHashReqResUse);
    std::vector<proto::BagSlot> own;
    const bool whole = L::kTalkEndAnswer && msg && world::client::apply::server_bag(&own) && own.size() == proto::kBagSlots;
    const uint64_t sp = guest::scratch(c, 0x200);
    if (whole) {
        const uint64_t at = msg.ptr() + L::kResUsePayloadOff;
        if (body) std::memcpy(reinterpret_cast<void*>(at), reinterpret_cast<const void*>(body), L::kResUsePayloadBytes);
        else std::memset(reinterpret_cast<void*>(at), 0, L::kResUsePayloadBytes);
        net_codec::put_bag(at, L::kResUseTalkEnd, own);
        const wall::OwnerScope owner;
        guest::call(c, s.base + L::kTalkEndAnswer, 0, at, 0, 0, 0, sp);
    }
    if (event_waits()) guest::call(c, s.base + L::kResourceWaitEnd, 0, 0, 0, 0, 0, sp);   // the game's refusal skips it when it finds no bag to write
    NXLOG_W(kTag, "event items: the event's request got no answer (%s): %s, an event still waits: %d", why,
            whole ? "refused as the game does it" : "only its wait ended", int(event_waits()));
}

// The game's own refusal of a pull up nobody answers: the player lets go of the plant, which stays. The game does not look whether its request
// went out, and would wait in the pulling motion. body: the request's, 0 when it is gone.
void refuse_pull_up(::Ctx* c, uint64_t body, const char* why) {
    State& s = st();
    const uint64_t own = players::in_slot(s.base, 0);
    const int action = own ? anim::action(own) : 0;
    const net_codec::Message msg(c, s.base, L::kMsgHashReqResUse);
    const bool pulls = L::kPullUpAnswer && msg && action == L::kPullUpAction;   // else the motion is over and must not end a second time
    if (pulls) {
        const uint64_t at = msg.ptr() + L::kResUsePayloadOff;
        if (body) std::memcpy(reinterpret_cast<void*>(at), reinterpret_cast<const void*>(body), L::kResUsePayloadBytes);
        else std::memset(reinterpret_cast<void*>(at), 0, L::kResUsePayloadBytes);
        const wall::TunnelResponseScope scope;
        guest::call(c, s.base + L::kPullUpAnswer, 0, at, 0, 0, 0, guest::scratch(c, 0x200));
    }
    NXLOG_W(kTag, "pull up: no answer will come (%s): %s, action %d -> %d", why, pulls ? "refused as the game does it" : "the player no longer pulls",
            action, own ? int(anim::action(own)) : 0);
}

// The game's own refusal of a request nobody answers. Furniture is given back, which stays reserved for this player otherwise; an object that
// is gone needs nothing, its handler finds that out itself. For wallpaper the player is told, and the chosen item is let go.
void refuse_unanswered(::Ctx* c, uint32_t kind, uint64_t body, const char* why) {
    State& s = st();
    const net_codec::Message msg(c, s.base, L::kMsgHashReqResUse);
    if (msg) {
        const uint64_t at = msg.ptr() + L::kResUsePayloadOff;
        std::memcpy(reinterpret_cast<void*>(at), reinterpret_cast<const void*>(body), L::kResUsePayloadBytes);
        const wall::TunnelResponseScope scope;
        guest::call(c, s.base + L::refusal_receiver(kind), 0, at, 0, 0, 0, guest::scratch(c, 0x200));
    }
    NXLOG_W(kTag, "item request: no answer will come for kind 0x%x at cell %08x (%s): %s", kind, guest::rd<uint32_t>(body + L::kResUseCellBodyOff), why,
            msg ? "refused as the game does it" : "no message to refuse it with");
}

// The game raises the wait before it asks whether it may send at all. With the request queue settled nobody will answer any more; the second
// frame in a row says it is not the frame of the sending itself.
void check_unanswered_event(::Ctx* c) {
    State& s = st();
    const bool waits = event_waits(), twice = waits && s.event_unanswered;
    s.event_unanswered = waits && !twice;
    if (!twice) return;
    refuse_event(c, 0, "none was on its way");
    restore_bag_once(c, "event items: never sent");
}

void check_queue_deadline(::Ctx* c) {
    State& s = st();
    const uint64_t world = s.base ? guest::deref(s.base + L::kWorld) : 0;
    if (!world || !guest::ok(world + L::kWorldRequests, 10)) return;
    const uint64_t q = world + L::kWorldRequests;
    const uint16_t q0 = guest::rd<uint16_t>(q);
    const uint16_t q1 = guest::rd<uint16_t>(q + 2);
    const uint16_t q4 = guest::rd<uint16_t>(q + 8);
    if (q0 == q1 && q4 == 0xffffu) {
        s.req_wait_start_ns = 0;
        check_unanswered_event(c);
        return;
    }
    s.event_unanswered = false;
    const uint64_t now = qpc::now_ns();
    if (!s.req_wait_start_ns || q0 != s.req_wait_q0) {
        s.req_wait_start_ns = now;
        s.req_wait_q0 = q0;
        return;
    }
    if (now - s.req_wait_start_ns < kReqQueueDeadlineNs) return;
    const double waited_s = static_cast<double>(now - s.req_wait_start_ns) / 1e9;
    s.req_wait_start_ns = 0;
    // Return q[0] to the last answered sequence q[1] (never zero q[0..1], which desyncs against host_q[slot]),
    // clear the locked kind q[4], and run the native unlock path so the next pickup works without a rejoin.
    // The next request reuses that number, so prepare() knows a late reply to this one by its tunnel sequence.
    if (s.sent.seq) s.expired[s.expired_at++ % s.expired.size()] = {s.sent, s.grants};
    s.sent = {};
    guest::wr<uint16_t>(q, q1);
    guest::wr<uint16_t>(q + 8, 0xffffu);
    const uint64_t sp = guest::scratch(c, 0x200);
    const uint64_t own = players::in_slot(s.base, 0);
    if (own) {
        if (L::kPlayerInputLockCall)
            guest::call_n<6>(c, s.base + L::kPlayerInputLockCall, {own, 0, 8, 0, 0x51, 0}, sp);
        if (L::kPlayerReqLockByte && guest::ok(own + L::kPlayerReqLockByte, 1)) {
            const uint8_t fl = guest::rd<uint8_t>(own + L::kPlayerReqLockByte);
            guest::wr<uint8_t>(own + L::kPlayerReqLockByte, static_cast<uint8_t>(fl & ~uint8_t{2}));
        }
    }
    if (event_waits()) refuse_event(c, 0, "request queue deadline");
    if (q4 == L::kResUsePullUp) refuse_pull_up(c, 0, "request queue deadline");
    if (L::refusal_receiver(q4) && s.refusable.size() == L::kResUsePayloadBytes)
        refuse_unanswered(c, q4, reinterpret_cast<uint64_t>(s.refusable.data()), "request queue deadline");
    s.refusable.clear();
    NXLOG_W(kTag, "terminal tunnel: request queue deadline (%.1f s) tripped: rolled q0 %u -> %u (q1=%u, q4=0x%x -> 0xffff) and unlocked input",
            waited_s, static_cast<unsigned>(q0), static_cast<unsigned>(q1), static_cast<unsigned>(q1), static_cast<unsigned>(q4));
    const bool was_bag_sync = net_codec::settles_bag(q4) || s.bag_sync_in_flight;
    if (net_codec::ends_reservation(q4)) s.return_box = true;
    world::client::apply::hold_online_bag(false);
    s.bag_sync_in_flight = false;
    s.bag_locally_edited = false;
    clear_pending_record();
    if (was_bag_sync) {
        restore_bag_once(c, "bag edit: request queue deadline");
    }
}

// The game sends nothing while another request is open, and the furniture does not look. It stays reserved until this player uses it again.
// A pull up does not look either, and no message means no refusal from the tunnel and no deadline: the player gets the refusal here.
int on_send(::Ctx* c, uint64_t, void*) {
    const uint64_t q = c->x[0], body = c->x[1];
    if (!tunnel::active() || !guest::ok(q, 10) || !guest::ok(body, L::kResUsePayloadBytes + 0x10)) return 0;
    const uint32_t kind = guest::rd<uint16_t>(body + L::kResUsePayloadBytes + L::kResUseKindOff - L::kResUseOverflowPtrOff);
    const uint16_t q0 = guest::rd<uint16_t>(q), q1 = guest::rd<uint16_t>(q + 2), locked = guest::rd<uint16_t>(q + 8);
    if ((L::refusal_receiver(kind) || kind == L::kResUsePrinter || kind == L::kResUseMusic) && (q0 != q1 || locked != 0xffffu))
        NXLOG_W(kTag, "%s: the game does not send kind 0x%x at cell %08x, an earlier request is still open: locked kind 0x%x, last sent kind 0x%x "
                "(q0=%u q1=%u)", kind == L::kResUsePrinter ? "printer" : kind == L::kResUseMusic ? "music player" :
                kind == L::kResUseWallpaper ? "wallpaper" : "furniture", kind,
                guest::rd<uint32_t>(body + L::kResUseCellBodyOff), unsigned(locked), st().sent_kind, unsigned(q0), unsigned(q1));
    if (kind == L::kResUsePullUp && (q0 != q1 || locked != 0xffffu)) {
        char why[160];
        std::snprintf(why, sizeof why, "not sent, an earlier request is still open: locked kind 0x%x, last sent kind 0x%x, q0=%u q1=%u",
                      unsigned(locked), st().sent_kind, unsigned(q0), unsigned(q1));
        refuse_pull_up(c, body, why);
    }
    return 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    st().base = base;
    if (L::kFurnitureAnswers[0] && L::kResUseSend) hooks.add_entry(base + L::kResUseSend, &on_send);
    box::install(base);
}

void reset() {
    State& s = st();
    s.req_wait_start_ns = 0;
    s.refusable.clear();
    g_edits_bag.store(false, std::memory_order_release);
    s.was_plain_bag_open = false;
    s.bag_locally_edited = false;
    s.bag_sync_in_flight = false;
    s.box_edited = false;
    s.box_closed_ns = 0;
    s.granted = {};
    g_granted_cell.store(0, std::memory_order_release);
    s.return_box = false;
    s.event_unanswered = false;
    box::reset();
    world::client::apply::hold_online_bag(false);
    clear_pending_record();
}

void on_queued(uint32_t type, uint64_t msg, uint32_t kind, uint64_t epoch, uint32_t seq) {
    st().sent = {epoch, seq};
    st().sent_kind = kind;
    st().refusable.clear();
    if (L::refusal_receiver(kind)) {
        const auto* body = reinterpret_cast<const uint8_t*>(msg + net_codec::item_fields(type).body);
        st().refusable.assign(body, body + L::kResUsePayloadBytes);
    }
    if (!net_codec::settles_bag(kind)) return;
    st().bag_locally_edited = st().box_edited = false;
    st().bag_sync_in_flight = true;
}

void on_not_sent(::Ctx* c, uint32_t type, uint64_t msg, uint32_t kind, const char* why) {
    st().unsent_kind = kind;
    st().unsent_ns = qpc::now_ns();
    if (kind == L::kResUseUnused)
        NXLOG_W(kTag, "item request kind 0x%02x of player %u was not sent, item %u at cell %08x: this game should never ask for it (%s)", kind,
                unsigned(tunnel_session::member()), guest::rd<uint32_t>(msg + net_codec::item_fields(type).body + L::kResUseItem2BodyOff) & items::kIdMask,
                guest::rd<uint32_t>(msg + net_codec::item_fields(type).body + L::kResUseCellBodyOff), why);
    if (kind == L::kResUsePullUp) refuse_pull_up(c, msg + net_codec::item_fields(type).body, why);
    if (net_codec::ends_reservation(kind)) st().return_box = true;
    if (L::refusal_receiver(kind)) refuse_unanswered(c, kind, msg + net_codec::item_fields(type).body, why);
    if (!net_codec::settles_bag(kind)) return;
    if (kind == L::kResUseTalkEnd) refuse_event(c, msg + net_codec::item_fields(type).body, why);
    st().bag_locally_edited = st().box_edited = false;
    st().bag_sync_in_flight = false;
    world::client::apply::hold_online_bag(false);
    restore_bag_once(c, why);
}

std::string last_not_sent() {
    const State& s = st();
    if (!s.unsent_ns) return "none";
    char b[64];
    std::snprintf(b, sizeof b, "kind 0x%02x, %.1f s ago", s.unsent_kind, static_cast<double>(qpc::now_ns() - s.unsent_ns) / 1e9);
    return b;
}

bool prepare(uint32_t type, uint64_t msg, uint64_t epoch, uint32_t reply_to, Reply* r, std::string* why) {
    const net_codec::ItemFields f = net_codec::item_fields(type);
    r->seq = guest::rd<uint16_t>(msg + f.seq);
    r->kind = guest::rd<uint16_t>(msg + f.kind);
    r->error = guest::rd<uint16_t>(msg + f.error);
    r->ok = guest::rd<uint8_t>(msg + f.ok);
    if (net_codec::ends_reservation(r->kind))
        r->box = {guest::rd<uint32_t>(msg + f.body + L::kResUseCellBodyOff), guest::rd<uint16_t>(msg + f.body + L::kResUseObjectTypeBodyOff), 0xff};
    const uint64_t world = guest::deref(st().base + L::kWorld);
    if (!world || !guest::ok(world + L::kWorldRequests, 10)) return true;
    const uint64_t q = world + L::kWorldRequests;
    r->q0_before = guest::rd<uint16_t>(q);
    r->q1_before = guest::rd<uint16_t>(q + 2);
    r->q4_before = guest::rd<uint16_t>(q + 8);
    const auto& gone = st().expired;
    const auto was = std::find_if(gone.begin(), gone.end(), [&](const Expired& e) { return e.sent == Sent{epoch, reply_to}; });
    if (reply_to && was != gone.end()) {
        r->late = true;
        r->has_again = r->box.cell && r->box.cell == st().granted.cell && st().grants != was->grants;
        *why = "late response: its request already ran into the deadline";
        return false;
    }
    if (r->q0_before == r->q1_before) {
        *why = "late response after queue already settled (q0 == q1)";
        return false;
    }
    if (r->seq == static_cast<uint16_t>(r->q1_before + 1)) return true;
    if (r->seq != r->q0_before) {
        *why = "stale response sequence mismatch";
        return false;
    }
    const uint16_t aligned = static_cast<uint16_t>(r->seq - 1);
    guest::wr<uint16_t>(q + 2, aligned);
    NXLOG_W(kTag, "terminal tunnel: aligned q1 %u -> %u for ResponseResourceUse resp_seq=%u (q0=%u, q4=0x%x)", unsigned(r->q1_before),
            unsigned(aligned), unsigned(r->seq), unsigned(r->q0_before), unsigned(r->q4_before));
    return true;
}

void after(::Ctx* c, Reply* r, bool dispatched) {
    State& s = st();
    const uint64_t world = guest::deref(s.base + L::kWorld);
    if (world && guest::ok(world + L::kWorldRequests, 4)) {
        r->q0_after = guest::rd<uint16_t>(world + L::kWorldRequests);
        r->q1_after = guest::rd<uint16_t>(world + L::kWorldRequests + 2);
    }
    if (r->late) {
        // The deadline put the server's bag back and let the bag go; what the player edits or asks for now is not this answer's. Only the box
        // it closed or the machine it used is still to be freed, unless the host has given it to the player again since.
        if (!r->has_again) free_here(c, r->box);
        else NXLOG_I(kTag, "terminal tunnel: a late answer for kind 0x%x leaves the object at %08x alone, this player has it again",
                     unsigned(r->kind), r->box.cell);
        return;
    }
    if (net_codec::settles_bag(r->kind)) {
        if (r->kind == L::kResUseStandTrade)
            NXLOG_I(kTag, "terminal tunnel: trade answered: %s (seq=%u error=0x%x)", r->ok ? "done" : "refused", unsigned(r->seq), unsigned(r->error));
        s.bag_sync_in_flight = false;
        world::client::apply::hold_online_bag(false);
        free_here(c, r->box);
        if (dispatched && r->ok && net_codec::ends_reservation(r->kind)) box::accepted();
        if (!dispatched) restore_bag_once(c, "bag edit: reply skipped");
        else if (!r->ok && !(r->kind == L::kResUseBagSync && r->error == L::kResUseErrBagReset)) restore_bag_once(c, "bag edit refused");
        else if (r->ok) mark_record_pending();
    } else {
        free_here(c, r->box);   // the printer or the music player, after a yes and a no
        if (dispatched && r->ok) mark_record_pending();
    }
}

void check_deadline(::Ctx* c) {
    sync_pending_record(c);
    check_queue_deadline(c);
}

// Who has an object reaches the other games as an event of the host's, which is not carried. The
// game waits for that event even for what this player gives back, and could never use the object again.
void free_here(::Ctx* c, const net_codec::ObjectRef& o) {
    if (!o.cell) return;
    const uint64_t sp = guest::scratch(c, 0x200), kind = sp + 0x100, member = sp + 0x110;
    guest::wr<uint16_t>(kind, o.type);
    guest::wr<uint8_t>(member, tunnel_session::member());
    const uint64_t freed = guest::call_n<8>(c, st().base + L::kGimmickOwnerApply,
                                            {kind, o.cell & 0xfffu, (o.cell >> 12) & 0xffu, o.cell >> 20, member, 0, 1, o.index}, sp);
    NXLOG_I(kTag, "terminal tunnel: the object at %08x (type 0x%x, seat %u) is free again in this game: %u", o.cell, o.type, o.index, unsigned(freed & 1));
}

void note_granted(const net_codec::ObjectRef& object) {
    st().granted = object;
    ++st().grants;
    g_granted_cell.store(object.cell, std::memory_order_release);
}

void note_bag_edit() {
    State& s = st();
    if (tunnel::active()) s.bag_locally_edited = true;
}

void note_box_edit() {
    if (!tunnel::active()) return;
    st().box_edited = true;
    world::client::apply::hold_online_bag(true);
}

void drop_box_edit(::Ctx* c) {
    State& s = st();
    if (!s.base || !tunnel::active()) return;
    s.box_edited = false;
    s.box_closed_ns = 0;
    world::client::apply::hold_online_bag(false);
    restore_bag_once(c, "the storage screen is over");
}

void give_up_box(::Ctx* c) {
    drop_box_edit(c);
    st().return_box = true;
}

namespace {

// A box screen can close without a request (some of the game's screens settle their items another way). The bag must not keep the edit then.
void check_box_close(::Ctx* c) {
    State& s = st();
    const bool changed = box::update(c), open = screens::box_panel_open(s.base);
    if (changed && open && !s.box_edited) note_box_edit();
    if (!s.box_edited || open) {
        s.box_closed_ns = 0;
        if (!open && !s.bag_sync_in_flight) box::settled();
        return;
    }
    const uint64_t now = qpc::now_ns();
    if (!s.box_closed_ns) s.box_closed_ns = now;
    if (now - s.box_closed_ns < kBoxCloseDeadlineNs) return;
    NXLOG_W(kTag, "terminal tunnel: a changed box closed %.1f s ago and the game sent nothing for it: putting the server's bag back",
            static_cast<double>(now - s.box_closed_ns) / 1e9);
    s.box_edited = false;
    s.box_closed_ns = 0;
    s.return_box = true;
    world::client::apply::hold_online_bag(false);
    restore_bag_once(c, "box edit never sent");
}

}  // namespace

bool edits_bag() { return g_edits_bag.load(std::memory_order_acquire); }

bool edits_building(uint64_t root, uint64_t save_off, uint64_t guest_fn_rel) {
    const uint32_t cell = g_granted_cell.load(std::memory_order_acquire);
    if (!cell || save_off < L::kBuildRecords || save_off >= L::kBuildRecords + uint64_t{L::kBuildRecordCount} * L::kBuildRecordSize) return false;
    const uint64_t in = (save_off - L::kBuildRecords) % L::kBuildRecordSize;
    const bool marks = in == L::kBuildRecordMarks && L::kBuildCheckMarks && guest_fn_rel == L::kBuildCheckMarks;
    if (in != L::kBuildRecordState && !marks) return false;
    const auto* key = reinterpret_cast<const uint16_t*>(root + save_off - in);   // x, y, z: the page is closed for writes only
    return key[0] == (cell & 0xfffu) && key[1] == ((cell >> 12) & 0xffu) && key[2] == cell >> 20;
}

void check_bag_close(::Ctx* c) {
    State& s = st();
    if (!s.base || !tunnel::active()) {
        g_edits_bag.store(false, std::memory_order_release);
        s.was_plain_bag_open = false;
        return;
    }
    sync_pending_record(c);
    check_box_close(c);
    if (s.return_box) return_box(c);
    const bool open = screens::plain_bag_open(s.base), event = event_runs();
    g_edits_bag.store(open || screens::trade_open(s.base) || event, std::memory_order_release);
    // The bag as a picker inside something larger: only the end of the whole decides whether an edit was sent. A box says it with its close, an
    // event with its own request, and the check runs when the event is over.
    if (s.was_plain_bag_open && !open && event) return;
    if (s.was_plain_bag_open && !open) {
        if (!s.bag_sync_in_flight) {
            // A no-op sort or commit sets bag_locally_edited without changing any slot, so the game rightly skips kind 0x1d.
            std::vector<proto::BagSlot> auth, live;
            const bool compared = world::client::apply::server_bag(&auth) && bag::read_online(s.base, &live);
            const bool differs = compared ? (live != auth) : s.bag_locally_edited;
            if (differs && screens::box_panel_open(s.base)) {   // its close sends the bag, or check_box_close's deadline ends it
                NXLOG_I(kTag, "terminal tunnel: the bag closed over an open box, the edit waits for the box's close");
                note_box_edit();
            } else if (differs) {
                uint16_t q0 = 0, q1 = 0, q4 = 0xffffu;
                if (const uint64_t world = guest::deref(s.base + L::kWorld); world && guest::ok(world + L::kWorldRequests, 10)) {
                    q0 = guest::rd<uint16_t>(world + L::kWorldRequests);
                    q1 = guest::rd<uint16_t>(world + L::kWorldRequests + 2);
                    q4 = guest::rd<uint16_t>(world + L::kWorldRequests + 8);
                }
                char why[160];
                std::snprintf(why, sizeof why, "changed Bag closed without kind 0x1d queued (edited=%d q=%u/%u q4=0x%x)",
                              s.bag_locally_edited ? 1 : 0, static_cast<unsigned>(q0), static_cast<unsigned>(q1),
                              static_cast<unsigned>(q4));
                s.bag_locally_edited = false;
                restore_bag_once(c, why);
            }
        }
        s.bag_locally_edited = false;
    }
    s.was_plain_bag_open = open;
}

}  // namespace nxrt::games::pkp::world::terminal::item_requests
