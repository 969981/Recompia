// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer, the graphics memory pools for render sizes above the console's (pkp_gfx_heap.h). Addresses are offsets in `main` of the
// 2.0.1 update; the sites are in recomp/games/pkp/main.sites.
//
// The game's graphics init (0x1793db0, x1 = a config) creates its NVN memory pools from a fixed config that 0x112ec80 builds on its stack
// and passes at 0x112f008 (x1 = sp+8): the general pool (flags 0x22) u64 at sp+0x40 = 0x14c00000 (332 MiB), the render-target pool
// (flags 0xa2) at sp+0xa0 = 0xdac00000 (3500 MiB), the shader pool at sp+0xd0. Pool storage comes from a game heap whose size the
// memory-config callback 0x112fae4 sets: u64 0x137c07008 at [x3+0x48] (exactly the five pools, 332 + 3500 + 256 + 500 + 400 MiB, plus
// 0x7008) before it branches on at 0x112fb08 (x3 still the struct). Per-pixel buffers of the render size live in the general pool (at 3840x2160
// twelve 1D buffers of 0x40bf00 x 4 B, among others): with play mode's targets about 3800x2140 and up it was ~1 MB short, an allocation failed, the game backed
// out of its init and its teardown unmounted "save" twice (svcBreak, fs 2002-6905; fork #49).
// High-water marks at boot (render size: general / RT): 1920x1080 223.7 / 937.6 MiB, 2560x1440 262.9 / 1179.3, 3712x2088 330.6 / 1788.8:
// the general pool grows ~17-24 B per pixel, the RT pool ~150. Start-up is all those marks cover: the first world load (after the loading
// jumping loading screen) needs more of both pools, by an amount nobody has measured. With the first plan (general +28 B per pixel, the RT
// pool grown only past 937.6 MiB + 160 B per extra pixel + 1 GiB, so left at 3500 MiB at 4K) a 3840x2160 render size started up, then the
// world load never finished (#164: a 1920x1080 window at 200%) or crashed on a null pointer right after its first world frame (#119: a 4K
// window; the general pool already past 384 of its 499 MiB). 2560x1440 runs, and a window on a 4K monitor renders a little below
// 3840x2160 (its client area is smaller), so it runs too. Neither log tells which pool ran out, so both now grow with margin:
//   general  +56 B per pixel above 1920x1080 (twice the start-up rate: +332 MiB at 4K);
//   RT       +160 B per pixel, so it keeps the console's headroom above start-up, up to kPoolCap (+595 MiB on 2.0.1).
// The arena grows by the sum (a pool grown alone fails its storage allocation). At 1920x1080 and below nothing is hooked.
// kPoolCap keeps the RT pool under 4 GiB to save memory, not because of the game: its pool allocator, that allocator's callers and the NVN
// calls keep offsets and sizes in 64 bits on both versions. The cap cuts the rate above from 2880x1620 up on 3.0.0 (3264x1836 on 2.0.1), by
// 555 MiB at 3840x2160 (355 on 2.0.1). A town at 3840x2160 on 3.0.0 passes 99 % of the capped pool, and the first resource that no longer fits
// stops the game's loader for good (#1305). So the pool gets what the cap took off (rt_cut) where the computer has the memory for it
// (full_pool_refused). That commits nothing more: the pool comes out of the game's heap, which is committed whole when the game sizes it.
// Game targets are also held to 3840x2160 pixels, the largest size known to load the world. Above it the start-up rate no longer holds:
// a 4K window at 133% (5088x2862) and at 200% (clamped to 5312x2988) both filled the 4095 MiB RT pool to 99% on the title screen (the
// estimate was ~2.7 GiB), and the world load then waited on the loading screen for good. Larger render scales are clamped to the
// same pixel count (the back end still scales the picture to the window).
#include "render/pkp_gfx_heap.h"
#include "core/pkp_game_version.h"
#include "core/pkp_guest.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>

