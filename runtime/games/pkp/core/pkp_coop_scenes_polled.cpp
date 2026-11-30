// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: seamless co-op, a polled content scene whose start aborts on a member (pkp_coop_internal.h). RE: modding-docs
// coop-v2/sync-overhaul (PLAN.md slice 4d, IMPL-4c-routed.md "Scene 1335", RE-NS-nonsync.md (e), IMPL-4d-polled.md).
//
// The contents scheduler's polled lists (SC + 0x786b8, lists 0..2 of 0x4208 bytes: trigger mask 0) are matched by every process's
// own tick, so a polled record runs on the authority and on each member alike, and a member's save copy runs again what the
// authority ran long ago. Its "play scene" command 2000 (0x12b544) queues the scene on this process's slot 0. On a member the
// start of such a scene can abort every time: content 467 record 1 (mode 0, condition AND{AND{}}, scene 1335 / event 1714, quest
// 358 at 3) aborted 45 and 136 times in two member logs, each a 3 s retry of the contents scenes' own (pkp_coop_contents.cpp) for
// 600 s. A member's start differs from the authority's (0x476100's visitor branch, IMPL-4d-polled.md): it asks the host for each free
// character (RequestCharacterOwnership, +0x1b10 the requests in flight, state 0 0x47bf80 waits for them, then aborts to 6 at
// 0x47c040 when one is not this process's), and every character it tests also needs the runner's u32 +0x1ab0 below 4. The
// authority's own start has neither: it takes a free character at once and refuses only one held by another node (the retry's
// character take answers that) or one not in its world.
//   0x12b544 (entry, pkp_coop.cpp, after sceneroute's look): on a member, the record that runs (behalf::running, from 0x131200) is
//   of mode 0 (+0x10) and on a polled list, and its scene is unplayed: the scene is remembered first, so the contents scenes' own
//   retry skips it (it remembers a scene once). Most of the time the game's queue takes it and the game's own start is the only
//   one: contents::Ask::Watch makes no start of ours and lets go of the scene once that start is decided (slot 0's runner idle:
//   0x2946d0 reads the runner's +0x10 event whatever its state, so the grant wait of state 0 counts as busy). When the queue is
//   seen refusing it at the command (a talk, a stage-change request below phase 5: 0x45d5a0's tests), Ask::WatchRetry makes one
//   start of ours at the next safe moment instead. Not getting past its start is an abort either way.
//   tick: a watched scene the retry let go of, unplayed and not running here, is asked of the authority once per session
//   (ScenePolled; one message, no answer). The authority keeps the ask (unless it is played there or given up there earlier this
//   session) and, once it is in that stage, nothing else asks for the scene (the contents scenes' retry, a route or an owed scene,
//   pkp_coop_scenes_route.cpp) and the retry has room, starts it with contents::Ask::Polled (the same retry, its character take
//   from the third start, given up after kPolledTries starts that did not wait for a busy holder). A stage change under that retry
//   puts the ask back to wait for the stage, at most kRounds times. Its end is written when the retry lets go of it: it plays, or
//   REFUSED and the scene is not asked for again in the session.
// Several members asking for one scene get one retry. A member's record run costs one start there (two when its queue refused it),
// down from one every 3 s for 600 s, and with them go most of what each start touches: the characters' ownership requests to the
// host (7 for event 1714). Whether those grants also caused the member's "too busy" line and HUD flicker (RE-NS-nonsync.md (e)) is
// not settled: the drawer of the line and the writer of 0x3180e0's activity object are open (IMPL-4d-polled.md).
// After slice 5 (members stop arming records) no member asks; a polled record the authority alone runs keeps the contents scenes'
// own retry there.
#include "core/pkp_contents_lists.h"
#include "core/pkp_coop_internal.h"
#include "core/pkp_guest.h"
#include "core/pkp_journal.h"
#include "core/pkp_layout.h"

#include <cstddef>
#include <cstdint>
#include <vector>

#include "nxrt/qpc.h"

