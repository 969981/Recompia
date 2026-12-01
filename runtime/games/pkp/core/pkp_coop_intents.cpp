// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: seamless co-op, a member's intents (pkp_coop_internal.h). What a member's player did that only the authority's world
// and story may make happen travels as one acknowledged queue: talked to a creature, an event ended, an object used, a creature fed,
// a first talk with a new creature, a quest step asked for, a request's world part. RE: modding-docs coop-v2/sync-overhaul (PLAN.md
// 3.6 and section 6 slice 2, RE-Q5-Q11-Q14-scheduler.md Q5 and Q14, RE-Q1-Q2-stage-entry.md on the trip window).
//
// The owners keep their hooks and their apply code: pkp_coop_feed.cpp (the contents notices and the feed), pkp_coop_newcomer.cpp,
// pkp_coop_quests.cpp (the flag ask), pkp_coop_outcomes.cpp. A hook on a member calls add(); this part sends, acknowledges, waits
// and retires; the owner's apply_intent() makes it happen on the authority and says what it made of it (intents::Verdict).
// The apply runs in the origin's actor scope (pkp_coop_actor.h, Row::why): every record the game queues inside it is that member's.
// Rule 2's look at the authority's contents scheduler is pkp_coop_intents_scan.cpp.
//
// A member: each intent gets the next sequence and is sent in order (a creature's intent once this player's talk has ended, or
// kSendWait after it was made: the creature's ownership is back by then). It is sent again every kResend until the authority's
// first IntentAck, then every kAskEnd until the retiring IntentAck (its end line: the authority answers a resend of one it holds or
// retired, so a lost retiring IntentAck is asked for again). Intents made in this process's trip window wait there
// (the tick is a held one, pkp_coop.cpp game_frame). Nothing is dropped by a timer or a stage.
// The authority: an Intent is a held route (pkp_coop_link.cpp), so it is received, acknowledged and applied only outside its own
// trip window (between the trip filing 0xbcde0 and the stage play start 0xb4240 the save block is reset and reloaded: what is
// applied there is undone). A sequence seen before (a resend) is answered again and never applied twice. The queue waits:
//   - for its area: an intent made in another stage than the authority's waits until the authority is there;
//   - for its moment, one such apply a frame (a record may queue a scene); quest asks need none (each is tried again kRetry after
//     a wait). The notices and the feed (whose eat is the creature's world state, then the kind-29 notice) go when the authority's
//     contents scheduler can take a notice (post_block, RE-Q5-Q11-Q14-scheduler.md 5.6): GM+0x8c bit 0 set, 0x538750() clear,
//     0xb530c(GM) clear (called, not copied: closed, 0x1353a0 returns 0 and the notice is lost), no stage-change request
//     (contents::stage_request: 0x45d5a0 would refuse the scene a record queues) and the autosave's step not 1..5 (a notice changes
//     saved records). The authority's own player is not asked: the game posts notices from inside a slot-0 event itself, and the
//     scene-class records (2000..5999) wait in the scheduler while slot 0 is busy (0x1186ec(0)), losing nothing. A first talk and a
//     request outcome are no notice: they run the creature's talk-end and request steps, so they keep the walk moment (no talk of
//     the authority's own, session::walk_block).
// Retired only when (PLAN.md 3.6):
//   1. it was applied, and for a notice a record took it: the notifier put a record into the run queue (0x1350c0 from 0x13552c /
//      0x13559c while the feed posts it, pkp_coop_feed.cpp). A notice no record took stays: posted again after each quest step
//      (any write through the state setter 0x5d865c on the authority) and after each of the authority's 0xb4240;
//   2. nothing waits on it: after such a post the notice's own trigger list on the authority's SC = *(GM+0xd8) holds no live record
//      whose condition has the notice's leaf with its value (Q14: a record sits in the list of the lowest bit of its trigger mask,
//      and a notice evaluates only that list), and no active contents entry is loading (status below 2), and kSettle later the active
//      entries (count SC+0, pointers SC+8.., ids and statuses) are unchanged and no quest step came. Lists and leaves (lift V):
//        talked to   SC+0x88ed8  leaf 0x3f2: u16 +8 the data id (== SC+0x11aaa0, kind 1)
//        scene ended SC+0x8d0e0  leaf 0x3fc: u16 +8 the scene (== SC+0x11aaf2); id ended: leaf 0x406, u16 +8 (== SC+0x11aaf4); the
//                                n notifier's leaf is not known: any live record of the list counts as waiting
//        used        SC+0xb6530  leaf 0x51e (0x135d80): u16 +8 the object (== SC+0x11aad4), u16 +12 the use (== SC+0x11aad6)
//                    SC+0xb2328  leaf 0x514 (0x135cf4): the same, and u32 +16 the mode (1: any, else == SC+0x11aad8)
//      A clause that fails keeps it (until the session ends, or a later post's records or scan retire it). An entry still loading
//      at the post (its records may be the ones that wait on it, the case the repost after a quest step exists for: 14.3.1) puts the
//      second look off by kSettle until no entry loads, and then the notice is posted again against the loaded lists;
//   3. a newer one replaces it: the same kind and target (talk, end, press: the same values from the same member; a first talk: the
//      same chara; a quest ask: the same quest from the same member; an outcome: the same request; a friendship flag or a talk
//      record flag: the same chara). Feeds and friendship gains are never replaced (each counts). The newer takes over the older's
//      posts, so a notice posted before is posted again at once;
//   4. a notice's, feed's or first talk's creature is not here kNoTarget seconds after the authority's last area entry, or after
//      the intent arrived when that was later (logged as a refusal). A request outcome is never retired so: it waits for its close
//      to run here (the record 5), and is then retired by its owner whatever its creature does (its world part waits for the
//      creature in pkp_coop_requests.cpp, not in this queue).
// Or an owner retires it: done here already, or refused (a quest ask for a state the authority is past).
// What the authority makes of an intent is echoed to its member in the IntentAck, with the reason: the retire's, and each new
// reason it waits for (at most once per kTellGap per intent, the reasons left out counted), so the member's log says why it waits.
// A member that leaves orphans its held intents: still applied, never answered, and their sequences are not remembered (a member
// that joins on that node starts its sequences over).
// Ends (census B-W01..B-W06, B-W21): no intent waits for ever.
//   - the authority gives up an intent it has held kHeldMax (whatever it waits for: a record, its area, a quest state, its moment),
//     retired with its member's IntentAck (a notice's Done: nothing more is done for it; any other kind Refused), the last wait
//     reason in the line (refuse "intents.given_up"). Not an outcome: a unique request's world part waits for the authority's walk
//     however long it takes (dropping it would lose the request for the group). Not an area-bound kind (talk, feed, newcomer,
//     friendship gain): it keeps waiting for the authority to come to its area, where rule 4 bounds it (a player's progress is
//     never dropped because the host was elsewhere; the session's end ends it);
//   - an orphan is given up kOrphanMax after its member left (refuse "intents.orphan_given_up"), not applied for a node that may be
//     another player by then;
//   - an intent still waiting kLongWait after it came (its moment: the authority's own talk or walk, its scheduler; or a record, an
//     area) gets one W line with what it waits for (refuse "intents.long_wait"); the moment is never forced (a notice posted while
//     the scheduler is closed is lost);
//   - a member gives up an intent kOutMax after it was made with no retiring IntentAck (refuse "intents.unanswered"): past the
//     authority's own bound, so only a lost end; the rest of its queue is sent on. Not an outcome, and not an area-bound kind the
//     authority has queued (as above).
// Standing (pkp_coop_standing.h): add() takes an intent while Member, and while Joining (the game in the host's world, the channel
// not up yet: an outcome handed in right after the join, B-R06) it keeps it unsent, with no node yet, and the channel's join keeps
// it; the first Member tick stamps this node and sends it in order ("released"). Standing Solo or Authority at add() refuses it
// (refuse "intents.not_member"). Intents kept while Joining that never reach Member (the game left the host's world first) end with
// a refusal each ("intents.join_ended"), and a queue of the other side's kind (a member's out on the authority, the authority's
// held on a member) ends with one each ("intents.role_flip", B-R07).
#include "core/pkp_contents_lists.h"
#include "core/pkp_coop_actor.h"
#include "core/pkp_coop_intents_internal.h"
#include "core/pkp_coop_internal.h"
#include "core/pkp_coop_refuse.h"
#include "core/pkp_coop_standing.h"
#include "core/pkp_guest.h"
#include "core/pkp_journal.h"
#include "core/pkp_layout.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "nxrt/log.h"
#include "nxrt/qpc.h"