#include "nxrt/hooks.h"
#include "nxrt/host_device.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "nxrt/nvn_backend.h"
#include "nxrt/nxmodule.h"
#include "nxrt/platform_facts.h"
#include "nxrt/svc.h"
#include "play_display.h"

namespace nxrt::games::pkp {

namespace {

constexpr const char* kTag = "pkp";

constexpr uint64_t kPassConfig = M(0x12754d8);     // mid: 0x112ec80 calling the graphics init 0x1793db0 (x1 = sp+8, the config)
constexpr uint64_t kArenaConfig = M(0x1275fd8);    // mid: the memory-config callback 0x112fae4 branching on (x3 = the struct)
constexpr uint64_t kGeneralOff = 0x40, kRtOff = 0xa0;   // from sp at kPassConfig
constexpr uint64_t kArenaOff = 0x48;                    // from x3 at kArenaConfig

constexpr uint64_t kMiB = 1ull << 20;
// The game sets its heap to the told memory less this (3.0.0, every SetHeapSize log line on a phone; 2.0.1a: the same line shows it)
constexpr uint64_t kGameHeapKept = 144 * kMiB;
// 3.0.0 grew the render-target pool to 3700 MiB (`mov w9, #0xe7400000` at 0x1275400) and the arena by the same 200 MiB
// (0x144407008 at 0x1275fb4..0x1275fcc); the general pool is unchanged.
constexpr uint64_t kGeneralPool = 0x14c00000ull, kRtPool = V300(0xe7400000ull, 0xdac00000ull), kArena = V300(0x144407008ull, 0x137c07008ull);
constexpr uint64_t kPoolCap = 0xfff00000ull;
// rt_cut is for graphics cards from 8 GB up (they report a little less: 7957 MiB), and has to leave this much of the game's heap free after the
// five regions, about what a phone's default settings leave on 3.0.0 at 1920x1080 (284 MiB). log_heap_left shows what the game takes of it.
constexpr uint64_t kFullPoolVideoMemory = 7 * 1024 * kMiB, kHeapLeft = 288 * kMiB;
constexpr int64_t kConsolePixels = 1920ll * 1080;
constexpr int64_t kMaxPixels = 3840ll * 2160;       // the largest game target size known to load the world (see the top of this file)
constexpr uint64_t kGeneralPerPixel = 56;
constexpr uint64_t kRtPerPixel = 160, kRtAt1080 = 9376ull * kMiB / 10, kRtMargin = 1024 * kMiB;

uint64_t round_up_mib(uint64_t v) { return (v + kMiB - 1) / kMiB * kMiB; }

GfxHeapPlan plan_for(int w, int h) {
    GfxHeapPlan p;
    p.w = w;
    p.h = h;
    const uint64_t dpx = static_cast<uint64_t>(std::max<int64_t>(0, static_cast<int64_t>(w) * h - kConsolePixels));
    p.extra_general = round_up_mib(kGeneralPerPixel * dpx);
    // the console's headroom kept (3500 MiB + the extra targets), up to the cap; never less than start-up use + 1 GiB (fits() checks that)
    const uint64_t rt_full = kRtPool + round_up_mib(kRtPerPixel * dpx), rt_want = std::min(rt_full, kPoolCap);
    const uint64_t rt_need = round_up_mib(kRtAt1080 + kRtPerPixel * dpx + kRtMargin);
    const uint64_t rt = std::max(rt_want, rt_need);
    p.extra_rt = rt > kRtPool ? rt - kRtPool : 0;
    p.general = kGeneralPool + p.extra_general;
    p.rt = kRtPool + p.extra_rt;
    p.arena = kArena + p.extra_general + p.extra_rt;
    p.rt_cut = rt_full > p.rt ? rt_full - p.rt : 0;
    return p;
}

bool fits(const GfxHeapPlan& p) {
    return p.general <= kPoolCap && p.rt <= kPoolCap && static_cast<int64_t>(p.w) * p.h <= kMaxPixels;
}

struct Heap {
    GfxHeapPlan plan;                           // fixed before the guest boots; both hooks read it
    std::atomic<uint64_t> rt{0};                // the render-target pool's size: the plan's, or with rt_cut (hook_arena_config, which runs first)
    std::atomic<bool> warned_cfg{false}, warned_arena{false};
    std::atomic<uint64_t> cfg_calls{0}, arena_calls{0};
};
Heap& heap() {
    static Heap h;
    return h;
}

using guest::rd;
using guest::wr;

int hook_pass_config(::Ctx* c, uint64_t, void*) {
    Heap& hp = heap();
    const uint64_t sp = c->x[31];
    if (!mem::is_mapped(sp + kGeneralOff, kRtOff - kGeneralOff + 8)) return 0;
    const uint64_t g = rd<uint64_t>(sp + kGeneralOff), rt = rd<uint64_t>(sp + kRtOff);
    if (g != kGeneralPool || rt != kRtPool) {
        if (!hp.warned_cfg.exchange(true))
            NXLOG_W(kTag, "graphics pools: unexpected config (general 0x%llx, render targets 0x%llx), left alone", static_cast<unsigned long long>(g),
                    static_cast<unsigned long long>(rt));
        return 0;
    }
    wr<uint64_t>(sp + kGeneralOff, hp.plan.general);
    const uint64_t rt_new = hp.rt.load();
    wr<uint64_t>(sp + kRtOff, rt_new);
    if (hp.cfg_calls.fetch_add(1) == 0)
        NXLOG_I(kTag, "graphics pools: general %llu MiB, render targets %llu MiB", static_cast<unsigned long long>(hp.plan.general / kMiB),
                static_cast<unsigned long long>(rt_new / kMiB));
    return 0;
}

// Why this computer keeps the capped render-target pool; null when it can have rt_cut. `regions`: the five regions with it.
const char* full_pool_refused(uint64_t rt, uint64_t video, uint64_t regions, uint64_t game_heap) {
    if (facts::kPhone || host_is_handheld()) return "a phone or handheld";
    if (video < kFullPoolVideoMemory) return "not a graphics card with 8 GB or more";
    if (!nvn::backend_pool_in_parts(rt)) return "the pool would be a single import";
    if (regions + kHeapLeft > game_heap) return "it does not fit the game's heap";
    return nullptr;
}

// The five regions main+0x249600 allocates in turn, in the game's struct `cfg`: size, alignment at +0x18 steps. The first that fails ends init.
constexpr uint64_t kRegions = 5, kRegionStep = 0x18;

// Grows the arena in `cfg` (the plan's) and the render-target pool by rt_cut where this computer can have it.
void lift_cap(Heap& hp, uint64_t cfg) {
    const uint64_t game_heap = svc_current_heap_size(), cut = hp.plan.rt_cut;
    if (!cut || !mem::is_mapped(cfg, kRegions * kRegionStep)) return;
    uint64_t regions = 0;
    for (uint64_t i = 0; i < kRegions; ++i) regions += rd<uint64_t>(cfg + i * kRegionStep);
    const uint64_t rt = hp.plan.rt + cut, video = play::discrete_video_memory();
    const char* refused = full_pool_refused(rt, video, regions + cut, game_heap);
    if (!refused) {
        hp.rt.store(rt);
        wr<uint64_t>(cfg + kArenaOff, hp.plan.arena + cut);
    }
    NXLOG_I(kTag, "graphics pools: %dx%d targets want %llu MiB of render targets: %s, %llu MiB used (graphics card memory %llu MiB, the regions %llu of the game heap's %llu MiB)",
            hp.plan.w, hp.plan.h, static_cast<unsigned long long>(rt / kMiB), refused ? refused : "it fits",
            static_cast<unsigned long long>(hp.rt.load() / kMiB), static_cast<unsigned long long>(video / kMiB),
            static_cast<unsigned long long>((regions + (refused ? 0 : cut)) / kMiB), static_cast<unsigned long long>(game_heap / kMiB));
}

int hook_arena_config(::Ctx* c, uint64_t, void*) {
    Heap& hp = heap();
    const uint64_t a = c->x[3] + kArenaOff;
    if (!c->x[3] || !mem::is_mapped(a, 8)) return 0;
    const uint64_t v = rd<uint64_t>(a);
    if (v != kArena) {
        if (!hp.warned_arena.exchange(true))
            NXLOG_W(kTag, "graphics arena: unexpected size 0x%llx, left alone", static_cast<unsigned long long>(v));
        return 0;
    }
    wr<uint64_t>(a, hp.plan.arena + (hp.rt.load() - hp.plan.rt));
    if (hp.arena_calls.fetch_add(1) == 0) {
        lift_cap(hp, c->x[3]);
        // #1289: the game's init fails when the arena does not fit the heap it set from the told memory
        NXLOG_I(kTag, "graphics arena: 0x%llx bytes (game heap %llu MiB, told memory %llu MiB)", static_cast<unsigned long long>(rd<uint64_t>(a)),
                static_cast<unsigned long long>(svc_current_heap_size() >> 20), static_cast<unsigned long long>(svc_total_memory() >> 20));
        for (uint64_t i = 0; i < kRegions; ++i) {
            const uint64_t r = c->x[3] + i * kRegionStep;
            if (!mem::is_mapped(r, 16)) break;
            NXLOG_I(kTag, "graphics arena: region %llu: %llu MiB (0x%llx), alignment 0x%llx", static_cast<unsigned long long>(i),
                    static_cast<unsigned long long>(rd<uint64_t>(r) >> 20), static_cast<unsigned long long>(rd<uint64_t>(r)),
                    static_cast<unsigned long long>(rd<uint64_t>(r + 8)));
        }
    }
    return 0;
}

// The game's malloc (nn::mem::StandardAllocator, set up over the whole heap at main+0x128a7d0). The five regions come out of it, so its free
// bytes are what the rest of the game has left.
constexpr uint64_t kMallocHeap = V300(0x3854b70ull, 0x36cbe00ull);

struct HeapLeft {
    uint64_t base = 0, free_fn = 0, block_fn = 0;   // main; the sdk's GetTotalFreeSize and GetAllocatableSize
    uint64_t lowest = UINT64_MAX;                   // at the last line
    std::chrono::steady_clock::time_point next{};
};
HeapLeft& heap_left() {   // the game thread, after install
    static HeapLeft s;
    return s;
}

void install_heap_left(const FeatureInstall& in) { heap_left().base = in.base; }

// Once a minute at most: a line when the free bytes are at least 4 MiB below the last line's. Each query takes the allocator's lock and walks
// its list of blocks, without touching the blocks.
void log_heap_left(::Ctx* c) {
    HeapLeft& s = heap_left();
    const auto now = std::chrono::steady_clock::now();
    if (now < s.next) return;
    s.next = now + std::chrono::minutes(1);
    if (!s.free_fn) s.free_fn = nxmodule_find_export("_ZNK2nn3mem17StandardAllocator16GetTotalFreeSizeEv");
    if (!s.block_fn) s.block_fn = nxmodule_find_export("_ZNK2nn3mem17StandardAllocator18GetAllocatableSizeEv");
    if (!s.free_fn || !s.block_fn) return;
    const uint64_t left = guest::call(c, s.free_fn, s.base + kMallocHeap);
    if (s.lowest != UINT64_MAX && left + 4 * kMiB > s.lowest) return;
    s.lowest = left;
    NXLOG_I(kTag, "game heap: %llu MiB left beside the memory regions, the lowest so far (largest block %llu MiB, heap %llu MiB)",
            static_cast<unsigned long long>(left / kMiB), static_cast<unsigned long long>(guest::call(c, s.block_fn, s.base + kMallocHeap) / kMiB),
            static_cast<unsigned long long>(svc_current_heap_size() / kMiB));
}

void remove_heap_left() { heap_left() = HeapLeft{}; }

}  // namespace

const Feature kGfxHeapFeature = {
    .name = "gfx_heap",
    .install = &install_heap_left,
    .remove = &remove_heap_left,
    .game_frame = &log_heap_left,
};

GfxHeapPlan gfx_heap_plan(int w, int h) {
    GfxHeapPlan p = plan_for(w, h);
    if (fits(p) || w <= 0 || h <= 0) return p;
    // the largest size of the same shape that fits: a 16:9 size in whole 32x18 steps (as pick_size makes them), any other in even sides
    const bool s169 = static_cast<int64_t>(w) * 9 == static_cast<int64_t>(h) * 16 && h % 18 == 0;
    const int step = s169 ? 18 : 2;
    for (int ch = h / step * step; ch >= step; ch -= step) {
        const int cw = s169 ? ch * 16 / 9 : static_cast<int>(std::lround(static_cast<double>(ch) * w / h)) & ~1;
        GfxHeapPlan q = plan_for(cw, ch);
        if (fits(q)) {
            q.clamped = true;
            return q;
        }
    }
    return plan_for(1920, 1080);   // not reached: any shape at 1080 lines fits
}

void gfx_heap_install(uint64_t base, const GfxHeapPlan& plan, HookSet& hooks) {
    Heap& hp = heap();
    hp.plan = plan;
    hp.rt.store(plan.rt);
    if (plan.extra_general == 0 && plan.extra_rt == 0) {
        NXLOG_I(kTag, "graphics pools: the console's (game targets %dx%d), not hooked", plan.w, plan.h);
        return;
    }
    hooks.add_mid(base + kPassConfig, &hook_pass_config);
    hooks.add_mid(base + kArenaConfig, &hook_arena_config);
    // #1289: the arena comes out of the heap the game sets from the told memory; a told memory sized for the console's arena
    // (phones' app_memory_mb) left the init's last region short and the game quit at boot, so the told memory grows with the arena.
    // The game sets its heap to the told memory less kGameHeapKept, and SetHeapSize fails past the heap section: the growth stops there
    // (an app_memory_mb raised by hand, the #1289 workaround, keeps booting as before).
    const uint64_t told = svc_total_memory(), section = mem::heap_planned(), grow = plan.extra_general + plan.extra_rt;
    const uint64_t room = !section ? grow : section + kGameHeapKept > told ? section + kGameHeapKept - told : 0;
    if (grow > room)
        NXLOG_W(kTag, "told memory: +%llu MiB of the +%llu MiB the arena needs fit the %llu MiB heap section; raise [memory] heap_gb",
                static_cast<unsigned long long>(room / kMiB), static_cast<unsigned long long>(grow / kMiB),
                static_cast<unsigned long long>(section / kMiB));
    svc_add_total_memory(std::min(grow, room), "the grown graphics arena");
    NXLOG_I(kTag, "graphics pools for %dx%d game targets: general +%llu MiB (%llu MiB), render targets +%llu MiB (%llu MiB), arena 0x%llx (+%llu MiB)",
            plan.w, plan.h, static_cast<unsigned long long>(plan.extra_general / kMiB), static_cast<unsigned long long>(plan.general / kMiB),
            static_cast<unsigned long long>(plan.extra_rt / kMiB), static_cast<unsigned long long>(plan.rt / kMiB),
            static_cast<unsigned long long>(plan.arena), static_cast<unsigned long long>((plan.extra_general + plan.extra_rt) / kMiB));
}

}  // namespace nxrt::games::pkp
