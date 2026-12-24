// SPDX-License-Identifier: GPL-3.0-or-later
// Client: the thought bubbles of the creatures (pkp_world_thoughts.h). A creature's behaviour puts a thought over it and takes it away
// again, and that runs on the server only. In the game's online play its host sends both to the visitors; here the creature's state does.
#include "world/client/pkp_world_thoughts.h"

#include <map>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::client::thoughts {
namespace {

namespace L = layout;
using proto::kTag;

constexpr uint32_t kNoCallback = 0xffffffff;   // what the game gives with a thought

struct Shown {
    uint64_t actor = 0;
    uint16_t id = 0, talk = 0;   // talk: the server's thought last taken over, 0 none
    uint16_t own = 0;            // a thought of this game's own that was taken away once: when this game gives it again, it stays
};
std::map<uint16_t, Shown> g_shown;   // game thread; chara ->
uint32_t g_changes = 0;

bool log_change() { return ++g_changes <= 300 || g_changes % 50 == 0; }

void take_away(::Ctx* c, uint64_t base, uint64_t part, uint16_t chara, uint16_t id, uint16_t talk, const char* why) {
    if (!talk || !residents::offers_talk(part, talk)) return;
    guest::call(c, base + L::kTalkBubbleRemove, part, talk);
    if (log_change())
        NXLOG_I(kTag, "thoughts: creature %u (0x%04x): talk %u %s: bubble %s (change #%u)", chara, id, talk, why,
                residents::offers_talk(part, talk) ? "NOT removed by the game" : "removed", g_changes);
}

}  // namespace

void creature(::Ctx* c, uint64_t base, uint16_t chara, uint64_t actor, uint16_t talk) {
    const uint64_t part = residents::talk_part(c, actor);
    if (!part) return;
    const uint16_t id = guest::rd<uint16_t>(actor + L::kPlayerActorId);
    Shown& s = g_shown[chara];
    if (s.actor != actor || s.id != id) s = {actor, id, 0, 0};   // made again: it has no thought taken over from the server
    // A thought this game gave the creature by itself while making it, which the server's creature does not have (any more).
    if (const uint16_t own = residents::thought(part); own && own != talk && own != s.talk && own != s.own) {
        s.own = own;
        take_away(c, base, part, chara, id, own, "is not the server's");
    }
    if (s.talk == talk) return;
    take_away(c, base, part, chara, id, s.talk, "is over on the server");
    s.talk = talk;
    if (!talk) return;
    const bool had = residents::offers_talk(part, talk);
    if (!had) {
        const uint64_t sp = guest::scratch(c), sender = sp + 0x10;
        guest::wr<uint16_t>(sender, id);   // read only when the bubble is also sent, which it is not
        guest::call_n<7>(c, base + L::kTalkBubbleAdd, {part, talk, kNoCallback, 0, 0, sender, 0}, sp);
    }
    if (log_change())
        NXLOG_I(kTag, "thoughts: creature %u (0x%04x): talk %u: bubble %s (change #%u)", chara, id, talk,
                had ? "was here already" : residents::offers_talk(part, talk) ? "shown" : "NOT taken by the game", g_changes);
}

void reset() { g_shown.clear(); }

}  // namespace nxrt::games::pkp::world::client::thoughts
