// SPDX-License-Identifier: GPL-3.0-or-later
// World server: server-queued presentation moments forwarded to the acting client (pkp_world_moments.h).
#include "world/server/pkp_world_moments.h"

#include <array>
#include <map>
#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_tunnel.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::server::moments {
namespace {

using proto::kTag;
namespace L = layout;

using WornRow = std::array<uint8_t, 0x20>;

struct State {
    uint64_t base = 0;
    std::mutex mu;
    std::vector<Outgoing> out;
    uint32_t next_seq = 0;
    uint64_t sent_dex = 0;
    uint64_t sent_recipe = 0;
    uint64_t sent_item = 0;
    uint64_t sent_all = 0;
    std::map<uint32_t, WornRow> worn;   // guarded by mu: per creature what it had on after its last refresh
    uint64_t dropped_no_actor = 0;
};

State& st() {
    static State s;
    return s;
}

unsigned long long caller_off(::Ctx* c, uint64_t base) {
    return static_cast<unsigned long long>(c->x[30] - base);
}

void emit(proto::MomentType type, uint32_t a, uint32_t b, uint32_t c_arg, uint32_t d, uint32_t e, unsigned long long from) {
    State& s = st();
    const int slot = acting::current_slot();
    if (slot < 0) {
        std::lock_guard<std::mutex> lk(s.mu);
        ++s.dropped_no_actor;
        NXLOG_I(kTag, "moments: %s (a=%u b=%u c=%u) queued outside any acting scope (from 0x%llx): not forwarded",
                proto::moment_type_name(type), a, b, c_arg, from);
        return;
    }
    uint32_t seq = 0;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        seq = ++s.next_seq;
        s.out.push_back(Outgoing{static_cast<unsigned>(slot), proto::Moment{type, seq, a, b, c_arg, d, e}});
        if (type == proto::MomentType::DexRegistered) ++s.sent_dex;
        else if (type == proto::MomentType::RecipeLearned) ++s.sent_recipe;
        else if (type == proto::MomentType::ItemScene) ++s.sent_item;
    }
    NXLOG_I(kTag, "moments: queued %s seq %u for acting slot %d (a=%u b=%u c=%u d=%u e=%u; from 0x%llx)",
            proto::moment_type_name(type), seq, slot, a, b, c_arg, d, e, from);
}

// To every player: something a creature shows. Nobody gets it later.
void emit_all(proto::MomentType type, uint32_t a, const char* what) {
    State& s = st();
    if (!tunnel::active()) return;   // nobody is here to see it
    std::lock_guard<std::mutex> lk(s.mu);
    s.out.push_back(Outgoing{kEveryone, proto::Moment{type, ++s.next_seq, a}});
    if (++s.sent_all <= 200 || s.sent_all % 100 == 0)
        NXLOG_I(kTag, "moments: queued %s seq %u for everybody: creature 0x%x %s (#%llu)", proto::moment_type_name(type), s.next_seq, a, what,
                static_cast<unsigned long long>(s.sent_all));
}

// Entry hook on kBubbleMark: x0 = the creature's bubble view, w1 = the player of this game, w2 = the bit, w3 = set.
int on_bubble_mark(::Ctx* c, uint64_t, void*) {
    const uint64_t view = c->x[0];
    if ((c->x[1] & 0xff) || static_cast<uint32_t>(c->x[2]) != L::kBubbleHeart || !(c->x[3] & 1) || !guest::ok(view, 0x20)) return 0;
    emit_all(proto::MomentType::Heart, guest::rd<uint16_t>(view + L::kBubbleActor), "shows a heart");
    return 0;
}

// Entry hook on kLooksRefresh: x0 = the creature's part of its looks. It runs often and mostly finds nothing new.
int on_looks_refresh(::Ctx* c, uint64_t, void*) {
    if constexpr (L::kWornSize != 0) {
        static_assert(sizeof(WornRow) == (L::kWornSize ? L::kWornSize : sizeof(WornRow)));
        State& s = st();
        const uint64_t looks = c->x[0], root = s.base ? guest::deref(s.base + L::kSaveRoot) : 0;
        if (!root || !guest::ok(looks, L::kLooksRedraw + 1)) return 0;
        const uint32_t chara = guest::rd<uint32_t>(looks + L::kLooksChara);
        WornRow now{};
        if (chara >= L::kCharaCount || !guest::read(root + L::kWorn + uint64_t{chara} * L::kWornSize, now)) return 0;
        {
            std::lock_guard<std::mutex> lk(s.mu);
            WornRow& had = s.worn[chara];   // at first nothing: a creature made with something on is told once, which changes nothing there
            if (had == now) return 0;
            had = now;
        }
        emit_all(proto::MomentType::Looks, chara, "has on what it wears now");
    }
    return 0;
}

