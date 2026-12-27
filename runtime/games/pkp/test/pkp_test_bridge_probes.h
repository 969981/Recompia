// SPDX-License-Identifier: GPL-3.0-or-later
// Test bridge probes & deterministic test-setup controls shared across solo pkp.exe, recompia-world, and recompia-server.
// Built only with NXRT_TESTTOOLS (never shipped to players).
#pragma once
#include <cstdint>
#include <string>

#include "core/pkp_hook_set.h"

struct Ctx;

namespace nxrt::games::pkp::test_bridge {

struct Role;

// JSON formatting & one-line JSON field parsing helpers shared with pkp_test_bridge.cpp.
std::string jstr(const std::string& s);
std::string jnum(double v);
const char* b2s(bool v);
std::string field_raw(const std::string& line, const char* key);
bool field_double(const std::string& line, const char* key, double* out);
bool field_int(const std::string& line, const char* key, int64_t* out);
bool field_bool(const std::string& line, const char* key, bool* out);

void probes_install(HookSet& hooks, uint64_t base, bool allow_world_mut);
void probes_remove();
void probes_game_frame(::Ctx* c, uint64_t base);

bool stage_is_up(uint64_t base);
uint8_t current_area(uint64_t base);
bool title_name_missing(::Ctx* c, uint64_t base);
// Role::container of the two world programs: the slots with something in them (slot, item word, count).
template <class Slots>
std::string slots_json(const Slots& slots) {
    std::string out = "[";
    for (size_t i = 0; i < slots.size(); ++i) {
        if (!slots[i].count) continue;
        if (out.size() > 1) out += ",";
        out += "{\"slot\":" + std::to_string(i) + ",\"item\":" + std::to_string(slots[i].item) + ",\"count\":" + std::to_string(slots[i].count) + "}";
    }
    return out + "]";
}

// Handles pos, bag, box, ui.screen, talk.text, npcs, target, ability, r_digest, wall.violations, tp, time.freeze, weather, npc.hold.
// Returns true if the method was recognized (*ok_out says whether it succeeded, *reply_out holds result JSON or error string).
bool dispatch_probe(::Ctx* c, uint64_t base, const Role& role, const std::string& method, const std::string& line, bool* ok_out,
                    std::string* reply_out);

// The same for quest.list {all}, quest.get {quest}, save.read {offset, count}, and on the server quest.met {quest}, quest.start {quest, state} and
// quest.state {quest, state} (pkp_test_bridge_quests.cpp).
bool dispatch_quests(::Ctx* c, uint64_t base, const Role& role, const std::string& method, const std::string& line, bool* ok_out,
                     std::string* reply_out);

// The same for what brings a world to a step: buried.list, buried.put {x, y, z, relic}, camera.get, and on the server story.about {slot},
// story.scene {slot, scene}, story.event {slot, event, callback}, story.point {group, point}, recipe.learn {slot, recipe} and
// dream.start {seed, theme} (pkp_test_bridge_staging.cpp).
bool dispatch_staging(::Ctx* c, uint64_t base, const Role& role, const std::string& method, const std::string& line, bool* ok_out,
                      std::string* reply_out);
bool server_stage(::Ctx* c, uint64_t base, const std::string& method, const std::string& line, std::string* out);   // Role::server_stage, in the server only

}  // namespace nxrt::games::pkp::test_bridge
