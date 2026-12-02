// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: seamless co-op's story orders (pkp_coop_internal.h): what a member's own content record orders a character to do (walk
// to a point, be placed, pose, join or leave) is made on the authority. RE: modding-docs coop-v2/ESCORT-WALK-RE.md.
//
// The contents actions that order a character (the 0x12f690 interpreter's cases below; each handler takes x0 = the action's words,
// id first, and its result is not read) end in the NPC command sink 0x29205c: it writes the order into the AIState record of this
// process (layout::kAiState, STGDAT) and sends nothing. The AI state tick 0x31bc10 that reads it (likely the one that carries the
// order out) returns at once on a visitor and, online, for an actor that is not IsMine: in a session only the authority moves the
// world's characters (both players saw the creature stand still). Most of these
// actions first release the character from its leader (0x2a1f44, 0x2a1dc0), then place or walk it (0x291fcc, 0x29205c).
// Since slice R14 a record runs on one process only (pkp_coop_claims.h): a member's granted record runs on the member, and the
// authority's copy of it is spent, not run. Such an order then lands in the member's AIState alone and no process carries it out:
// the creature says "follow me" (the same record's story talk) and stands still, and the story waits on it reaching its point (cond
// 0xd52) for ever. The game's design (the order is local, the AI runs where the actor is owned) is right for one process and fights
// "a member runs its own records", so the order is not run on the member at all and the authority runs the same action:
//   - a member, in a session: an order action of a record of its own claims that runs here (claims::member_running) is not run here
//     (the entry hook returns 1: no local release, leave or AIState write either); its words go to the authority as an intent
//     (intents::Kind::StoryOrder, sent once this player's talk has ended: the talked-to creature is held by that talk). Any other
//     run of these actions on a member (a per-player record, which every process runs and the authority's own copy too; records let
//     go with no co-op channel; the actions outside a record) runs as the game's own, with a line.
//   - the authority, at a safe moment in the member's area, in the member's actor scope (pkp_coop_actor.h: the escorts' release
//     rules see the member's record): the same handler with the same words, as the authority's own run of the record would have
//     called it. The character's AIState order before and after is logged; for the actions whose word +4 is read as the data id, a
//     character not in this stage waits (rule 3 of the intents: retired 30 s after the authority's area entry).
// The follow attach actions 0xdac / 0xdf2 are not here: their attach is the escorts' (pkp_coop_follow.cpp, 0x2a1ed4 and the member's
// StoryFollow ask).
// Lines (tag "Co-op orders:"): the member's "sent to the authority" / "runs here" per action, the authority's "applied" with the
// order before and after, and its waits and refusals.
#include "core/pkp_coop_actor.h"
#include "core/pkp_coop_claims.h"
#include "core/pkp_coop_internal.h"
#include "core/pkp_guest.h"
#include "core/pkp_layout.h"

#include <cstdio>
#include <string>

#include "nxrt/log.h"