namespace nxrt::games::pkp::coop::scenepoll {

namespace {

constexpr uint64_t kPolledLists = 3;   // SC + layout::kContentsLists: lists 0..2 are the polled ones
constexpr size_t kMost = 16;
constexpr uint8_t kRounds = 3;         // the authority: retries of one ask that a stage change cut short, at most

// A member: a scene its polled record queued, watched until the game's start of it is decided.
struct Watched {
    uint16_t scene, event, content;
    uint32_t record;
    uint8_t stage;
    double at;
};

// The authority: a scene a member asked for, kept until its retry here let go of it.
struct Asked {
    uint16_t scene, event;
    uint8_t node, stage;
    double at;
    bool started;     // its retry runs here now
    uint8_t rounds;   // retries started
};

struct State {
    std::vector<Watched> watched;
    std::vector<uint16_t> told;      // a member: the scenes asked of the authority this session
    std::vector<Asked> asked;
    std::vector<uint16_t> refused;   // the authority: the scenes given up this session
};
State& st() {
    static State s;
    return s;
}

bool listed(const std::vector<uint16_t>& v, uint16_t scene) {
    for (const uint16_t s : v)
        if (s == scene) return true;
    return false;
}

void add(std::vector<uint16_t>& v, uint16_t scene) {
    if (!listed(v, scene) && v.size() < 4 * kMost) v.push_back(scene);
}

// The record is a node of one of the polled lists (it stays in its list while it runs; 0x134b80 takes a mode-0 one out after).
bool on_polled_list(uint64_t sc, uint64_t record) {
    for (uint64_t i = 0; i < kPolledLists; ++i)
        if (contentslists::each_record(sc, layout::kContentsLists + i * layout::kContentsListSize,
                                       [record](uint64_t rec) { return rec == record; }) == contentslists::Walk::Stopped)
            return true;
    return false;
}

uint16_t content_of(uint64_t sc, uint32_t entry) {
    const uint64_t at = sc + layout::kContentsEntries + entry * layout::kContentsEntrySize + layout::kContentsEntryId;
    return entry < layout::kContentsEntryCount && guest::ok(at, 2) ? guest::rd<uint16_t>(at) : 0;
}

bool plays(uint16_t scene, uint16_t event) { return contents::scene_played(scene) || (event && contents::playing(event)); }

// A member: the watched scene's start is decided (the retry let go of it): it plays here, or the authority is asked once.
void settle_member(const Watched& w) {
    State& s = st();
    journal::Rec rec(journal::Area::Event, "polled scene here");
    rec.in("scene=%u event=%u content=%u record=%u stage=%u here=%u after %.0f s", w.scene, w.event, w.content, w.record, w.stage,
           stage_here(), qpc::seconds() - w.at);
    if (plays(w.scene, w.event)) {
        rec.out("its start got past its start: it plays here");
        return;
    }
    if (listed(s.told, w.scene)) {
        rec.out("not retried here: asked of the authority already this session");
        return;
    }
    if (!link::to_authority(wire::Type::ScenePolled,
                            wire::Writer(link::self()).u16(w.scene).u8(w.stage).u16(w.content).u32(w.record).take())) {
        rec.refused("its start did not get past its start here, and the authority could not be asked");
        return;
    }
    add(s.told, w.scene);
    rec.out("its start did not get past its start here; not retried here, asked of the authority once")
        .expect("the authority starts it with its own retry when it is in stage %u, or refuses", w.stage);
}

// The authority: an asked scene that waits starts its retry here when nothing else asks for it in its stage.
void start_asked(::Ctx* c, Asked& a) {
    if (stage_here() != a.stage || contents::asking(a.scene) || sceneroute::holds(a.scene)) return;   // waits
    contents::ask_scene(c, a.scene, "a member's polled record could not start it there; it plays here", contents::Ask::Polled);
    if (!contents::asking(a.scene)) return;   // the retry is full: tried again next frame
    a.started = true;
    ++a.rounds;
    journal::Rec rec(journal::Area::Event, "polled scene start");
    rec.in("scene=%u event=%u for n%u stage=%u round %u after %.0f s", a.scene, a.event, a.node, a.stage, a.rounds,
           qpc::seconds() - a.at);
    rec.out("asked for here with the contents scenes' retry (a few starts)").expect("it plays on the authority");
}

// The authority: the retry let go of an asked scene. True: the ask is done.
bool settle_authority(Asked& a) {
    State& s = st();
    journal::Rec rec(journal::Area::Event, "polled scene end");
    rec.in("scene=%u event=%u for n%u stage=%u here=%u round %u after %.0f s", a.scene, a.event, a.node, a.stage, stage_here(),
           a.rounds, qpc::seconds() - a.at);
    if (plays(a.scene, a.event)) {
        rec.out("it plays here").ok(true);
        return true;
    }
    if (stage_here() != a.stage && a.rounds < kRounds) {
        a.started = false;
        rec.out("the stage changed under its retry; kept").expect("started again when the authority is in stage %u", a.stage);
        return false;
    }
    add(s.refused, a.scene);
    rec.refused("its starts did not get past their start here either; not asked again this session");
    return true;
}

}  // namespace

int on_play_scene(::Ctx* c) {
    if (!link::in_session() || link::is_authority() || c->x[30] != base() + layout::kPlaySceneFromRecord)
        return 0;   // a member's record run only
    if (!c->x[0] || !guest::ok(c->x[0] + layout::kPlaySceneCmdScene, 2)) return 0;
    const uint16_t scene = guest::rd<uint16_t>(c->x[0] + layout::kPlaySceneCmdScene);
    if (static_cast<uint32_t>(scene - 1) >= layout::kPlaySceneMax || contents::scene_played(scene) || contents::asking(scene))
        return 0;
    behalf::Run run;
    const uint64_t sc = contentslists::scheduler(base());
    if (!sc || !behalf::running(&run) || !guest::ok(run.record + layout::kContentsRecMode, 4)) return 0;
    if (guest::rd<uint32_t>(run.record + layout::kContentsRecMode) != 0 || !on_polled_list(sc, run.record)) return 0;
    State& s = st();
    const uint16_t content = content_of(sc, run.entry);
    uint32_t phase = 0, kind = 0;
    const bool talking = talk::talking(), changing = contents::stage_request(&phase, &kind);
    journal::Rec rec(journal::Area::Event, "polled scene");
    rec.in("scene=%u event=%u content=%u record=%u stage=%u talking=%d stage-change request phase %u kind %u", scene,
           contents::event_of(c, scene), content, run.id, stage_here(), talking ? 1 : 0, phase, kind);
    if (s.watched.size() >= kMost) {
        rec.out("not watched: %zu scenes are watched already", s.watched.size()).expect("the contents scenes' retry asks for it here");
        return 0;
    }
    const bool refusing = talking || changing;
    contents::ask_scene(c, scene,
                        refusing ? "was queued by a polled record while the queue refuses it; one try here, then the authority"
                                 : "was queued by a polled record; the game's own start only, then the authority",
                        refusing ? contents::Ask::WatchRetry : contents::Ask::Watch);
    if (!contents::asking(scene)) {
        rec.out("not watched: the contents scenes' retry is full");
        return 0;
    }
    s.watched.push_back(Watched{scene, contents::event_of(c, scene), content, run.id, stage_here(), qpc::seconds()});
    rec.out(refusing ? "watched: the queue refuses it now, one try here at a safe moment, no 600 s retry"
                     : "watched: the game's own start only, no 600 s retry")
        .expect("it plays here, or the authority is asked once");
    return 0;
}

void on_ask_message(::Ctx*, int, uint8_t origin, wire::Reader& r) {
    const uint16_t scene = r.u16();
    const uint8_t stage = r.u8();
    const uint16_t content = r.u16();
    const uint32_t record = r.u32();
    if (!r.ok() || !link::is_authority() || static_cast<uint32_t>(scene - 1) >= layout::kPlaySceneMax) return;
    State& s = st();
    journal::Rec rec(journal::Area::Event, "polled scene asked");
    rec.in("scene=%u content=%u record=%u from n%u stage=%u here=%u", scene, content, record, origin, stage, stage_here());
    if (contents::scene_played(scene)) {
        rec.out("played here already: nothing to ask");
        return;
    }
    for (const Asked& a : s.asked)
        if (a.scene == scene) {
            rec.out("asked for already by n%u: one retry for both", a.node);
            return;
        }
    if (listed(s.refused, scene)) {
        rec.refused("given up here earlier this session");
        return;
    }
    if (s.asked.size() >= kMost) {
        rec.refused("%zu asked scenes wait here already", s.asked.size());
        return;
    }
    s.asked.push_back(Asked{scene, 0, origin, stage, qpc::seconds(), false, 0});
    rec.out("kept: its retry starts here in stage %u once nothing else asks for it", stage).expect("it plays on the authority");
}

void tick(::Ctx* c) {
    State& s = st();
    if (!link::in_session()) {
        s = State{};
        return;
    }
    for (size_t i = 0; i < s.watched.size();) {
        if (contents::asking(s.watched[i].scene)) {   // its start is not decided yet
            ++i;
            continue;
        }
        const Watched w = s.watched[i];
        s.watched.erase(s.watched.begin() + static_cast<std::ptrdiff_t>(i));
        settle_member(w);
    }
    if (!c || !link::is_authority()) return;
    for (size_t i = 0; i < s.asked.size();) {
        Asked& a = s.asked[i];
        if (!a.event) a.event = contents::event_of(c, a.scene);
        bool done = false;
        if (!a.started) {
            if (contents::scene_played(a.scene)) {   // another ask or the group played it meanwhile
                journal::Rec rec(journal::Area::Event, "polled scene end");
                rec.in("scene=%u for n%u, not started here yet", a.scene, a.node).out("played here").ok(true);
                done = true;
            } else {
                start_asked(c, a);
            }
        } else if (!contents::asking(a.scene)) {
            done = settle_authority(a);
        }
        if (done) s.asked.erase(s.asked.begin() + static_cast<std::ptrdiff_t>(i));
        else ++i;
    }
}

void reset() { st() = State{}; }

}  // namespace nxrt::games::pkp::coop::scenepoll
