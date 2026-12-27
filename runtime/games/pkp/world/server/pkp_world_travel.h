// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the area move on the server's own game. The whole server is in one area, so its game moves for everyone: the session
// layer (pkp_world_server_travel.cpp) asks with begin(), and the game thread files the move with the game's own filer once nothing of the
// old area is in the way (a talk, an event, a load, a carried object, the native host session), at most kFileWaitSeconds later. From
// then on the game does everything. A move the server's game wants by itself (a story event) is held back and comes out of take_requests.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_dream.h"
#include "world/shared/pkp_world_trip.h"

struct Ctx;
namespace nxrt::games::pkp {
class HookSet;
}

namespace nxrt::games::pkp::world::server::travel {

inline constexpr double kFileWaitSeconds = 30.0;   // begin -> filed
inline constexpr double kMoveSeconds = 300.0;      // filed -> the new area is up (a first visit builds it: longer)

struct Report {
    enum Kind : uint8_t {
        Left,      // the move is certain now: the server's game leaves the area. `move` is what was filed
        Arrived,   // the new area is up
        Refused,   // the game never left the area
        Failed,    // it left, and no new area came up in time
    } kind = Refused;
    uint32_t id = 0;
    trip::Move move;
    int stage = -1;
    std::string why;
    double seconds = 0;   // since begin
    bool island_failed = false;   // Arrived, but nobody could land on the Dream Island: the group has to go home
};

void install(HookSet& hooks, uint64_t base);
void stop();
void game_frame(::Ctx* c, bool up);
// Game thread: the server's game is making a Dream Island (from the island's load until Arrived or Failed). The arrival save holds all of
// it, so what the game writes now is no change to send to anyone, and a save asked before must not copy a half-made island.
bool building_island();

// Main thread. map: a departure on the map, whose first flag the game works out from the area.
void begin(uint32_t id, const trip::Move& m, bool map, const dream::State* dream = nullptr);
bool take_report(Report* out);
uint8_t dream_home();   // while on a Dream Island: the area the group came from
std::vector<trip::Move> take_requests();
// A talk on the server's game wanted a trip to a Dream Island (home without `enter`) and was held back.
struct DreamRequest {
    bool enter = false;
    uint8_t slot = proto::kTravelByServer;   // the player whose talk it is
    dream::State dream;
};
std::vector<DreamRequest> take_dream_requests();
}  // namespace nxrt::games::pkp::world::server::travel
