// SPDX-License-Identifier: GPL-3.0-or-later
// World server: a story dig spot that was dug up while a task still waits for a find there is given back (pkp_world_spot_return.h).
// A bridge: a story spot is dug once (its found bit) and the game has no way to undo that. A task that waits for "something dug
// up inside this box" and missed the find (older co-op did not tell it online) can then never go on. Once per area, for each such
// box holding a dug story spot, the found bit is cleared and the game's own builder places the spot again. The bits are cleared
// for the build and set again for every other spot, so the net change is nothing where no task waits.
#include "world/server/pkp_world_spot_return.h"

#include <array>
#include <vector>

#include "core/pkp_contents_lists.h"
#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_habitats.h"

namespace nxrt::games::pkp::world::server::spot_return {
namespace {

using proto::kTag;
namespace L = layout;
namespace hb = world::habitats;

constexpr uint32_t kSettleFrames = 600;   // after the area is up: its contents have loaded and their records wait
constexpr uint32_t kRetryFrames = 300;    // no loaded content yet: look again

uint64_t g_base = 0;
uint32_t g_frames = 0;
int g_stage = -1;
bool g_done = false;

struct Box {
    int32_t lo[3], hi[3];
    uint32_t record;
};

// The game's own answer to "record id of this content is done": its condition [1, not negated, id].
bool record_done(::Ctx* c, uint32_t entry, uint32_t id) {
    const uint64_t at = guest::scratch(c, 0x200), leaf = at + 0x120, out = at + 0x100;
    guest::wr<uint32_t>(leaf, L::kCondRecordDone);
    guest::wr<uint32_t>(leaf + 4, 0);
    guest::wr<uint32_t>(leaf + 8, id);
    guest::wr<uint32_t>(out, 0);
    guest::wr<uint64_t>(out + 8, 0);
    guest::call_n<6>(c, g_base + L::kContentsConditionTrue, {0, entry, leaf, out, out + 8, 0}, at);
    return guest::rd<uint32_t>(out) != 0;
}

// The boxes of the records that wait for a dug find inside them. `loaded` counts the contents looked at.
std::vector<Box> waiting_boxes(::Ctx* c, uint64_t sc, uint32_t* loaded) {
    std::vector<Box> boxes;
    for (uint32_t e = 0; e < L::kContentsEntryCount; ++e) {
        const uint64_t entry = sc + L::kContentsEntries + e * L::kContentsEntrySize;
        if (!guest::ok(entry, L::kContentsEntrySize)) break;
        const uint32_t status = guest::rd<uint32_t>(entry + L::kContentsEntryStatus);
        const uint32_t n = guest::rd<uint32_t>(entry + L::kContentsEntryRecCount);
        if (status < L::kContentsEntryLoaded || status >= L::kContentsEntryAlive || n > L::kContentsPoolMax) continue;
        if (n) ++*loaded;
        for (uint32_t i = 0; i < n; ++i) {
            const uint64_t rec = guest::rd<uint64_t>(entry + L::kContentsEntryRecs + i * 8);
            if (!rec || !guest::ok(rec, L::kContentsPoolRecSize)) continue;
            if ((guest::rd<uint8_t>(rec + L::kContentsRecOff) & 3) || guest::rd<uint16_t>(rec + L::kContentsRecState)) continue;
            const uint64_t cond = guest::rd<uint64_t>(rec + L::kContentsRecCond);
            const auto any = [](uint64_t, uint64_t) { return true; };
            if (contentslists::each_leaf(cond, L::kCondDugFind, 16, any) != contentslists::Scan::Found) continue;
            const uint32_t record = guest::rd<uint32_t>(rec + L::kContentsRecId);
            if (record_done(c, e, record)) continue;
            contentslists::each_leaf(cond, L::kCondPlayerInArea, 32, [&](uint64_t at, uint64_t left) {
                if (left < 32) return false;
                Box b;
                for (unsigned k = 0; k < 3; ++k) {
                    b.lo[k] = guest::rd<int32_t>(at + 8 + 4 * k);
                    b.hi[k] = guest::rd<int32_t>(at + 20 + 4 * k);
                }
                b.record = record;
                NXLOG_I(kTag, "dig: record %u waits for a find in %d,%d,%d..%d,%d,%d", record, b.lo[0], b.lo[1], b.lo[2], b.hi[0], b.hi[1],
                        b.hi[2]);
                boxes.push_back(b);
                return true;
            });
        }
    }
    return boxes;
}

// The box is where a player stands to dig: the spot is under it, so height has some room.
bool inside(const Box& b, uint64_t cell) {
    const int32_t x = static_cast<int16_t>(cell), y = static_cast<int16_t>(cell >> 16), z = static_cast<int16_t>(cell >> 32);
    return x >= b.lo[0] && x <= b.hi[0] && y >= b.lo[1] - 2 && y <= b.hi[1] + 2 && z >= b.lo[2] && z <= b.hi[2];
}

// False while no content is loaded: nothing could be read.
bool give_back(::Ctx* c, uint64_t sc, uint8_t stage) {
    uint32_t loaded = 0;
    const std::vector<Box> boxes = waiting_boxes(c, sc, &loaded);
    if (!loaded) return false;
    if (boxes.empty()) return true;
    const uint64_t root = guest::deref(g_base + L::kSaveRoot), manager = guest::deref(g_base + L::kDigSpotRoot);
    const uint64_t rm = manager ? manager + L::kDigSpotManager : 0;
    if (!root || !rm || !guest::ok(rm + L::kSpots, uint64_t{L::kSpotCount} * L::kSpotSize) ||
        !guest::ok(root + L::kSpotFound, (L::kSpotCount >> 3) + 1))
        return true;
    uint32_t dug = 0;
    for (uint32_t id = 1; id <= L::kSpotCount; ++id)
        if (guest::rd<uint8_t>(root + L::kSpotFound + (id >> 3)) & (1u << (id & 7))) dug |= 1u << (id - 1);
    NXLOG_I(kTag, "dig: area %u, %u waiting boxes, dug story spots mask 0x%x", unsigned(stage), unsigned(boxes.size()), dug);
    if (!dug) return true;
    const auto mark = [&](uint32_t id, bool on) {
        const uint64_t at = root + L::kSpotFound + (id >> 3);
        const uint8_t bits = guest::rd<uint8_t>(at);
        guest::wr<uint8_t>(at, static_cast<uint8_t>(on ? bits | (1u << (id & 7)) : bits & ~(1u << (id & 7))));
    };
    // The builder places only spots not dug up: unmark them all, let it build, then mark again every one no task waits for.
    for (uint32_t id = 1; id <= L::kSpotCount; ++id)
        if (dug & (1u << (id - 1))) mark(id, false);
    guest::call(c, g_base + L::kSpotBuild, rm, 0, 0, 0, 0, guest::scratch(c, 0x200));
    for (uint32_t id = 1; id <= L::kSpotCount; ++id) {
        if (!(dug & (1u << (id - 1)))) continue;
        const uint64_t at = rm + L::kSpots + uint64_t{id - 1} * L::kSpotSize;
        const Box* wanted = nullptr;
        const bool placed = guest::rd<uint8_t>(at + L::kSpotValid) && guest::rd<uint8_t>(at + L::kSpotStage) == stage;
        uint64_t cell = 0;
        if (placed) {
            cell = guest::call(c, g_base + L::kSpotCell, rm, id, 0, 0, 0, guest::scratch(c, 0x200));
            for (const Box& b : boxes)
                if (inside(b, cell)) { wanted = &b; break; }
        }
        NXLOG_I(kTag, "dig: dug spot %u %s, cell %d,%d,%d, %s", id, placed ? "placed" : "not placed here",
                static_cast<int16_t>(cell), static_cast<int16_t>(cell >> 16), static_cast<int16_t>(cell >> 32),
                wanted ? "in a waiting box" : "not asked for");
        if (wanted)
            NXLOG_I(kTag, "dig: story spot %u given back, record %u still waits for a find there (area %u)", id, wanted->record,
                    unsigned(stage));
        else
            mark(id, true);
    }
    hb::clear_found_spots(c, g_base);   // the ones marked again: their entry and glow go, as after a dig
    return true;
}

}  // namespace

void start(uint64_t base) { g_base = L::kSpotBuild && L::kSpotCell && L::kSpotFound && L::kContentsConditionTrue ? base : 0; }

void stop() { g_base = 0; g_frames = 0; g_stage = -1; g_done = false; }

void game_frame(::Ctx* c, bool stage_up) {
    const uint64_t gm = g_base ? guest::deref(g_base + L::kGameState) : 0;
    const int stage = gm && stage_up ? guest::rd<uint8_t>(gm + L::kStateStage) : -1;
    if (stage != g_stage) { g_stage = stage; g_frames = 0; g_done = false; }
    if (stage < 0 || g_done || !(guest::rd<uint8_t>(gm + L::kStateStoryOn) & 1) || ++g_frames < kSettleFrames) return;
    const uint64_t sc = contentslists::scheduler(g_base);
    g_done = sc && give_back(c, sc, static_cast<uint8_t>(stage));
    if (!g_done) g_frames = kSettleFrames - kRetryFrames;
}

}  // namespace nxrt::games::pkp::world::server::spot_return
