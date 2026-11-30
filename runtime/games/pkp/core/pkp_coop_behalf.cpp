// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: seamless co-op's records run on a member's behalf (pkp_coop_internal.h). A member's notice that the authority posts
// in its own contents scheduler (pkp_coop_feed.cpp: a talk, an event's end, an object's use) makes the authority's copy of a record
// run, for the group's story. It is the only copy that runs: a member's content matcher is held (pkp_coop_memberhold.cpp). What the
// record does to the acting player would land on the host's player, who did nothing (a member's press of a story gate played the
// gate's refusal on the host's screen). Its scenes go to the member (pkp_coop_scenes_route.cpp); its warps and its push are left out
// here, and the member gets none either. RE: modding-docs coop-v2/sync-overhaul/IMPL-5-members.md ("The actions on the acting
// player"): of the content records a notice runs, one carries such an action (content 126 record 2, "event ended": a warp to a
// stage point); the warps and pushes of the polled records are not a member's.
//
// The contents scheduler SC (RE: modding-docs coop-v2/quests/QUEST-START-RE.md sections 1-3): a notifier 0x1353a0 matches its
// list's records (0x133020) and puts each that passes into the run queue with 0x1350c0(SC, run slot), whose first u64 is the
// record; its two calls of it return to 0x13552c and 0x13559c. The tick then runs each queued slot with 0x131200(run slot), which
// calls the action interpreter 0x12f690 per action; a record stays queued (record + 0x2c bit 1) until it has run.
//   0x1350c0 (entry hook), called from the notifier while the feed posts a member's notice (begin / end around the post): the
//   record is remembered with the member's node.
//   0x131200 (entry hook): the record whose actions run from now.
//   0x12af00, 0x12b108, 0x12dbb8 (entry hooks): the actions on the acting player, the warps 0x4a6 / 0x4ab and the push 0xe74 (each
//   on this process's own player). While a remembered record runs, on the authority, they do not run (the handlers return nothing
//   the interpreter reads: it steps by the action's own length).
// A member's finished request is the other way a member makes the authority's records run (WATERFALL-MOVE-RE.md): its hand-in
// closes the request on the authority (requests::close, written at the authority's safe moment), and a polled record whose
// condition reads that request (leaf 0x9c4: u32 +8 the request id, the authority's own record of it) passes at the next poll and
// queues the reward's follow-up scene (content 688 record 1: request 137 done and the swimming move -> scene 1895, whose end closes
// quest 539 and writes ability 58). No notice queued it, so it was the authority's own: its scene played on the host's screen, far
// from the creature. The pollers queue with the same 0x1350c0, returning to 0x13491c (ids >= 7000), 0x134a1c (6000..6999) and
// 0x134b1c (the rest); a record one of them queues on the authority is remembered for the member whose hand-in the authority closed
// kCreditKeep seconds or less before (requests::closed_for), when its condition has a 0x9c4 leaf of that request, negate 0, any
// value. The scan is by words (contentslists::each_leaf): an argument word that looks like such a leaf over-matches, within that
// window only.
// Who queued the record that runs now is also what the scene routing and the escorts ask (running(): pkp_coop_scenes_route.cpp,
// pkp_coop_follow.cpp). A record is forgotten once it is no longer queued, or after kKeep seconds.
#include "core/pkp_contents_lists.h"
#include "core/pkp_coop_internal.h"
#include "core/pkp_guest.h"
#include "core/pkp_journal.h"
#include "core/pkp_layout.h"

#include <cstddef>
#include <cstdint>
#include <vector>

#include "nxrt/log.h"
#include "nxrt/qpc.h"

