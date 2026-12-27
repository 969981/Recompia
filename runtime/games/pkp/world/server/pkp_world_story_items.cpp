// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the items the story gives by itself (pkp_world_story_items.h).
#include "world/server/pkp_world_story_items.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <functional>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_items.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_bodies.h"
#include "world/server/pkp_world_event_lane.h"
#include "world/server/pkp_world_executor.h"
#include "world/server/pkp_world_shared_bags.h"
#include "world/server/pkp_world_story_players.h"

namespace nxrt::games::pkp::world::server::story_items {
namespace {

using proto::kTag;
namespace L = layout;

struct Pickup {
    static inline thread_local Pickup* active = nullptr;
    uint64_t body;
    uint16_t item;
    Pickup* previous = active;
    Pickup(uint64_t player, uint16_t id) : body(player), item(id) { active = this; }
    ~Pickup() { active = previous; }
};

uint64_t g_base = 0;
bool g_giving = false;   // the game's own action runs from here

// `run` (the player's body) gives, with the player the story is for as the game's own. The hooks' answer: 0 leaves it to the game.
int give(const std::string& what, const std::function<void(uint64_t body)>& run, ::Ctx* c) {
    std::string how, why = "nobody is here", whose;
    const int who = story_players::owner(&how);
    unsigned shown = 0;
    const bool ran = who >= 0 && actions::act(c, static_cast<unsigned>(who), 0, "the story's gift", [&] {
        const uint64_t body = acting::acting_body();
        guest::wr<uint64_t>(body + L::kToastCount, 0);
        g_giving = true;
        run(body);
        g_giving = false;
        shown = pass_on_messages(static_cast<unsigned>(who), body);
    }, &why);
    if (ran) {
        NXLOG_I(kTag, "story: gave %s to %s, who %s; %u pickup messages sent", what.c_str(), actions::who_in(static_cast<unsigned>(who)).c_str(), how.c_str(), shown);
        return 1;
    }
    const uint64_t own = acting::server_own_body(g_base);
    const bool kept = own && shared_bags::give_into([&] {
        g_giving = true;
        run(own);
        g_giving = false;
    }, &whose);
    if (kept) NXLOG_W(kTag, "story: gives %s, but no player can take it now (%s): it went into the bag of %s", what.c_str(), why.c_str(), whose.c_str());
    else NXLOG_E(kTag, "story: gives %s, but no player can take it (%s) and no bag is known: it is LOST", what.c_str(), why.c_str());
    return kept;
}

int on_give(::Ctx* c, uint64_t addr, void*) {
    // Inside a talk the game's own player is the speaker already.
    if (!g_base || g_giving || acting::current_slot() >= 0) return 0;
    const uint64_t action = c->x[0];
    const uint32_t id = guest::rd<uint16_t>(action + 4);
    const bool lot = addr - g_base == L::kStoryGiveLot;
    const std::string what = lot ? "reward lot " + std::to_string(id) : "item " + std::to_string(id) + " x" + std::to_string(guest::rd<uint8_t>(action + 8));
    return give(what, [&](uint64_t) { guest::call(c, addr, action); }, c);
}

// The one way into a bag, for the server's own body outside every player's scope: a scene that runs without a player gives something.
// Any other gift to that body is left alone and logged with its caller.
int on_bag(::Ctx* c, uint64_t addr, void*) {
    // The scripted gift normally has a window and asks for no toast. Let the bag report what actually fit.
    if (Pickup::active && c->x[0] == Pickup::active->body && guest::ok(c->x[1], items::kSlotSize) &&
        items::id_of(guest::rd<uint64_t>(c->x[1] + items::kSlotPayload)) == Pickup::active->item) {
        Pickup::active = nullptr;
        c->x[3] = 1;
    }
    if (!g_base || g_giving || acting::current_slot() >= 0) return 0;
    const uint64_t own = acting::server_own_body(g_base);
    if (!own || c->x[0] != own || bodies::slot0_seated() || !guest::ok(c->x[1], items::kSlotSize)) return 0;
    std::array<uint64_t, 8> args;
    std::copy_n(c->x, args.size(), args.begin());
    const uint64_t payload = guest::rd<uint64_t>(args[1] + items::kSlotPayload);
    const event_lane::Runner r = event_lane::runner(g_base);
    char what[128];
    std::snprintf(what, sizeof what, "item %u x%u (event %u without a player, caller +0x%llx)", items::id_of(payload), items::count_of(payload), r.event, static_cast<unsigned long long>(c->x[30] - g_base));
    if (!r.busy()) {
        NXLOG_W(kTag, "story: the server's own body gets %s, and no event runs: it stays there", what);
        return 0;
    }
    uint64_t got = 0;   // the caller looks at the answer
    const int done = give(what, [&](uint64_t body) {
        args[0] = body;
        got = guest::call_n<8>(c, addr, args);   // on the caller's stack, where its ninth argument lies
    }, c);
    if (done) c->x[0] = got;
    return done;
}

}  // namespace

unsigned give_with_pickup(::Ctx* c, unsigned slot, uint64_t body, uint64_t action, uint64_t sp, unsigned find_row) {
    guest::wr<uint64_t>(body + L::kToastCount, 0);
    {
        Pickup request{body, guest::rd<uint16_t>(action + 4)};
        guest::call(c, g_base + L::kStoryGiveItem, action, 0, 0, 0, 0, sp);
        if (Pickup::active) NXLOG_W(kTag, "story: gift %u missed the pickup request for slot %u", unsigned(request.item), slot);
    }
    return pass_on_messages(slot, body, find_row + 1);
}

unsigned pass_on_messages(unsigned slot, uint64_t body, unsigned find_tag) {
    const uint64_t rows = guest::rd<uint64_t>(body + L::kToastEntries), n = std::min(guest::rd<uint64_t>(body + L::kToastCount), L::kToastMost);
    unsigned sent = 0;
    for (uint64_t i = 0; i < n && guest::ok(rows + i * L::kToastSize, L::kToastSize); ++i, ++sent) {
        const uint64_t row = rows + i * L::kToastSize;
        proto::Cue cue;
        cue.kind = proto::CueKind::ItemGot;
        cue.id = guest::rd<uint16_t>(row + 4);
        cue.actor_id = guest::rd<uint16_t>(row + 6);
        cue.at[0] = (guest::rd<uint8_t>(row + 8) & 1) ? 1.0f : 0.0f;
        if (!sent) cue.at[1] = static_cast<float>(find_tag);
        executor::cue(static_cast<int>(slot), std::move(cue));
    }
    guest::wr<uint64_t>(body + L::kToastCount, 0);
    return sent;
}

void install(HookSet& hooks, uint64_t base) {
    stop();
    if (!L::kStoryGiveItem || !L::kStoryGiveLot) return;
    g_base = base;
    const bool one = hooks.add_entry(base + L::kStoryGiveItem, &on_give), lot = hooks.add_entry(base + L::kStoryGiveLot, &on_give);
    if (!hooks.add_entry(base + L::kBagGiveFunnel, &on_bag))
        NXLOG_E(kTag, "story: what a scene gives without a player stays with the server's own body: no hook at the bag");
    if (one && lot) NXLOG_I(kTag, "story: its items go to the player it is about");
    else NXLOG_E(kTag, "story: its items stay with the server's own body: no hook at the giving actions (item %d, lot %d)", one ? 1 : 0, lot ? 1 : 0);
}

void stop() {
    g_base = 0;
    g_giving = false;
}

}  // namespace nxrt::games::pkp::world::server::story_items
