// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: seamless co-op, a content scene on the member who caused it (pkp_coop_internal.h). RE: modding-docs
// coop-v2/sync-overhaul (PLAN.md section 6 slice 4c, RE-Q3-Q4-Q6-scenes.md Q6 and its Verification, IMPL-4c-routed.md).
//
// A content record's "play scene" command 2000 is 0x12b544(cmd): scene u16 at cmd +4 (1..2999), its event the scene table's row
// +0x1a; it calls 0x2e6ce0(slot 0, scene, &local player id, -1, .., flag 1), which queues the event on this process's slot 0
// (0x45d5a0), and returns nothing. Its only caller, the interpreter case 0x12fa1c, steps to cmd +8 at once (return 0x12fa20). So a
// record waits only on that queue call, never on the scene's end: what waits on the end is another record, fed by the kind-2
// "event ended" notice that the runner's end state 4 (0x47e140) posts on the process that played the scene.
// On the authority, the records that run for a member (pkp_coop_actor.h: queued inside a member's intent apply, chained from such a
// record, or polled and credited by the ledger, such as a record that reads a request the authority closed for a member's hand-in;
// actor::member_now names the member) would play their scenes on the host's screen, for a player who did nothing there.
// So at 0x12b544 (entry; the member's own copy of the record never runs, its matcher is held: pkp_coop_memberhold.cpp), for an
// unplayed scene of such a record:
//   - a scene of kRouted goes to that member (SceneRoute) and the command does not run here. The member asks for it with the
//     contents scenes' retry (contents::ask_scene: the retry at a safe moment and the character take of a refused scene), so it
//     plays on the member's own runner (0x2e6ce0 -> 0x45d5a0; the setup 0x476100 takes the characters on the claims' answer, pkp_coop_charown.h). Its end
//     reaches the authority as the member's kind-2 intent (pkp_coop_feed.cpp) and its played bit with the event history.
//   - any other scene stays here, with the contents scenes' retry, and the member gets a line in its message log (SceneElsewhere).
// The limit (Q6): on the member the scene's script runs as a visitor, and a command whose visitor branch leaves out a host-only
// step loses it there (0x4e: a building's completion becomes the member's SyncGimmickParam state 0xc, whose apply on the authority
// raises no kind-23 notice; pkp_coop_builddone.cpp posts it). So kRouted holds only the scenes judged from their scripts (LINKDATA
// #12074 + the event table #1164 row byte +0x21; IMPL-4c-routed.md has the tool and the rule): an unplayed content scene a notice
// record asks for (talked to, event ended, object used), or a polled record that reads a unique request (0x9c4: the reward's
// follow-up, 1893 and 1895 of content 688, WATERFALL-MOVE-RE.md), whose script has no command that reaches the online state (IsOnline
// 0x207b0, IsHost 0xa40bc, the send to the host 0x2cb584, within two calls), none whose handler itself tests the visitor bit 0x376c4
// or those (but 0x4 and 0xb, read: their tests pick the actor or its motion), no item or drop, home or building (0x4e relayed),
// text input or sub-command. Left out besides: the area gates' refusal and
// hint scenes (pkp_coop_travel.cpp asks the group from the authority's copy) and the scenes of the contents scenes' lost-scene
// rows (their rescue looks at the authority's own retry).
// Not routed either: a scene the authority's own retry asks for already (its record ran here before and the queue refused it), and
// a scene routed to a member already (a mode-1 record of another member's notice) or owed (below): one screen plays it, never two.
// The member asks with Ask::Routed: its first try at the next safe moment, given up after a few starts that did not get past their
// start (an actor not in its world aborts the start every time: scene 1335 asked 45 times on a member, RE-NS-nonsync.md (e)). It
// answers each route once (SceneRouteEnd): "it plays" (its runner is past the event's start, or its played bit is set) ends the
// route; "played here before", "in another stage" and "not played" (its retry gave it up, or a stage change dropped it) hand the
// scene back: the authority asks for it with its own retry, at once when it is in the route's stage, else it is owed until the
// authority is back in that stage (the record is spent and saved as done, so nothing else would ask for it again).
// Every route is a claim (pkp_coop_lease.h, kind "route", census C-43): its member beats it while its retry still asks for the
// scene; no beat for 6 s (a lost SceneRoute, a hung or deaf member), the member left, or kRouteUnknowns looks (~1 min) with no end:
// given up and handed back the same way, with the lease's line. A route whose played bit came here without its end ends as played.
// Every owed scene is a claim too (kind "owed", local, census C-44): looked at every kOwedTtl, given up once it was played here,
// ended with the session (a quit loses it, as the lease's session line says). Routes and owed scenes are kMax each; one more stays
// here with a refusal line (route.full, route.owed_full).
#include "core/pkp_coop_actor.h"
#include "core/pkp_coop_internal.h"
#include "core/pkp_coop_lease.h"
#include "core/pkp_coop_refuse.h"
#include "core/pkp_guest.h"
#include "core/pkp_journal.h"
#include "core/pkp_layout.h"
#include "core/pkp_strings.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <vector>

