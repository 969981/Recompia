// SPDX-License-Identifier: GPL-3.0-or-later
// Client: the talks a creature offers with a bubble over it (pkp_world_thoughts.h). A creature's behaviour puts a talk in its list and
// takes it out again, and that runs on the server only. Here the game adds some by itself while it makes the creature, and nothing would
// ever take them away: their text came up again at every approach. So the whole list is made the server's, with the game's own functions.
#include "world/client/pkp_world_thoughts.h"

#include <map>
#include <set>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::client::thoughts {
namespace {

namespace L = layout;
using proto::kTag;

constexpr uint32_t kNoCallback = 0xffffffff;   // what the game gives with a thought. A press only names the creature: the server runs the talk

struct Shown {
    uint64_t actor = 0;
    uint16_t id = 0;
    proto::TalkOffers server;   // the server's list as last taken over
    std::set<uint16_t> own;     // talks of this game's own that were taken away once: when this game gives one again, it stays
};
std::map<uint16_t, Shown> g_shown;   // game thread; chara ->
uint32_t g_changes = 0;

bool log_change() { return ++g_changes <= 300 || g_changes % 50 == 0; }

void take_away(::Ctx* c, uint64_t base, uint64_t part, uint16_t chara, uint16_t id, uint16_t talk, const char* why) {
    if (!residents::offers_talk(part, talk)) return;
    guest::call(c, base + L::kTalkBubbleRemove, part, talk);
    if (log_change())
        NXLOG_I(kTag, "thoughts: creature %u (0x%04x): talk %u %s: bubble %s (change #%u)", chara, id, talk, why,
                residents::offers_talk(part, talk) ? "NOT removed by the game" : "removed", g_changes);
}

void give(::Ctx* c, uint64_t base, uint64_t part, uint16_t chara, uint16_t id, const proto::TalkOffer& o) {
    const bool had = residents::offers_talk(part, o.talk);
    if (!had) {
        const uint64_t sp = guest::scratch(c), sender = sp + 0x10;
        guest::wr<uint16_t>(sender, id);   // read only when the bubble is also sent, which it is not
        guest::call_n<7>(c, base + L::kTalkBubbleAdd, {part, o.talk, kNoCallback, static_cast<uint32_t>(int32_t{o.kind}), 0, sender, 0}, sp);
    }
    if (log_change())
        NXLOG_I(kTag, "thoughts: creature %u (0x%04x): talk %u: bubble %s (change #%u)", chara, id, o.talk,
                had ? "was here already" : residents::offers_talk(part, o.talk) ? "shown" : "NOT taken by the game", g_changes);
}

}  // namespace

void creature(::Ctx* c, uint64_t base, uint16_t chara, uint64_t actor, const proto::TalkOffers& offers) {
    const uint64_t part = residents::talk_part(c, actor);
    if (!part) return;
    const uint16_t id = guest::rd<uint16_t>(actor + L::kPlayerActorId);
    Shown& s = g_shown[chara];
    if (s.actor != actor || s.id != id) s = {actor, id, {}, {}};   // made again: it has nothing taken over from the server
    const proto::TalkOffers here = residents::offers(part);
    for (uint8_t i = 0; i < here.n; ++i) {
        const uint16_t talk = here.at[i].talk;
        if (offers.has(talk)) continue;
        if (s.server.has(talk)) take_away(c, base, part, chara, id, talk, "is over on the server");
        else if (s.own.insert(talk).second) take_away(c, base, part, chara, id, talk, "is not the server's");
    }
    if (s.server == offers) return;
    for (uint8_t i = 0; i < offers.n; ++i)   // after the ones that went: the game's list has few places
        if (!s.server.has(offers.at[i].talk)) give(c, base, part, chara, id, offers.at[i]);
    s.server = offers;
}

void reset() { g_shown.clear(); }

}  // namespace nxrt::games::pkp::world::client::thoughts
