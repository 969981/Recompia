// SPDX-License-Identifier: GPL-3.0-or-later
// What the client's frame leaves out of the game's own (pkp_terminal_frame_steps.h).
#include "world/terminal/pkp_terminal_frame_steps.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <set>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_layout_frame.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::terminal::frame_steps {
namespace {

namespace L = layout;
using proto::kTag;

constexpr uint32_t kObserveFrames = 60, kWalkLineFrames = 300, kLightLineFrames = 600;

// Every function the code of `part` calls, or leaves to at its end: the targets of its bl, and of a b that goes outside it.
std::set<uint32_t> targets(uint64_t base, const L::FramePart& part) {
    std::set<uint32_t> out;
    for (uint32_t at = part.fn; at < part.fn + part.size; at += 4) {
        const uint32_t word = guest::rd<uint32_t>(base + at);
        const uint32_t op = word & 0xfc000000u;
        if (op != 0x94000000u && op != 0x14000000u) continue;
        const uint32_t to = at + static_cast<uint32_t>(static_cast<int32_t>(word << 6) >> 6) * 4u;
        if (op == 0x14000000u && to >= part.fn && to < part.fn + part.size) continue;
        out.insert(to);
    }
    return out;
}

void check_part(uint64_t base, const L::FramePart& part) {
    if (!guest::ok(base + part.fn, part.size)) {
        NXLOG_W(kTag, "game frame: %s: the game's code cannot be read, the list is not checked", part.name);
        return;
    }
    std::set<uint32_t> code = targets(base, part);
    const size_t calls = code.size();
    std::array<unsigned, 5> by{};
    std::string missing;
    for (const L::FrameStep& s : part.steps) {
        ++by[static_cast<size_t>(s.by)];
        if (code.erase(s.fn) == 0)
            NXLOG_W(kTag, "game frame: %s: step +0x%x (%s) is listed, but the game does not call it here", part.name, s.fn, s.what);
        if (s.by != L::StepBy::Missing) continue;
        char t[16];
        std::snprintf(t, sizeof t, "+0x%x ", s.fn);
        missing += (missing.empty() ? "" : "; ") + std::string(t) + s.what;
    }
    const auto n = [&by](L::StepBy b) { return by[static_cast<size_t>(b)]; };
    NXLOG_I(kTag, "game frame: %s: %zu calls: %u the game's own, %u ours, %u left to the server, %u not run, %u no steps, %zu not listed",
            part.name, calls, n(L::StepBy::Game), n(L::StepBy::Ours), n(L::StepBy::Server), n(L::StepBy::Missing), n(L::StepBy::Helper), code.size());
    if (!missing.empty()) NXLOG_I(kTag, "game frame: %s: not run: %s", part.name, missing.c_str());
    for (const uint32_t fn : code) NXLOG_W(kTag, "game frame: %s: step +0x%x is not run and not listed", part.name, fn);
}

uint64_t ask(::Ctx* c, uint64_t actor, uint64_t slot) {
    const uint64_t fn = guest::deref(guest::rd<uint64_t>(actor) + slot);
    return fn ? guest::call(c, fn, actor) : 0;
}

struct Kind {
    unsigned mine = 0, others = 0;
    unsigned owner = 0;   // the owner byte of the last body asked
};

Kind ask_kind(::Ctx* c, uint64_t pm, uint64_t first, unsigned count) {
    Kind k;
    for (unsigned i = 0; i < count; ++i) {
        const uint64_t actor = guest::deref(pm + first + uint64_t{i} * 8);
        if (!actor || !guest::ok(actor, 8)) continue;
        ++((ask(c, actor, L::kActorVtMoveGate) & 1u) ? k.mine : k.others);
        k.owner = static_cast<unsigned>(ask(c, actor, L::kActorVtOwner) & 0xffu);
    }
    return k;
}

// The game moves, frees and shows the bodies it counts as its own differently from the others.
void owned_bodies(::Ctx* c, uint64_t base, uint64_t pm) {
    const Kind own = ask_kind(c, pm, L::kManagerPlayer, 1);
    const Kind players = ask_kind(c, pm, L::kManagerPlayer + 8, L::kManagerPlayers - 1);
    const Kind creatures = ask_kind(c, pm, L::kManagerKind2, L::kManagerKind2Count);
    const Kind third = ask_kind(c, pm, L::kManagerKind3, L::kManagerKind3Count);
    const Kind fourth = ask_kind(c, pm, L::kManagerKind4, L::kManagerKind4Count);
    const uint64_t nm = guest::deref(guest::deref(base + L::kOwnMemberIndexRef));
    const unsigned index = guest::ok(nm + L::kOwnMemberIndex, 1) ? guest::rd<uint8_t>(nm + L::kOwnMemberIndex) : 0xffu;

    // Counts of others come and go with the world; only the first of a kind makes a line.
    const std::array<unsigned, 15> now{own.mine, own.owner, index, players.mine, players.others != 0, players.owner, creatures.mine, creatures.others != 0,
                                       creatures.owner, third.mine, third.others != 0, third.owner, fourth.mine, fourth.others != 0, fourth.owner};
    static std::array<unsigned, 15> last{};
    static bool logged = false;
    if (logged && now == last) return;
    logged = true;
    last = now;
    NXLOG_I(kTag, "bodies this game counts as its own: own player %s (owner %u, this game's index %u); other players %u of %u (owner %u); creatures "
                  "%u of %u (owner %u); third kind %u of %u (owner %u); fourth kind %u of %u (owner %u)",
            own.mine ? "yes" : "NO", own.owner, index, players.mine, players.mine + players.others, players.owner, creatures.mine,
            creatures.mine + creatures.others, creatures.owner, third.mine, third.mine + third.others, third.owner, fourth.mine,
            fourth.mine + fourth.others, fourth.owner);
}

// The world step empties this list and fills it again in every frame; without it the count stays as it was when the area was entered.
void lights(uint64_t base, uint64_t n) {
    static uint32_t last = UINT32_MAX;
    static uint64_t line_at = 0;
    const uint64_t list = guest::deref(guest::deref(base + L::kGotLights));
    uint32_t count = 0;
    if (!list || !guest::read(list + L::kLightCount, count) || count == last || (line_at && n - line_at < kLightLineFrames)) return;
    NXLOG_I(kTag, "lights cast by placed objects: %u in the list", count);
    last = count;
    line_at = n;
}

// The speed and angle the game chooses walk, run or idle by. For another player's body they have to come from that player's game.
void walk_numbers(uint64_t base, uint64_t pm, uint64_t n) {
    static std::array<float, L::kManagerPlayers> last{};
    static std::array<uint64_t, L::kManagerPlayers> line_at{};
    for (unsigned i = 0; i < L::kManagerPlayers; ++i) {
        const uint64_t actor = guest::deref(pm + L::kManagerPlayer + uint64_t{i} * 8);
        if (!actor || !guest::ok(actor + L::kActorOffMoveDst, 6)) continue;
        const float speed = guest::rd<float>(actor + L::kActorOffMoveDst);
        if ((line_at[i] && speed == last[i]) || (line_at[i] && n - line_at[i] < kWalkLineFrames)) continue;
        last[i] = speed;
        line_at[i] = n;
        NXLOG_I(kTag, "walk numbers: %s in slot %u: %.3f, %u", i == 0 ? "own player" : "other player", i, speed,
                guest::rd<uint16_t>(actor + L::kActorOffMoveDst + 4));
    }
}

}  // namespace

void observe(::Ctx* c, uint64_t base) {
    static uint64_t frame = 0;
    if (++frame % kObserveFrames != 1) return;
    if (frame == 1) {   // not at install: the game's code is loaded after that
        for (const L::FramePart& part : L::kFrameParts)
            if (kGameBuild < 300 || part.fn != L::kActorMotionStep) check_part(base, part);
        if constexpr (kGameBuild >= 300)
            for (const L::FramePart& part : L::kSplitFrameParts) check_part(base, part);
    }
    const uint64_t pm = guest::deref(base + L::kPlayerManager);
    if (!pm || !guest::ok(pm + L::kManagerKind4 + uint64_t{L::kManagerKind4Count} * 8, 8)) return;
    owned_bodies(c, base, pm);
    lights(base, frame);
    walk_numbers(base, pm, frame);
}

}  // namespace nxrt::games::pkp::world::terminal::frame_steps
