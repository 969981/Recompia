// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode (H8): Dream Island state and guest calls (pkp_world_dream.h).
#include "world/shared/pkp_world_dream.h"

#include <cstdio>
#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_trip.h"

namespace nxrt::games::pkp::world::dream {
namespace {

using proto::kTag;
namespace L = layout;

constexpr uint8_t kMagic[4] = {'P', 'K', 'P', 'D'};
constexpr uint16_t kSidecarVersion = 1;

uint64_t gen_obj(uint64_t base) {
    const uint64_t gm = trip::game_state(base);
    if (!gm) return 0;
    const uint64_t g = guest::rd<uint64_t>(gm + L::kDreamGenObj);
    return guest::ok(g + L::kDreamGenSeed, 8) ? g : 0;
}

uint64_t save_root(uint64_t base) {
    const uint64_t r = guest::rd<uint64_t>(base + L::kSaveRoot);
    return guest::ok(r + L::kDreamReturnStage, 1) ? r : 0;
}

}  // namespace

std::string describe(const State& s) {
    char b[160];
    std::snprintf(b, sizeof b, "seed 0x%08x theme %u themed %u param %u scale %.2f return stage %u", s.seed, s.theme, s.themed, s.param, s.scale,
                  s.return_stage);
    return b;
}

bool active(uint64_t base) {
    if (!base) return false;
    const int stg = trip::stage(base);
    if (stg == L::kStageDreamIsland) return true;
    if (stg != L::kStageDreamOffline) return false;
    const uint64_t gm = trip::game_state(base);
    // Not kGmDreamFlags: the game sets its bit 0 at every area load, so it is on in the free-build town as well.
    return gm && guest::ok(gm + L::kGmDreamOffline, 1) && guest::rd<uint8_t>(gm + L::kGmDreamOffline) != 0;
}

uint64_t island_state_ptr(uint64_t base) {
    const uint64_t root = guest::rd<uint64_t>(base + L::kDreamStateRoot);
    if (!guest::ok(root, 8)) return 0;
    const uint64_t obj = guest::rd<uint64_t>(root);
    const uint64_t st = obj ? obj + L::kDreamStateOffset : 0;
    return st && guest::ok(st, L::kDreamStateTarget + 1) ? st : 0;
}

uint8_t read_return_stage(uint64_t base) {
    const uint64_t r = save_root(base);
    if (!r) {
        NXLOG_W(kTag, "dream: read_return_stage: save root unavailable, falling back to stage 1");
        return 1;
    }
    const uint8_t s = guest::rd<uint8_t>(r + L::kDreamReturnStage);
    if (s >= 1 && s <= trip::kMaxStage && s != L::kStageDreamIsland) return s;
    NXLOG_W(kTag, "dream: R+0x%llx return stage %u is out of range (1..%u, != 0xb): falling back to stage 1",
            static_cast<unsigned long long>(L::kDreamReturnStage), s, trip::kMaxStage);
    return 1;
}

int raw_return_stage(uint64_t base) {
    const uint64_t r = save_root(base);
    return r ? guest::rd<uint8_t>(r + L::kDreamReturnStage) : -1;
}

uint32_t phase(uint64_t base) {
    const uint64_t st = island_state_ptr(base);
    return st ? guest::rd<uint32_t>(st + L::kDreamStatePhase) : UINT32_MAX;
}

void write_return_stage(uint64_t base, uint8_t stage) {
    const uint64_t r = save_root(base);
    if (!r || stage < 1 || stage > trip::kMaxStage || stage == L::kStageDreamIsland) return;
    guest::wr<uint8_t>(r + L::kDreamReturnStage, stage);
}

bool read_memory(uint64_t base, State* out) {
    const uint64_t g = gen_obj(base);
    const uint64_t st = island_state_ptr(base);
    if (!g && !st) return false;
    State s;
    if (g) {
        s.seed = guest::rd<uint32_t>(g + L::kDreamGenSeed);
        s.theme = guest::rd<uint16_t>(g + L::kDreamGenTheme);
        s.themed = guest::rd<uint8_t>(g + L::kDreamGenThemed);
    }
    if (st) {
        s.param = guest::rd<uint16_t>(st + L::kDreamStateParam);
        s.scale = guest::rd<float>(st + L::kDreamStateScale);
        if (!s.themed) s.themed = guest::rd<uint8_t>(st + L::kDreamStateThemed);
    }
    s.return_stage = read_return_stage(base);
    *out = s;
    return true;
}

bool apply_memory(uint64_t base, const State& s, const char* who) {
    const uint64_t g = gen_obj(base);
    const uint64_t st = island_state_ptr(base);
    if (g) {
        guest::wr<uint32_t>(g + L::kDreamGenSeed, s.seed);
        guest::wr<uint16_t>(g + L::kDreamGenTheme, s.theme);
        guest::wr<uint8_t>(g + L::kDreamGenThemed, s.themed ? 1 : 0);
    }
    if (st) {
        guest::wr<uint16_t>(st + L::kDreamStateParam, s.param);
        guest::wr<float>(st + L::kDreamStateScale, s.scale > 0.0f ? s.scale : 1.0f);
        // Loader state 11 takes the themed generator path iff *(islandState + kDreamStateThemed) != 0, and the unthemed path
        // when it is 0. Writing 1 for theme == 0 makes the themed entry fail with phase 0x11.
        guest::wr<uint8_t>(st + L::kDreamStateThemed, (s.themed || s.theme != 0) ? 1 : 0);
        // islandState + kDreamStateTarget is the return stage (populated from R + kDreamReturnStage).
        guest::wr<uint8_t>(st + L::kDreamStateTarget, s.return_stage ? s.return_stage : 1);
    }
    write_return_stage(base, s.return_stage);
    NXLOG_I(kTag, "%s dream: applied state to memory (%s; gen %d state %d)", who, describe(s).c_str(), g ? 1 : 0, st ? 1 : 0);
    return g != 0 || st != 0;
}

uint8_t resolve_theme(::Ctx* c, uint64_t base, uint16_t theme) {
    if (!c || !base || !L::kDreamThemeResolve) return 0xff;
    const uint64_t sp = guest::scratch(c);
    guest::wr<uint16_t>(sp + 0x10, 0);
    return static_cast<uint8_t>(guest::call(c, base + L::kDreamThemeResolve, theme, sp + 0x10, 0, 0, 0, sp) & 0xff);
}

std::vector<uint8_t> encode_sidecar(const State& s) {
    proto::Writer w;
    w.bytes(kMagic, 4).u16(kSidecarVersion).u32(s.seed).u16(s.theme).u8(s.themed).u16(s.param).f32(s.scale).u8(s.return_stage);
    return std::move(w.b);
}

bool decode_sidecar(const uint8_t* data, size_t n, State* out, std::string* why) {
    proto::Reader r(data, n);
    uint8_t m[4] = {};
    r.bytes(m, 4);
    const uint16_t ver = r.u16();
    State s;
    s.seed = r.u32();
    s.theme = r.u16();
    s.themed = r.u8();
    s.param = r.u16();
    s.scale = r.f32();
    s.return_stage = r.u8();
    if (!r.done() || std::memcmp(m, kMagic, 4) != 0 || ver != kSidecarVersion) {
        if (why) *why = "invalid dream state sidecar (len " + std::to_string(n) + ", ver " + std::to_string(ver) + ")";
        return false;
    }
    if (s.return_stage < 1 || s.return_stage > trip::kMaxStage || s.return_stage == L::kStageDreamIsland) s.return_stage = 1;
    *out = s;
    return true;
}

}  // namespace nxrt::games::pkp::world::dream
