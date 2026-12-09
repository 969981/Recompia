// SPDX-License-Identifier: GPL-3.0-or-later
// World client: area travel (modding-docs world-server/P7-NOTES.md). A client's game never changes area on its own (D2: the server's
// world is in one area, the server decides):
//   cuts     the map page's departures (layout::kDepartEvent with the events kDepartPlain / kDepartOnline, kDepartFollower,
//            kDepartFollower2) and an area gate's entry (kGateEntry, resolved to its destination index and stage) are cut before their
//            presentation starts and sent to the server as a travel Request; every filing of either filer that is not our own replay is
//            refused (logged). Cloud Island and a gate with no destination go on as the game has them (the server refuses Cloud Island).
//   vote     an Ask opens the prompt (pkp_world_travel_prompt.h); its answer goes back as a Vote.
//   follow   Begin: positions stop, the replica, the applied world and the own player's place are reset for the new area (their own
//            on_travel); Go: the new area's save files (the server's save after its move) replace the save image's (fsapi::
//            update_save_images), the target's visited bit is set (so the act reads its STGDAT, R11 8.4) and the same move is filed on
//            this game once its stage is up and its trip record idle; once the new stage is up, Ready; Done: the stream runs again.
//   Deadlines (each logged, the forced outcome given): Begin -> Go kGoWaitSeconds, Go -> filed kFileWaitSeconds, filed -> the new stage
//   up kMoveSeconds, Ready -> Done kDoneWaitSeconds; past one the client stops waiting (positions go out again) and the server's own deadline drops it from the session.
// on_message / take_outgoing / holding on the main thread; the hooks and game_frame on the game thread.
#pragma once
#include <cstdint>
#include <vector>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp {
class HookSet;
}

namespace nxrt::games::pkp::world::client::travel {

inline constexpr double kGoWaitSeconds = 480.0;
inline constexpr double kFileWaitSeconds = 30.0;
inline constexpr double kMoveSeconds = 300.0;
inline constexpr double kDoneWaitSeconds = 60.0;
inline constexpr double kAskAgainSeconds = 10.0;   // the same cut press (a gate trigger stood in) is not sent again this soon

void install(HookSet& hooks, uint64_t base);
void remove();
void on_message(const proto::Travel& t);
// H8: extracts /G00/DREAMSTATE.BIN from a join snapshot (late-join mid-Dream-Island) to apply once GM exists.
void apply_snapshot_dream(const proto::Snapshot& s);
std::vector<proto::Travel> take_outgoing();
bool holding();   // Begin .. Done (or a deadline): no positions go out
void game_frame(::Ctx* c, bool stage_up);

}  // namespace nxrt::games::pkp::world::client::travel
