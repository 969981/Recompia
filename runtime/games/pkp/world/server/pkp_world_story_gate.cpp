// SPDX-License-Identifier: GPL-3.0-or-later
// World server: when the world's story stands still (pkp_world_story_gate.h).
#include "world/server/pkp_world_why.h"
#include "world/server/pkp_world_story_gate.h"

#include <algorithm>
#include <array>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_tables.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_bodies.h"
#include "world/server/pkp_world_story_players.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::story_gate {
namespace {

using proto::kTag;
namespace L = layout;

constexpr uint64_t kLookNs = 2'000'000'000, kAgainNs = 30'000'000'000;

// Where the game asks whether its player is busy: w0 bit 0 the answer.
struct Site {
    uint64_t at;
    const char* what;
    uint64_t asked = 0, passed = 0;   // how often, and how often the hidden body said yes
};
std::array<Site, 4> g_sites{{
    {L::kStoryBusyTick, "the story's tick"},
    {L::kStoryBusyQuests, "the quests' tick"},
    {L::kStoryBusyList, "the list of the area's quests"},
    {L::kStoryBusyNotice, "a notice to the story"},
}};

// The ticks themselves: the frame leaves them out during some scenes and trips.
struct Tick {
    uint64_t at;
    uint64_t ran = 0;
};
std::array<Tick, 2> g_ticks{{{L::kContentsSchedulerTick}, {L::kStoryPumpTick}}};

uint64_t g_base = 0;
uint64_t g_next_ns = 0, g_said_ns = 0;
std::string g_said;

// The player the game asks now is the server's own body and nobody plays it.
bool nobody_plays_it() {
    const uint64_t pm = players::manager(g_base);
    return pm && !bodies::slot0_seated() && guest::rd<uint64_t>(pm + L::kManagerPlayer) == acting::server_own_body(g_base);
}

int on_busy(::Ctx* c, uint64_t, void* user) {
    Site& s = *static_cast<Site*>(user);
    if (!g_base) return 0;
    ++s.asked;
    if (!(c->x[0] & 1) || !nobody_plays_it()) return 0;
    c->x[0] = 0;
    if (++s.passed == 1) NXLOG_I(kTag, "story: %s goes on: the busy player is the server's own body, which nobody plays", s.what);
    return 0;
}

// Quests that are met wait while the player does certain things (w0 the action). A body nobody plays does nothing.
uint64_t g_let_go = 0;
int on_action(::Ctx* c, uint64_t, void*) {
    const uint32_t action = static_cast<uint32_t>(c->x[0]) & 0xffff;
    if (!g_base || !action || !nobody_plays_it()) return 0;
    c->x[0] = 0;
    if (++g_let_go == 1) NXLOG_I(kTag, "story: met quests are not held back by the server's own body, whose action is 0x%x", action);
    return 0;
}

// The game keeps its player near the story's place while it teaches them. Here it would measure the server's own body and take that one
// back, so the talk about it came to a player without end. The limit does not hold on the server.
void no_leash() {
    const uint64_t gm = guest::deref(g_base + L::kGameState);
    const uint64_t gate = gm && guest::ok(gm + L::kGmStoryGateOff, 8) ? guest::rd<uint64_t>(gm + L::kGmStoryGateOff) : 0;
    const uint64_t row = gate + L::kStoryLeash + L::kLeashRow;
    const uint64_t on = gate + L::kStoryLeash + L::kLeashOn;
    if (!L::kStoryLeash || !gate || !guest::ok(row, 1) || !guest::ok(on, 1)) return;
    const uint8_t was_row = guest::rd<uint8_t>(row), was_on = guest::rd<uint8_t>(on);
    if (!was_row && !was_on) return;
    guest::wr<uint8_t>(row, 0);
    guest::wr<uint8_t>(on, 0);
    NXLOG_I(kTag, "story: players may go as far as they like (play area row %u->0, leash %u->0)", unsigned(was_row), unsigned(was_on));
}

int on_tick(::Ctx*, uint64_t, void* user) {
    Tick& t = *static_cast<Tick*>(user);
    ++t.ran;
    if (g_base && t.at == L::kStoryPumpTick) no_leash();   // the limit is asked later in the same frame
    return 0;
}

bool busy(::Ctx* c, uint64_t actor) {
    const uint64_t vt = actor ? guest::deref(actor) : 0;
    return vt && guest::ok(vt + L::kActorBusy, 8) && (guest::call(c, guest::rd<uint64_t>(vt + L::kActorBusy), actor) & 1);
}

// What a quest waits for: its condition's type, "told" when only a notice can meet it, "met" when it only waits to move on.
std::string condition(::Ctx* c, uint32_t quest, bool to_start) {
    const uint64_t story = guest::deref(g_base + L::kSaveRoot), sp = guest::scratch(c, 0x100), out = sp + 0x40;
    if (!story || !quest || quest > L::kQuestWordCount) return "";
    std::array<uint8_t, 16> none{};
    guest::wr(out, none);
    guest::call_n<4>(c, g_base + L::kQuestCondition, {quest, 0, to_start ? 1u : 0u, out}, sp);
    const uint32_t type = guest::rd<uint8_t>(out);
    std::string s = ":" + std::to_string(type);
    const uint64_t row = type ? tables::row(c, g_base, L::kQuestTypes, type) : 0, data = row ? guest::deref(row + 8) : 0;
    const bool told = data && (guest::rd<uint8_t>(data) & 1);
    if (told) s += " told";
    const bool met = guest::call(c, g_base + L::kQuestMet, story + L::kSaveStory, quest) & 1;
    if (met) s += " MET";
    why::gate(quest, to_start, told, met, out);
    return s;
}

enum class Until { Start, End, Time };
std::string quests(::Ctx* c, uint64_t at, Until until) {
    const uint64_t stride = until == Until::Time ? 8 : 2;
    if (!guest::ok(at, 4 + L::kQuestListMost * stride)) return "?";
    const uint32_t n = guest::rd<uint32_t>(at);
    std::string s = std::to_string(n) + " (";
    for (uint32_t i = 0; i < std::min(n, L::kQuestListMost); ++i) {
        const uint32_t id = guest::rd<uint16_t>(at + 4 + i * stride);
        s += (i ? ", " : "") + std::to_string(id);
        if (until != Until::Time) s += condition(c, id, until == Until::Start);
        else why::timed(id);
    }
    return s + ")";
}

// The story's contents, and the first that is still loading: with one of those the tick asks no condition and runs no record.
std::string contents(uint64_t scheduler) {
    if (!scheduler || !guest::ok(scheduler, L::kContentsActiveFirst + 8)) return "none";
    const uint32_t n = guest::rd<uint32_t>(scheduler + L::kContentsActive);
    std::string s = std::to_string(n);
    for (uint32_t i = 0; i < std::min(n, L::kContentsEntryCount); ++i) {
        const uint64_t e = guest::rd<uint64_t>(scheduler + L::kContentsActiveList + 8 * i);
        if (!guest::ok(e, L::kContentsEntryStatus + 4)) continue;
        const uint32_t status = guest::rd<uint32_t>(e + L::kContentsEntryStatus);
        if (status < L::kContentsEntryLoaded) s += ", " + std::to_string(guest::rd<uint16_t>(e + L::kContentsEntryId)) + " still loads (" + std::to_string(status) + ")";
    }
    return s;
}

std::string state(::Ctx* c, uint64_t gm) {
    const uint64_t own = acting::server_own_body(g_base), pump = gm + L::kGmStoryPumpOff;
    std::string s = std::string("the story is ") + (guest::rd<uint8_t>(gm + L::kStateStoryOn) & 1 ? "on" : "OFF");
    if (guest::call(c, g_base + L::kContentsHold, 0) & 1) s += " and HELD";
    s += guest::rd<uint64_t>(gm + L::kStateStoryPlayer) ? ", asks whether its player is busy" : ", asks no player";
    s += std::string("; the server's own body is ") + (busy(c, own) ? "busy" : "free");
    for (unsigned i = bodies::slot0_seated() ? 0 : 1; i < players::kSlots; ++i)
        if (const uint64_t body = players::in_slot(g_base, i)) s += ", " + actions::who_in(i) + (busy(c, body) ? " busy" : " free");
    s += "; contents " + contents(guest::deref(gm + L::kContentsScheduler));
    s += std::string("; met quests ") + (guest::call(c, g_base + L::kQuestsWait, 0) & 1 ? "WAIT" : "move on");
    const uint64_t marks = guest::deref(gm + L::kGmStoryGateOff) + L::kQuestsWaitMarks;
    s += " (event " + std::to_string(guest::call(c, g_base + L::kLaneEvent, 0) & 0xffff) + ", marks " +
         (guest::ok(marks, 2) ? std::to_string(guest::rd<uint8_t>(marks)) + " " + std::to_string(guest::rd<uint8_t>(marks + 1)) : std::string("?")) + ")";
    s += "; quests to start " + quests(c, pump + L::kQuestsToStart, Until::Start) + ", timed " + quests(c, pump + L::kQuestsTimed, Until::Time) +
         ", to end " + quests(c, pump + L::kQuestsToEnd, Until::End);
    const uint64_t isl = guest::deref(g_base + L::kIslandRoot), island = isl ? guest::deref(isl) : 0;
    s += "; trip phase " + (island && guest::ok(island + L::kIslandPhase, 4) ? std::to_string(guest::rd<int32_t>(island + L::kIslandPhase)) : std::string("?"));
    return s;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    stop();
    if (!L::kStoryBusyTick) return;   // not mapped for this version of the game
    g_base = base;
    why::install(base);
    for (Site& s : g_sites) hooks.add_mid(base + s.at, &on_busy, &s);
    hooks.add_mid(base + L::kQuestsWaitAction, &on_action);
    for (Tick& t : g_ticks) hooks.add_entry(base + t.at, &on_tick, &t);
}

void stop() {
    why::reset();
    g_base = 0;
    g_next_ns = g_said_ns = 0;
    g_said.clear();
    for (Site& s : g_sites) s.asked = s.passed = 0;
    for (Tick& t : g_ticks) t.ran = 0;
    g_let_go = 0;
}

void game_frame(::Ctx* c, bool world_up) {
    const uint64_t now = qpc::now_ns();
    if (!world_up) {
        why::unload();
        return;
    }
    if (!g_base || now < g_next_ns) return;
    g_next_ns = now + kLookNs;
    const uint64_t gm = guest::deref(g_base + L::kGameState);
    if (!gm || !guest::ok(gm, L::kContentsScheduler + 8)) return;
    why::begin_sample();
    std::string s = state(c, gm);
    why::sample(c, gm);
    if (s == g_said && now - g_said_ns < kAgainNs) return;
    std::string asked;
    for (const Site& site : g_sites)
        asked += std::string(asked.empty() ? "" : ", ") + site.what + " " + std::to_string(site.asked) + " (" + std::to_string(site.passed) + ")";
    const uint64_t own = acting::server_own_body(g_base);
    NXLOG_I(kTag, "story watch: %s; the own body's action %llu", s.c_str(), own ? static_cast<unsigned long long>(guest::call(c, g_base + L::kActorAction, own) & 0xffff) : 0);
    NXLOG_I(kTag, "story watch: so far the story's tick ran %llu times, the quests' %llu; busy was asked (the own body said yes) in %s; players were asked %s",
            static_cast<unsigned long long>(g_ticks[0].ran), static_cast<unsigned long long>(g_ticks[1].ran), asked.c_str(), story_players::asked().c_str());
    g_said = std::move(s);
    g_said_ns = now;
}

}  // namespace nxrt::games::pkp::world::server::story_gate
