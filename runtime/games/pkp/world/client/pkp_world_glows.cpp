// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the world's dig-spot glows (pkp_world_glows.h).
#include "world/client/pkp_world_glows.h"

#include <cstdio>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::client::glows {
namespace {

using proto::kTag;
namespace L = layout;

uint64_t g_base = 0, g_frames = 0, g_ended1 = 0, g_ended2 = 0, g_cuts = 0;
bool g_was_up = false;
double g_census_s = 0;

uint64_t manager() {
    const uint64_t fm = guest::deref(g_base + L::kDigSpotRoot);
    return fm && guest::ok(fm + L::kDigSpotManager, L::kSpots + L::kSpotCount * L::kSpotSize) ? fm + L::kDigSpotManager : 0;
}
uint64_t relic(uint64_t rm, uint32_t i) { return rm + uint64_t{i} * L::kRelicSize; }
uint64_t spot(uint64_t rm, uint32_t id) { return rm + L::kSpots + uint64_t{id - 1} * L::kSpotSize; }

void kill(::Ctx* c, uint64_t handle_at) {
    if (guest::rd<uint16_t>(handle_at) != L::kGlowNone) guest::call(c, g_base + L::kGlowKill, 0, handle_at);
    guest::wr<uint16_t>(handle_at, L::kGlowNone);
}

// 0x980ca0's list-1 clear (0x980ec8..): item word &= 1 << 31, count, drop id, glow, valid, +0x21, +0x25. The save is the server's.
void end_relic(::Ctx* c, uint64_t rm, uint32_t i, const char* why) {
    const uint64_t e = relic(rm, i);
    const int x = guest::rd<int16_t>(e + L::kRelicCell), y = guest::rd<int16_t>(e + L::kRelicCell + 2), z = guest::rd<int16_t>(e + L::kRelicCell + 4);
    guest::wr<uint32_t>(e + 8, guest::rd<uint32_t>(e + 8) & 0x80000000u);
    guest::wr<uint8_t>(e + 0xc, 0);
    guest::wr<uint16_t>(e + 0x10, 0);
    kill(c, e + L::kRelicGlow);
    guest::wr<uint8_t>(e + L::kRelicValid, 0);
    guest::wr<uint8_t>(e + 0x21, 0);
    guest::wr<uint8_t>(e + 0x25, 0);
    ++g_ended1;
    NXLOG_I(kTag, "glows: buried item %u at (%d, %d, %d) ended on this client (%s; %llu so far)", i, x, y, z, why,
            static_cast<unsigned long long>(g_ended1));
}

// 0x980ca0's list-2 clear (0x980f9c..): drop id, glow, stage, row, valid. The found bit is the server's.
void end_spot(::Ctx* c, uint64_t rm, uint32_t id, const char* why) {
    const uint64_t e = spot(rm, id);
    const unsigned row = guest::rd<uint16_t>(e + L::kSpotKey);
    guest::wr<uint16_t>(e, 0);
    kill(c, e + L::kSpotGlow);
    guest::wr<uint8_t>(e + L::kSpotStage, 0);
    guest::wr<uint16_t>(e + L::kSpotKey, 0);
    guest::wr<uint8_t>(e + L::kSpotValid, 0);
    ++g_ended2;
    NXLOG_I(kTag, "glows: story dig spot %u (row %u) ended on this client (%s; %llu so far)", id, row, why, static_cast<unsigned long long>(g_ended2));
}

uint8_t stage_now() {
    const uint64_t gs = guest::deref(g_base + L::kGameState);
    return gs && guest::ok(gs + L::kStateStage, 1) ? guest::rd<uint8_t>(gs + L::kStateStage) : 0xff;
}

void census(uint64_t rm, const char* when) {
    std::string l1, l2;
    unsigned n1 = 0, n2 = 0;
    char t[48];
    for (uint32_t i = 0; i < L::kRelicCount; ++i) {
        const uint64_t e = relic(rm, i);
        if (!guest::rd<uint8_t>(e + L::kRelicValid)) continue;
        if (++n1 <= 16) {
            std::snprintf(t, sizeof t, "%s%u@%d,%d,%d", l1.empty() ? "" : " ", i, guest::rd<int16_t>(e + L::kRelicCell),
                          guest::rd<int16_t>(e + L::kRelicCell + 2), guest::rd<int16_t>(e + L::kRelicCell + 4));
            l1 += t;
        }
    }
    for (uint32_t id = 1; id <= L::kSpotCount; ++id) {
        const uint64_t e = spot(rm, id);
        if (!guest::rd<uint8_t>(e + L::kSpotValid)) continue;
        ++n2;
        std::snprintf(t, sizeof t, "%s%u@stage %u", l2.empty() ? "" : " ", id, guest::rd<uint8_t>(e + L::kSpotStage));
        l2 += t;
    }
    NXLOG_I(kTag, "glows: census (%s, stage %u): buried items valid %u [%s%s], story dig spots valid %u [%s]; ended here %llu + %llu, cuts %llu",
            when, stage_now(), n1, l1.c_str(), n1 > 16 ? " ..." : "", n2, l2.c_str(), static_cast<unsigned long long>(g_ended1),
            static_cast<unsigned long long>(g_ended2), static_cast<unsigned long long>(g_cuts));
}

}  // namespace

