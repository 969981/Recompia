// SPDX-License-Identifier: GPL-3.0-or-later
// World server: a card reader whose scene never came to its end (pkp_world_story_reader.h).
#include "world/server/pkp_world_story_reader.h"

#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_placing.h"
#include "world/shared/pkp_world_trip.h"

namespace nxrt::games::pkp::world::server::story_reader {
namespace {

using proto::kTag;
namespace L = layout;

constexpr double kEverySeconds = 1.0, kGiveUpSeconds = 30.0;   // the area's objects can come up after the area does
constexpr int kColumns = 2;                                    // the reader is in the same building as its door: this many columns around it

bool g_up = false, g_open = false;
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

bool on_at(::Ctx* c, uint64_t base, uint32_t point, uint16_t part) {
    if (!L::kPlacePoint || trip::stage(base) != L::kReaderStage) return false;
    uint16_t cell[3] = {};
    const uint64_t record = at_point(c, base, point, part, cell);
    return record && active(record);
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

// False while something is not there yet.
bool look(::Ctx* c, uint64_t base, bool last) {
    uint16_t at_door[3] = {}, at_machine[3] = {};
    const uint64_t door = at_point(c, base, L::kReaderDoorPoint, L::kReaderDoorPart, at_door);
    const uint64_t machine = at_point(c, base, L::kReaderMachinePoint, L::kReaderMachinePart, at_machine);
    const uint64_t reader = door && machine ? find_reader(base, at_door) : 0;
    if (!reader) {
        if (last)
            NXLOG_W(kTag, "story reader: not looked at, not found after %.0f s: door (%u,%u,%u) %s, machine (%u,%u,%u) %s, reader %s", kGiveUpSeconds,
                    unsigned(at_door[0]), unsigned(at_door[1]), unsigned(at_door[2]), door ? "found" : "missing", unsigned(at_machine[0]),
                    unsigned(at_machine[1]), unsigned(at_machine[2]), machine ? "found" : "missing", door && machine ? "missing" : "not searched");
        return false;
    }
    const bool stuck = active(reader) && !active(door) && !active(machine);
    if (stuck) guest::call(c, base + L::kPartSetActive, reader, 0, 0, 0, 0, guest::scratch(c, 0x100));
    NXLOG_I(kTag, "story reader: reader %s, door %s, machine %s%s", stuck || active(reader) ? "used" : "not used", active(door) ? "open" : "shut",
            active(machine) ? "on" : "off",
            !stuck ? "" : active(reader) ? ": its scene never ended, and it could NOT be made unused" : ": its scene never ended, it can be used again");
    return true;
}

}  // namespace

bool machine_on(::Ctx* c, uint64_t base) { return on_at(c, base, L::kReaderMachinePoint, L::kReaderMachinePart); }

bool door_open(::Ctx* c, uint64_t base) { return on_at(c, base, L::kReaderDoorPoint, L::kReaderDoorPart); }

void game_frame(::Ctx* c, uint64_t base, bool stage_up) {
    const uint64_t now = qpc::now_ns();
    if (stage_up != g_up) {
        g_up = stage_up;
        g_open = stage_up && L::kPlacePoint && trip::stage(base) == L::kReaderStage;
        g_since_ns = now, g_last_ns = 0;
    }
    if (!g_open || (g_last_ns && static_cast<double>(now - g_last_ns) < kEverySeconds * 1e9)) return;
    g_last_ns = now;
    const bool last = static_cast<double>(now - g_since_ns) >= kGiveUpSeconds * 1e9;
    if (look(c, base, last) || last) g_open = false;
}

}  // namespace nxrt::games::pkp::world::server::story_reader
