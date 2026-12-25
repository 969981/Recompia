// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the area move on the server's own game. The whole server is in one area, so its game moves for everyone: the session
// layer (pkp_world_server_travel.cpp) asks with begin(), and the game thread files the move with the game's own filer once nothing of the
// old area is in the way (a talk, an event, a load, a carried object, the native host session), at most kFileWaitSeconds later. From
// then on the game does everything. A move the server's game wants by itself (a story event) is held back and comes out of take_requests.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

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
};

void install(HookSet& hooks, uint64_t base);
void stop();
void game_frame(::Ctx* c, bool up);

// Main thread. map: a departure on the map, whose first flag the game works out from the area.
void begin(uint32_t id, const trip::Move& m, bool map, const dream::State* dream = nullptr);
bool take_report(Report* out);
std::vector<trip::Move> take_requests();
}  // namespace nxrt::games::pkp::world::server::travel
