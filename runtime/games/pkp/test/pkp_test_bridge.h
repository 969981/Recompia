// SPDX-License-Identifier: GPL-3.0-or-later
// Test tool: a loopback JSON-RPC server (127.0.0.1, [test] bridge_port / NXRT_TEST_BRIDGE_PORT; 0 = off) shared across solo pkp.exe,
// recompia-world, and recompia-server. Only built with NXRT_TESTTOOLS (never shipped to players).
#pragma once
#include <cstdint>
#include <string>

#include "core/pkp_feature.h"

struct Ctx;

namespace nxrt::games::pkp {

namespace test_bridge {

struct Role {
    const char* name = "solo";
    bool has_renderer = true;
    bool allow_world_mut = true;   // true on solo & world_server; false on world_client (write-wall/logic-wall)
    bool (*status)(::Ctx* c, uint64_t base, uint64_t frame, std::string* out_json) = nullptr;
    bool (*stores)(::Ctx* c, uint64_t base, std::string* out_json) = nullptr;
    bool (*wall_violations)(std::string* out_json) = nullptr;
    bool (*extra_ui_screen)(std::string* out_json) = nullptr;
    bool (*extra_talk)(std::string* out_json) = nullptr;
    bool (*extra_target)(std::string* out_json) = nullptr;
    // The slots of one container (kind, type, id as the open box screen names it) in this program's copy, as a JSON array.
    bool (*container)(::Ctx* c, uint64_t base, uint32_t kind, uint32_t type, uint32_t id, std::string* out_json) = nullptr;
    // The block and the byte beside it of one cell, in this program's world. False outside the map or in a part that is not loaded.
    bool (*cell)(uint64_t base, int x, int y, int z, uint16_t* cell, uint8_t* b2) = nullptr;
    // Server only: the bag and money of the player in this slot as the server has them, as {"money":n,"slots":[...]}.
    bool (*quests)(unsigned id, std::string* out_json) = nullptr;
    bool (*server_player)(unsigned slot, std::string* out_json) = nullptr;
    bool (*server_tp)(unsigned slot, const float pos[3], float yaw, std::string* out_msg) = nullptr;
    bool (*server_weather)(unsigned id, bool lock, std::string* out_msg) = nullptr;
    bool (*server_give)(unsigned slot, uint32_t item, uint8_t count, std::string* out_msg) = nullptr;
    // Server only: the part of pkp_test_bridge_staging.cpp that needs the server's own modules (pkp_test_bridge_server.cpp).
    bool (*server_stage)(::Ctx* c, uint64_t base, const std::string& method, const std::string& line, std::string* out) = nullptr;
    // Server only: read-only native walk telemetry for one resident actor (pkp_test_bridge_server.cpp), as a JSON object; false if unavailable.
    bool (*server_npc_walk)(::Ctx* c, uint64_t base, uint64_t actor, std::string* out_json) = nullptr;
    void (*on_logic_violation)(const char* detail, uint64_t fn_rel) = nullptr;
};

void set_role(const Role& role);
bool server_npc_walk(::Ctx* c, uint64_t base, uint64_t actor, std::string* out_json);   // Role::server_npc_walk, in the server only

}  // namespace test_bridge

extern const Feature kTestBridgeFeature;

}  // namespace nxrt::games::pkp
