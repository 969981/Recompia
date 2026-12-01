// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: seamless co-op's record claims (pkp_coop_claims.h): the hook, the record helpers both sides use, a member's asks.
#include "core/pkp_coop_claims.h"

#include <algorithm>
#include <iterator>
#include <vector>

#include "core/pkp_contents_lists.h"
#include "core/pkp_coop_internal.h"
#include "core/pkp_coop_posters.h"
#include "core/pkp_coop_standing.h"
#include "core/pkp_guest.h"
#include "core/pkp_journal.h"
#include "core/pkp_layout.h"

#include "nxrt/log.h"
#include "nxrt/qpc.h"

namespace nxrt::games::pkp::coop::claims {

namespace {

constexpr const char* kTag = "pkp";
constexpr uint64_t kQueueInsert = 0x1350c0;   // (SC, &slot) -> 1 queued, 0 the node pool is full
constexpr uint64_t kListOf = 0x134e2c;        // (SC, record) -> the record's trigger list
constexpr uint64_t kUnlink = 0x132f00;        // (list, record, 0): out of its list, unless mode 1
constexpr uint64_t kNotifiedFrom[] = {0x13552c, 0x13559c};           // the notifier 0x1353a0's returns from 0x1350c0
constexpr uint64_t kPolledFrom[] = {0x13491c, 0x134a1c, 0x134b1c};   // the three pollers'
constexpr uint64_t kResumedFrom = 0x132ba0;                          // the resume 0x132a40's
constexpr uint64_t kNoticeKind = 0x11aae0;    // SC + : u32 the notice kind the notifier evaluates now
constexpr uint64_t kEntrySortedCount = 0x12e8, kEntrySorted = 0x12f0;   // entry + : the content's records sorted by id (count, pointers)
constexpr uint32_t kSortedMax = 600;          // 0x131da0 loads 600 nodes at most
constexpr uint64_t kRecRuns = 0x22, kRecMask = 0x30, kRecProgress = 0x48, kRecSize = 0x50;
constexpr uint64_t kProgState = 0xc, kProgPc = 0xd, kProgFlags = 0xe;
constexpr uint64_t kSlotSize = 0x18;
constexpr uint16_t kQueuedBit = 0x2, kDoneBit = 0x1;
constexpr double kResend = 1.0;        // a member: an unanswered ask again after this long
constexpr double kAskMax = 10.0;       // a member: an ask unanswered this long (counted while Member) is decided here
constexpr double kJoiningMax = 60.0;   // a member: Joining this long with no channel: the records run here
constexpr size_t kLocalSaidMax = 512;

enum class Step : uint8_t { Waiting, Running, Spend };

struct Ask {
    uint64_t key = 0, slot = 0, rec = 0;
    Source src = Source::Poll;
    bool mode1 = false;
    Step step = Step::Waiting;
    double made = 0, sent = 0, waited = 0;   // waited: seconds as a Member with no answer
    uint16_t runs = 0;                       // Running: the record's finished runs before its insert
    bool answered = false;
    bool claimed = false;                    // the authority granted it (its lease lives there): beaten while it runs
    Verdict verdict = Verdict::Held;
    int node = -1;                           // the verdict's node (the holder, the one that ran it)
    const char* why = "";                    // Spend: why
};

struct State {
    std::vector<Ask> asks;                // a member's parked, granted and running records
    uint64_t pass = 0;                    // our own insert of this slot: let through
    bool let_go = false;                  // Joining kJoiningMax with no channel: nothing is parked
    double joining_since = 0;
    double ticked = 0;
    double ran_at = 0;                    // last_run()
    std::vector<uint64_t> local_said;     // per-player keys said this session
};
State& st() {
    static State s;
    return s;
}

template <size_t N>
bool one_of(const uint64_t (&set)[N], uint64_t v) {
    return std::find(std::begin(set), std::end(set), v) != std::end(set);
}

const char* source_name(Source s) {
    switch (s) {
    case Source::Notice: return "a notice";
    case Source::Poll: return "a poller";
    case Source::Resume: return "its save's resume";
    }
    return "?";
}

const char* verdict_name(Verdict v) {
    switch (v) {
    case Verdict::Granted: return "granted";
    case Verdict::Held: return "held by another process";
    case Verdict::Ran: return "ran on another process";
    case Verdict::GivenUp: return "given up by the authority";
    }
    return "?";
}

void send_claim(Ask& a, double now) {
    a.sent = now;
    link::to_authority(wire::Type::RecordClaim, wire::Writer(static_cast<uint8_t>(link::self()))
                                                    .u64(a.key)
                                                    .u8(static_cast<uint8_t>(a.src))
                                                    .u8(a.mode1 ? 1 : 0)
                                                    .u8(stage_here())
                                                    .take());
}

void send_end(uint64_t key, End how) {
    link::to_authority(wire::Type::RecordEnd,
                       wire::Writer(static_cast<uint8_t>(link::self())).u64(key).u8(static_cast<uint8_t>(how)).take());
}

// A per-player record (the notice's poster row says so): runs here as the game queued it, said once per key and session.
void say_local(uint64_t key, uint32_t kind) {
    State& s = st();
    if (std::find(s.local_said.begin(), s.local_said.end(), key) != s.local_said.end()) return;
    if (s.local_said.size() >= kLocalSaidMax) s.local_said.clear();
    s.local_said.push_back(key);
    NXLOG_I(kTag, "Co-op claims: record %s (notice kind %u) is per player: it runs on every process with no claim (logged once per "
            "record and session)", detail::name(key).c_str(), kind);
}

// An ask whose record is still the key's and still queued (parked in its slot, or running).
bool live_ask(uint64_t sc, const Ask& a) {
    if (a.step == Step::Spend) return false;
    if (detail::record_of(sc, a.key) != a.rec || !detail::queued(a.rec)) return false;
    return a.step == Step::Running || detail::parked_in(a.slot, a.rec);
}

// A member: the record waits in its slot for the authority's answer.
int member_queued(::Ctx* c, uint64_t slot, uint64_t rec, uint64_t key, Source src) {
    State& s = st();
    if (s.let_go) return 0;   // Joining long with no channel: this game's own records run here
    const double now = qpc::seconds();
    Ask a;
    a.key = key;
    a.slot = slot;
    a.rec = rec;
    a.src = src;
    a.mode1 = detail::mode1(rec);
    a.made = now;
    const uint64_t sc = c->x[0];
    bool twice = false;
    for (size_t i = 0; i < s.asks.size();) {   // an ask of the same key: still live (this one is a second queue), or stale (dropped)
        Ask& o = s.asks[i];
        if (o.key != key) {
            ++i;
            continue;
        }
        if (live_ask(sc, o)) {
            twice = true;
            ++i;
            continue;
        }
        if (o.sent && o.step != Step::Spend) send_end(o.key, End::Lost);
        NXLOG_I(kTag, "Co-op claims: record %s: its earlier ask is stale (its record or slot went, an area load or a scheduler "
                "reset): dropped for this new queue", detail::name(key).c_str());
        s.asks.erase(s.asks.begin() + static_cast<std::ptrdiff_t>(i));
    }
    if (src == Source::Resume || twice) {
        a.step = Step::Spend;
        a.why = twice ? "queued again while its claim is open" : "resumed from this save: the authority's own resume runs it";
    }
    NXLOG_I(kTag, "Co-op claims: record %s parked (queued by %s, mode %u)%s", detail::name(key).c_str(), source_name(src),
            a.mode1 ? 1 : 0, a.step == Step::Spend ? ": spent here, not asked" : ": asked of the authority");
    s.asks.push_back(a);
    c->x[0] = 1;   // "queued": the caller goes on, the record stays in its slot
    return 1;
}

// A member: the answer for one ask (in the tick, outside the trip window): Running, or Spend with why.
void member_decide(::Ctx* c, uint64_t sc, Ask& a) {
    if (a.verdict != Verdict::Granted) {
        a.step = Step::Spend;
        a.why = verdict_name(a.verdict);
        return;
    }
    if (detail::record_of(sc, a.key) != a.rec) {   // its content went or was reloaded (A5.2 point 2): not inserted
        send_end(a.key, End::Lost);
        a.step = Step::Spend;
        a.slot = 0;
        a.why = "claimed, but its content is gone or reloaded here";
        return;
    }
    a.runs = detail::runs(a.rec);
    if (detail::insert(c, sc, a.slot, a.rec)) {
        a.step = Step::Running;
        st().ran_at = qpc::seconds();
        NXLOG_I(kTag, "Co-op claims: record %s claimed: inserted here after %.0f ms; it runs on this player",
                detail::name(a.key).c_str(), (qpc::seconds() - a.made) * 1000.0);
        return;
    }
    send_end(a.key, End::NotRun);
    a.step = Step::Spend;
    a.slot = 0;   // let go by insert()
    a.why = "claimed, but the run queue refused it here (full): the authority runs its copy";
}

// Joining with no channel for kJoiningMax lets go (every parked record runs here); the channel in holds again.
void joining_edge(State& s, bool member, double now) {
    if (member) {
        if (s.let_go) NXLOG_I(kTag, "Co-op claims: the channel is in: records are claimed again");
        s.let_go = false;
        s.joining_since = 0;
        return;
    }
    if (!s.joining_since) s.joining_since = now;
    if (s.let_go || now - s.joining_since < kJoiningMax) return;
    s.let_go = true;
    NXLOG_W(kTag, "Co-op claims: in the host's world %.0f s with no co-op channel: %zu parked record(s) and every new one run here "
            "until the channel is in", now - s.joining_since, s.asks.size());
    for (Ask& a : s.asks)
        if (a.step == Step::Waiting && !a.answered) {
            a.answered = true;
            a.verdict = Verdict::Granted;
        }
}

// A member's waiting ask: lost from its slot, timed out, answered, or asked (again).
void member_wait(::Ctx* c, uint64_t sc, Ask& a, bool member, double now, double dt) {
    if (!detail::parked_in(a.slot, a.rec)) {
        if (a.sent) send_end(a.key, End::Lost);
        a.step = Step::Spend;
        a.slot = 0;
        a.why = "lost from its slot before it ran (a scheduler reset or an area load)";
        return;
    }
    if (!a.answered && member) {
        a.waited += dt;
        if (a.waited >= kAskMax) {
            a.answered = true;
            const bool notice = a.src == Source::Notice;
            a.verdict = notice ? Verdict::Granted : Verdict::Held;
            NXLOG_W(kTag, "Co-op claims: record %s: no answer from the authority in %.0f s: %s", detail::name(a.key).c_str(), kAskMax,
                    notice ? "its notice was this player's, so it runs here" : "polled, spent here (the authority's own poller has "
                                                                              "its copy)");
        } else if (!a.sent || now - a.sent >= kResend) {
            send_claim(a, now);
        }
    }
    if (a.answered) member_decide(c, sc, a);
}

void member_tick(::Ctx* c, uint64_t sc, double dt) {
    State& s = st();
    if (!link::visiting()) {
        if (!s.asks.empty())
            NXLOG_I(kTag, "Co-op claims: out of the host's world: %zu parked record(s) dropped (the area load empties their slots)",
                    s.asks.size());
        s.asks.clear();
        s.let_go = false;
        s.joining_since = 0;
        return;
    }
    const double now = qpc::seconds();
    const bool member = link::standing() == link::Standing::Member;
    joining_edge(s, member, now);
    const bool trip = entry::in_trip();   // the save block reloads: nothing is inserted or spent, a lost slot is seen after
    for (size_t i = 0; i < s.asks.size();) {
        Ask& a = s.asks[i];
        if (a.claimed && a.step == Step::Running) lease::beat_mine(detail::record_kind(), a.key);
        if (trip) {
            ++i;
            continue;
        }
        if (a.step == Step::Running) {
            s.ran_at = now;   // running, or finished since the last tick: what this save shows now may be its write
            if (detail::record_of(sc, a.key) != a.rec) {   // an area load or a scheduler reset took it: no run is claimed
                send_end(a.key, End::Lost);
                NXLOG_I(kTag, "Co-op claims: record %s lost here while it ran (its content went: an area load or a scheduler reset)",
                        detail::name(a.key).c_str());
                s.asks.erase(s.asks.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            if (detail::queued(a.rec)) {
                ++i;
                continue;
            }
            const bool ran = detail::runs(a.rec) != a.runs;
            send_end(a.key, ran ? End::Ran : End::NotRun);
            NXLOG_I(kTag, "Co-op claims: record %s %s (%.1f s after its queue)", detail::name(a.key).c_str(),
                    ran ? journal::fmt("ran on %d", link::self()).c_str() : "left the queue here without a finished run", now - a.made);
            s.asks.erase(s.asks.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        if (a.step == Step::Waiting) member_wait(c, sc, a, member, now, dt);
        if (a.step != Step::Spend) {
            ++i;
            continue;
        }
        if (detail::parked_in(a.slot, a.rec)) detail::spend(c, sc, a.rec, a.slot);
        if (a.node >= 0)
            NXLOG_I(kTag, "Co-op claims: record %s spent here, not run: %s (n%d)", detail::name(a.key).c_str(), a.why, a.node);
        else
            NXLOG_I(kTag, "Co-op claims: record %s spent here, not run: %s", detail::name(a.key).c_str(), a.why);
        s.asks.erase(s.asks.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

}  // namespace

namespace detail {

bool key_of(uint64_t sc, uint64_t rec, uint64_t* key) {
    if (!sc || !guest::ok(rec, kRecSize)) return false;
    const uint32_t index = guest::rd<uint32_t>(rec + layout::kContentsRecEntry);
    if (index >= layout::kContentsEntryCount) return false;
    const uint64_t entry = sc + layout::kContentsEntries + index * layout::kContentsEntrySize;
    if (!guest::ok(entry, kEntrySorted + 8)) return false;
    const uint32_t n = guest::rd<uint32_t>(entry + kEntrySortedCount);
    if (n > kSortedMax || !guest::ok(entry + kEntrySorted, n * 8ull + 8)) return false;
    for (uint32_t i = 0; i < n; ++i)
        if (guest::rd<uint64_t>(entry + kEntrySorted + i * 8ull) == rec) {
            const uint64_t content = guest::rd<uint16_t>(entry + layout::kContentsEntryId);
            *key = content << 48 | uint64_t{i} << 32 | guest::rd<uint32_t>(rec + layout::kContentsRecId);
            return true;
        }
    return false;
}

uint64_t record_of(uint64_t sc, uint64_t key) {
    if (!sc) return 0;
    const uint16_t content = static_cast<uint16_t>(key >> 48);
    const uint32_t ordinal = static_cast<uint32_t>(key >> 32) & 0xffff, id = static_cast<uint32_t>(key);
    for (uint32_t i = 0; i < layout::kContentsEntryCount; ++i) {
        const uint64_t entry = sc + layout::kContentsEntries + i * layout::kContentsEntrySize;
        if (!guest::ok(entry, kEntrySorted + 8) || guest::rd<uint16_t>(entry + layout::kContentsEntryId) != content) continue;
        if (guest::rd<uint32_t>(entry + layout::kContentsEntryStatus) >= layout::kContentsEntryAlive) continue;
        const uint32_t n = guest::rd<uint32_t>(entry + kEntrySortedCount);
        if (ordinal >= n || n > kSortedMax || !guest::ok(entry + kEntrySorted + ordinal * 8ull, 8)) continue;
        const uint64_t rec = guest::rd<uint64_t>(entry + kEntrySorted + ordinal * 8ull);
        if (guest::ok(rec, kRecSize) && guest::rd<uint32_t>(rec + layout::kContentsRecId) == id) return rec;
    }
    return 0;
}

std::string name(uint64_t key) {
    return journal::fmt("%u/%u (#%u)", static_cast<unsigned>(key >> 48), static_cast<uint32_t>(key),
                        static_cast<unsigned>(key >> 32 & 0xffff));
}

bool queued(uint64_t rec) {
    return guest::ok(rec, kRecSize) && (guest::rd<uint16_t>(rec + layout::kContentsRecState) & kQueuedBit);
}

uint16_t runs(uint64_t rec) { return guest::ok(rec, kRecSize) ? guest::rd<uint16_t>(rec + kRecRuns) : 0; }

bool mode1(uint64_t rec) { return guest::ok(rec, kRecSize) && guest::rd<uint32_t>(rec + layout::kContentsRecMode) == 1; }

bool parked_in(uint64_t slot, uint64_t rec) {
    return slot && guest::ok(slot, kSlotSize) && guest::rd<uint64_t>(slot) == rec && queued(rec);
}


namespace {

// The record is in the trigger list at list (absolute): 0x132f00 is only called for a listed record.
bool listed_in(uint64_t sc, uint64_t list, uint64_t rec) {
    if (!list || list < sc) return false;
    return contentslists::each_record(sc, list - sc, [rec](uint64_t r) { return r == rec; }) == contentslists::Walk::Stopped;
}

void unlink(::Ctx* c, uint64_t sc, uint64_t rec) {
    const uint64_t list = guest::call(c, base() + kListOf, sc, rec);
    if (listed_in(sc, list, rec)) guest::call(c, base() + kUnlink, list, rec, 0);
}

void clear_slot(uint64_t slot) {
    if (!slot || !guest::ok(slot, kSlotSize)) return;
    guest::wr<uint64_t>(slot, 0);
    guest::wr<uint64_t>(slot + 8, 0);
    guest::wr<uint64_t>(slot + 0x10, 0);
}

}  // namespace

void spend(::Ctx* c, uint64_t sc, uint64_t rec, uint64_t slot) {
    if (!guest::ok(rec, kRecSize)) return;
    guest::wr<uint16_t>(rec + kRecRuns, static_cast<uint16_t>(guest::rd<uint16_t>(rec + kRecRuns) + 1));
    const bool one = mode1(rec);
    const uint64_t prog = guest::rd<uint64_t>(rec + kRecProgress);
    const bool prog_ok = prog && guest::ok(prog, kProgFlags + 1);
    if (one && guest::rd<uint64_t>(rec + kRecMask) == 0) {
        guest::wr<uint16_t>(rec + layout::kContentsRecState, guest::rd<uint16_t>(rec + layout::kContentsRecState) | kDoneBit);
        if (prog_ok) guest::wr<uint8_t>(prog + kProgFlags, guest::rd<uint8_t>(prog + kProgFlags) | 1);
    }
    if (prog_ok) {
        guest::wr<uint8_t>(prog + kProgState, one ? 0 : 2);
        if (one) guest::wr<uint8_t>(prog + kProgPc, 0);
    }
    unlink(c, sc, rec);
    guest::wr<uint16_t>(rec + layout::kContentsRecState, guest::rd<uint16_t>(rec + layout::kContentsRecState) & ~kQueuedBit);
    clear_slot(slot);
}

bool insert(::Ctx* c, uint64_t sc, uint64_t slot, uint64_t rec) {
    State& s = st();
    s.pass = slot;
    const bool in = guest::call(c, base() + kQueueInsert, sc, slot) & 1;
    s.pass = 0;
    if (in) return true;
    guest::wr<uint16_t>(rec + layout::kContentsRecState, guest::rd<uint16_t>(rec + layout::kContentsRecState) & ~kQueuedBit);
    unlink(c, sc, rec);
    clear_slot(slot);
    return false;
}

}  // namespace detail

bool passing(const ::Ctx* c) { return c->x[1] && c->x[1] == st().pass; }

int on_record_queued(::Ctx* c) {
    const uint64_t slot = c->x[1];
    if (passing(c)) return 0;   // our own insert of a granted or released record
    const bool authority = link::in_session() && link::is_authority();
    if (!authority && !link::visiting()) return 0;   // single player, a host before its channel: the game's own
    const uint64_t sc = c->x[0];
    uint64_t rec = 0, key = 0;
    if (!guest::read(slot, rec) || !detail::key_of(sc, rec, &key)) return 0;   // not a record we can name: the game's own
    const uint64_t from = c->x[30] - base();
    const Source src = one_of(kNotifiedFrom, from) ? Source::Notice : from == kResumedFrom ? Source::Resume : Source::Poll;
    if (src == Source::Notice) {
        uint32_t kind = 0;
        if (guest::read(sc + kNoticeKind, kind) && posters::local_kind(kind)) {
            say_local(key, kind);
            return 0;
        }
    }
    (void)kPolledFrom;   // every other caller (the pollers, ours) is read as a poller's
    if (authority) return detail::authority_queued(c, sc, slot, rec, key, src);
    return member_queued(c, slot, rec, key, src);
}

void on_verdict_message(::Ctx*, int, uint8_t, wire::Reader& r) {
    const uint64_t key = r.u64();
    const auto v = static_cast<Verdict>(r.u8());
    const uint8_t node = r.u8();
    if (!r.ok() || static_cast<uint8_t>(v) < 1 || static_cast<uint8_t>(v) > 4) return;
    State& s = st();
    for (Ask& a : s.asks) {
        if (a.key != key) continue;
        if (a.step == Step::Waiting && !a.answered) {
            a.answered = true;
            a.verdict = v;
            a.claimed = v == Verdict::Granted;
            a.node = node == wire::kNobody ? -1 : node;
            return;
        }
        if (a.step == Step::Running && v == Verdict::GivenUp)
            NXLOG_W(kTag, "Co-op claims: record %s runs here and the authority gave its claim up (its beats were lost): its copy "
                    "runs there too", detail::name(key).c_str());
        return;
    }
    if (v == Verdict::Granted) {   // a late grant for a record decided here already: never run, the claim ends
        send_end(key, End::NotTaken);
        NXLOG_I(kTag, "Co-op claims: record %s granted after it was decided here: not taken", detail::name(key).c_str());
    }
}

void tick(::Ctx* c) {
    State& s = st();
    const double now = qpc::seconds();
    const double dt = s.ticked ? std::min(now - s.ticked, 1.0) : 0.0;
    s.ticked = now;
    const uint64_t sc = contentslists::scheduler(base());
    if (link::in_session() && link::is_authority()) s.asks.clear();
    else member_tick(c, sc, dt);
    detail::authority_tick(c, sc);
}

void on_member(int node, bool joined) {
    if (!joined && link::in_session() && link::is_authority())
        NXLOG_I(kTag, "Co-op claims: node %d left: its record claims are given up by the lease registry (its parked records run "
                "here)", node);
}

void on_session_change(bool joined) {
    State& s = st();
    s.local_said.clear();
    detail::authority_session(joined);
}

void reset() {
    st() = State{};
    detail::authority_reset();
}

double last_run() { return st().ran_at; }

}  // namespace nxrt::games::pkp::coop::claims
