// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: seamless co-op's creature events (pkp_coop_internal.h): what a member's player did to a creature, made again on the
// authority, so the group's world and story react to it once, on the authority. RE: modding-docs coop-v2/quests/QUEST-START-RE.md
// (sections 2, 4, 5a), coop-v2/P0-RE.md (talk start), coop-v2/role-census/verify/v0.md, coop-v2/role-census/build/talk-events.md.
//
// The contents scheduler SC = GM+0xd8 runs the contents scripts (the story's per-character behaviour). A notifier writes the event
// into SC's notification block (u32 kind at SC+0x11aae0, its payload SC+0x11aaa0..), calls 0x1353a0(SC, the kind's list, p3, p4),
// which evaluates that list's records now (an event condition is true only inside that call), and clears the block. A quest whose
// condition is the contents (type 0x15) is stepped by the authority's own pump (pkp_coop_quests.cpp), so the authority's SC is the
// one whose records count for the group; what they do reaches every member through the story's sharing.
//
// Kind 1, "talked to": 0x1355ec(SC, &u16 actor id). Its only caller is the A press 0x31347c, right after the talk start 0x3180e0
// claimed the talk (0x314058 `tbz w0` skips it otherwise). It posts only when 0x286de4(&id) (a resident whose idx +0x39f2 is not in
// the special range 0x400..0x415), not GM+0x90 bit 2 (a Link Play visitor: every co-op member), not on Cloud Island (0x77ecb0:
// GM+0x18 == 0x11), and the data id 0x27d848(&id) is 1..0x3ff; it then writes the data id at SC+0x11aaa0, the kind at +0x11aae0
// and calls 0x1353a0(SC, SC+0x88ed8, 1, 0). So a member's talk never reached any scheduler: content records waiting on "talked to
// X" (quest starts and steps) never ran for it. Nothing else forwards the event (the talk-end record carries the item and request steps of
// 0x46e308, not kind 1), so it reaches the authority once, from here.
//   0x1355ec (entry hook), on a member in the session (quests::member_rules()): when the game's own tests other than the visitor bit
//   pass (0x286de4 called, the stage compared, 0x27d848 called), the event (this stage, the data id) becomes an intent for the
//   authority (pkp_coop_intents.cpp: sent once this player's talk has ended, so a scene the record queues on the authority is not
//   refused for the creature; it waits for its area and for the authority's scheduler to take a notice, and is retired by its rules). The game's own code runs on
//   and returns at its visitor test, as before. On the authority the game's own 0x1355ec runs with its copy of that character:
//   0x28cc60(player manager, data id), the first live resident of that data id
//   outside the special idx range (the same rule 0x286de4 applies), and its u16 actor id at actor +0x27fe (0x597820 passes that
//   address to the triad notifier 0x136548 as &actor id). The scheduler keys on the data id alone, so which of two residents of one
//   data id is found does not change the event. No such character here: the intent's NoTarget. The records the post queues are
//   the member's (the intents' apply runs in its actor scope, pkp_coop_actor.h), so a scene one of them asks for can go to that
//   member (pkp_coop_scenes_route.cpp).
//
// Kind 29, "fed": a field feed, the player holding food and using it on a creature. That is held-item command kind 9 (vtable
// 0x325a5f8, bound by the command constructor 0x588d20), whose execute slot 3 0x597820(cmd, action component, &start params) the
// action step 0x584ae0 calls at 0x5853cc. It acts only for a local player (player vt+0x1e0 at 0x597854), so the authority never
// runs it for a member's player. Its params: [0] the creature's data id, [count > 1 ? 1 : 0] the bag slot, [count > 2 ? 2 : 0] held
// in w24 (callee-saved) as the flag 0x333be0 gets (w2 = w24 > 0). It walks the player manager's PM+0x4550 list of that data id with
// 0x28cc60's rules, looks the slot's item up in the item table (manager +0x638, or +0 below 200 tables; record [row + 8], or the
// default record [GOT 0x3483c58]), and when the record's byte +0x3a is 7 (food) calls 0x333be0(0x276540(creature), item, flag, 0, 0):
// the creature eats. 0x333be0 drives the creature's world state: the AI state's handler (table [GOT 0x3484ee8][AIState byte +8],
// AIState R+0x7b26e8 + chara*0x1e0) vt+0x78(creature +0x2e0, item), the friend record's fed byte +0x176 and meter (0x3bc034), and
// the eating reaction 0x333fa0, whose 0x33503c reports request progress (unique 0x61c9f4 at 0x3353f8, general type 0x2d 0x62be5c
// at 0x335410, which returns on a visitor). On a member each of these lands in its own copy or own save (0x376c4 selects the host's
// records' copy R+0x14c2d28; 0x3bc034 returns before its store on a visitor; CharacterHostReplication does not carry AIState back;
// the unique record is the member's own CMNDAT), so the host's creature never ate: the player report "only the host can feed them;
// a teammate's creature eats, the story does not move on".
// Then 0x597820 takes the item out of the bag (0x2e8220) and calls 0x136548(SC, creature +0x27fe, item) (its only caller), the
// kind 29 notice, which returns on a visitor or on Cloud Island (0x136548..0x136598) and writes the data id at SC+0x11aad2, the item
// at +0x11aad0. No contents record ever waits on it (0x130cc4, the record's trigger mask, never sets bit 29: list SC+0xfc7b8 stays
// empty), so it is the feed's marker here, not the step itself.
//   0x136548 (entry hook), on a member in the session, called from 0x597820 (x30 = its return 0x597a6c): with the game's own tests
//   but the visitor bit (0x286de4, not Cloud Island, item 1..0x11f7, data id 1..0x3ff), the intent (stage, data id, the item with
//   the flag in bit 15) is made as kind 1's. The member's own feed has run already (its creature eats there).
//   On the authority: its creature of that data id (0x28cc60); the same item table test; for food the
//   game's own 0x333be0(0x276540(creature), item, flag, 0, 0), as 0x597820 makes it; then 0x136548 as 0x597820 calls it. Never
//   0x597820 itself: it would take the item out of the host's bag. The host's apply of a member's talk give (0x2197a0 at 0x21c440)
//   makes the same 0x333be0 call on the host, so a fed creature on the authority is the game's own design for a visitor's give.
// The other notices (RE: modding-docs coop-v2/robustness/RE-Q2-Q4.md Q2; the table is pkp_coop_posters.inc, pkp_coop_posters.h): every
// contents notice is posted by one of 39 call sites of the notifier 0x1353a0 (SC, list, p3, p4), each a row. The notifier's entry
// hook (the journal's site too) finds the row by the poster's return address x30. A row the table forwards makes one intent
// (Kind::Notice: the row and up to three arguments read from the notice block) on a member; the authority replays it by calling
// the row's poster, not the notifier, so the poster's own bounds, clears and counters run. A return address in no row is a refusal
// ("notice.unknown_poster", once per address), never silence. The forwarded rows today: "event ended" (kind 2: three posters
// 0x1356b8 / 0x135720 / 0x135788, each writing one payload field), "object used" (kind 14: 0x135d80 and 0x135cf4 with a mode), the
// item got / used, a move used / hit, and the plain value kinds 4, 6, 15, 25. The authority remembers each kDedupe row it posted
// (kRecent) with the player it was posted for (actor::now: a member's inside its intent's scope, else its own player), and posts a
// member's with the poster unless at its first post the same one was posted there for that same member in the last kRecent seconds
// (a repeat; census A-203: keyed on the node, a second player's end of the same scene was dropped with its records and its routed
// scene). The posters that return at the visitor test before they write the block (0x135ed8 kind 19 and 0x1363dc kind 26: every
// member is a visitor) are hooked at their own entry (on_poster), and 0x135ed8's own rate counter is replaced by the row's gap.
// The authority's own notices are never sent. Every 0x135d80 notice on the authority (its player's, or a member's posted there) is
// also handed to the contents scenes (pkp_coop_contents.cpp), whose lost-scene rows include a press a lost record waited on.
// A notice is posted on the member's own process too, but no record of the member's takes them there: its content matcher
// 0x133020 is held (pkp_coop_memberhold.cpp), so the authority's copy is the only one that runs. What that record does to the
// acting player is the member's, not the host's: its scenes are routed (pkp_coop_scenes_route.cpp), its warps and push are left
// out on the authority (pkp_coop_actor.cpp).
//   0x1350c0 (entry hook), on the authority, while one of its posts below runs, each record the notifier queues (from 0x13552c /
//   0x13559c) is counted: the intent's "a record ran" (the posters return their range test, not 0x1353a0's result, so the return
//   is not that signal). A post that queued none leaves a kLasting row's intent to its retire rules (pkp_coop_intents.cpp), and it is
//   posted again (again: the notice only, never a feed's eat, never the kRecent test); any other row's intent retires with it.
#include "core/pkp_coop_actor.h"
#include "core/pkp_coop_internal.h"
#include "core/pkp_coop_posters.h"
#include "core/pkp_coop_refuse.h"
#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_tables.h"

