// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the join snapshot and the world save (modding-docs world-server/gate0 G0.3-RUNTIME.md). The server's world is the
// game's own save in the world folder, so one mechanism does both: the game's autosave is asked now (world-dirty byte set, then the
// autosave's "now" call on its machine), and while it runs every write to the save's G00 files is captured through the runtime's save
// write tap (nxrt/services_api.h). The autosave writes CMNDAT, the current stage's STGDAT and SCSHDAT, one whole write each from offset
// 0 and no truncation, so the captured bytes are exactly the files (their write lengths, never the disk sizes). When the autosave is back
// at idle the files are packed (zlib, on a worker thread: the game's main loop never waits for it) into a Snapshot body.
//
// Threads: ask() and take() on the main thread (the server's frame), game_frame() on the game thread, the tap on the save writer's.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::snapshot {

void start(uint64_t base);   // sets the write tap
void stop();                 // clears it

// Asks for a world save now (`why` is logged: "join of X", "console save"). Asks while one is pending share it. `mark` is the caller's own
// monotonic stamp of what it knows the save will hold (the server's cell rows counted so far); when asks are shared the lowest mark
// stays, and the finished Result returns it. 0 claims nothing.
// `join`: a player waits for it.
void ask(const std::string& why, uint64_t mark = 0, bool join = false);
bool busy();   // asked and not finished

// Game thread. What a talk or a scene keeps waiting: the save, for so long, and whether a joining player needs it.
struct Held {
    double seconds = 0;
    bool join = false;
};
Held held();
// Game thread: the game copies the world for a save now, or is about to. Never true for longer than kCopySeconds.
bool copying();

struct Result {
    bool ok = false;
    std::string why;                                    // !ok: what went wrong
    uint32_t id = 0;
    uint32_t gen = 0;                                   // the ask the save answered (regions::baseline was taken there, P6a)
    uint64_t mark = 0;                                  // the lowest ask() mark of the request this save answered (ok or not)
    std::shared_ptr<const std::vector<uint8_t>> body;   // the Snapshot message body (ok)
    proto::SnapshotSizes sizes;
    std::vector<std::pair<std::string, size_t>> files;  // path, bytes
    double save_s = 0;                                  // ask -> autosave idle
};
// A finished save since the last call: true with *out.
bool take(Result* out);

// Every run of the game's save, asked here or started by the game, is numbered when the game has taken its copy of the world: what
// changes later is not in that save. watch: game thread, before anything else changes the world in this frame; the number of a save whose
// copy was taken since the last call, else 0. written: the last save whose files are on disk (any thread).
uint32_t watch();
uint32_t written();

void game_frame(::Ctx* c, uint64_t tick);

}  // namespace nxrt::games::pkp::world::server::snapshot
