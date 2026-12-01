// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: seamless co-op's ground items (RE: modding-docs coop-v2/GROUND-ITEMS-RE.md). Two systems put a pickable item on the
// ground: the drop manager (GM+0xb8, lists 1 and 2; a member's walk-over asks with request 0x1c, pkp_journal_items.cpp logs it) and
// the world item pool ([main+0x3561900] + 0xb5760, 0x1000 entities of 0xa0 bytes: crop and tree fruits, what a cut or a break
// drops). A world item's walk-over is 0x93f348(item, chara, 0x80): it needs the chara's vt+0x1e0, flags +0x92 bit 4 and bit 3
// clear and the latch +0x95 at 0, sets the latch and runs 0x93f7c0, which on a visitor sends request type 5 (flags 0x65, the walk
// kind bit 6) from 0x93f9b4 and leaves the latch set until the host's answer 0x227b08 clears it. Nothing else on a visitor ever
// clears the latch (not the fall 0x93e2f0, not the replication 0x947a88), the touch list only holds what 0x93e89c registered on this
// process, and every early return of 0x93f348 / 0x93f7c0 after the latch is set leaves it set. A member's copy of a world item is
// the host's item replayed, so these local gates went stale on it: a tester's crops that Cut dropped never got one request out.
//
// Rebuilt our way (project rule 6.7): on a member the game's walk-over of world items is off (entry 0x93f348, kind 0x80, returns at
// once) and this part asks for every fallen world item the player reaches: every few frames it walks the pool, and for a fallen
// item (bit 1) not taken (bit 3) and touchable (bit 4) within reach it sets the latch as 0x93f348 would and runs the game's own
// 0x93f7c0 (its bag check, its request). The host's 0x218758 decides with the host's state of the item; its answer comes back in
// 0x227b08. No answer, or a refusal, is asked again after kRetry, kTries times, then parked until the item's flags change. The
// press (kind 0x100, 0x93fc80) and the plant's hand pick (0x805280) are the game's own and stay.
//
// Lines (tag "Co-op ground:", project rule 6.8): every ask and its outcome; each near item's state when it changes (flags, claim,
// latch, distance); the game's walk-over that was handed over; on the host every apply of a request (index, item, flags, the host's
// state of the item and the refusal 0x218758 would make); on a member every answer; every world item create 0x7ab170, fall
// 0x93e2f0 and state apply 0x947a88; the crop plant's drop 0x803698 and the drop manager's spawn 0x74f7a0. The flood-prone ones
// share a per-second budget.
#include "core/pkp_coop_internal.h"
#include "core/pkp_coop_standing.h"
#include "core/pkp_guest.h"
#include "core/pkp_layout.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "nxrt/log.h"
#include "nxrt/qpc.h"