// Entry hook on kDexScene (0x3b9060): w0 = slot, x1 = &u16 actor_id. A player's game may still be making the creature, so the
// client gets the creature's chara (a) and finds its own actor; b is the server's actor id and c the slot argument, for the logs.
int on_dex_scene(::Ctx* c, uint64_t, void*) {
    State& s = st();
    if (!s.base) return 0;
    const uint16_t actor = guest::ok(c->x[1], 2) ? guest::rd<uint16_t>(c->x[1]) : 0;
    const uint32_t chara = residents::chara_of(s.base, residents::actor_by_id(s.base, actor));
    NXLOG_I(kTag, "moments: dex scene 0x3b9060(slot %llu, actor 0x%x = chara %u) from 0x%llx in acting scope %d%s",
            static_cast<unsigned long long>(c->x[0] & 0xff), actor, chara, static_cast<unsigned long long>(caller_off(c, s.base)),
            acting::current_slot(), chara < L::kCharaCount ? "" : ": not a resident here, no client can find it (not sent)");
    if (chara >= L::kCharaCount) return 0;
    emit(proto::MomentType::DexRegistered, chara, actor, static_cast<uint32_t>(c->x[0] & 0xff), 0, 0, caller_off(c, s.base));
    return 0;
}

// Entry hook on kRecipeLearn (0x2e7240): x0 = player, w1 = recipe_id, w2 = quiet, w3..w7 = notice args.
// Only forwards when the recipe is genuinely new (bit 1 of R+0x6cfdf0+id*6 clear) and !quiet.
// The game then opens the same window as a scene of its own; here that scene went to whichever player had the last one. So a plain
// window (no notice args) that a player's game gets is left out here with the game's own quiet, which skips nothing else. With args it is
// another scene, which stays.
int on_recipe_learn(::Ctx* c, uint64_t, void*) {
    State& s = st();
    if (!s.base) return 0;
    const uint32_t id = static_cast<uint32_t>(c->x[1] & 0xffffu);
    const uint32_t quiet = static_cast<uint32_t>(c->x[2] & 1u);
    if (quiet || id == 0 || id > L::kRecipeMax) return 0;
    const uint64_t r = guest::deref(s.base + L::kSaveRoot);
    if (!r) return 0;
    const uint8_t flags = guest::rd<uint8_t>(r + L::kSaveRecipes + uint64_t{id} * L::kRecipeSize + L::kRecipeFlags);
    if (flags & L::kRecipeKnown) return 0;   // already learned; 0x2e7240 won't show the new-recipe notice
    emit(proto::MomentType::RecipeLearned, id,
         static_cast<uint32_t>(c->x[3]),
         static_cast<uint32_t>(c->x[4] & 1u),
         static_cast<uint32_t>(c->x[5] & 1u),
         static_cast<uint32_t>(c->x[6] & 1u),
         caller_off(c, s.base));
    if (acting::current_slot() < 0) return 0;   // no player's game gets it
    const bool plain = !(c->x[3] & 0xffffu) && !((c->x[4] | c->x[5] | c->x[6]) & 1u) && !(c->x[7] & 0xffffu);
    if (plain) c->x[2] |= 1;
    NXLOG_I(kTag, "moments: recipe %u: the server's own window %s", id, plain ? "is left out" : "opens too (it is not the plain one)");
    return 0;
}

// Entry hook on kItemScene: w0 = slot, w1 = event. The scene only shows a pose and a window, so it belongs on the buyer's screen; here it
// would hold the server's event lane with a window nobody can close. The hand-over goes on as if it was queued.
int on_item_scene(::Ctx* c, uint64_t, void*) {
    State& s = st();
    if (!s.base || acting::current_slot() < 0) return 0;
    emit(proto::MomentType::ItemScene, static_cast<uint32_t>(c->x[1] & 0xffffu), 0, 0, 0, 0, caller_off(c, s.base));
    c->x[0] = 1;
    return 1;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    State& s = st();
    {
        std::lock_guard<std::mutex> lk(s.mu);
        s.base = base;
        s.out.clear();
        s.next_seq = 0;
        s.worn.clear();
        s.sent_dex = s.sent_recipe = s.sent_item = s.sent_all = s.dropped_no_actor = 0;
    }
    hooks.add_entry(base + L::kDexScene, &on_dex_scene);
    hooks.add_entry(base + L::kRecipeLearn, &on_recipe_learn);
    if (L::kItemScene) hooks.add_entry(base + L::kItemScene, &on_item_scene);
    if (L::kBubbleMark) hooks.add_entry(base + L::kBubbleMark, &on_bubble_mark);
    if (L::kLooksRefresh) hooks.add_entry(base + L::kLooksRefresh, &on_looks_refresh);
    NXLOG_I(kTag, "moments: server hooks installed on dex scene 0x%llx, recipe learn 0x%llx (kind %u)",
            static_cast<unsigned long long>(L::kDexScene), static_cast<unsigned long long>(L::kRecipeLearn),
            static_cast<unsigned>(proto::Kind::Moment));
}

void stop() {
    State& s = st();
    uint64_t d = 0, r = 0, i = 0, dr = 0;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        d = s.sent_dex;
        r = s.sent_recipe;
        i = s.sent_item;
        dr = s.dropped_no_actor;
        s.out.clear();
        s.worn.clear();
        s.base = 0;
    }
    NXLOG_I(kTag, "moments: server off (%llu dex, %llu recipe, %llu item scenes sent; %llu outside acting scope)",
            static_cast<unsigned long long>(d), static_cast<unsigned long long>(r),
            static_cast<unsigned long long>(i), static_cast<unsigned long long>(dr));
}

std::vector<Outgoing> take_out() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    std::vector<Outgoing> v;
    v.swap(s.out);
    return v;
}

}  // namespace nxrt::games::pkp::world::server::moments
