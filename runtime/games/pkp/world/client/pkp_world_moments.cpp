// SPDX-License-Identifier: GPL-3.0-or-later
// World client: plays server-forwarded presentation moments (pkp_world_moments.h).
#include "world/client/pkp_world_moments.h"

#include <deque>
#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/client/pkp_world_worn.h"
#include "world/shared/pkp_world_bubbles.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::client::moments {
namespace {

using proto::kTag;
namespace L = layout;

struct State {
    uint64_t base = 0;
    std::mutex mu;
    std::deque<proto::Moment> queue;
    uint64_t played_dex = 0;
    uint64_t played_recipe = 0;
    uint64_t played_item = 0;
};

State& st() {
    static State s;
    return s;
}

// The Pokédex event starts without its creature, as the game's own habitat event does. With one, a visitor's game first asks the
// host for the creature. The co-op connection always refuses that request, and the event would end before it began. The card has its own number.
bool leave_creature_out(uint64_t base, uint32_t seq) {
    const uint64_t queue = guest::deref(base + L::kEventQueue), none = guest::deref(base + L::kSceneActorPtr);
    if (!L::kQueueRecActor || !queue || !guest::ok(none, 2)) return false;
    for (uint32_t i = 0; i < L::kQueueRecords; ++i) {   // the game takes an event only once, so there is one record at most
        const uint64_t rec = queue + i * L::kQueueRecSize;
        if (!guest::ok(rec, L::kQueueRecSize) || guest::rd<uint16_t>(rec + L::kQueueRecId) != L::kDexEvent) continue;
        const uint16_t was = guest::rd<uint16_t>(rec + L::kQueueRecActor), now = guest::rd<uint16_t>(none);
        guest::wr<uint16_t>(rec + L::kQueueRecActor, now);
        NXLOG_I(kTag, "moments: DexRegistered seq %u: event %u (record %u) starts without its creature: 0x%x -> 0x%x", seq, L::kDexEvent, i, was, now);
        return true;
    }
    return false;
}

void play_one(::Ctx* c, uint64_t base, const proto::Moment& m) {
    State& s = st();
    switch (m.type) {
        case proto::MomentType::DexRegistered: {
            const uint64_t actor = residents::actor_of(base, m.a);   // a = chara; b, the server's actor id, is for the log
            if (!actor) {
                NXLOG_W(kTag, "moments: DexRegistered seq %u: resident %u (server actor 0x%x) is not on this stage here: scene not played", m.seq,
                        m.a, m.b);
                break;
            }
            const uint16_t id = guest::rd<uint16_t>(actor + L::kPlayerActorId);
            const uint64_t sp = guest::scratch(c), at = sp + 0x10;
            guest::wr<uint16_t>(at, id);
            // On a stack below the number: on the frame's own one the game wrote over it before it read it, and its card had no creature.
            const bool queued = guest::call(c, base + L::kDexScene, 0u, at, 0, 0, 0, sp) & 1;
            ++s.played_dex;
            NXLOG_I(kTag, "moments: DexRegistered seq %u for resident %u (actor 0x%x here, 0x%x on the server, server slot arg %u) %s", m.seq, m.a, id,
                    m.b, m.c, queued ? "queued on this player's lane" : "NOT queued: the game refused it");
            if (queued && !leave_creature_out(base, m.seq))
                NXLOG_W(kTag, "moments: DexRegistered seq %u: event %u is NOT in the queue: it keeps its creature and will not start", m.seq, L::kDexEvent);
            break;
        }
        case proto::MomentType::RecipeLearned: {
            // 0x2f5480(slot=0, recipe_id, w2, w3, w4, w5, w6=0)
            guest::call_n<7>(c, base + L::kRecipeNotice, {0u, m.a, m.b, m.c, m.d, m.e, 0u});
            ++s.played_recipe;
            NXLOG_I(kTag, "moments: played RecipeLearned seq %u (recipe %u, args %u/%u/%u/%u) on client slot 0",
                    m.seq, m.a, m.b, m.c, m.d, m.e);
            break;
        }
        case proto::MomentType::ItemScene: {   // the game holds it until the PC is closed, as in solo
            const bool queued = L::kItemScene && (guest::call(c, base + L::kItemScene, 0u, m.a) & 1);
            ++s.played_item;
            NXLOG_I(kTag, "moments: ItemScene seq %u (event 0x%x) %s", m.seq, m.a, queued ? "queued on this player's lane" : "NOT queued: the game refused it");
            break;
        }
        case proto::MomentType::Heart: {   // what a visitor's game does with this mark in its host's message
            const uint64_t view = L::kBubbleMark ? bubbles::view_of(c, residents::actor_by_id(base, static_cast<uint16_t>(m.a))) : 0;
            if (view) guest::call(c, base + L::kBubbleMark, view, 0, L::kBubbleHeart, 1);
            NXLOG_I(kTag, "moments: Heart seq %u of creature 0x%x %s", m.seq, m.a, view ? "given to the game" : "not shown: it is not here");
            break;
        }
        case proto::MomentType::Looks: worn::on_server(m.a); break;
    }
}

}  // namespace

void start(uint64_t base) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.base = base;
    s.queue.clear();
    s.played_dex = s.played_recipe = s.played_item = 0;
    NXLOG_I(kTag, "moments: client playback ready (kind %u)", static_cast<unsigned>(proto::Kind::Moment));
}

void stop() {
    State& s = st();
    uint64_t d = 0, r = 0, i = 0;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        d = s.played_dex;
        r = s.played_recipe;
        i = s.played_item;
        s.queue.clear();
        s.base = 0;
    }
    NXLOG_I(kTag, "moments: client off (%llu dex, %llu recipe, %llu item scenes played)",
            static_cast<unsigned long long>(d), static_cast<unsigned long long>(r),
            static_cast<unsigned long long>(i));
}

void on_moment(const proto::Moment& m) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!s.base) return;
    NXLOG_I(kTag, "moments: received %s seq %u from server (a=%u b=%u c=%u)",
            proto::moment_type_name(m.type), m.seq, m.a, m.b, m.c);
    s.queue.push_back(m);
}

void game_frame(::Ctx* c, bool stage_up) {
    State& s = st();
    if (!s.base || !stage_up) return;
    std::deque<proto::Moment> work;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (s.queue.empty()) return;
        work.swap(s.queue);
    }
    for (const proto::Moment& m : work) play_one(c, s.base, m);
}

}  // namespace nxrt::games::pkp::world::client::moments