namespace nxrt::games::pkp::coop::orders {

namespace {

constexpr const char* kTag = "pkp";
constexpr uint64_t kFirstOf = 0x28cc60;      // (player manager, data id) -> the first live resident of that data id, or 0
constexpr uint64_t kActorId = 0x27fe;        // resident actor + : u16 its actor id
constexpr uint64_t kAiSlotOf = 0x291fcc;     // (&u16 actor id) -> the actor's AI command slot (its part + 0x2830), else main+kNoSlot
constexpr uint64_t kNoSlot = 0x3568a50;      // main + : 0x291fcc's stand-in slot (no actor, or no AI part)
constexpr uint64_t kSlotChara = 0xc;         // AI command slot + : u32 the chara (the AIState index; 0x29205c / 0x336214)
constexpr uint32_t kDataIdMax = 0x3ff;       // the actions' own bound on the character's data id (0x11a544: 1..0x3ff)

// An order action: its id, its handler (the interpreter's case), its size in bytes (the interpreter's step), what it orders, and
// whether word +4 is read as the character's data id (0x12cb40 -> 0x11a544 -> 0x117d44 -> 0x28cc60, 0x12cdc4 -> 0x117d44, 0x12cfb0
// -> 0x28cc60; the others pass word +4 on first, likely the same id). Ids, handlers and sizes: the case table of 0x12f690 (lift);
// every one reaches 0x29205c (lift call graph).
struct Action {
    uint32_t id;
    uint64_t handler;
    uint32_t bytes;
    const char* what;
    bool id_checked;
};
constexpr Action kActions[] = {
    {0x4b1, 0x12b29c, 20, "walk to a block point (0x137320)", false},
    {0xdb4, 0x12c98c, 28, "place or move (0x11690c)", false},
    {0xdb7, 0x12caf4, 28, "move (0x117ff4)", false},
    {0xdc3, 0x12cb40, 24, "walk to or place at a block point (0x11a544)", true},
    {0xdc4, 0x12cb70, 16, "move (0x117f24)", false},
    {0xdc6, 0x12cba0, 12, "pose (0x117c28)", false},
    {0xdca, 0x12cd54, 32, "walk (0x123f5c)", false},
    {0xdcd, 0x12cd88, 28, "walk (0x124320)", false},
    {0xdd0, 0x12cdc4, 28, "walk to a position (0x117d44)", true},
    {0xdd4, 0x12ce90, 12, "place or move (0x11690c)", false},
    {0xded, 0x12cfb0, 8, "AI order (0x29205c)", true},
    {0xdf4, 0x12d09c, 16, "join or leave (0x34a724)", false},
    {0xdf6, 0x12d558, 16, "order (0x12d598)", false},
    {0xe02, 0x12d6dc, 32, "reset (0x123a58)", false},
};

const Action* by_handler(uint64_t handler) {
    for (const Action& a : kActions)
        if (a.handler == handler) return &a;
    return nullptr;
}

const Action* by_id(uint32_t id) {
    for (const Action& a : kActions)
        if (a.id == id) return &a;
    return nullptr;
}

std::string words_text(const uint32_t* w, size_t n) {
    std::string s;
    for (size_t i = 0; i < n; ++i) {
        char b[16];
        std::snprintf(b, sizeof b, i ? " %x" : "%x", w[i]);
        s += b;
    }
    return s;
}

struct Order {
    bool have = false;
    uint32_t chara = 0;
    uint8_t kind = 0, priority = 0;
};

// The character's AIState order here (have: the character is here and has an AI part).
Order order_of(::Ctx* c, uint64_t actor) {
    Order o;
    if (!actor || !guest::ok(actor + kActorId, 2)) return o;
    const uint64_t sp = guest::scratch(c);
    guest::wr<uint16_t>(sp + 0x10, guest::rd<uint16_t>(actor + kActorId));
    const uint64_t slot = guest::call(c, base() + kAiSlotOf, sp + 0x10, 0, 0, 0, 0, sp);
    if (!slot || slot == base() + kNoSlot || !guest::ok(slot + kSlotChara, 4)) return o;
    o.chara = guest::rd<uint32_t>(slot + kSlotChara);
    if (o.chara >= layout::kCharaCount) return o;
    const uint64_t root = guest::deref(base() + layout::kCharaStatusRoot);
    const uint64_t rec = root ? root + layout::kAiState + uint64_t{o.chara} * layout::kAiStateSize : 0;
    if (!rec || !guest::ok(rec, layout::kAiStatePriority + 1)) return o;
    o.kind = guest::rd<uint8_t>(rec + layout::kAiStateOrder);
    o.priority = guest::rd<uint8_t>(rec + layout::kAiStatePriority);
    o.have = true;
    return o;
}

}  // namespace

int on_action(::Ctx* c, uint64_t site) {
    if (!link::in_session() || link::is_authority()) return 0;   // single player and the authority: the game's own
    const Action* a = by_handler(site);
    if (!a) return 0;
    const uint64_t at = c->x[0];
    const size_t n = a->bytes / 4;
    uint32_t w[intents::kIntentWordsMax] = {};
    if (n > intents::kIntentWordsMax || !guest::ok(at, a->bytes) || !guest::read(at, w, a->bytes)) return 0;
    if (w[0] != a->id) {
        NXLOG_W(kTag, "Co-op orders: action at main+0x%llx has id 0x%x, not 0x%x: runs here as the game's own",
                static_cast<unsigned long long>(site), w[0], a->id);
        return 0;
    }
    actor::Record r;
    const bool in_record = actor::running(&r);
    uint64_t key = 0;
    bool granted = false;
    if (!claims::member_running(actor::running_record(), &key, &granted)) {
        if (in_record)
            NXLOG_I(kTag, "Co-op orders: action 0x%x (%s) of character %u [%s] runs here: its record %u/%u is not one of this member's "
                    "claims (a per-player record, which the authority runs too, or one let go with no co-op channel)", a->id, a->what,
                    w[1], words_text(w, n).c_str(), r.content, r.id);
        else
            NXLOG_I(kTag, "Co-op orders: action 0x%x (%s) of character %u [%s] runs here: outside a content record (none named this "
                    "frame)", a->id, a->what, w[1], words_text(w, n).c_str());
        return 0;
    }
    const uint32_t ia = a->id | (w[1] & 0xffffu) << 16;
    const uint32_t ib = r.content | (r.id & 0xffffu) << 16;
    const uint32_t seq = intents::add_words(intents::Kind::StoryOrder, stage_here(), ia, ib, w, n);
    if (!seq) {
        NXLOG_W(kTag, "Co-op orders: record %s action 0x%x (%s) of character %u [%s]: no intent could be made (not a member now): runs "
                "here (no process may carry it out)", claims::record_name(key).c_str(), a->id, a->what, w[1],
                words_text(w, n).c_str());
        return 0;
    }
    NXLOG_I(kTag, "Co-op orders: record %s (%s) action 0x%x (%s) of character %u [%s]: not run here (a character's AI runs on the "
            "authority alone, and its copy of this record is spent): intent seq %u for the authority", claims::record_name(key).c_str(),
            granted ? "granted" : "run here with no answer", a->id, a->what, w[1], words_text(w, n).c_str(), seq);
    return 1;   // the action's handler does not run here; 0x12f690 goes on with the next action
}

bool valid_intent(const intents::Intent& it) {
    if (it.nwords == 0) return false;
    const Action* a = by_id(it.words[0]);
    return a && it.nwords == a->bytes / 4 && (it.a & 0xffffu) == a->id && (it.a >> 16) == (it.words[1] & 0xffffu);
}

intents::Result apply_intent(::Ctx* c, const intents::Intent& it, bool) {
    const Action* a = by_id(it.words[0]);
    if (!a) return {intents::Verdict::Refused, 0, "not an order action"};
    const uint32_t data = it.words[1];
    const std::string words = words_text(it.words, it.nwords);
    uint64_t actor = 0;
    if (data >= 1 && data <= kDataIdMax) {
        const uint64_t pm = guest::rd<uint64_t>(base() + layout::kPlayerManager);
        actor = pm ? guest::call(c, base() + kFirstOf, pm, data) : 0;
        // Only where word +4 is read as the data id (a->id_checked) does a missing character wait (the queue's own line says so,
        // each try); for the others the handler runs, as the authority's own run of the record would.
        if (!actor && a->id_checked) return {intents::Verdict::NoTarget, 0, "the character is not in this stage here"};
    }
    const Order before = order_of(c, actor);
    const uint64_t sp = guest::scratch(c, 0x200);
    const uint64_t buf = sp + 0x10;
    for (uint8_t i = 0; i < it.nwords; ++i) guest::wr<uint32_t>(buf + uint64_t{i} * 4, it.words[i]);
    const uint64_t result = guest::call(c, base() + a->handler, buf, 0, 0, 0, 0, sp);
    const Order after = order_of(c, actor);
    NXLOG_I(kTag, "Co-op orders: n%u's order 0x%x (%s) of character %u [%s] (content %u record %u) made here (returned %llu): "
            "chara %u AIState order %u (priority %u) -> %u (priority %u)%s", it.origin, a->id, a->what, data, words.c_str(),
            it.b & 0xffffu, it.b >> 16, static_cast<unsigned long long>(result & 0xff), after.have ? after.chara : before.chara,
            before.kind, before.priority, after.kind, after.priority,
            !before.have || !after.have ? " (no AI part read)"
            : before.kind == after.kind && before.priority == after.priority ? " (unchanged: the same order again, or a higher priority holds)"
                                                                            : "");
    return {intents::Verdict::Applied, 0, "made here through the same action"};
}

}  // namespace nxrt::games::pkp::coop::orders
