// SPDX-License-Identifier: GPL-3.0-or-later
// Test bridge, the server's part of pkp_test_bridge_staging.cpp (Role::server_stage): whom the story is about, a scene or an event of the game,
// a recipe, a trip to a Dream Island. Each through the game's own function. Runs on the game thread, with an area up.
#include <cstdint>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "test/pkp_test_bridge_probes.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_story_notices.h"
#include "world/server/pkp_world_story_players.h"
#include "world/server/pkp_world_talks.h"
#include "world/shared/pkp_world_dream.h"

namespace nxrt::games::pkp::test_bridge {
namespace {

namespace L = layout;
namespace srv = world::server;

constexpr const char* kHow = "is named by a test";

// Whose the next scene, item or warp of the story is.
bool about(unsigned slot, std::string* out) {
    srv::story_players::involved(slot, kHow);
    std::string how;
    const int who = srv::story_players::owner(&how);
    *out = "{\"owner\":" + std::to_string(who) + ",\"how\":" + jstr(how) + "}";
    return who == static_cast<int>(slot);
}

// A scene, or an event that is no scene, for one player. It starts within a moment, or waits as any other of the game's queue.
bool play(::Ctx* c, unsigned slot, bool event, const std::string& line, std::string* out) {
    int64_t id = 0, callback = -1;
    if (!field_int(line, event ? "event" : "scene", &id) || id < 1 || id > 0xffff || (event && (!field_int(line, "callback", &callback) || callback < 0 || callback > 0xffff))) {
        *out = event ? "story.event requires slot, event and callback (the number the game's own call passes with this event)" : "story.scene requires slot and scene";
        return false;
    }
    if (const std::string taken = srv::talks::taken(); !taken.empty()) {   // it would become a part of the running talk, with that talk's player
        *out = taken;
        return false;
    }
    if (!(event ? srv::story_notices::stage_event(c, static_cast<uint32_t>(id), static_cast<uint32_t>(callback))
                : srv::story_notices::stage_scene(c, static_cast<uint32_t>(id)))) {
        *out = "the game's queue did not take it";
        return false;
    }
    return about(slot, out);
}

// The cell of a point the story's records name by two numbers, as the game's camera question resolves it.
bool point(::Ctx* c, uint64_t base, const std::string& line, std::string* out) {
    int64_t group = 0, key = 0;
    const uint64_t gm = guest::deref(guest::deref(base + L::kGameManagerGot));
    const uint64_t rows = L::kStoryPoint && gm && guest::ok(gm + L::kStoryPointGroups, 8) ? guest::rd<uint64_t>(gm + L::kStoryPointGroups) : 0;
    if (!field_int(line, "group", &group) || !field_int(line, "point", &key) || group < 1 || group > 0x7fe || key < 0 || key > 0xffff) {
        *out = "story.point requires group 1..2046 and point";
        return false;
    }
    const uint64_t row = rows + static_cast<uint64_t>(group) * L::kStoryPointGroupSize;
    const uint64_t sp = guest::scratch(c, 0x200), at = sp + 0x100;
    if (!rows || !guest::ok(row, L::kStoryPointGroupSize) || guest::rd<int16_t>(row + L::kStoryPointGroupStage) < 0) {
        *out = "this area has no such group";
        return false;
    }
    for (unsigned k = 0; k < 4; ++k) guest::wr<uint32_t>(at + 4 * k, 0);
    const uint64_t found = guest::call_n<6>(c, base + L::kStoryPoint, {row + L::kStoryPointGroupRow, static_cast<uint64_t>(key), at, at + 4, at + 8, at + 12}, sp);
    if (!found) {
        *out = "the group has no such point";
        return false;
    }
    *out = "{\"x\":" + std::to_string(guest::rd<int16_t>(at)) + ",\"y\":" + std::to_string(guest::rd<int16_t>(at + 4)) + ",\"z\":" +
           std::to_string(guest::rd<int16_t>(at + 8)) + "}";
    return true;
}

bool learn(::Ctx* c, uint64_t base, unsigned slot, const std::string& line, std::string* out) {
    int64_t recipe = 0;
    if (!field_int(line, "recipe", &recipe) || recipe < 1 || recipe > static_cast<int64_t>(L::kRecipeMax)) {
        *out = "recipe.learn requires slot and recipe 1.." + std::to_string(L::kRecipeMax);
        return false;
    }
    const uint64_t root = guest::deref(base + L::kSaveRoot), flags = root + L::kSaveRecipes + static_cast<uint64_t>(recipe) * L::kRecipeSize + L::kRecipeFlags;
    if (!root || !guest::ok(flags, 1)) {
        *out = "no world is loaded";
        return false;
    }
    const auto known = [&] { return (guest::rd<uint8_t>(flags) & L::kRecipeKnown) != 0; };
    const bool before = known();
    // 1: without its notice, as for a recipe out of an item ball.
    if (!srv::actions::act(c, slot, 0, "a test's recipe", [&] {
            guest::call_n<8>(c, base + L::kRecipeLearn, {srv::acting::acting_body(), static_cast<uint64_t>(recipe), 1, 0, 0, 0, 0, 0}, guest::scratch(c, 0x200));
        }, out))
        return false;
    *out = std::string("{\"known\":") + b2s(known()) + ",\"before\":" + b2s(before) + "}";
    return known();
}

// The game's own start of a Dream Island. The server holds it back and takes everybody there instead (pkp_world_trip.h), as after a talk.
bool dream(::Ctx* c, uint64_t base, const std::string& line, std::string* out) {
    int64_t seed = 1, theme = 0;
    field_int(line, "seed", &seed);
    field_int(line, "theme", &theme);
    const uint64_t island = world::dream::island_state_ptr(base);
    if (seed < 1 || seed > 0xffffffffll || theme < 0 || theme > 0xffff) *out = "dream.start takes seed (not 0) and theme (a doll's item, 0 none)";
    else if (world::dream::active(base)) *out = "everybody is on a Dream Island already";
    else if (!island) *out = "the game has no island state now";
    else {
        guest::call_nf<6, 1>(c, base + L::kDreamIslandEnter, {island, 0, static_cast<uint64_t>(seed), static_cast<uint64_t>(theme), theme != 0, 0}, {1.0f},
                             nullptr, guest::scratch(c, 0x200));
        *out = "{\"asked\":true}";
        return true;
    }
    return false;
}

}  // namespace

bool server_stage(::Ctx* c, uint64_t base, const std::string& method, const std::string& line, std::string* out) {
    if (method == "story.point") return point(c, base, line, out);
    if (method == "dream.start") return dream(c, base, line, out);
    int64_t slot = 0;
    if (!field_int(line, "slot", &slot) || slot < 1 || slot > 0xff || !srv::story_players::here(static_cast<unsigned>(slot))) {
        *out = method + " requires the slot of a player who is in the world";
        return false;
    }
    const unsigned who = static_cast<unsigned>(slot);
    if (method == "story.about") return about(who, out);
    if (method == "recipe.learn") return learn(c, base, who, line, out);
    return play(c, who, method == "story.event", line, out);
}

}  // namespace nxrt::games::pkp::test_bridge