#include <algorithm>
#include <cstddef>
#include <vector>

#include "nxrt/log.h"
#include "nxrt/qpc.h"

namespace nxrt::games::pkp::coop::feed {

namespace {

constexpr refuse::Reason kNoticeUnshared{"feed.notice_unshared", journal::Area::Service, 60.0};

constexpr uint64_t kTalkedTo = 0x1355ec;    // (SC, &u16 actor id) -> 1 when a record was queued
constexpr uint64_t kFedNotice = 0x136548;   // (SC, &u16 actor id, u16 item) -> 1 when a record was queued
constexpr uint64_t kFedReturn = 0x597a6c;   // 0x136548's only call returns here (0x597820, held-item command kind 9's execute)
constexpr uint64_t kEat = 0x333be0;         // (creature object, item, w2 flag, w3, w4): the creature eats the item
constexpr uint64_t kCreatureObj = 0x276540; // (resident) -> its creature object (+0x3a50, or the GM+0xa0 list's entry), or 0
constexpr uint64_t kResident = 0x286de4;    // (&u16 actor id) -> a resident whose idx is outside 0x400..0x415
constexpr uint64_t kDataIdOf = 0x27d848;    // (&u16 actor id) -> u16 the character's data id
constexpr uint64_t kFirstOf = 0x28cc60;     // (player manager, data id) -> the first live resident of that data id, or 0
constexpr uint64_t kActorId = 0x27fe;       // resident actor + : u16 its actor id
constexpr uint64_t kItemDefault = 0x3483c58;   // GOT: the item table's default record (a row with no record of its own)
constexpr uint64_t kItemKind = 0x3a;        // item record + : u8 its kind; 7 = food (0x597988)
constexpr uint8_t kFood = 7;
constexpr uint16_t kDataIdMax = 0x3ff;      // the notifiers' own bound: 1..0x3ff
constexpr uint16_t kItemMax = 0x11f7;       // 0x136548's bound: 1..0x11f7
constexpr uint16_t kItemMask = 0x1fff;      // 0x597820's item: the bag entry +8 & 0x1fff
constexpr uint16_t kFedFlag = 0x8000;       // a feed intent's b: 0x333be0's w2 (the item takes the low 13 bits)
constexpr uint64_t kNotice = 0x11aae0;      // SC + : u32 the notice kind, then its payload fields
constexpr double kRecent = 30.0;            // the authority: the same kDedupe notice posted there for the same player this recently: a repeat
constexpr size_t kPostedMax = 32;
constexpr const char* kTag = "pkp";
constexpr refuse::Reason kUnknownPoster{"notice.unknown_poster", journal::Area::Sync, 0.0};
constexpr refuse::Reason kListMismatch{"notice.list_mismatch", journal::Area::Sync, 30.0};
constexpr uint64_t kQueuedFromA = 0x13552c, kQueuedFromB = 0x13559c;   // the notifier 0x1353a0's two returns from 0x1350c0

// The authority: a kDedupe notice posted in its scheduler (its own or a member's), for the repeat test.
struct Posted {
    int node;   // the player it was posted for (actor::now, else this process's own)
    int row;
    uint32_t a, b;   // the intent's packing of its arguments
    double at;
};

struct State {
    std::vector<Posted> posted;   // the authority's kDedupe posts of the last kRecent seconds
    bool posting = false;         // the authority, inside one of its posts: the records the notifier queues are counted
    uint32_t queued = 0;
    std::vector<double> entry_at;     // a member: when each row last forwarded (its gap)
    std::vector<uint64_t> unknown;    // posters seen that are in no row (said once each)
};
State& st() {
    static State s;
    return s;
}

uint64_t game_state() { return guest::rd<uint64_t>(base() + layout::kGameState); }

// The notifiers' own tests but the visitor bit, on a member: 0x286de4, Cloud Island (0x77ecb0 only compares the stage), then the data
// id's range. The data id, or 0 when one fails.
uint16_t member_data_id(::Ctx* c, uint64_t id) {
    if (!guest::ok(id, 2)) return 0;
    if (!(guest::call(c, base() + kResident, id) & 1) || stage_here() == layout::kStageCloudIsland) return 0;
    const uint16_t data = static_cast<uint16_t>(guest::call(c, base() + kDataIdOf, id));
    return static_cast<uint16_t>(data - 1) < kDataIdMax ? data : 0;
}

// The item's record is food (0x597820's test: record [row + 8], or the table's default record; byte +0x3a == 7).
bool is_food(::Ctx* c, uint16_t item) {
    const uint64_t row = tables::row_or_first(c, base(), layout::kItemTable, item);
    if (!row || !guest::ok(row + 8, 8)) return false;   // 0x597820 returns before the feed without a row
    uint64_t rec = guest::rd<uint64_t>(row + 8);
    if (!rec) rec = guest::rd<uint64_t>(base() + kItemDefault);
    return guest::ok(rec + kItemKind, 1) && guest::rd<uint8_t>(rec + kItemKind) == kFood;
}

// The authority: the same notice was posted in its scheduler for node in the last kRecent seconds.
bool posted_recently(int node, int row, uint32_t a, uint32_t b) {
    const double now = qpc::seconds();
    for (const Posted& p : st().posted)
        if (p.node == node && p.row == row && p.a == a && p.b == b && now - p.at < kRecent) return true;
    return false;
}

// One of the authority's notices, with the records it queues counted (on_record_queued); how many.
template <class F>
uint32_t counted(F&& post) {
    State& s = st();
    s.posting = true;
    s.queued = 0;
    post();
    s.posting = false;
    return s.queued;
}

bool in_bounds(const posters::Arg& a, uint32_t v) { return v <= 0xffff && (!a.max || v - 1 < a.max); }

// A forwarded poster's arguments from the notice block, at the notifier's entry; false: one is unreadable or past the poster's bound.
bool read_block(uint64_t sc, const posters::Row& r, uint32_t v[posters::kMaxArgs]) {
    for (size_t k = 0; k < posters::kMaxArgs; ++k) {
        v[k] = 0;
        if (k >= r.nargs) continue;
        const posters::Arg& a = r.args[k];
        if (a.src != posters::Src::Block || !guest::ok(sc + a.at, a.size)) return false;
        v[k] = a.size == 1 ? guest::rd<uint8_t>(sc + a.at) : a.size == 2 ? guest::rd<uint16_t>(sc + a.at) : guest::rd<uint32_t>(sc + a.at);
        if (!in_bounds(a, v[k])) return false;
    }
    return true;
}

// A member: the notice of row i with its arguments is one intent for the authority.
void forward(int i, const uint32_t v[posters::kMaxArgs]) {
    const posters::Row& r = posters::row(i);
    if (r.gap > 0) {   // the row's rate: a stream of instants is thinned here, not queued
        State& s = st();
        if (s.entry_at.size() != posters::count()) s.entry_at.assign(posters::count(), 0.0);
        const double now = qpc::seconds();
        if (now - s.entry_at[i] < r.gap) return;
        s.entry_at[i] = now;
    }
    uint32_t a = 0, b = 0;
    posters::pack(i, v, &a, &b);
    intents::add(intents::Kind::Notice, stage_here(), a, b);
}

// A return address in no row: said once per address.
void unknown_poster(uint64_t ret) {
    State& s = st();
    if (std::find(s.unknown.begin(), s.unknown.end(), ret) != s.unknown.end()) return;
    s.unknown.push_back(ret);
    refuse::say(kUnknownPoster, -1, "the notifier 0x1353a0 was called from main+0x%llx, a poster in no row of pkp_coop_posters.inc: its notice is not forwarded",
                static_cast<unsigned long long>(ret));
}

}  // namespace

int on_talked_to(::Ctx* c) {
    if (!quests::member_rules()) return 0;
    const uint16_t data = member_data_id(c, c->x[1]);
    if (data) intents::add(intents::Kind::Talked, stage_here(), data, 0);
    return 0;   // the game's own code runs on and returns at its visitor test
}

int on_fed(::Ctx* c) {
    if (!quests::member_rules() || c->x[30] != base() + kFedReturn) return 0;
    const uint16_t item = static_cast<uint16_t>(c->x[2]);
    if (static_cast<uint16_t>(item - 1) >= kItemMax) return 0;
    const uint16_t data = member_data_id(c, c->x[1]);
    // x24: 0x597820's w24 (its params' [2], or [0] with fewer; 0x333be0 got w2 = (w24 > 0), which 0x333fa0 clears from the
    // eat record's item, 0x3341ac). Loaded at 0x597898; the lift writes it to the context at the next call (0x2e7efc at 0x5978a0)
    // and the callees after it keep it (callee-saved), so the context holds it here although the call to 0x136548 spills only x0..x2.
    if (data) intents::add(intents::Kind::Fed, stage_here(), data, item | (static_cast<int32_t>(c->x[24]) > 0 ? kFedFlag : 0u));
    return 0;   // the game's own code runs on and returns at its visitor test
}

int on_record_queued(::Ctx* c) {
    State& s = st();
    const uint64_t from = c->x[30] - base();
    if (from != kQueuedFromA && from != kQueuedFromB) return 0;
    if (s.posting) ++s.queued;
    return 0;
}

int on_notice(::Ctx* c) {
    State& s = st();
    if (!link::in_session()) return 0;
    const uint64_t sc = c->x[0];
    const uint64_t ret = c->x[30] - base();
    const int i = posters::by_ret(ret);
    if (i < 0) {
        unknown_poster(ret);
        return 0;
    }
    const posters::Row& r = posters::row(i);
    if (!(r.flags & posters::kForward) || (r.flags & posters::kEntry)) return 0;   // not forwarded, or forwarded from the poster's entry
    uint32_t kind = 0;
    if (!guest::read(sc + kNotice, kind) || kind != r.kind || c->x[1] != sc + posters::list_offset(r)) {
        refuse::say(kListMismatch, -1, "poster %s (main+0x%llx): kind %u, list 0x%llx, expected kind %u, list 0x%llx", r.name,
                    static_cast<unsigned long long>(ret), kind, static_cast<unsigned long long>(c->x[1] - sc), r.kind,
                    static_cast<unsigned long long>(posters::list_offset(r)));
        return 0;
    }
    uint32_t v[posters::kMaxArgs];
    if (!read_block(sc, r, v)) {   // the poster's own bound would have stopped it
        refuse::say(kNoticeUnshared, -1, "poster %s (main+0x%llx): a block argument is unreadable or out of range: not forwarded", r.name,
                    static_cast<unsigned long long>(c->x[30] - base()));
        return 0;
    }
    if (link::is_authority()) {
        if (r.flags & posters::kPress) contents::on_object_used(static_cast<uint16_t>(v[1]), static_cast<uint16_t>(v[0]));   // a lost scene may wait on it
        if (r.flags & posters::kDedupe) {
            const double now = qpc::seconds();
            std::vector<Posted>& p = s.posted;
            p.erase(std::remove_if(p.begin(), p.end(), [now](const Posted& q) { return now - q.at >= kRecent; }), p.end());
            if (p.size() >= kPostedMax) p.erase(p.begin());
            actor::Cause who;
            const int node = actor::now(&who) && who.node >= 0 ? who.node : link::self();
            uint32_t a = 0, b = 0;
            posters::pack(i, v, &a, &b);
            p.push_back(Posted{node, i, a, b, now});
        }
    } else if (quests::member_rules()) {
        forward(i, v);
    }
    return 0;   // the game's own notice runs here as well
}

// A poster's entry (the visitor-skip posters: 0x135ed8, 0x1363dc): a member's notice is an intent, the poster returns at its
// visitor test as before. The poster's own tests but the visitor's are made here: the resident test and the data id's range.
int on_poster(::Ctx* c, uint64_t entry) {
    if (!quests::member_rules()) return 0;
    const int i = posters::by_entry(entry);
    if (i < 0) return 0;
    const posters::Row& r = posters::row(i);
    if (!(r.flags & posters::kEntry)) return 0;
    uint32_t v[posters::kMaxArgs] = {};
    for (size_t k = 0; k < r.nargs; ++k) {
        const posters::Arg& a = r.args[k];
        if (a.src == posters::Src::Actor) {
            v[k] = member_data_id(c, c->x[a.at]);
            if (!v[k]) return 0;
        } else {
            v[k] = static_cast<uint32_t>(a.size == 1 ? (c->x[a.at] & 0xff) : (c->x[a.at] & 0xffff));
            if (a.max && !in_bounds(a, v[k])) return 0;
        }
    }
    forward(i, v);
    return 0;
}

bool valid_intent(const intents::Intent& it) {
    switch (it.kind) {
    case intents::Kind::Talked: return it.a - 1 < kDataIdMax && it.b == 0;
    case intents::Kind::Fed:
        return it.a - 1 < kDataIdMax && (it.b & ~uint32_t{kItemMask | kFedFlag}) == 0 && (it.b & kItemMask) - 1 < kItemMax;
    case intents::Kind::Notice: {
        int i = -1;
        uint32_t v[posters::kMaxArgs];
        return posters::unpack(it.a, it.b, &i, v);
    }
    default: return false;
    }
}

namespace {

// The authority: the notice of the intent's row, posted with the row's poster; the records it queued.
intents::Result apply_notice(::Ctx* c, const intents::Intent& it, bool again, uint64_t sched) {
    using intents::Verdict;
    int i = -1;
    uint32_t v[posters::kMaxArgs];
    if (!posters::unpack(it.a, it.b, &i, v)) return {Verdict::Refused, 0, "not a poster row"};
    const posters::Row& r = posters::row(i);
    if (!again && (r.flags & posters::kDedupe) && posted_recently(it.origin, i, it.a, it.b))
        return {Verdict::Done, 0, "the same notice was posted here for this member in the last 30 s"};
    uint64_t arg[posters::kMaxArgs] = {v[0], v[1], v[2]};
    for (size_t k = 0; k < r.nargs; ++k) {
        if (r.args[k].src != posters::Src::Actor) continue;
        const uint64_t pm = guest::rd<uint64_t>(base() + layout::kPlayerManager);
        if (!pm) return {Verdict::Wait, 0, "no player manager here"};
        const uint64_t actor = guest::call(c, base() + kFirstOf, pm, v[k]);
        if (!actor || !guest::ok(actor + kActorId, 2)) return {Verdict::NoTarget, 0, "no such character here"};
        arg[k] = actor + kActorId;
    }
    const uint32_t ran = counted([&] { guest::call(c, base() + r.entry, sched, arg[0], arg[1], arg[2]); });
    actor::Cause who;
    const bool have = actor::now(&who);
    NXLOG_I(kTag, "Co-op notice: %s (kind %u, poster 0x%llx) for %s: %u records queued%s", r.name, r.kind,
            static_cast<unsigned long long>(r.entry), have ? actor::name(who).c_str() : "nobody", ran, again ? " (posted again)" : "");
    if (r.flags & posters::kLasting) return {Verdict::Posted, ran, r.name};
    return {Verdict::Applied, ran, r.name};   // an instant: posted once, a post no record takes is lost as the game loses it
}

}  // namespace

intents::Result apply_intent(::Ctx* c, const intents::Intent& it, bool again) {
    using intents::Verdict;
    const uint64_t gm = game_state();
    const uint64_t sched = guest::ok(gm, layout::kContentsScheduler + 8) ? guest::rd<uint64_t>(gm + layout::kContentsScheduler) : 0;
    if (!sched) return {Verdict::Wait, 0, "no contents scheduler here"};
    if (it.kind == intents::Kind::Notice) return apply_notice(c, it, again, sched);
    const uint64_t pm = guest::rd<uint64_t>(base() + layout::kPlayerManager);
    if (!pm) return {Verdict::Wait, 0, "no player manager here"};
    const uint64_t actor = guest::call(c, base() + kFirstOf, pm, it.a);
    if (!actor || !guest::ok(actor + kActorId, 2)) return {Verdict::NoTarget, 0, "no such character here"};
    if (it.kind == intents::Kind::Fed) {   // the eat, as 0x597820 makes it, then its notice; never 0x597820 (the host's bag)
        const uint16_t item = static_cast<uint16_t>(it.b & kItemMask);
        const bool food = is_food(c, item);
        const uint64_t obj = food ? guest::call(c, base() + kCreatureObj, actor) : 0;
        if (obj) guest::call(c, base() + kEat, obj, item, (it.b & kFedFlag) ? 1 : 0, 0, 0);
        guest::call(c, base() + kFedNotice, sched, actor + kActorId, item);
        return {Verdict::Applied, 0, obj ? "it ate here" : food ? "no creature object here: the notice only" : "not food: the notice only"};
    }
    const uint32_t ran = counted([&] { guest::call(c, base() + kTalkedTo, sched, actor + kActorId); });
    return {Verdict::Posted, ran, "0x1355ec"};
}

void reset() { st() = State{}; }

}  // namespace nxrt::games::pkp::coop::feed