void start(uint64_t base) {
    g_base = base;
    g_frames = g_ended1 = g_ended2 = g_cuts = 0;
    g_was_up = false;
    g_census_s = 0;
}

void stop() { g_base = 0; }

void on_removed(::Ctx* c, uint16_t x, uint16_t y, uint16_t z, bool applying, uint64_t from) {
    const uint64_t rm = g_base ? manager() : 0;
    ++g_cuts;
    unsigned l1 = 0, l2 = 0;
    if (rm) {
        for (uint32_t i = 0; i < L::kRelicCount; ++i) {
            const uint64_t e = relic(rm, i);
            if (guest::rd<uint8_t>(e + L::kRelicValid) && guest::rd<uint16_t>(e + L::kRelicCell) == x &&
                guest::rd<uint16_t>(e + L::kRelicCell + 2) == y && guest::rd<uint16_t>(e + L::kRelicCell + 4) == z) {
                end_relic(c, rm, i, "its cell was removed");
                ++l1;
            }
        }
        const uint8_t stage = stage_now();
        for (uint32_t id = 1; id <= L::kSpotCount; ++id) {
            const uint64_t e = spot(rm, id);
            if (!guest::rd<uint8_t>(e + L::kSpotValid) || guest::rd<uint8_t>(e + L::kSpotStage) != stage) continue;
            const uint64_t at = guest::call(c, g_base + L::kSpotCell, rm, id);
            if (static_cast<uint16_t>(at) == x && static_cast<uint16_t>(at >> 16) == y && static_cast<uint16_t>(at >> 32) == z) {
                end_spot(c, rm, id, "its cell was removed");
                ++l2;
            }
        }
    }
    NXLOG_I(kTag, "glows: 0x980ca0 cut at (%d, %d, %d) from 0x%llx (%s): %u buried items, %u story dig spots ended here%s (%llu cuts)",
            static_cast<int16_t>(x), static_cast<int16_t>(y), static_cast<int16_t>(z), static_cast<unsigned long long>(from),
            applying ? "the server's cell" : "NOT a server write", l1, l2, rm ? "" : " (no dig-spot manager)", static_cast<unsigned long long>(g_cuts));
}

void game_frame(::Ctx* c, bool stage_up, double now_s) {
    if (!g_base) return;
    if (!stage_up) {
        g_was_up = false;
        return;
    }
    const uint64_t rm = manager(), root = guest::deref(g_base + L::kSaveRoot);
    if (!rm || !root) return;
    if (!g_was_up || now_s - g_census_s > kCensusSeconds) {
        census(rm, g_was_up ? "periodic" : "stage up");
        g_census_s = now_s;
        g_was_up = true;
    }
    if (++g_frames % kReconcileFrames) return;
    for (uint32_t id = 1; id <= L::kSpotCount; ++id) {
        if (!guest::rd<uint8_t>(spot(rm, id) + L::kSpotValid)) continue;
        if ((guest::rd<uint8_t>(root + L::kSpotFound + (id >> 3)) >> (id & 7)) & 1) end_spot(c, rm, id, "the server set its found bit");
    }
    for (uint32_t i = 0; i < L::kRelicCount; ++i) {
        const uint64_t e = relic(rm, i), s = root + L::kRelicSave + uint64_t{i} * 8 + L::kRelicSaveCell;
        if (!guest::rd<uint8_t>(e + L::kRelicValid)) continue;
        if (guest::rd<uint16_t>(s) != guest::rd<uint16_t>(e + L::kRelicCell) || guest::rd<uint16_t>(s + 2) != guest::rd<uint16_t>(e + L::kRelicCell + 2) ||
            guest::rd<uint16_t>(s + 4) != guest::rd<uint16_t>(e + L::kRelicCell + 4))
            end_relic(c, rm, i, "the server's save entry no longer holds it");
    }
}

}  // namespace nxrt::games::pkp::world::client::glows
