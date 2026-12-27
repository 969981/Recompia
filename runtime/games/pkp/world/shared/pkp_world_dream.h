// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode (H8): Dream Island state and guest calls (modding-docs world-server/re/DREAM-ISLAND-WS-RE.md).
// The game keeps Dream Island's seed/theme/themed only in memory (*(GM + kDreamGenObj) + kDreamGenSeed/Theme/Themed) and its
// manager parameters only in memory (islandState = *(main + kDreamStateRoot) + kDreamStateOffset), while the return stage lives
// in CMNDAT at R + kDreamReturnStage. The server carries the memory-only state alongside CMNDAT.BIN in its travel snapshot
// (/G00/DREAMSTATE.BIN). The land is in STGDAT12.BIN, the area file the island shares with the free-build town: a player's game shows the
// island in that file and never builds it again. CMNDAT.BIN names the return stage as the area to start in.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct Ctx;

namespace nxrt::games::pkp::world::dream {

inline constexpr const char* kSidecarPath = "/G00/DREAMSTATE.BIN";

struct State {
    uint32_t seed = 0;
    uint16_t theme = 0;
    uint8_t themed = 0;
    uint16_t param = 0;       // islandState + kDreamStateParam (from 0x9a4b28)
    float scale = 1.0f;       // islandState + kDreamStateScale (from 0x9a4b28, default 1.0)
    uint8_t return_stage = 1; // R + kDreamReturnStage (the area we left)
};

std::string describe(const State& s);

// Guest memory reads / writes (game thread or plain reads while GM exists).
bool active(uint64_t base);                   // true when on Dream Island (stage 0xb, or 0xc loaded with the dream mark; without it 0xc is the free-build town)
uint64_t island_state_ptr(uint64_t base);   // *(main + kDreamStateRoot) + kDreamStateOffset, or 0
uint8_t read_return_stage(uint64_t base);   // R + kDreamReturnStage (falls back to 1 if invalid or 0xb)
int raw_return_stage(uint64_t base);        // the same as it stands, -1: not readable
uint32_t phase(uint64_t base);              // the step of the game's own island state, UINT32_MAX: none
void write_return_stage(uint64_t base, uint8_t stage);
bool read_memory(uint64_t base, State* out);
bool apply_memory(uint64_t base, const State& s, const char* who);

// Resolves a doll theme item id through the game's own table check (1..31 = valid & unlocked, 0 = invalid/locked, 0xff = unavailable).
uint8_t resolve_theme(::Ctx* c, uint64_t base, uint16_t theme);

// Sidecar binary codec (24 bytes: magic "PKPD", u16 version 1, State fields).
std::vector<uint8_t> encode_sidecar(const State& s);
bool decode_sidecar(const uint8_t* data, size_t n, State* out, std::string* why = nullptr);
}  // namespace nxrt::games::pkp::world::dream