namespace nxrt::games::pkp::coop::ground {

namespace {

constexpr const char* kTag = "pkp";
// the world item pool
constexpr uint64_t kPoolOwner = 0x3561900;      // main + : -> the owner; + kPool the pool
constexpr uint64_t kPool = 0xb5760;
constexpr uint64_t kPoolItems = 0x8020;         // pool + : the entities, kStride each
constexpr uint64_t kPoolLive = 0xa8020;         // pool + : u64 per index, nonzero while that entity is alive
constexpr uint64_t kStride = 0xa0;
constexpr uint32_t kCount = 0x1000;
// an entity
constexpr uint64_t kVtPos = 0x28;               // vtable + : (entity) -> &position (vec4)
constexpr uint64_t kObject = 0x60, kIndex = 0x80, kItem = 0x90, kFlags = 0x92, kClaim = 0x94, kLatch = 0x95;
constexpr uint16_t kFallen = 0x2, kInGrid = 0x4, kTaken = 0x8, kNoTouch = 0x10, kReplicated = 0x800;
constexpr uint16_t kItemMax = 0x11f7, kObjectMax = 0xfff;
// the character
constexpr uint64_t kVtCanTake = 0x1e0, kVtPlayer = 0x3e8, kVtPosition = 0x10;
// the game's functions
constexpr uint64_t kWalkTake = 0x93f7c0;        // (entity, player): the walk-over's take; on a visitor the bag check and request 5
constexpr uint16_t kWalkKind = 0x80;
// the request record (0x214974's): u32 index +0x264, u32 item word +0x26c (item in bits 0..12), u32 flags +0x274, u16 type +0x3b8
constexpr uint64_t kRecIndex = 0x264, kRecItem = 0x26c, kRecFlags = 0x274, kRecCount = 0x2ca, kRecType = 0x3b8;
constexpr uint32_t kRecWorldItem = 0x20, kRecWalk = 0x40, kRecClaim = 0x4;
constexpr uint32_t kStrictTypes = 0xa0000c00;   // 0x218758's "walk kind" test leaves these types out
// the reach and the pace
constexpr float kReach = 150.0f, kReachUp = 200.0f, kNear = 400.0f;
constexpr double kScan = 0.1, kRetry = 2.5;
constexpr uint8_t kTries = 3;
constexpr uint32_t kAsksPerScan = 4;
constexpr uint32_t kLinesPerSecond = 40;

struct Ask {
    uint16_t item = 0, object = 0, flags = 0;
    uint8_t tries = 0;
    bool parked = false;
    double at = 0;
};
struct Seen {
    uint16_t flags = 0, item = 0;
    uint8_t claim = 0, latch = 0;
    bool close = false;   // within kNear ("near" is a Windows macro)
};
struct State {
    std::vector<Ask> asks;
    std::vector<Seen> seen;
    double next = 0;
    bool could_take = true;
    double budget_at = 0;
    uint32_t budget_used = 0, budget_dropped = 0;
    uint64_t handed = 0;
};
State& st() {
    static State s;
    return s;
}

bool member_here() { return link::standing() == link::Standing::Member; }

uint64_t pool() {
    const uint64_t owner = guest::deref(base() + kPoolOwner);
    return owner ? owner + kPool : 0;
}
uint64_t entity(uint64_t p, uint32_t idx) { return p + kPoolItems + idx * kStride; }
// The pool's entities and its live table, checked once (the tick then reads them raw).
bool pool_ok(uint64_t p) { return p && guest::ok(p + kPoolItems, kCount * kStride) && guest::ok(p + kPoolLive, kCount * 8); }
bool live(uint64_t p, uint32_t idx) { return idx < kCount && guest::rd<uint64_t>(p + kPoolLive + idx * 8); }

// Requests this member has sent: q[0] of the Link Play request queue (pkp_journal_services_queue.cpp).
uint16_t sent_count() {
    const uint64_t world = guest::deref(base() + layout::kWorld);
    return world && guest::ok(world + layout::kWorldRequests, 2) ? guest::rd<uint16_t>(world + layout::kWorldRequests) : 0;
}

// A world item's item as 0x93f7c0 takes it: +0x90 when it is an item id, else its object (resolved by the game, 0x940480).
const char* item_text(uint64_t e, char* buf, size_t n) {
    const uint16_t item = guest::rd<uint16_t>(e + kItem), object = guest::rd<uint16_t>(e + kObject);
    if (static_cast<uint16_t>(item - 1) < kItemMax) std::snprintf(buf, n, "item %u", item);
    else if (static_cast<uint16_t>(object - 1) < kObjectMax) std::snprintf(buf, n, "object %u (item from its table row)", object);
    else std::snprintf(buf, n, "no item (item %u, object %u: 0x93f7c0 returns at once)", item, object);
    return buf;
}
const char* flags_text(uint16_t f, char* buf, size_t n) {
    std::snprintf(buf, n, "0x%04x%s%s%s%s%s", f, (f & kFallen) ? " fallen" : " not-fallen", (f & kInGrid) ? " in-touch-grid" : "",
                  (f & kTaken) ? " taken" : "", (f & kNoTouch) ? " no-touch" : "", (f & kReplicated) ? " replicated" : "");
    return buf;
}

// The flood-prone lines share kLinesPerSecond.
bool budget() {
    State& s = st();
    const double now = qpc::seconds();
    if (now - s.budget_at >= 1.0) {
        if (s.budget_dropped) NXLOG_I(kTag, "Co-op ground: %u more lines in one second not written", s.budget_dropped);
        s.budget_at = now;
        s.budget_used = s.budget_dropped = 0;
    }
    if (s.budget_used < kLinesPerSecond) {
        ++s.budget_used;
        return true;
    }
    ++s.budget_dropped;
    return false;
}

const char* role() { return link::is_authority() ? "host" : member_here() ? "member" : "solo"; }

bool position(::Ctx* c, uint64_t obj, uint64_t slot, float out[3]) {
    const uint64_t vt = guest::deref(obj);
    const uint64_t fn = vt ? guest::deref(vt + slot) : 0;
    const uint64_t p = fn ? guest::call(c, fn, obj) : 0;
    if (!guest::ok(p, 12)) return false;
    for (int i = 0; i < 3; ++i) out[i] = guest::rd<float>(p + 4 * i);
    return true;
}

void forget(State& s) {
    s.asks.assign(kCount, Ask{});
    s.seen.assign(kCount, Seen{});
}

// One fallen world item in reach: ask the host for it through the game's own take (0x93f7c0), or wait, or give up.
bool ask(::Ctx* c, State& s, uint32_t idx, uint64_t e, uint16_t flags, uint64_t player, float dist) {
    Ask& a = s.asks[idx];
    const uint16_t item = guest::rd<uint16_t>(e + kItem), object = guest::rd<uint16_t>(e + kObject);
    if (a.item != item || a.object != object || a.flags != flags) a = Ask{item, object, flags, 0, false, 0};
    if (a.parked) return false;
    const double now = qpc::seconds();
    if (a.at > 0 && now - a.at < kRetry) return false;
    char it[96], fl[96];
    if (a.tries >= kTries) {
        a.parked = true;
        NXLOG_I(kTag, "Co-op ground: world item #%u (%s, flags %s) not taken after %u asks; asked again once its state changes", idx,
                item_text(e, it, sizeof it), flags_text(flags, fl, sizeof fl), a.tries);
        return false;
    }
    guest::wr<uint8_t>(e + kLatch, 1);   // as the game's touch 0x93f348 sets it; 0x93f7c0 and the answer clear it
    const uint16_t before = sent_count();
    guest::call(c, base() + kWalkTake, e, player);
    const bool sent = sent_count() != before;
    const uint8_t latch = guest::rd<uint8_t>(e + kLatch);
    if (!sent) guest::wr<uint8_t>(e + kLatch, 0);   // nothing in flight: no answer will clear it
    if (sent) a.tries++;   // only a request the host can answer counts toward parking; a full bag waits kRetry and asks again
    a.at = now;
    NXLOG_I(kTag, "Co-op ground: asks the host for world item #%u (%s, flags %s, claim %u) at %.0f units, request %u of %u: %s", idx,
            item_text(e, it, sizeof it), flags_text(flags, fl, sizeof fl), guest::rd<uint8_t>(e + kClaim), dist, a.tries, kTries,
            sent ? "request 5 sent"
                 : latch ? "not sent (0x93f7c0 returned early: no item to take, or no drop manager)"
                         : "not sent (the bag is full, or the queue refused it)");
    return true;
}

// A near item's state, when it changes (or it comes near), for the logs.
void watch(State& s, uint32_t idx, uint64_t e, uint16_t flags, float dist, bool close) {
    Seen& w = s.seen[idx];
    const Seen now{flags, guest::rd<uint16_t>(e + kItem), guest::rd<uint8_t>(e + kClaim), guest::rd<uint8_t>(e + kLatch), close};
    if (w.close == now.close && (!close || (w.flags == now.flags && w.item == now.item && w.claim == now.claim && w.latch == now.latch)))
        return;
    if (!close) {
        w = now;
        return;
    }
    if (!budget()) return;   // not stored: said at the next scan with budget left
    w = now;
    char it[96], fl[96];
    NXLOG_I(kTag, "Co-op ground: near world item #%u: %s, flags %s, claim %u, latch %u, %.0f units away", idx, item_text(e, it, sizeof it),
            flags_text(flags, fl, sizeof fl), now.claim, now.latch, dist);
}

}  // namespace

void tick(::Ctx* c, bool in_game) {
    State& s = st();
    if (!c || !member_here()) {
        if (!s.asks.empty()) forget(s);
        return;
    }
    const double now = qpc::seconds();
    if (now < s.next) return;
    s.next = now + kScan;
    if (s.asks.empty()) forget(s);
    const uint64_t chara = local_player(), p = pool();
    if (!chara || !pool_ok(p) || !session::can_walk(in_game) || talk::talking()) return;
    if (guest::ok(chara + layout::kInputLock, 1) && (guest::rd<uint8_t>(chara + layout::kInputLock) & layout::kInputLockBit)) return;
    const uint64_t vt = guest::deref(chara);
    const bool can_take = vt && (guest::call(c, guest::deref(vt + kVtCanTake), chara) & 0xffffffffu) != 0;
    if (can_take != s.could_take) {
        s.could_take = can_take;
        NXLOG_I(kTag, "Co-op ground: the player %s take world items now (chara vt+0x1e0)", can_take ? "can" : "cannot");
    }
    const uint64_t player = can_take ? guest::call(c, guest::deref(vt + kVtPlayer), chara) : 0;
    float me[3];
    if (!player || !position(c, chara, kVtPosition, me)) return;
    uint32_t asked = 0;
    for (uint32_t idx = 0; idx < kCount; ++idx) {
        if (!live(p, idx)) {
            Ask& a = s.asks[idx];
            if (a.tries) NXLOG_I(kTag, "Co-op ground: world item #%u (item %u) is gone after %u asks", idx, a.item, a.tries);
            a = Ask{};
            s.seen[idx] = Seen{};
            continue;
        }
        const uint64_t e = entity(p, idx);
        const uint16_t flags = guest::rd<uint16_t>(e + kFlags);
        if (!(flags & kFallen)) {
            if (s.seen[idx].close) s.seen[idx] = Seen{};
            continue;
        }
        float at[3];
        if (!position(c, e, kVtPos, at)) continue;
        const float dx = at[0] - me[0], dy = at[1] - me[1], dz = at[2] - me[2];
        const float flat = std::sqrt(dx * dx + dz * dz);
        watch(s, idx, e, flags, flat, flat <= kNear);
        if ((flags & (kTaken | kNoTouch)) || flat > kReach || std::fabs(dy) > kReachUp) {
            Ask& a = s.asks[idx];
            if (a.tries && !(flags & kTaken)) a = Ask{};   // out of reach: asked afresh when the player comes back
            continue;
        }
        if (asked < kAsksPerScan && ask(c, s, idx, e, flags, player, flat)) ++asked;
    }
}

int on_touch(::Ctx* c) {
    if (!member_here() || static_cast<uint16_t>(c->x[2]) != kWalkKind) return 0;
    State& s = st();
    ++s.handed;
    if (s.handed <= 3 || s.handed % 100 == 0) {
        const uint64_t e = c->x[0];
        NXLOG_I(kTag, "Co-op ground: the game's walk-over of world item #%u (flags 0x%04x, latch %u) is off on a member: this part asks "
                      "for it (%llu so far)", guest::ok(e + kIndex, 4) ? guest::rd<uint32_t>(e + kIndex) : 0xffffffffu,
                guest::ok(e + kFlags, 2) ? guest::rd<uint16_t>(e + kFlags) : 0, guest::ok(e + kLatch, 1) ? guest::rd<uint8_t>(e + kLatch) : 0,
                static_cast<unsigned long long>(s.handed));
    }
    return 1;   // void 0x93f348: nothing to set
}

int on_host_apply(::Ctx* c) {
    const uint64_t rec = c->x[2];
    if (!link::in_session() || !guest::ok(rec + kRecIndex, kRecType + 2 - kRecIndex)) return 0;
    const uint32_t idx = guest::rd<uint32_t>(rec + kRecIndex), word = guest::rd<uint32_t>(rec + kRecItem), fl = guest::rd<uint32_t>(rec + kRecFlags);
    const uint16_t type = guest::rd<uint16_t>(rec + kRecType), item = word & 0x1fff;
    const int16_t count = guest::rd<int16_t>(rec + kRecCount);
    if (!(fl & kRecWorldItem)) {
        if (budget())
            NXLOG_I(kTag, "Co-op ground: host applies request %u of slot %u: object #%u, item %u x%d, flags 0x%x (a placed object's take)",
                    type, static_cast<uint8_t>(c->x[1]), idx, item, count, fl);
        return 0;
    }
    const uint64_t p = pool();
    const char* why = nullptr;
    char buf[128], fl_text[96] = "-";
    uint8_t claim = 0xff, latch = 0;
    if (!pool_ok(p) || !live(p, idx)) {
        why = "no such world item here (gone): refused, the member's latch is cleared by the answer";
    } else {
        const uint64_t e = entity(p, idx);
        const uint16_t f = guest::rd<uint16_t>(e + kFlags), have = guest::rd<uint16_t>(e + kItem), object = guest::rd<uint16_t>(e + kObject);
        claim = guest::rd<uint8_t>(e + kClaim);
        latch = guest::rd<uint8_t>(e + kLatch);
        flags_text(f, fl_text, sizeof fl_text);
        const bool walk = (fl & kRecWalk) && (type > 0x1f || !((kStrictTypes >> (type & 0x1f)) & 1));
        const bool by_id = static_cast<uint16_t>(have - 1) < kItemMax;
        if (walk && !by_id && static_cast<uint16_t>(object - 1) >= kObjectMax) why = "the host's item has no item id: refused";
        else if (by_id && have != item) {
            std::snprintf(buf, sizeof buf, "the host's item is %u, not %u: refused", have, item);
            why = buf;
        } else if ((fl & kRecClaim) && claim != 0xff) {
            std::snprintf(buf, sizeof buf, "claimed already (claim %u): refused", claim);
            why = buf;
        }
    }
    NXLOG_I(kTag, "Co-op ground: host applies request %u of slot %u for world item #%u: item %u x%d, flags 0x%x; host's item: flags %s, "
                  "claim %u, latch %u: %s", type, static_cast<uint8_t>(c->x[1]), idx, item, count, fl, fl_text, claim, latch,
            why ? why : "taken unless the slot's bag is full (0x5bc67c)");
    return 0;
}

int on_answer(::Ctx* c) {
    const uint64_t rec = c->x[1];
    if (!member_here() || !guest::ok(rec + kRecIndex, kRecType + 2 - kRecIndex)) return 0;
    const uint32_t idx = guest::rd<uint32_t>(rec + kRecIndex), fl = guest::rd<uint32_t>(rec + kRecFlags);
    const bool ok = c->x[2] & 1;
    NXLOG_I(kTag, "Co-op ground: the host's answer to request %u for %s #%u (item %u, flags 0x%x): %s", guest::rd<uint16_t>(rec + kRecType),
            (fl & kRecWorldItem) ? "world item" : "object", idx, guest::rd<uint32_t>(rec + kRecItem) & 0x1fff, fl,
            ok ? "taken, the item goes into the bag" : "refused, the item's taken bit and latch are cleared");
    State& s = st();
    if (!ok && (fl & kRecWorldItem) && idx < s.asks.size()) s.asks[idx].at = qpc::seconds();   // the retry waits from the refusal
    return 0;
}

int on_state(::Ctx* c) {
    if (!link::in_session() || !budget()) return 0;
    const uint32_t idx = static_cast<uint32_t>(c->x[1]);
    const uint8_t mask = guest::ok(c->x[3], 1) ? guest::rd<uint8_t>(c->x[3]) : 0;
    const uint64_t p = c->x[0];
    char fl[96] = "-";
    const bool here = pool_ok(p) && live(p, idx);
    if (here) flags_text(guest::rd<uint16_t>(entity(p, idx) + kFlags), fl, sizeof fl);
    NXLOG_I(kTag, "Co-op ground: %s applies world item #%u's update (mask 0x%x:%s%s); before: %s", role(), idx, mask,
            (mask & 1) ? " create" : "", (mask & 2) ? " state" : "", here ? fl : "no item in that slot");
    return 0;
}

int on_fall(::Ctx* c) {
    if (!link::in_session() || !budget()) return 0;
    const uint64_t e = c->x[0];
    if (!guest::ok(e, kStride)) return 0;
    char it[96], fl[96];
    NXLOG_I(kTag, "Co-op ground: %s: world item #%u %s (%s, flags %s) from main+0x%llx", role(), guest::rd<uint32_t>(e + kIndex),
            (c->x[1] & 1) ? "falls to the ground" : "is set back (not fallen)", item_text(e, it, sizeof it),
            flags_text(guest::rd<uint16_t>(e + kFlags), fl, sizeof fl), static_cast<unsigned long long>(c->x[30] - base()));
    return 0;
}

int on_create(::Ctx* c) {
    if (!link::in_session() || !budget()) return 0;
    const uint64_t desc = c->x[1];
    NXLOG_I(kTag, "Co-op ground: %s creates a world item (descriptor u16 %u) from main+0x%llx", role(),
            guest::ok(desc, 2) ? guest::rd<uint16_t>(desc) : 0, static_cast<unsigned long long>(c->x[30] - base()));
    return 0;
}

int on_crop_drop(::Ctx* c) {
    if (!link::in_session()) return 0;
    const uint64_t plant = c->x[0];
    if (!guest::ok(plant + 0x24, 0x24)) return 0;
    NXLOG_I(kTag, "Co-op ground: %s: crop plant %d drops its fruits (world items %d, %d, %d)%s, from main+0x%llx", role(),
            guest::rd<int32_t>(plant + 0x44), guest::rd<int32_t>(plant + 0x24), guest::rd<int32_t>(plant + 0x28), guest::rd<int32_t>(plant + 0x2c),
            member_here() ? "; a member unlinks them only, the host's fall reaches it as an update" : "",
            static_cast<unsigned long long>(c->x[30] - base()));
    return 0;
}

int on_drop_spawn(::Ctx* c) {
    if (!link::in_session() || !budget()) return 0;
    NXLOG_I(kTag, "Co-op ground: %s spawns a drop manager item (w1 0x%x, w2 0x%x, w3 0x%x, w6 0x%x) from main+0x%llx", role(),
            static_cast<uint32_t>(c->x[1]), static_cast<uint32_t>(c->x[2]), static_cast<uint32_t>(c->x[3]), static_cast<uint32_t>(c->x[6]),
            static_cast<unsigned long long>(c->x[30] - base()));
    return 0;
}

void reset() { st() = State{}; }

}  // namespace nxrt::games::pkp::coop::ground