namespace nxrt::games::pkp::coop::behalf {

namespace {

constexpr const char* kTag = "pkp";
constexpr uint64_t kQueuedFromA = 0x13552c, kQueuedFromB = 0x13559c;   // the notifier's two returns from 0x1350c0
constexpr uint64_t kPolledFrom[] = {0x13491c, 0x134a1c, 0x134b1c};    // the three pollers' returns from 0x1350c0
constexpr uint64_t kRecordFlags = layout::kContentsRecState;   // record + : u16, bit 1 queued
constexpr uint16_t kQueuedBit = 0x2;
constexpr uint64_t kRecordContent = layout::kContentsRecEntry, kRecordId = layout::kContentsRecId;   // u32 entry index, u32 id
constexpr uint32_t kLeafRequest = 0x9c4;   // condition leaf: u32 +8 the unique request id, u32 +12 the state it tests
constexpr uint64_t kLeafRequestSize = 16;
constexpr double kKeep = 120.0;
constexpr double kCreditKeep = 300.0;   // a close for a member's hand-in credits the polled records queued this long after it
constexpr size_t kMost = 16;

struct Quiet {
    uint64_t record;
    uint8_t origin;   // the member whose notice queued it, or whose finished request its condition reads
    double at;
    bool logged;
    bool outcome;     // credited by a request outcome (not a notice)
};

struct State {
    std::vector<Quiet> quiet;
    int posting = -1;       // the member whose notice the feed is posting now (-1: none)
    uint64_t running = 0;   // the record whose actions run now
};
State& st() {
    static State s;
    return s;
}

Quiet* find(uint64_t record) {
    for (Quiet& q : st().quiet)
        if (q.record == record) return &q;
    return nullptr;
}

bool polled(uint64_t from) {
    for (uint64_t f : kPolledFrom)
        if (from == f) return true;
    return false;
}

// The authority, a record a poller queues: the member whose finished request its condition reads, closed here kCreditKeep seconds
// or less ago (-1: none). *request: that request.
int outcome_of(uint64_t record, uint32_t* request, double* ago) {
    if (!guest::ok(record, layout::kContentsRecCond + 8)) return -1;
    const uint64_t cond = guest::rd<uint64_t>(record + layout::kContentsRecCond);
    if (!cond) return -1;
    const double now = qpc::seconds();
    int origin = -1;
    contentslists::each_leaf(cond, kLeafRequest, kLeafRequestSize, [&](uint64_t leaf, uint64_t left) {
        if (left < kLeafRequestSize) return false;
        const uint32_t id = guest::rd<uint32_t>(leaf + 8);
        uint8_t who = 0;
        double at = 0;
        if (!requests::closed_for(id, &who, &at) || now - at > kCreditKeep) return false;
        origin = who;
        *request = id;
        *ago = now - at;
        return true;
    });   // words that cannot be read: no credit (the record stays the authority's own)
    return origin;
}

}  // namespace

void begin(uint8_t origin) { st().posting = origin; }
void end() { st().posting = -1; }

int on_record_queued(::Ctx* c) {
    State& s = st();
    const uint64_t from = c->x[30] - base();
    const bool notice = s.posting >= 0 && (from == kQueuedFromA || from == kQueuedFromB);
    const bool poll = !notice && polled(from) && link::in_session() && link::is_authority();
    if (!notice && !poll) return 0;
    uint64_t record = 0;
    if (!guest::read(c->x[1], record) || !guest::ok(record, kRecordFlags + 2) || find(record)) return 0;
    uint32_t request = 0;
    double ago = 0;
    const int origin = notice ? s.posting : outcome_of(record, &request, &ago);
    if (origin < 0 || origin == link::self()) return 0;
    const uint16_t content = contentslists::content_id(contentslists::scheduler(base()), guest::rd<uint32_t>(record + kRecordContent));
    const uint32_t id = guest::rd<uint32_t>(record + kRecordId);
    if (s.quiet.size() >= kMost) {
        if (poll)
            journal::Rec(journal::Area::Event, "outcome record")
                .in("content=%u record=%u reads request %u, closed %.0f s ago for n%d", content, id, request, ago, origin)
                .out("not credited: %zu records are remembered already", s.quiet.size())
                .expect("it runs as the authority's own record (its scenes play here)")
                .warn();
        return 0;
    }
    s.quiet.push_back(Quiet{record, static_cast<uint8_t>(origin), qpc::seconds(), false, poll});
    if (poll)
        journal::Rec(journal::Area::Event, "outcome record")
            .in("content=%u record=%u queued by the poller (main+0x%llx); it reads request %u, closed here %.0f s ago for n%d's hand-in",
                content, id, static_cast<unsigned long long>(from), request, ago, origin)
            .out("runs for n%d", origin)
            .expect("its scenes go to n%d (routed scene), its warps and push are left out here", origin);
    return 0;
}

int on_record_run(::Ctx* c) {
    uint64_t record = 0;
    st().running = guest::read(c->x[0], record) ? record : 0;
    return 0;
}

bool running(Run* out) {
    const State& s = st();
    if (!guest::ok(s.running, kRecordFlags + 2)) return false;
    out->entry = guest::rd<uint32_t>(s.running + kRecordContent);
    out->id = guest::rd<uint32_t>(s.running + kRecordId);
    out->content = contentslists::content_id(contentslists::scheduler(base()), out->entry);
    const Quiet* q = find(s.running);
    out->origin = q ? q->origin : -1;
    out->outcome = q && q->outcome;
    return true;
}

int on_actor_action(::Ctx*) {
    State& s = st();
    if (s.quiet.empty() || !s.running || !link::in_session() || !link::is_authority()) return 0;
    Quiet* q = find(s.running);
    if (!q) return 0;
    if (!q->logged) {
        q->logged = true;
        NXLOG_I(kTag, "Co-op feed: content %u record %u runs here for node %u's %s: its warp or push is that player's and is not "
                "made here", contentslists::content_id(contentslists::scheduler(base()), guest::rd<uint32_t>(q->record + kRecordContent)),
                guest::rd<uint32_t>(q->record + kRecordId), q->origin, q->outcome ? "finished request" : "notice");
    }
    return 1;
}

void tick() {
    State& s = st();
    s.running = 0;   // a frame's records have run: a release outside a record is nobody's relay
    if (s.quiet.empty()) return;
    if (!link::in_session() || !link::is_authority()) {
        s = State{};
        return;
    }
    const double now = qpc::seconds();
    for (size_t i = 0; i < s.quiet.size();) {
        const Quiet& q = s.quiet[i];
        const bool queued = guest::ok(q.record, kRecordFlags + 2) && (guest::rd<uint16_t>(q.record + kRecordFlags) & kQueuedBit);
        if (queued && now - q.at < kKeep) {
            ++i;
            continue;
        }
        if (s.running == q.record) s.running = 0;
        s.quiet.erase(s.quiet.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

void reset() { st() = State{}; }

}  // namespace nxrt::games::pkp::coop::behalf
