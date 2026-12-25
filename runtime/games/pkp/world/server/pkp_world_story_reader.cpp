// SPDX-License-Identifier: GPL-3.0-or-later
// World server: a card reader whose scene never came to its end (pkp_world_story_reader.h).
#include "world/server/pkp_world_story_reader.h"

#include <string>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_story_notices.h"
#include "world/server/pkp_world_talks.h"
#include "world/shared/pkp_world_cells.h"
#include "world/shared/pkp_world_placing.h"
#include "world/shared/pkp_world_trip.h"

namespace nxrt::games::pkp::world::server::story_reader {
namespace {

using proto::kTag;
namespace L = layout;

constexpr double kEverySeconds = 1.0, kGiveUpSeconds = 30.0;   // the area's objects can come up after the area does
constexpr int kColumns = 2;                                    // the reader is in the same building as its door: this many columns around it

bool g_up = false, g_open = false, g_seen_stuck = false, g_told_wait = false;
uint64_t g_since_ns = 0, g_last_ns = 0;

bool active(uint64_t record) { return guest::rd<uint32_t>(record + L::kPartActivationWord) >> 31; }

// The record of `part` at a point of the reader's building, 0 while it is not there.
uint64_t at_point(::Ctx* c, uint64_t base, uint32_t point, uint16_t part, uint16_t (&cell)[3]) {
    const uint64_t sp = guest::scratch(c, 0x100), pos = sp + 0x40, facing = sp + 0x50;
    guest::wr<uint64_t>(pos, 0);
    if (!(guest::call(c, base + L::kPlacePoint, L::kReaderPlace, point, pos, facing, 0, sp) & 1)) return 0;
    for (int k = 0; k < 3; ++k) cell[k] = guest::rd<uint16_t>(pos + 2 * k);
    const uint64_t record = placing::part_at(base, cell[0], cell[1], cell[2], true);
    return placing::part_id(record) == part ? record : 0;
}

// What at_point found there, for the log.
std::string there(uint64_t base, uint64_t record, const uint16_t (&cell)[3]) {
    const std::string at = "(" + std::to_string(cell[0]) + "," + std::to_string(cell[1]) + "," + std::to_string(cell[2]) + ") ";
    if (record) return at + "found";
    if (cells::chunk_slot(cells::world(base), cell[0], cell[2]) < 0) return at + "missing, its column is not loaded";
    const uint16_t other = placing::part_id(placing::part_at(base, cell[0], cell[1], cell[2], false));
    return at + (other ? "missing, part " + std::to_string(other) + " is there" : "missing, no part is there");
}

enum class State { Missing, Off, On };
State state_at(::Ctx* c, uint64_t base, uint32_t point, uint16_t part, const char* what) {
    if (!L::kPlacePoint || trip::stage(base) != L::kReaderStage) return State::Missing;
    uint16_t cell[3] = {};
    const uint64_t record = at_point(c, base, point, part, cell);
    if (record) return active(record) ? State::On : State::Off;
    NXLOG_W(kTag, "story reader: asked for the %s: %s", what, there(base, record, cell).c_str());
    return State::Missing;
}

uint64_t find_reader(uint64_t base, const uint16_t (&door)[3]) {
    std::vector<placing::Anchored> parts;
    for (int cx = (door[0] >> 5) - kColumns; cx <= (door[0] >> 5) + kColumns; ++cx)
        for (int cz = (door[2] >> 5) - kColumns; cz <= (door[2] >> 5) + kColumns; ++cz) {
            if (cx < 0 || cz < 0 || cx > 63 || cz > 63 || !placing::anchored_parts(base, cx, cz, &parts)) continue;
            for (const placing::Anchored& p : parts)
                if ((p.word & 0xfff) == L::kReaderPart)
                    return placing::part_at(base, p.cell & 0xfff, (p.cell >> 12) & 0xff, p.cell >> 20, true);
        }
    return 0;
}

// False: look again.
bool look(::Ctx* c, uint64_t base, bool last) {
    uint16_t at_door[3] = {}, at_machine[3] = {};
    const uint64_t door = at_point(c, base, L::kReaderDoorPoint, L::kReaderDoorPart, at_door);
    const uint64_t machine = at_point(c, base, L::kReaderMachinePoint, L::kReaderMachinePart, at_machine);
    const uint64_t reader = door && machine ? find_reader(base, at_door) : 0;
    if (!reader) {
        if (last)
            NXLOG_W(kTag, "story reader: not looked at, not found after %.0f s: door %s, machine %s, reader %s", kGiveUpSeconds,
                    there(base, door, at_door).c_str(), there(base, machine, at_machine).c_str(), door && machine ? "missing" : "not searched");
        return last;
    }
    const bool stuck = active(reader) && !active(door) && !active(machine);
    if (stuck) {
        // The same between a press and the end of its scene. The press comes before the notice that asks for the scene, hence two looks.
        const std::string busy = story_notices::scene_waits(L::kReaderScene) ? "its scene is asked for" : talks::taken();
        const bool again = g_seen_stuck;
        g_seen_stuck = busy.empty();
        if (!busy.empty() && !g_told_wait) {
            g_told_wait = true;
            NXLOG_I(kTag, "story reader: reader used, door shut, machine off: not touched while %s", busy.c_str());
        }
        if (!busy.empty() || !again) return false;
    }
    if (stuck) guest::call(c, base + L::kPartSetActive, reader, 0, 0, 0, 0, guest::scratch(c, 0x100));
    NXLOG_I(kTag, "story reader: reader %s, door %s, machine %s%s", stuck || active(reader) ? "used" : "not used", active(door) ? "open" : "shut",
            active(machine) ? "on" : "off",
            !stuck ? "" : active(reader) ? ": its scene never ended, and it could NOT be made unused" : ": its scene never ended, it can be used again");
    return true;
}

}  // namespace

bool machine_off(::Ctx* c, uint64_t base) { return state_at(c, base, L::kReaderMachinePoint, L::kReaderMachinePart, "machine") == State::Off; }

bool door_open(::Ctx* c, uint64_t base) { return state_at(c, base, L::kReaderDoorPoint, L::kReaderDoorPart, "door") == State::On; }

void game_frame(::Ctx* c, uint64_t base, bool stage_up) {
    const uint64_t now = qpc::now_ns();
    if (stage_up != g_up) {
        g_up = stage_up;
        g_open = stage_up && L::kPlacePoint && trip::stage(base) == L::kReaderStage;
        g_seen_stuck = g_told_wait = false;
        g_since_ns = now, g_last_ns = 0;
    }
    if (!g_open || (g_last_ns && static_cast<double>(now - g_last_ns) < kEverySeconds * 1e9)) return;
    g_last_ns = now;
    const bool last = static_cast<double>(now - g_since_ns) >= kGiveUpSeconds * 1e9;
    if (look(c, base, last)) g_open = false;   // once each time the area comes up
}

}  // namespace nxrt::games::pkp::world::server::story_reader