#include "nxrt/qpc.h"

namespace nxrt::games::pkp::coop::sceneroute {

namespace {

constexpr size_t kMax = 64;                  // routes waiting for their end, owed scenes, a member's asked routes (was 16, C-43)
constexpr double kTellGap = 30.0;            // a member is told of the same scene staying on the authority at most this often
constexpr size_t kToldMax = 16;
constexpr double kRouteTtl = 6.0;            // a beaten claim: three of the member's 2 s beats (the channel's own receive timeout)
constexpr uint8_t kRouteUnknowns = 10;       // looks with beats but no end before the route is given up anyway (~1 min)
constexpr double kOwedTtl = 30.0;

constexpr refuse::Reason kRoutesFull{"route.full", journal::Area::Event, 10.0};
constexpr refuse::Reason kOwedFull{"route.owed_full", journal::Area::Event, 10.0};

// The routed scenes (the header's rule, applied to every content file by the script in IMPL-4c-routed.md).
constexpr uint16_t kRouted[] = {
    12, 13, 16, 33, 38, 79, 80, 81, 92, 97, 107, 108, 110, 123, 124, 126, 132, 149, 155, 162, 163, 165, 168, 241, 242, 246, 247,
    272, 500, 503, 522, 603, 608, 613, 614, 684, 743, 772, 834, 840, 846, 869, 911, 918, 1148, 1149, 1163, 1168, 1184, 1194, 1328,
    1329, 1759, 1760, 1763, 1765, 1766, 1767, 1769, 1771, 1773, 1780, 1794, 1809, 1826, 1827, 1867, 1868, 1875, 1893, 1895, 1972,
    2095, 2218, 2227, 2255, 2256, 2304, 2321, 2365,
};
static_assert(std::is_sorted(std::begin(kRouted), std::end(kRouted)), "kRouted is searched by halves");

// The authority: a scene sent to a member, until its end (claim: its route lease), or owed back here (claim: its owed lease).
struct Out {
    uint16_t scene;
    uint8_t node, stage;
    double at;
    lease::Id claim = 0;
};

// A member: a scene the authority sent here, until it plays or is given up.
struct In {
    uint16_t scene, event;
    uint8_t stage;
    double at;
};

struct Told {
    uint16_t scene;
    uint8_t node;
    double at;
};

// The authority: the last scene its own record asked for, logged (the same scene again within kTellGap is counted, not logged).
struct Own {
    uint16_t scene = 0;
    double at = 0;
    uint32_t unlogged = 0;
};

// The authority: a route the lease gave up, handed back at the next tick (the give-up has no game context).
struct Back {
    Out out;
    std::string why;
};

struct State {
    std::vector<Out> out;
    std::vector<Out> owed;    // the authority: a route handed back while it was in another stage, asked for when it is back there
    std::vector<Back> back;
    std::vector<In> in;
    std::vector<Told> told;   // the authority: SceneElsewhere sent lately, per member
    Own own;
};
State& st() {
    static State s;
    return s;
}

lease::Live check_route(uint64_t key, int owner);
void give_up_route(uint64_t key, int owner, const char* why);
lease::Live check_owed(uint64_t key, int owner);
void give_up_owed(uint64_t key, int owner, const char* why);
// A route: beaten by its member while its retry asks for the scene; no real state here says more (Unknown) until its end or its
// played bit comes. The give-up only queues the hand back (no save write: trip_safe).
constexpr lease::Kind kRoute{lease::KindId::Route, "route", kRouteTtl, true, &check_route, &give_up_route, kRouteUnknowns, true};
// An owed scene: live while unplayed here; ended when asked here or at the session's end.
constexpr lease::Kind kOwed{lease::KindId::Owed, "owed", kOwedTtl, false, &check_owed, &give_up_owed, 0, true};

bool routed(uint16_t scene) { return std::binary_search(std::begin(kRouted), std::end(kRouted), scene); }

const char* end_name(End e) {
    switch (e) {
    case End::Plays: return "it plays there";
    case End::PlayedBefore: return "played there before";
    case End::OtherStage: return "that member is in another stage";
    case End::NotPlayed: return "not played there (its starts did not get past their start, or the stage changed)";
    }
    return "?";
}

std::vector<Out>::iterator find_out(uint16_t scene, int node) {
    std::vector<Out>& v = st().out;
    return std::find_if(v.begin(), v.end(), [&](const Out& o) { return o.scene == scene && (node < 0 || o.node == node); });
}

lease::Live check_route(uint64_t key, int owner) {
    const uint16_t scene = static_cast<uint16_t>(key);
    if (!contents::scene_played(scene)) return lease::Live::Unknown;
    State& s = st();
    const auto it = find_out(scene, owner);   // played (the event history brought its bit) with no end: the end was lost
    if (it != s.out.end()) {
        journal::Rec(journal::Area::Event, "routed scene end")
            .in("scene=%u node=%u stage=%u after %.0f s", it->scene, it->node, it->stage, qpc::seconds() - it->at)
            .out("its played bit came with no SceneRouteEnd: played there");
        lease::end(it->claim, "played (its played bit came)");
        s.out.erase(it);
    }
    return lease::Live::Yes;   // ended above: the lease finds no claim any more
}

void give_up_route(uint64_t key, int owner, const char* why) {
    State& s = st();
    const auto it = find_out(static_cast<uint16_t>(key), owner);
    if (it == s.out.end()) return;
    Out o = *it;
    s.out.erase(it);
    o.claim = 0;
    s.back.push_back(Back{o, journal::fmt("route given up: %s", why)});
}

lease::Live check_owed(uint64_t key, int) {
    return contents::scene_played(static_cast<uint16_t>(key)) ? lease::Live::No : lease::Live::Yes;
}

void give_up_owed(uint64_t key, int, const char* why) {
    State& s = st();
    const uint16_t scene = static_cast<uint16_t>(key);
    for (size_t i = 0; i < s.owed.size(); ++i)
        if (s.owed[i].scene == scene) {
            journal::Rec(journal::Area::Event, "routed scene owed")
                .in("scene=%u node=%u stage=%u after %.0f s", scene, s.owed[i].node, s.owed[i].stage, qpc::seconds() - s.owed[i].at)
                .out("no longer owed: %s (played here already: nothing to ask)", why);
            s.owed.erase(s.owed.begin() + static_cast<std::ptrdiff_t>(i));
            return;
        }
}

void send_end(uint16_t scene, End e) {
    link::to_authority(wire::Type::SceneRouteEnd, wire::Writer(link::self()).u16(scene).u8(static_cast<uint8_t>(e)).take());
}

void ask_here(::Ctx* c, const Out& o) {
    contents::ask_scene(c, o.scene, "came back from the member it was routed to; it plays here");
}

// The authority: a route that did not play on its member comes back to the authority's own retry (unplayed; in the route's stage
// now, else owed until it is).
void hand_back(::Ctx* c, Out o, const char* why) {
    State& s = st();
    journal::Rec rec(journal::Area::Event, "routed scene end");
    rec.in("scene=%u node=%u stage=%u here=%u after %.0f s: %s", o.scene, o.node, o.stage, stage_here(), qpc::seconds() - o.at, why);
    if (contents::scene_played(o.scene)) {
        rec.out("played here already: nothing to ask");
        return;
    }
    if (c && stage_here() == o.stage) {
        ask_here(c, o);
        rec.out("asked for here with the contents scenes' retry").expect("it plays on the authority");
        return;
    }
    for (const Out& w : s.owed)
        if (w.scene == o.scene) {
            rec.out("owed here already");
            return;
        }
    if (s.owed.size() >= kMax) {
        rec.out("not asked here: %zu scenes are owed already", s.owed.size()).expect("lost until a record asks for it again");
        refuse::say(kOwedFull, o.node, "scene %u (stage %u): %zu scenes are owed already; lost until a record asks for it again",
                    o.scene, o.stage, s.owed.size());
        return;
    }
    o.claim = lease::take(kOwed, o.scene, link::self());
    s.owed.push_back(o);
    rec.out("owed: the authority is not in that stage now").expect("asked for here when the authority is back in stage %u", o.stage);
}

// The authority, an unplayed scene that stays: its member is told once in a while (true: told now).
bool tell_elsewhere(int node, uint16_t scene) {
    State& s = st();
    const double now = qpc::seconds();
    s.told.erase(std::remove_if(s.told.begin(), s.told.end(), [now](const Told& t) { return now - t.at >= kTellGap; }), s.told.end());
    for (const Told& t : s.told)
        if (t.scene == scene && t.node == node) return false;
    if (!link::to_node(node, wire::Type::SceneElsewhere, wire::Writer(link::self()).u16(scene).take())) return false;
    if (s.told.size() >= kToldMax) s.told.erase(s.told.begin());
    s.told.push_back(Told{scene, static_cast<uint8_t>(node), now});
    return true;
}

// The authority: its routes and owed scenes whose claim ended without this part (the session's end) are dropped.
void prune(State& s) {
    std::erase_if(s.out, [](const Out& o) { return lease::find(kRoute, o.scene) != o.claim; });
    std::erase_if(s.owed, [](const Out& o) { return lease::find(kOwed, o.scene) != o.claim; });
}

void authority_tick(::Ctx* c) {
    State& s = st();
    prune(s);
    std::vector<Back> back = std::move(s.back);
    s.back.clear();
    for (const Back& b : back) hand_back(c, b.out, b.why.c_str());
    for (size_t i = 0; i < s.owed.size();) {   // an owed scene is asked for once the authority is back in its stage
        const Out o = s.owed[i];
        const bool played = contents::scene_played(o.scene);
        if (!played && stage_here() != o.stage) {
            ++i;
            continue;
        }
        s.owed.erase(s.owed.begin() + static_cast<std::ptrdiff_t>(i));
        lease::end(o.claim, played ? "played here already" : "back in its stage: asked for here");
        journal::Rec rec(journal::Area::Event, "routed scene owed");
        rec.in("scene=%u node=%u stage=%u after %.0f s", o.scene, o.node, o.stage, qpc::seconds() - o.at);
        if (played) {
            rec.out("played here already: nothing to ask");
            continue;
        }
        ask_here(c, o);
        rec.out("back in its stage: asked for here with the contents scenes' retry").expect("it plays on the authority");
    }
}

}  // namespace

int on_play_scene(::Ctx* c) {
    if (!link::in_session() || !link::is_authority() || c->x[30] != base() + layout::kPlaySceneFromRecord)
        return 0;   // not a record's run
    if (!c->x[0] || !guest::ok(c->x[0] + layout::kPlaySceneCmdScene, 2)) return 0;
    const uint16_t scene = guest::rd<uint16_t>(c->x[0] + layout::kPlaySceneCmdScene);
    if (static_cast<uint32_t>(scene - 1) >= layout::kPlaySceneMax || contents::scene_played(scene))
        return 0;   // the game's own way
    actor::Record run;
    actor::running(&run);
    actor::Cause cause;
    State& s = st();
    if (!actor::member_now(&cause)) {   // the authority's own record
        const double now = qpc::seconds();
        if (s.own.scene == scene && now - s.own.at < kTellGap) {
            ++s.own.unlogged;
            return 0;
        }
        journal::Rec(journal::Area::Event, "content scene")
            .in("scene=%u event=%u content=%u record=%u stage=%u", scene, contents::event_of(c, scene), run.content, run.id, stage_here())
            .out("plays here: the authority's own record (no member caused it)")
            .note("%u more asks of it unlogged", s.own.scene == scene ? s.own.unlogged : 0u);
        s.own = Own{scene, now, 0};
        return 0;
    }
    prune(s);
    const uint8_t node = static_cast<uint8_t>(cause.node), stage = stage_here();
    journal::Rec rec(journal::Area::Event, "routed scene");
    rec.in("scene=%u event=%u content=%u record=%u for %s stage=%u", scene, contents::event_of(c, scene), run.content, run.id,
           actor::name(cause).c_str(), stage);
    for (const Out& o : s.out)
        if (o.scene == scene) {
            rec.out("routed to n%u already; not queued here", o.node).expect("it plays on n%u", o.node);
            return 1;
        }
    bool owed = false;
    for (const Out& w : s.owed) owed = owed || w.scene == scene;
    const char* stays = !routed(scene)           ? "not a routed scene (its script is not judged for a member)"
                        : contents::asking(scene) ? "the authority's own retry asks for it already"
                        : owed                    ? "it is owed to the authority already"
                                                  : nullptr;
    if (stays) {
        const bool told = tell_elsewhere(node, scene);
        rec.out("stays here: %s", stays).expect("it plays here; n%u %s", node, told ? "is told" : "was told lately");
        return 0;
    }
    if (s.out.size() >= kMax) {
        rec.out("stays here: %zu routes wait for their end", s.out.size()).expect("it plays here");
        refuse::say(kRoutesFull, node, "scene %u for %s: %zu routes wait for their end; it plays here", scene,
                    actor::name(cause).c_str(), s.out.size());
        return 0;
    }
    if (!link::to_node(node, wire::Type::SceneRoute, wire::Writer(link::self()).u16(scene).u8(stage).take())) {
        rec.out("stays here: the route could not be sent").expect("it plays here");
        return 0;
    }
    s.out.push_back(Out{scene, node, stage, qpc::seconds(), lease::take(kRoute, scene, node)});
    rec.out("routed to n%u; not queued here", node).expect("it plays on n%u; its end comes back as n%u's event-ended intent", node, node);
    return 1;
}

void on_route_message(::Ctx* c, int, uint8_t origin, wire::Reader& r) {
    const uint16_t scene = r.u16();
    const uint8_t stage = r.u8();
    if (!r.ok() || link::is_authority() || static_cast<uint32_t>(scene - 1) >= layout::kPlaySceneMax) return;
    State& s = st();
    journal::Rec rec(journal::Area::Event, "routed scene here");
    rec.in("scene=%u from n%u stage=%u here=%u", scene, origin, stage, stage_here());
    if (stage != stage_here()) {
        send_end(scene, End::OtherStage);
        rec.out("not played: %s", end_name(End::OtherStage)).expect("it plays on the authority");
        return;
    }
    if (contents::scene_played(scene)) {
        send_end(scene, End::PlayedBefore);
        rec.out("not played: %s", end_name(End::PlayedBefore)).expect("it plays on the authority");
        return;
    }
    for (const In& i : s.in)
        if (i.scene == scene) {
            rec.out("asked for here already");
            return;
        }
    const char* no = !c ? "no game context at this message" : s.in.size() >= kMax ? "too many routes wait here" : nullptr;
    if (!no) {
        contents::ask_scene(c, scene, "was routed here: the authority's record queued it for this player's action",
                            contents::Ask::Routed);
        if (!contents::asking(scene)) no = "the contents scenes' retry is full";
    }
    if (no) {
        send_end(scene, End::NotPlayed);
        rec.out("not played: %s", no).expect("it plays on the authority");
        return;
    }
    s.in.push_back(In{scene, contents::event_of(c, scene), stage, qpc::seconds()});
    lease::beat_mine(kRoute, scene);
    rec.out("asked for here with the contents scenes' retry").expect("it plays here; its end goes to the authority as an intent");
}

void on_end_message(::Ctx* c, int, uint8_t origin, wire::Reader& r) {
    const uint16_t scene = r.u16();
    const uint8_t result = r.u8();
    if (!r.ok() || !link::is_authority() || result < 1 || result > 4) return;
    State& s = st();
    const End e = static_cast<End>(result);
    const auto it = find_out(scene, origin);
    if (it == s.out.end()) {
        journal::Rec(journal::Area::Event, "routed scene end")
            .in("scene=%u node=%u: %s", scene, origin, end_name(e))
            .out("no route of it waits here (given up before: it was handed back then)");
        return;
    }
    const Out o = *it;
    s.out.erase(it);
    lease::end(o.claim, end_name(e));
    if (e == End::Plays) {
        journal::Rec(journal::Area::Event, "routed scene end")
            .in("scene=%u node=%u stage=%u after %.0f s", o.scene, o.node, o.stage, qpc::seconds() - o.at)
            .out("%s", end_name(e))
            .expect("its end comes as that member's event-ended intent");
        return;
    }
    hand_back(c, o, end_name(e));
}

void on_elsewhere_message(::Ctx*, int, uint8_t origin, wire::Reader& r) {
    const uint16_t scene = r.u16();
    if (!r.ok() || link::is_authority()) return;
    journal::Rec(journal::Area::Event, "scene elsewhere")
        .in("scene=%u on n%u", scene, origin)
        .out("told in the message log")
        .expect("it plays on the authority's screen");
    notice::post(strings::fmt(base(), strings::Str::CoopSceneOnHost, notice::name_of(origin)));
}

void tick(::Ctx* c) {
    State& s = st();
    if (!link::in_session()) {
        s = State{};
        return;
    }
    if (!c) return;
    if (link::is_authority()) {
        authority_tick(c);
        return;
    }
    for (size_t i = 0; i < s.in.size();) {
        const In& in = s.in[i];
        const bool plays = contents::scene_played(in.scene) || (in.event && contents::playing(in.event));
        if (!plays && contents::asking(in.scene)) {   // still asked for: the retry goes on, and the route is beaten
            lease::beat_mine(kRoute, in.scene);
            ++i;
            continue;
        }
        const End e = plays ? End::Plays : End::NotPlayed;
        send_end(in.scene, e);
        journal::Rec(journal::Area::Event, "routed scene here end")
            .in("scene=%u event=%u stage=%u here=%u after %.0f s", in.scene, in.event, in.stage, stage_here(), qpc::seconds() - in.at)
            .out("%s; told the authority", end_name(e))
            .expect(e == End::Plays ? "its end goes to the authority as an intent" : "it plays on the authority");
        s.in.erase(s.in.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

void reset() { st() = State{}; }

}  // namespace nxrt::games::pkp::coop::sceneroute
