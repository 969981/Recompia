// SPDX-License-Identifier: GPL-3.0-or-later
// World server: temporary photo album row bridge for photo contest judging on 3.0.0.
// The photo album stays local on each player's PC. When a player picks a photo in command 0xd1, its 0xf8-byte row rides in the
// CommandDone answer and is placed in the server's album memory only for the synchronous duration of the outermost talk scope (never
// during a save copy, never left behind between frames, and dropped on talk end, leave, or stop). If the game marks the photo as
// entered (bit 1 of +0x7c), the mark is returned to that player in PresentType::End.
#pragma once
#include <array>
#include <cstdint>
#include <string>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::talk_photo {

// True while a player's picked photo row is held for an active contest judging talk (used by snapshot to defer starting a save copy).
bool held();

// Called before command 0xd1 is sent: resets runner + kRunnerPhotoPick to -1 so cancelling leaves -1.
void prepare(uint64_t runner);

// Called when CommandDone for 0xd1 arrives: validates and stores the picked photo row, setting runner + kRunnerPhotoPick to 0
// (or -1 on cancel/invalid payload). If an outermost Guard is already open in this scope, engages it immediately so the first reader
// in the same scope sees the row and that same guard restores everything on exit.
void apply(::Ctx* c, uint64_t base, uint64_t runner, const proto::Answer& a, std::string* note);

// RAII guard for talks::scoped() (outermost only): injects the picked photo row into the server's album memory and list entry 0
// for the duration of the synchronous game call, then copies any in-memory updates back and restores the server's original bytes.
// Nested Guards are no-ops; only the outermost Guard injects and restores. Skips with a warning if snapshot::copying() is true.
class Guard {
public:
    Guard(::Ctx* c, uint64_t base);
    ~Guard();
    Guard(const Guard&) = delete;
    Guard& operator=(const Guard&) = delete;

    void engage(::Ctx* c, uint64_t base);

private:
    uint64_t list_ = 0;
    uint64_t row_addr_ = 0;
    uint32_t saved_count_ = 0;
    uint32_t saved_entry0_ = 0;
    std::array<uint8_t, proto::kPhotoRowBytes> saved_row_{};
    bool owns_slot_ = false;
    bool active_ = false;
};

// Called at talk end (before send_end): returns photo_number + 1 if the game set the "entered" mark during this talk, else 0.
// Always clears the held photo state.
uint32_t take_entered_and_drop();

// Drops any held photo state without returning a mark (talk start failure, server stop).
void drop();

}  // namespace nxrt::games::pkp::world::server::talk_photo
