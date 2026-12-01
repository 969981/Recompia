// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: seamless co-op intents' kinds (pkp_coop_intents_internal.h): what each kind is (its area and moment, whether it is a
// notice), who applies it, and rule 3's "a newer one replaces it". The queues are pkp_coop_intents.cpp.
#include "core/pkp_coop_intents_internal.h"

namespace nxrt::games::pkp::coop::intents {

namespace {

constexpr Row kRows[] = {
    {Kind::Talked, "talked to", true, Moment::Scheduler, true, true, actor::Why::Notice, &feed::valid_intent, &feed::apply_intent,
     nullptr},
    {Kind::Ended, "event ended", true, Moment::Scheduler, true, true, actor::Why::Notice, &feed::valid_intent, &feed::apply_intent,
     nullptr},
    {Kind::Used, "object used", true, Moment::Scheduler, true, true, actor::Why::Notice, &feed::valid_intent, &feed::apply_intent,
     nullptr},
    {Kind::Fed, "fed", true, Moment::Scheduler, false, true, actor::Why::Notice, &feed::valid_intent, &feed::apply_intent, nullptr},
    {Kind::Newcomer, "first talk", true, Moment::World, false, true, actor::Why::Talk, &newcomer::valid_intent, &newcomer::apply_intent,
     nullptr},
    {Kind::QuestAsk, "quest ask", false, Moment::Any, false, false, actor::Why::QuestAsk, &quests::valid_intent, &quests::apply_intent,
     nullptr},
    // Not by area: the close it waits for runs wherever the authority is, and its creature's world part waits in requests.
    {Kind::Outcome, "request outcome", false, Moment::World, false, false, actor::Why::Outcome, &outcomes::valid_intent,
     &outcomes::apply_intent, &outcomes::receive_intent},
    // By area: its creature's actor handle is the world's where the gain was made (rule 4 then waits for the creature).
    {Kind::FriendGain, "friendship gain", true, Moment::Any, false, false, actor::Why::Shared, &friendship::valid_intent,
     &friendship::apply_intent, nullptr},
    {Kind::FriendFlag, "friendship flag", false, Moment::Any, false, false, actor::Why::Shared, &friendship::valid_intent,
     &friendship::apply_intent, nullptr},
    {Kind::TalkArmed, "talk record armed", false, Moment::Any, false, false, actor::Why::Shared, &talkrec::valid_intent,
     &talkrec::apply_intent, nullptr},
};

}  // namespace

const Row* row_of(Kind kind) {
    for (const Row& r : kRows)
        if (r.kind == kind) return &r;
    return nullptr;
}

const char* name_of(Kind kind) {
    const Row* r = row_of(kind);
    return r ? r->name : "?";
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

}  // namespace nxrt::games::pkp::coop::intents