namespace nxrt::games::pkp::coop::intents {

namespace {

constexpr const char* kTag = "pkp";
constexpr double kResend = 10.0;     // a member: an intent with no IntentAck this long is sent again (same sequence)
constexpr double kAskEnd = 30.0;     // a member: a queued intent with no retiring IntentAck this long is sent again
constexpr double kSendWait = 30.0;   // a member: a creature's intent waits for this player's talk to end, at most this long
constexpr double kSettle = 1.0;      // the authority: rule 2's second look comes this long after the scan
constexpr double kNoTarget = 30.0;   // the authority: a creature not here this long after its area entry ends the intent (rule 4)
constexpr double kRetry = 1.0;       // the authority: an intent that had to wait is tried again after this long
constexpr size_t kSeenMax = 1024;    // the authority: retired sequences remembered, to answer a resend
constexpr double kTellGap = 10.0;    // the authority: a waiting intent's new reason is told its member at most this often
constexpr double kHeldMax = 600.0;   // the authority: an intent held this long is given up
constexpr double kOrphanMax = 60.0;  // the authority: an orphan is given up this long after its member left
constexpr double kLongWait = 60.0;   // the authority: an intent still waiting this long gets one line
constexpr double kOutMax = 900.0;    // a member: an intent with no retiring IntentAck this long after it was made is given up
constexpr size_t kWhyMax = 120;      // bytes of a reason in an IntentAck

constexpr refuse::Reason kNotMember{"intents.not_member", journal::Area::Sync, 10.0};
constexpr refuse::Reason kJoinEnded{"intents.join_ended", journal::Area::Sync, 0.0};
constexpr refuse::Reason kMessageDropped{"intents.message_dropped", journal::Area::Sync, 10.0};
constexpr refuse::Reason kAuthorityRefused{"intents.refused", journal::Area::Sync, 10.0};
constexpr refuse::Reason kRoleFlip{"intents.role_flip", journal::Area::Sync, 0.0};
constexpr refuse::Reason kGivenUp{"intents.given_up", journal::Area::Sync, 0.0};
constexpr refuse::Reason kOrphanGivenUp{"intents.orphan_given_up", journal::Area::Sync, 0.0};
constexpr refuse::Reason kLongWaitLine{"intents.long_wait", journal::Area::Sync, 0.0};
constexpr refuse::Reason kUnanswered{"intents.unanswered", journal::Area::Sync, 0.0};

enum class Ack : uint8_t { Queued = 1, Applied = 2, NothingWaits = 3, Replaced = 4, Done = 5, Refused = 6, Waits = 7 };

// When the authority may apply an intent.
enum class Moment : uint8_t {
    Any,         // whenever its retry time has come (all of them a frame)
    Scheduler,   // the contents scheduler can take a notice (post_block; one a frame)
    Walk,        // no talk of the authority's own and its player can walk (one a frame)
};

// What each kind is and who applies it.
struct Row {
    Kind kind;
    const char* name;
    bool area;         // waits for the origin's stage
    Moment moment;
    bool notice;       // a contents notice: retired by rules 1 and 2
    bool after_talk;   // a member sends it once its talk has ended
    actor::Why why;    // its apply runs in the origin's actor scope (pkp_coop_actor.h): what the game queues there is that member's
    bool (*valid)(const Intent&);
    Result (*apply)(::Ctx*, const Intent&, bool again);
    Result (*receive)(const Intent&, bool waiting);   // the authority, at receipt (nullptr: none)
};
constexpr Row kRows[] = {
    {Kind::Talked, "talked to", true, Moment::Scheduler, true, true, actor::Why::Notice, &feed::valid_intent, &feed::apply_intent,
     nullptr},
    {Kind::Ended, "event ended", true, Moment::Scheduler, true, true, actor::Why::Notice, &feed::valid_intent, &feed::apply_intent,
     nullptr},
    {Kind::Used, "object used", true, Moment::Scheduler, true, true, actor::Why::Notice, &feed::valid_intent, &feed::apply_intent,
     nullptr},
    {Kind::Fed, "fed", true, Moment::Scheduler, false, true, actor::Why::Notice, &feed::valid_intent, &feed::apply_intent, nullptr},
    {Kind::Newcomer, "first talk", true, Moment::Walk, false, true, actor::Why::Talk, &newcomer::valid_intent, &newcomer::apply_intent,
     nullptr},
    {Kind::QuestAsk, "quest ask", false, Moment::Any, false, false, actor::Why::QuestAsk, &quests::valid_intent, &quests::apply_intent,
     nullptr},
    // Not by area: the close it waits for runs wherever the authority is, and its creature's world part waits in requests.
    {Kind::Outcome, "request outcome", false, Moment::Walk, false, false, actor::Why::Outcome, &outcomes::valid_intent,
     &outcomes::apply_intent, &outcomes::receive_intent},
    // By area: its creature's actor handle is the world's where the gain was made (rule 4 then waits for the creature).
    {Kind::FriendGain, "friendship gain", true, Moment::Any, false, false, actor::Why::Shared, &friendship::valid_intent,
     &friendship::apply_intent, nullptr},
    {Kind::FriendFlag, "friendship flag", false, Moment::Any, false, false, actor::Why::Shared, &friendship::valid_intent,
     &friendship::apply_intent, nullptr},
    {Kind::TalkArmed, "talk record armed", false, Moment::Any, false, false, actor::Why::Shared, &talkrec::valid_intent,
     &talkrec::apply_intent, nullptr},
};

const Row* row_of(Kind kind) {
    for (const Row& r : kRows)
        if (r.kind == kind) return &r;
    return nullptr;
}

const char* name_of(Kind kind) {
    const Row* r = row_of(kind);
    return r ? r->name : "?";
}

const char* ack_name(Ack a) {
    switch (a) {
    case Ack::Queued: return "queued";
    case Ack::Applied: return "applied";
    case Ack::NothingWaits: return "retired: nothing waits on it";
    case Ack::Replaced: return "replaced by a newer one";
    case Ack::Done: return "nothing to do there";
    case Ack::Refused: return "refused";
    case Ack::Waits: return "waits";
    }
    return "?";
}

// Rule 3: b replaces a (a waits, b is newer).
bool same_target(const Intent& a, const Intent& b) {
    if (a.kind != b.kind) return false;
    switch (a.kind) {
    case Kind::Talked:
    case Kind::Ended:
    case Kind::Used: return a.origin == b.origin && a.stage == b.stage && a.a == b.a && a.b == b.b;
    case Kind::Fed:
    case Kind::FriendGain: return false;   // each counts
    case Kind::Newcomer: return (a.a >> 16) == (b.a >> 16);
    case Kind::QuestAsk: return a.origin == b.origin && a.a == b.a;
    case Kind::Outcome: return a.a == b.a;
    case Kind::FriendFlag:
    case Kind::TalkArmed: return a.a == b.a && a.b == b.b;
    }
    return false;
}

// A member's intent.
struct Out {
    Intent it;
    double made_at = 0;
    double sent_at = 0;   // 0: not sent yet
    bool acked = false;   // the authority queued it: sent again only every kAskEnd, kept for its end line
    bool asked_end = false;   // sent again after it was queued (logged once)
    bool joining = false;     // made while Joining: not sent yet, no node yet (released at the first Member tick)
    std::string told;         // the authority's last wait reason logged here
};

// The authority's intent.
struct Held {
    Intent it;
    double got_at = 0;
    double next_try = 0;      // not tried before this
    uint32_t posts = 0;       // notices posted for it here
    uint32_t posted_step = 0; // the quest-step count at the last post
    bool repost = false;      // a quest step or an area entry came after a post no record took
    bool clear = false;       // rule 2's scan found nothing waiting, or an entry was loading; the second look is due at clear_at
    bool load_wait = false;   // that second look is for an entry that was loading (then posted again)
    double clear_at = 0;
    uint64_t clear_sig = 0;
    bool orphan = false;      // its member left: still applied, never answered
    double orphan_at = 0;     // since then
    bool long_told = false;   // its kLongWait line was written
    const char* said = nullptr;   // the last wait reason logged for it
    double told_at = -1e9;    // its member was last told a wait reason then
    uint32_t untold = 0;      // new wait reasons since, not told
};

struct Seen {
    uint8_t origin;
    uint32_t seq;
    Ack ack;
    uint16_t records;
    std::string why;   // the retire's reason, sent again with a resend's answer
};

struct State {
    uint32_t next_seq = 1;          // a member: this launch's next sequence (never reused in a launch)
    std::vector<Out> out;           // a member's intents, in order
    std::vector<Held> held;         // the authority's queue
    std::deque<Seen> seen;          // the authority: retired sequences
    uint32_t steps = 0;             // the authority: quest steps seen
    double entered_at = 0;          // the authority: its last area entry (or the session's start)
};
State& st() {
    static State s;
    return s;
}

uint64_t game_state() { return guest::rd<uint64_t>(base() + layout::kGameState); }

uint64_t scheduler() { return contentslists::scheduler(base()); }

void journal_in(journal::Rec& r, const Intent& it) {
    r.in("n%u seq=%u %s stage=%u a=%u b=0x%x", it.origin, it.seq, name_of(it.kind), it.stage, it.a, it.b);
}

// ---- the authority ----

void ack(const Intent& it, Ack a, uint32_t records, const std::string& why = {}) {
    const size_t n = std::min(why.size(), kWhyMax);
    link::to_node(it.origin, wire::Type::IntentAck,
                  wire::Writer(link::self())
                      .u32(it.seq)
                      .u8(static_cast<uint8_t>(a))
                      .u16(static_cast<uint16_t>(std::min(records, 0xffffu)))
                      .u8(static_cast<uint8_t>(n))
                      .bytes(reinterpret_cast<const uint8_t*>(why.data()), n)
                      .take());
}

void remember(const Intent& it, Ack a, uint32_t records, const char* why) {
    State& s = st();
    if (s.seen.size() >= kSeenMax) s.seen.pop_front();
    s.seen.push_back(Seen{it.origin, it.seq, a, static_cast<uint16_t>(std::min(records, 0xffffu)), why});
}

// Retires h (index i of the queue): its line, the member's IntentAck, the sequence remembered.
void retire(size_t i, Ack a, uint32_t records, const char* why) {
    State& s = st();
    const Held h = s.held[i];
    s.held.erase(s.held.begin() + static_cast<std::ptrdiff_t>(i));
    journal::Rec r(journal::Area::Sync, "intent retired");
    journal_in(r, h.it);
    if (a == Ack::Refused) r.refused("%s", why);
    else r.out("%s%s%s", ack_name(a), *why ? ": " : "", why);
    r.note("waited %.1f s, %u posts%s", qpc::seconds() - h.got_at, h.posts, h.orphan ? "; its member left: not answered" : "");
    if (a == Ack::Applied && records) r.note("%u records ran", records);
    if (h.orphan) return;   // its member left: a new one on that node reuses the sequence
    remember(h.it, a, records, why);
    ack(h.it, a, records, why);
}

// A wait's reason, logged once per reason and intent, and told its member (Ack::Waits) at most once per kTellGap.
void waits(Held& h, const char* why) {
    if (h.said == why) return;
    h.said = why;
    journal::Rec r(journal::Area::Sync, "intent wait");
    journal_in(r, h.it);
    r.out("waits: %s", why);
    const double now = qpc::seconds();
    if (h.orphan || now - h.told_at < kTellGap) {
        ++h.untold;
        return;
    }
    ack(h.it, Ack::Waits, 0, h.untold ? journal::fmt("%s (%u other reasons since the last told)", why, h.untold) : std::string(why));
    h.told_at = now;
    h.untold = 0;
}

// What the owner's apply said, for intent i.
void settle(::Ctx*, size_t i, const Row& row, const Result& res, double now) {
    State& s = st();
    Held& h = s.held[i];
    h.next_try = now + kRetry;
    switch (res.verdict) {
    case Verdict::Wait: waits(h, *res.why ? res.why : "not now"); return;
    case Verdict::Applied: return retire(i, Ack::Applied, res.records, res.why);
    case Verdict::Done: return retire(i, Ack::Done, 0, res.why);
    case Verdict::Refused: return retire(i, Ack::Refused, 0, res.why);
    case Verdict::NoTarget:
        if (now - std::max(s.entered_at, h.got_at) >= kNoTarget)
            return retire(i, Ack::Refused, 0, "its creature is not here 30 s after the area entry (or its arrival)");
        waits(h, "its creature is not here (yet)");
        return;
    case Verdict::Posted: break;
    }
    ++h.posts;
    h.posted_step = s.steps;
    h.repost = false;
    if (res.records || !row.notice) return retire(i, Ack::Applied, res.records, res.why);
    const uint64_t sc = scheduler();
    bool loading = false;
    const uint64_t sig = sc ? scan::entries_sig(sc, &loading) : 0;
    const bool waiting = !sc || scan::record_waits(sc, h.it);
    if (!waiting || loading) {
        h.clear = true;
        h.clear_at = now + kSettle;
        h.clear_sig = sig;
        h.load_wait = loading;
        if (loading) waits(h, "posted, no record took it; a contents entry is loading (posted again once it has loaded)");
        return;
    }
    waits(h, "posted, no record took it; a record of its list waits on it (posted again after a quest step or an area entry)");
}

// Rule 2's second look at the intents whose scan found nothing waiting.
void second_looks(double now) {
    State& s = st();
    const uint64_t sc = scheduler();
    for (size_t i = 0; i < s.held.size();) {
        Held& h = s.held[i];
        if (!h.clear || now < h.clear_at) {
            ++i;
            continue;
        }
        bool loading = false;
        const uint64_t sig = sc ? scan::entries_sig(sc, &loading) : 0;
        if (h.load_wait) {
            if (loading) {   // still loading: looked at again later
                h.clear_at = now + kSettle;
                ++i;
                continue;
            }
            h.clear = false;   // loaded: posted again against the loaded lists
            h.load_wait = false;
            h.repost = true;
            ++i;
            continue;
        }
        h.clear = false;
        if (sc && sig == h.clear_sig && !loading && h.posted_step == s.steps) {
            retire(i, Ack::NothingWaits, 0, "no record of its list waits on it, no entry loads, the entries and quests did not move");
            continue;
        }
        h.repost = true;   // the contents moved since the scan: post again
        ++i;
    }
}

// The owner's apply, in the origin's actor scope: every record the game queues inside it runs for that member (pkp_coop_actor.h).
Result apply(::Ctx* c, const Row& row, const Held& h) {
    const actor::Scope as(actor::Cause{h.it.origin, row.why, h.it.a, h.it.seq});
    return row.apply(c, h.it, h.posts > 0);
}

// The intent can be tried now (its area, its post state, its retry time); why not, for the log.
const char* not_ready(const Held& h, const Row& row, uint8_t here, double now) {
    if (row.area && h.it.stage != here) return "its area: another stage here";
    if (h.clear) return "";
    if (row.notice && h.posts && !h.repost) return "";
    if (now < h.next_try) return "";
    return nullptr;
}

// The authority's ends (the header's Ends): given up, orphans, the long-wait line.
void ends(double now) {
    State& s = st();
    for (size_t i = 0; i < s.held.size();) {
        Held& h = s.held[i];
        const Row* row = row_of(h.it.kind);
        const char* last = h.said && *h.said ? h.said : "nothing said";
        if (h.orphan && now - h.orphan_at >= kOrphanMax) {
            refuse::say(kOrphanGivenUp, h.it.origin, "n%u seq=%u %s stage=%u a=%u b=0x%x given up: its member left %.0f s ago (held %.0f s, "
                        "%u posts, last wait: %s)", h.it.origin, h.it.seq, name_of(h.it.kind), h.it.stage, h.it.a, h.it.b,
                        now - h.orphan_at, now - h.got_at, h.posts, last);
            retire(i, Ack::Refused, 0, "given up: its member left");
            continue;
        }
        if (now - h.got_at >= kHeldMax && h.it.kind != Kind::Outcome && !(row && row->area)) {
            const std::string why = journal::fmt("given up after %.0f s held here (last wait: %s)", now - h.got_at, last);
            refuse::say(kGivenUp, h.it.origin, "n%u seq=%u %s stage=%u a=%u b=0x%x %s, %u posts", h.it.origin, h.it.seq,
                        name_of(h.it.kind), h.it.stage, h.it.a, h.it.b, why.c_str(), h.posts);
            retire(i, row && row->notice ? Ack::Done : Ack::Refused, 0, why.c_str());
            continue;
        }
        if (!h.long_told && now - h.got_at >= kLongWait) {
            h.long_told = true;
            refuse::say(kLongWaitLine, h.it.origin, "n%u seq=%u %s stage=%u a=%u b=0x%x still waits after %.0f s: %s (%u posts; %s)",
                        h.it.origin, h.it.seq, name_of(h.it.kind), h.it.stage, h.it.a, h.it.b, now - h.got_at, last, h.posts,
                        h.it.kind == Kind::Outcome ? "an outcome is never given up"
                        : row && row->area         ? "waits for its area for the session"
                                                   : "given up at 600 s");
        }
        ++i;
    }
}

void authority_tick(::Ctx* c, bool in_game) {
    State& s = st();
    if (s.held.empty()) return;
    const double now = qpc::seconds();
    ends(now);
    second_looks(now);
    const uint8_t here = stage_here();
    // Quest asks: all of them, each when its retry time has come (no moment needed).
    for (size_t i = 0; i < s.held.size();) {
        Held& h = s.held[i];
        const Row* row = row_of(h.it.kind);
        const size_t before = s.held.size();
        if (row && row->moment == Moment::Any) {
            if (const char* why = not_ready(h, *row, here, now)) {
                if (*why) waits(h, why);
            } else {
                settle(c, i, *row, apply(c, *row, h), now);
            }
        }
        if (s.held.size() == before) ++i;
    }
    // The others: one a frame, at their moment (each moment's test is made once, when an intent first needs it).
    const char* gate = nullptr;
    const char* walk = nullptr;
    bool gate_read = false, walk_read = false;
    for (size_t i = 0; i < s.held.size(); ++i) {
        Held& h = s.held[i];
        const Row* row = row_of(h.it.kind);
        if (!row || row->moment == Moment::Any) continue;
        const char* why = not_ready(h, *row, here, now);
        if (why) {
            if (*why) waits(h, why);
            continue;
        }
        if (row->moment == Moment::Scheduler) {
            if (!gate_read) gate = post_block(c);
            gate_read = true;
            why = gate;
        } else {
            if (!walk_read) walk = talk::talking() ? "a safe moment (this player's own talk)" : session::walk_block(in_game);
            walk_read = true;
            why = walk;
        }
        if (why) {
            waits(h, why);
            continue;
        }
        settle(c, i, *row, apply(c, *row, h), now);
        return;
    }
}

// ---- a member ----

void member_tick() {
    State& s = st();
    const double now = qpc::seconds();
    size_t released = 0;
    for (Out& o : s.out) {
        if (!o.joining) continue;
        o.joining = false;
        o.it.origin = link::self();
        ++released;
        journal::Rec r(journal::Area::Sync, "intent");
        journal_in(r, o.it);
        r.out("released: made while Joining %.1f s ago, standing Member now", now - o.made_at);
    }
    if (released)
        NXLOG_I(kTag, "Co-op intents: %zu intents made while Joining released to the authority (node %u)", released, link::self());
    std::erase_if(s.out, [now](const Out& o) {
        const Row* row = row_of(o.it.kind);
        if (o.joining || o.it.kind == Kind::Outcome || (o.acked && row && row->area) || now - o.made_at < kOutMax) return false;
        refuse::say(kUnanswered, -1, "seq=%u %s stage=%u a=%u b=0x%x given up: no end from the authority %.0f s after it was made (%s; "
                    "its last wait: %s)", o.it.seq, name_of(o.it.kind), o.it.stage, o.it.a, o.it.b, now - o.made_at,
                    o.acked ? "queued there" : o.sent_at ? "sent, never acknowledged" : "never sent",
                    o.told.empty() ? "none told" : o.told.c_str());
        return true;
    });
    for (Out& o : s.out) {
        if (o.sent_at != 0 && now - o.sent_at < (o.acked ? kAskEnd : kResend)) continue;
        const Row* row = row_of(o.it.kind);
        if (o.sent_at == 0 && row && row->after_talk && talk::talking() && now - o.made_at < kSendWait) break;   // in order
        const bool sent = link::to_authority(wire::Type::Intent, wire::Writer(link::self())
                                                                     .u32(o.it.seq)
                                                                     .u8(static_cast<uint8_t>(o.it.kind))
                                                                     .u8(o.it.stage)
                                                                     .u32(o.it.a)
                                                                     .u32(o.it.b)
                                                                     .take());
        if (!sent) break;   // kept for the next frame
        const bool first = o.sent_at == 0, quiet = o.acked && o.asked_end;
        o.sent_at = now;
        if (quiet) continue;   // asked for its end again: logged the first time only
        if (o.acked) o.asked_end = true;
        journal::Rec r(journal::Area::Sync, "intent");
        journal_in(r, o.it);
        r.out(first ? "sent to the authority"
                    : o.acked ? "sent again: queued there, no end yet (asked again every 30 s, logged once)" : "sent again: no IntentAck yet");
        r.expect("an IntentAck, then its end");
    }
}

// The standing says this process is not the side a queue is for: each intent in it ends with a refusal. The authority holds no
// member's out (B-R07: a role flip used to clear it silently), a non-authority no held; Solo keeps nothing made while Joining (the
// game left the host's world before the channel came up).
void end_other_side(link::Standing standing) {
    State& s = st();
    const char* now = link::standing_name(standing);
    if (standing == link::Standing::Authority) {
        for (const Out& o : s.out)
            refuse::say(kRoleFlip, -1, "%s seq=%u stage=%u a=%u b=0x%x: this member's intent ends, standing %s (made %.1f s ago, %s)",
                        name_of(o.it.kind), o.it.seq, o.it.stage, o.it.a, o.it.b, now, qpc::seconds() - o.made_at,
                        o.sent_at ? "sent" : "never sent");
        s.out.clear();
    } else {
        for (const Held& h : s.held)
            refuse::say(kRoleFlip, h.it.origin, "%s seq=%u stage=%u a=%u b=0x%x: the authority's held intent ends, standing %s (%u posts)",
                        name_of(h.it.kind), h.it.seq, h.it.stage, h.it.a, h.it.b, now, h.posts);
        s.held.clear();
    }
    if (standing != link::Standing::Solo) return;
    for (const Out& o : s.out)
        if (o.joining)
            refuse::say(kJoinEnded, -1, "%s stage=%u a=%u b=0x%x: made while Joining %.1f s ago, standing Solo before the channel came up",
                        name_of(o.it.kind), o.it.stage, o.it.a, o.it.b, qpc::seconds() - o.made_at);
    std::erase_if(s.out, [](const Out& o) { return o.joining; });
}

// The session ends: each intent still unanswered gets its end line.
void end_unanswered(const char* why) {
    State& s = st();
    for (const Out& o : s.out) {
        journal::Rec r(journal::Area::Sync, "intent done");
        journal_in(r, o.it);
        r.out("not retired: %s", why);
        r.warn();
    }
    for (const Held& h : s.held) {
        journal::Rec r(journal::Area::Sync, "intent retired");
        journal_in(r, h.it);
        r.out("not retired: %s", why);
        r.note("%u posts", h.posts);
        r.warn();
    }
}

}  // namespace

const char* post_block(::Ctx* c) {
    const uint64_t gm = game_state();
    if (!guest::ok(gm, layout::kStateStoryOn + 1) || !guest::ok(gm + layout::kStateAutosave, 4)) return "no game state";
    if (!(guest::rd<uint8_t>(gm + layout::kStateStoryOn) & 1)) return "the story is off (GM+0x8c bit 0)";
    if (guest::call(c, base() + layout::kContentsHold, 0) & 1) return "the contents are held (0x538750)";
    if (guest::call(c, base() + layout::kContentsPlayerHold, gm) & 1) return "slot 0's player holds the contents (0xb530c)";
    uint32_t phase = 0, kind = 0;
    if (contents::stage_request(&phase, &kind)) return "a stage-change request (GM+0x3bb600)";
    if (guest::rd<uint32_t>(gm + layout::kStateAutosave) - 1 < 5) return "an autosave is running";
    return nullptr;
}

uint32_t add(Kind kind, uint8_t stage, uint32_t a, uint32_t b) {
    State& s = st();
    const link::Standing standing = link::standing();
    const bool joining = standing == link::Standing::Joining;
    if (standing != link::Standing::Member && !joining) {
        refuse::say(kNotMember, -1, "%s stage=%u a=%u b=0x%x: standing %s, not a member", name_of(kind), stage, a, b,
                    link::standing_name(standing));
        return 0;
    }
    const Intent made{0, joining ? wire::kNobody : link::self(), kind, stage, a, b};
    for (Out& o : s.out) {
        // an equal one not sent yet is this one; a quest ask equal to one not retired yet waits already
        const bool equal = o.it.kind == kind && o.it.stage == stage && o.it.a == a && o.it.b == b && kind != Kind::Fed &&
                           kind != Kind::FriendGain;   // two equal feeds or gains are two
        if (equal && (o.sent_at == 0 || kind == Kind::QuestAsk)) return o.it.seq;
    }
    Out o;
    o.it = made;
    o.it.seq = s.next_seq++;
    o.made_at = qpc::seconds();
    o.joining = joining;
    s.out.push_back(o);
    journal::Rec r(journal::Area::Sync, "intent");
    journal_in(r, o.it);
    r.out(joining ? "made here while Joining: kept until the channel is up (%zu in this member's queue)" : "made here (%zu in this member's queue)",
          s.out.size());
    if (joining) r.expect("released at standing Member");
    return o.it.seq;
}

void retire_matching(Kind kind, uint32_t a, const char* why) {
    State& s = st();
    if (!link::is_authority()) return;
    for (size_t i = 0; i < s.held.size();) {
        if (s.held[i].it.kind == kind && s.held[i].it.a == a) retire(i, Ack::Done, 0, why);
        else ++i;
    }
}

void on_quest_step() {
    State& s = st();
    if (!link::is_authority()) return;
    ++s.steps;
    for (Held& h : s.held)
        if (h.posts) h.repost = true;
}

void on_area_entry() {
    State& s = st();
    if (!link::is_authority()) return;
    s.entered_at = qpc::seconds();
    for (Held& h : s.held)
        if (h.posts) {
            h.repost = true;   // an applied, unretired intent is applied again after the load
            h.clear = false;
            h.load_wait = false;
        }
}

void on_intent_message(::Ctx*, int, uint8_t origin, wire::Reader& r) {
    State& s = st();
    Intent it;
    it.seq = r.u32();
    it.kind = static_cast<Kind>(r.u8());
    it.stage = r.u8();
    it.a = r.u32();
    it.b = r.u32();
    it.origin = origin;
    if (!r.ok() || !link::is_authority()) {
        refuse::say(kMessageDropped, origin, "an Intent from node %u is ignored: %s", origin, !r.ok() ? "short body" : "this process is not the authority");
        return;
    }
    for (const Seen& seen : s.seen)
        if (seen.origin == origin && seen.seq == it.seq) {
            ack(it, seen.ack, seen.records, seen.why);   // a resend of a retired one
            return;
        }
    for (const Held& h : s.held)
        if (!h.orphan && h.it.origin == origin && h.it.seq == it.seq) {
            ack(it, Ack::Queued, 0, h.said ? h.said : "");   // a resend of a waiting one, with what it waits for
            return;
        }
    const Row* row = row_of(it.kind);
    if (!row || !row->valid(it)) {
        journal::Rec rec(journal::Area::Sync, "intent retired");
        journal_in(rec, it);
        rec.refused("not a valid intent");
        remember(it, Ack::Refused, 0, "not a valid intent");
        ack(it, Ack::Refused, 0, "not a valid intent");
        return;
    }
    bool waiting = false;
    uint32_t posts = 0;   // the replaced one's posts: a notice posted before is posted again, never a first post (kRecent)
    for (size_t i = 0; i < s.held.size(); ++i)
        if (same_target(s.held[i].it, it)) {
            posts = s.held[i].posts;
            retire(i, Ack::Replaced, 0, journal::fmt("n%u seq=%u replaces it", origin, it.seq).c_str());
            waiting = true;
            break;
        }
    if (row->receive) {
        const Result res = row->receive(it, waiting);
        if (res.verdict == Verdict::Done || res.verdict == Verdict::Refused) {   // a receive answers Wait, Done or Refused
            journal::Rec rec(journal::Area::Sync, "intent retired");
            journal_in(rec, it);
            const Ack a = res.verdict == Verdict::Refused ? Ack::Refused : Ack::Done;
            if (a == Ack::Refused) rec.refused("%s", res.why);
            else rec.out("%s at receipt: %s", ack_name(a), res.why);
            remember(it, a, 0, res.why);
            ack(it, a, 0, res.why);
            return;
        }
    }
    Held h;
    h.it = it;
    h.got_at = qpc::seconds();
    h.posts = posts;
    h.repost = posts > 0;
    h.posted_step = s.steps;
    s.held.push_back(h);
    ack(it, Ack::Queued, 0);
    journal::Rec rec(journal::Area::Sync, "intent");
    journal_in(rec, it);
    rec.out("queued here (%zu waiting)%s", s.held.size(), waiting ? ", in the place of an older one" : "");
}

void on_ack_message(::Ctx*, int, uint8_t, wire::Reader& r) {
    State& s = st();
    const uint32_t seq = r.u32();
    const auto a = static_cast<Ack>(r.u8());
    const uint16_t records = r.u16();
    char why[kWhyMax + 1] = {};
    const uint8_t n = r.u8();
    r.bytes(reinterpret_cast<uint8_t*>(why), std::min<size_t>(n, kWhyMax));
    if (!r.ok() || link::is_authority()) {
        refuse::say(kMessageDropped, -1, "an IntentAck (seq %u) is ignored: %s", seq, !r.ok() ? "short body" : "this process is the authority");
        return;
    }
    for (size_t i = 0; i < s.out.size(); ++i) {
        Out& o = s.out[i];
        if (o.it.seq != seq) continue;
        if (a == Ack::Queued || a == Ack::Waits) {
            const bool told = a == Ack::Waits || (o.acked && *why && o.told != why);   // a resend's answer: logged when it changed
            o.acked = true;
            if (told) {
                o.told = why;
                journal::Rec rec(journal::Area::Sync, "intent wait");
                journal_in(rec, o.it);
                rec.out("the authority: waits: %s", *why ? why : "(no reason given)");
                rec.note("%.1f s after it was made", qpc::seconds() - o.made_at);
            }
            return;
        }
        journal::Rec rec(journal::Area::Sync, "intent done");
        journal_in(rec, o.it);
        if (a == Ack::Refused) {
            rec.refused("the authority refused it: %s", *why ? why : "(no reason given)");
            refuse::say(kAuthorityRefused, -1, "%s seq=%u: the authority refused it: %s", name_of(o.it.kind), seq, *why ? why : "(no reason given)");
        }
        else
            rec.out("%s on the authority%s%s%s", ack_name(a), a == Ack::Applied ? journal::fmt(", %u records ran", records).c_str() : "",
                    *why ? ": " : "", why);
        rec.note("%.1f s after it was made", qpc::seconds() - o.made_at);
        s.out.erase(s.out.begin() + static_cast<std::ptrdiff_t>(i));
        return;
    }
}

void on_session_change(bool joined) {
    State& s = st();
    // A join keeps the member's queue: a leave ended the last session's, so what is in it was made while Joining (or released in
    // the frames before this join's event was drained). Each is sent again from the start; the authority answers a sequence it holds.
    // A leave keeps those never released (the join's trip window holds the tick, so a channel that drops before this member's first
    // Member tick would lose them): end_other_side ends them with a refusal if the standing falls to Solo.
    std::vector<Out> keep;
    if (joined) {
        keep = std::move(s.out);
        s.out.clear();
        for (Out& o : keep) {
            o.sent_at = 0;
            o.acked = false;
            o.asked_end = false;
        }
    } else {
        for (const Out& o : s.out)
            if (o.joining) keep.push_back(o);
        std::erase_if(s.out, [](const Out& o) { return o.joining; });
    }
    if (!keep.empty())
        NXLOG_I(kTag, "Co-op intents: %s the session's channel; %zu intents made while Joining kept for the send", joined ? "joined" : "left",
                keep.size());
    end_unanswered("the session changed");
    s.out = std::move(keep);
    s.held.clear();
    s.seen.clear();
    s.steps = 0;
    s.entered_at = qpc::seconds();
}

void on_member_change(int node, bool) {
    State& s = st();
    // A member that leaves or joins starts its sequences over: its old ones are not answered, and are no resend of a new one.
    std::erase_if(s.seen, [node](const Seen& x) { return x.origin == node; });
    for (Held& h : s.held)
        if (h.it.origin == node && !h.orphan) {
            h.orphan = true;
            h.orphan_at = qpc::seconds();
        }
}

void tick(::Ctx* c, bool in_game) {
    if (!c) return;
    const link::Standing standing = link::standing();
    end_other_side(standing);
    if (standing == link::Standing::Authority) authority_tick(c, in_game);
    else if (standing == link::Standing::Member) member_tick();
}

void reset() { st() = State{}; }

}  // namespace nxrt::games::pkp::coop::intents
