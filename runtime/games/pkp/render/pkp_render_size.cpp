// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer, play mode: native render resolution (pkp_play.h; split out of pkp_play.cpp). Offsets in `main` of the 2.0.1 update.
//
// Render resolution. KTGL's dynamic-resolution manager (the object at [0x35618d0]) sizes everything from a level table of 34 sizes
// (0x2849658 widths, 0x28496e0 heights: 960x540 + 32x18 per level, then 2560x1440, 3840x2160, 7680x4320), read only through two getters
// (0x1129990 width, 0x11299d0 height). At start it is set up with level 30 (1920x1080) as the target size (the swap chain, the scene and UI
// targets: manager +16/+20, copied to +72/+76 which the window set-up and every pass read) and as the largest scene size (+24/+28). Each frame
// it picks a lower level when the GPU is late (docked tables top out at level 30) and scales by a quality factor, giving the scene's viewport
// (+32/+36). The hooks: the two getters answer the configured size for level 30 and scale the levels below it in proportion (so the
// game's own dynamic resolution still steps down smoothly from the new top), the fallbacks 0x1129980 / 0x11299c0 (1920 / 1080 while the
// manager does not exist yet) answer the same size, and the per-frame copy of the parameters (0x22d1e0) gets the full size as the viewport
// while [display] dynamic_resolution is off. The scene passes keep viewports authored for 1920x1080: the command context's SetViewport(s)
// (0x17b509c / 0x17b5240, which also derive the 2/w, -2/h screen constants from the rect) get the target's size, and the render thread's
// replay (0x17b6c98) stretches what still arrives sized for 1920x1080. The internal size is fixed at start (the targets are created once).
// The terrain occlusion pass's copy into its fixed 80x45 targets takes its source rect from a viewport recorded as 1920x1080;
// hook_record_viewports below gives that record the target's size (without the right source rect, a hard-edged dark patch showed on the
// ground). [pkp] render_override (default 1 since the
// 2026-11-02 run confirmed that fix; 0 = the game's 1080p layout) switches all of it on.
#include "input/pkp_play_internal.h"
#include "render/pkp_gfx_heap.h"
#include "core/pkp_settings.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>

#include "nxrt/config.h"
#include "nxrt/extras.h"
#include "nxrt/gfx_tuning.h"
#include "nxrt/hooks.h"
#include "nxrt/host_device.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "nxrt/platform_facts.h"
#include "nxrt/vr.h"
#include "play_display.h"
#include "render/pkp_phone_res.h"
#include "render/pkp_photo_shot.h"

namespace nxrt::games::pkp::play_detail {

// ---- render resolution ----
// Phones: a scene below the game's lowest level (level 0, half the targets). Every reader of the level sizes goes through the getters
// below, so level 0 answers the smaller size while it is set (percent of the targets per side, 0 = off) and the level and the size the
// manager holds still agree. Measured clean on the desktop down to 25 % of the targets.
struct SubLevel { std::atomic<float> w{0.f}, h{0.f}; };
inline SubLevel& sub_level_pct() {
    static SubLevel pct;
    return pct;
}
// The scene's percent of the targets per side. In a headset's views inside the world the 16:9 picture covers nearly as much up and down as
// to the sides (nxrt/vr.h kViewTan*): the same number of pixels, spread so that they are square in the player's view.
struct ScenePct { float w, h; };
ScenePct scene_pct(int pct) {
    // The Table's picture takes in only the model (vr::Stage::reach): that much less of it, and 1.2 times the other views' pixels a degree
    const float table = vr::view() == vr::View::Table ? std::min(0.12f * static_cast<float>(vr::reach()), 1.f) : 1.f;
    const float p = static_cast<float>(pct) * (pct < 100 && vr::inside() ? table : 1.f);   // 100: a photo
    if (pct >= 100 || !vr::inside()) {
        // In a headset the scene's rows are a multiple of 18, so 16:9 gives whole, even columns. Some passes
        // take their width from the height, cut to whole pixels: 728 rows gave 1294 of the 1296 columns, and the upscaler drew those out over
        // the picture, up to 4.4 of 2880 pixels to the right of its own depth, by which the eyes are made.
        const int full = st().h.load(std::memory_order_relaxed);
        if (pct >= 100 || full < 36 || !vr::headset()) return {p, p};
        const float r = std::max(1.f, std::round(static_cast<float>(full) * p / 1800.f)) * 1800.f / static_cast<float>(full);
        return {r, r};
    }
    const float h = std::min(100.f, p * std::sqrt(vr::kViewTanY / vr::kViewTanX * static_cast<float>(kTableW) / static_cast<float>(kTableH)));
    return {p * p / h, h};
}
// A phone's resolution (render/pkp_phone_res.h): the ceiling the targets were made at, the highest percent at all and the screen, set
// once at start (phone_res_install).
std::atomic<int> g_ph_ceiling{100}, g_ph_max{100}, g_ph_win_w{0}, g_ph_win_h{0};

// The render scale of a phone's targets (tw x th at scale 1) and, the first time, [pkp] resolution from the keys before it. The live
// percent then picks the scene's part of those targets (phone_scene_pct). The targets are made at the whole screen, so every percent is
// live: measured on the desktop (a near-square window), a scene part of larger targets cost no more GPU time than targets of the scene's own size at
// 62 % (50.7 / 49.0 against 49.7 ms a frame, within the runs' spread), and targets made small cost much more (25 % as targets at a 0.28
// scale: 50 to 100 ms a frame; as 25 % of screen-scale targets: 19 ms). Under [gfx] present_scale (the low-memory profile's 75, the swapchain's share
// of the screen) they are made at the player's percent instead, at least 50 % and at most that share, to keep memory (about 140 bytes per
// pixel of the targets: a 4-megapixel screen is about 560 MiB of them); a higher percent then applies at the next start.
float phone_res_install(const play::DisplaySettings& d, int window_w, int window_h, int tw, int th, int base_w) {
    const int top = static_cast<int>(std::clamp<int64_t>(config_get_int("gfx", "present_scale", 100), 25, 100));
    g_ph_max.store(top);
    g_ph_win_w.store(window_w);
    g_ph_win_h.store(window_h);
    if (settings::get_int(settings::Key::Resolution) <= 0) {
        // [display] render_scale (percent of the game's targets, auto = 100) x [upscale] scene_scale, as a share of the screen: the same
        // pixels as before, on the targets' width before they took the screen's (base_w: a near-square inner screen at 70 and 100 is
        // 1344 of 1920, so 62 % of that screen's width)
        const int rs = d.render_scale > 0 ? d.render_scale : 100, ss = extras::upscale_scene_scale_player();
        const int pct = std::clamp(static_cast<int>(std::lround(rs * ss / 100.0 * base_w / std::max(1, window_w))), kPhoneResMin, 100);
        settings::set_int(settings::Key::Resolution, pct);
        NXLOG_I(kTag, "resolution: %d%% of the screen, from [display] render_scale %d and [upscale] scene_scale %d (the keys before [pkp] resolution)", pct, rs, ss);
    }
    if (settings::get_int(settings::Key::SceneUpscaler) == 2) {   // bicubic, no longer offered: the Upscaler row shows it as SGSR
        settings::set_int(settings::Key::SceneUpscaler, 1);
        NXLOG_I(kTag, "scene upscaler: bicubic (an earlier build's 2) is now SGSR");
    }
    // SGSR 2 and FSR 3 are not offered on the low-memory profile (extras low_memory_phone), nor FSR 3 in a build without the FidelityFX SDK: a
    // stored sgsr2 / fsr3 runs as Off there, so SGSR takes its place
    const extras::UpscaleMode stored = play::current_settings().extras.upscale.mode;
    const bool no_fsr3 = stored == extras::UpscaleMode::Fsr3 && !extras::upscale_mode_available(extras::UpscaleMode::Fsr3);
    if (((extras::low_memory_phone() && (stored == extras::UpscaleMode::Sgsr2 || stored == extras::UpscaleMode::Fsr3)) || no_fsr3) &&
        settings::get_int(settings::Key::SceneUpscaler) == 0) {
        settings::set_int(settings::Key::SceneUpscaler, 1);
        NXLOG_I(kTag, "scene upscaler: SGSR in place of SGSR 2 / FSR 3, which the low-memory profile (FSR 3: this build) does not offer");
    }
    const double per_pct = static_cast<double>(window_w) / std::max(1, tw) / 100.0;   // render scale per percent of the screen
    const int lowest = static_cast<int>(std::ceil(0.25 / per_pct - 1e-6));
    // Upright (portrait), the 16:9 menus and HUD span only the screen's width, so at the player's percent their text would get about half the
    // pixels it gets in landscape and look soft: there the targets take the whole share and the percent still picks the scene's part.
    const bool upright = window_w < window_h;
    const int ceiling = top >= 100 || upright ? top : std::clamp(phone_res_setting(), std::min(std::max(lowest, 50), top), top);
    g_ph_ceiling.store(ceiling);
    const float scale = static_cast<float>(ceiling * per_pct);
    NXLOG_I(kTag, "resolution: %d%% of the %dx%d screen (live from %d to %d %%%s); the %dx%d targets are made at %d %% of it (scale %.3f)", phone_res_value(),
            window_w, window_h, kPhoneResMin, ceiling, ceiling < top ? ", higher from the next start" : "", tw, th, ceiling, static_cast<double>(scale));
    return scale;
}

// The scene's percent of the targets for [pkp] resolution, lowered by the phone's dynamic resolution when it is on. [upscale]
// scene_scale_watch, a test aid, wins over the setting with a percent of the screen too.
int phone_scene_pct(bool dyn) {
    if (photo_shot::active()) return 100;   // a photo for the gallery: all of the targets
    const int c = g_ph_ceiling.load(std::memory_order_relaxed), w = extras::scene_scale_watch();
    const int cap = w > 0 ? std::clamp(w, std::min(kPhoneResMin, c), c) : phone_res_value();
    const int pct = dynres_pct(cap, dyn);
    gfx::Tuning& tu = gfx::tuning();   // the frame rate counter's resolution line
    tu.res_pct.store(pct, std::memory_order_relaxed);
    tu.res_cap.store(cap, std::memory_order_relaxed);
    tu.res_dynamic.store(dyn, std::memory_order_relaxed);
    return std::clamp(static_cast<int>(std::lround(pct * 100.0 / c)), 1, 100);
}

uint32_t level_size(int level, bool width) {
    const int full = width ? st().w.load(std::memory_order_relaxed) : st().h.load(std::memory_order_relaxed);
    if (level == kFullLevel) return static_cast<uint32_t>(full);
    if constexpr (facts::kPhone)
        if (const float sub = (width ? sub_level_pct().w : sub_level_pct().h).load(std::memory_order_relaxed); level == 0 && sub > 0)
            return std::max<uint32_t>(2, static_cast<uint32_t>(std::lround(full * static_cast<double>(sub) / 100.0)) & ~1u);
    // the game's own table: levels 0..29 are 960x540 + 32x18 per level (scaled with the new top), 31..33 are 1440p, 4K, 8K (kept)
    static constexpr int kHighW[3] = {2560, 3840, 7680}, kHighH[3] = {1440, 2160, 4320};
    if (level > 33) return static_cast<uint32_t>(full);              // the game's own out-of-range answer is level 30's
    if (level > kFullLevel) return static_cast<uint32_t>(width ? kHighW[level - 31] : kHighH[level - 31]);
    const int table = width ? 960 + 32 * level : 540 + 18 * level;
    const double ref = width ? kTableW : kTableH;
    return static_cast<uint32_t>(std::lround(table * full / ref)) & ~1u;
}

int hook_level_w(::Ctx* c, uint64_t, void*) {
    c->x[0] = level_size(static_cast<int>(c->x[0] & 0xff), true);
    st().res_calls.fetch_add(1, std::memory_order_relaxed);
    return 1;
}
int hook_level_h(::Ctx* c, uint64_t, void*) {
    c->x[0] = level_size(static_cast<int>(c->x[0] & 0xff), false);
    st().res_calls.fetch_add(1, std::memory_order_relaxed);
    return 1;
}
int hook_full_w(::Ctx* c, uint64_t, void*) { c->x[0] = static_cast<uint64_t>(st().w.load()); return 1; }
int hook_full_h(::Ctx* c, uint64_t, void*) { c->x[0] = static_cast<uint64_t>(st().h.load()); return 1; }

// [upscale] scene_scale (#116; extras::upscale_scene_scale: percent per side, or the temporal quality preset's) shrinks the scene viewport
// (+32 / +36) the way the game's own dynamic resolution does: the scene passes render into the top-left of the full-size targets and the
// composite pass (the tone-map draw, KTGL cbComposite: scene UV = uv * c5[11].zw + c5[11].xy) stretches that part over the frame with one
// bilinear tap; the HUD and the post chain stay at full size. With dynamic resolution on, the game's own pick is capped at that size.
// extras::scene_fraction tells the back end's scene upscalers (FSR 1 / NIS / FSR 3 / DLSS at the tone-map draw) which part to upscale. It is
// published only with dynamic resolution off and one view: a size that changes every frame or a split screen keeps the game's own stretch.
std::atomic<int> g_scene_pct{-1};   // the percent the last copy applied (logged when it changes)
uint32_t scene_side(uint32_t full, int pct) { return std::max<uint32_t>(2, static_cast<uint32_t>((static_cast<uint64_t>(full) * pct + 50) / 100) & ~1u); }
// The scene's part of its targets as the game will use it this frame (view 0's scene size / target size, per side; 1 = all of it), for the
// viewport hooks below (#163). Unlike extras::scene_fraction it is also kept with dynamic resolution on; a split screen keeps 1.
std::atomic<float> g_vp_kx{1.0f}, g_vp_ky{1.0f};

int hook_copy_params(::Ctx* c, uint64_t, void*) {
    State& s = st();
    photo_shot::frame(c, s.base);
    // a phone runs its own dynamic resolution (pkp_dynres.cpp): its percent is written like a fixed one, over the game's own pick
    const bool dyn = !facts::kPhone && s.dynres.load(std::memory_order_relaxed);
    const int pct = [&] {
        if constexpr (facts::kPhone) return phone_scene_pct(s.dynres.load(std::memory_order_relaxed));
        else return std::clamp(extras::upscale_scene_scale(), 25, 100);
    }();
    const ScenePct part = facts::kPhone ? scene_pct(pct) : ScenePct{static_cast<float>(pct), static_cast<float>(pct)};
    // not one of the game's levels: level 0 answers it (level_size)
    const bool own_size = facts::kPhone && (part.w < 50.f || part.w != part.h || (pct < 100 && vr::headset()));
    if constexpr (facts::kPhone) {
        sub_level_pct().w.store(own_size ? part.w : 0.f, std::memory_order_relaxed);
        sub_level_pct().h.store(own_size ? part.h : 0.f, std::memory_order_relaxed);
        static bool was = false;
        if (const bool now = part.w != part.h; now != was) {
            was = now;
            NXLOG_I(kTag, "scene resolution: %.1f x %.1f %% of the targets (%s)", static_cast<double>(part.w), static_cast<double>(part.h), now ? "inside the world" : "the screen");
        }
    }
    if (g_scene_pct.exchange(pct, std::memory_order_relaxed) != pct)
    {
        // the game's sizes, and the pixels the back end renders them at ([display] render_scale)
        const float rs = std::max(gfx::tuning().render_scale.load(std::memory_order_relaxed), 0.01f);
        const auto px = [rs](uint32_t v) { return static_cast<unsigned>(std::lround(v * rs)); };
        const uint32_t sw = scene_side(s.w.load(), pct), sh = scene_side(s.h.load(), pct);
        NXLOG_I(kTag, "scene resolution %d%%: %ux%u of the %dx%d targets, %ux%u of %ux%u pixels at render scale %.2f ([upscale] scene_scale%s)", pct,
                sw, sh, s.w.load(), s.h.load(), px(sw), px(sh), px(static_cast<uint32_t>(s.w.load())), px(static_cast<uint32_t>(s.h.load())), rs,
                dyn ? "; the cap of the game's dynamic resolution, upscaled by the game" : "");
    }
    const uint64_t mgr = c->x[0];
    if (!mgr || !mem::is_mapped(mgr, 16 + 2 * kViewStride)) {
        extras::scene_fraction_set(1.0f, 1.0f);
        g_vp_kx.store(1.0f, std::memory_order_relaxed);
        g_vp_ky.store(1.0f, std::memory_order_relaxed);
        return 0;
    }
    int views = 1;
    const uint64_t vo = rd<uint64_t>(s.base + kViewsGlobal);
    if (vo && mem::is_mapped(vo + 562, 1) && rd<uint8_t>(vo + 562)) views = 2;
    // the viewport hooks' fraction: what view 0 renders after this copy (the game's own pick with dynamic resolution, capped below)
    const auto publish_vp_fraction = [&] {
        float kx = 1.0f, ky = 1.0f;
        const uint32_t tw = rd<uint32_t>(mgr + kTgtW), th = rd<uint32_t>(mgr + kTgtH), cw = rd<uint32_t>(mgr + kCurW), ch = rd<uint32_t>(mgr + kCurH);
        if (views == 1 && tw > 0 && th > 0 && cw > 0 && ch > 0 && cw <= tw && ch <= th) {
            kx = static_cast<float>(cw) / static_cast<float>(tw);
            ky = static_cast<float>(ch) / static_cast<float>(th);
        }
        g_vp_kx.store(kx, std::memory_order_relaxed);
        g_vp_ky.store(ky, std::memory_order_relaxed);
    };
    if (dyn && pct >= 100) {
        extras::scene_fraction_set(1.0f, 1.0f);
        publish_vp_fraction();
        return 0;
    }
    float fx = 1.0f, fy = 1.0f;
    // A percent below 100 is one of the game's own levels (960x540 + 32x18 per level of the 1920x1080 table, scaled like the level getters):
    // the level and the size the manager holds then agree, as when the game's own dynamic resolution picks them. Writing a size between levels
    // with the top level left in place drew some passes at the wrong scale (a floating band of sky on the cliff, a grid on the ground at 50 %).
    // The game's table starts at 50 % (level 0); level 0 itself (exactly half the targets) still drew the sky band and the ground rectangles
    // on desktop, level 1 (51.7 %) and above did not, so the lowest level used is 1. The cause (fix_rect, below: the game's height-derived
    // rect missed at levels whose height loses a row, level 0 among them) is handled on phones, which use level 0 too.
    // Phones only (facts::kPhone): elsewhere the percent the player chose is the size, as before (a 33 % or 50 % upscaler preset keeps its
    // pixel count), with the top level left in place.
    const bool by_level = facts::kPhone && pct < 100;
    const int lvl = !by_level ? kFullLevel : own_size ? 0 : std::clamp(static_cast<int>(std::lround((static_cast<double>(part.w) * kTableW / 100.0 - 960.0) / 32.0)), 0, kFullLevel - 1);
    for (int i = 0; i < views; ++i) {
        const uint64_t v = mgr + i * kViewStride;
        const uint32_t mw = rd<uint32_t>(v + kMaxW), mh = rd<uint32_t>(v + kMaxH);
        const int W = s.w.load(std::memory_order_relaxed), H = s.h.load(std::memory_order_relaxed);
        const uint32_t sw = pct >= 100 ? mw : !by_level ? scene_side(mw, pct)
                                                        : static_cast<uint32_t>(static_cast<uint64_t>(mw) * level_size(lvl, true) / std::max(1, W)) & ~1u;
        const uint32_t sh = pct >= 100 ? mh : !by_level ? scene_side(mh, pct)
                                                        : static_cast<uint32_t>(static_cast<uint64_t>(mh) * level_size(lvl, false) / std::max(1, H)) & ~1u;
        if (dyn) {
            wr<uint32_t>(v + kCurW, std::min(rd<uint32_t>(v + kCurW), sw));
            wr<uint32_t>(v + kCurH, std::min(rd<uint32_t>(v + kCurH), sh));
            continue;
        }
        wr<uint32_t>(v + kCurW, sw);
        wr<uint32_t>(v + kCurH, sh);
        wr<uint8_t>(v + kLvlCur, by_level ? static_cast<uint8_t>(lvl) : rd<uint8_t>(v + kLvlMax));
        const uint32_t tw = rd<uint32_t>(v + kTgtW), th = rd<uint32_t>(v + kTgtH);   // the targets the scene is drawn into
        if (i == 0 && tw > 0 && th > 0) {
            fx = static_cast<float>(sw) / static_cast<float>(tw);
            fy = static_cast<float>(sh) / static_cast<float>(th);
        }
    }
    if (dyn || views > 1) fx = fy = 1.0f;
    extras::scene_fraction_set(fx, fy);
    publish_vp_fraction();
    s.copy_calls.fetch_add(1, std::memory_order_relaxed);
    return 0;                                       // the game's copy runs with the chosen size in place
}

// The scene passes store their viewports as authored for 1920x1080 (the render thread replays them; the targets themselves follow the new
// size). Right before the replay hands them to nvnCommandBufferSetViewports (sp+216: count x {x, y, w, h} floats; sp+24: the scissors as ints,
// which default to the target's size): a viewport at the origin whose size is the target's size scaled by 1920x1080 / the internal size is
// stretched to the whole target. Smaller fractional targets (half size and so on) get the same treatment; anything else is left alone.
// The command context's SetViewport(s) (0x17b509c / 0x17b5240) record the pass's viewport and, from its size, the screen constants the
// shaders read (2/w, -2/h in vs ubo0). Rects are {w, h, x, y, min, max} (ints, then floats; stride 24). The pass state in use
// (ctx [+0x18] + 616 * ctx [+0x24]) holds the bound target at +0x50, its size at +0x58 / +0x5c. A rect at the origin sized for a
// 1920x1080 frame on a target of the render size is made the target's size here, so the constants follow it too.
// The other viewport setter, 0x17c0420 (64 callers: the G-buffer, the deferred passes and most scene passes; x0 = ctx + 0x10, w1 count,
// x2 rects), only records the rects into the pass state (+0x60 viewports, +0x58 scissors). The screen constants are derived later from
// that record (0x17b3000, 0x17b45c0, 0x17b9700, 0x17bac00: 2 / pass[+0x60].w, -2 / h), so a rect kept at 1920x1080 there gave the
// render-size passes 2/1920, -2/1080 while the replay stretched the viewport itself: a quad in pixel units (vs 821538a4) then covered
// 1.333x the target from the top-left, and its UVs with it. At 2560x1440 the G-buffer AO composite (fs 90107dd3, t428 into the
// albedo's alpha) showed the AO of the characters as dark blue silhouettes at 1.333x their screen position and moved the ground's
// AO the same way (the mottled, world-fixed haze of upstream #17). The entry hook there fixes the rects the same way, before they are
// recorded, so the constants, the replayed viewport and the terrain occlusion copy's source rect all follow.
// A scene rendered below its targets' size ([upscale] scene_scale, a temporal upscaler's preset, dynamic resolution: g_vp_kx / ky) has
// its viewports authored as that fraction of the 1920x1080 frame: 1440x810 at 75% (#163). On a 16:9 render size of 1920x1080 that is
// the right rect; on any other render size it must become the same fraction of the target, 1440x900 on 1920x1200. Kept at 1440x810 on a
// 16:10 target, the scene passes drew into a 16:9 part (an empty band below it in the composite) and the screen constants the
// characters and objects are placed with disagreed with the terrain's: players sank into the ground, the #73 symptoms. So a rect at the
// origin of the full authored size or of the scene's fraction of it is matched, nothing in between.
// [pkp] scene_viewport_fix (default true) turns this on; false keeps the full-frame match only (the old behaviour).
std::atomic<uint64_t> g_set_vp_fixes{0}, g_rec_vp_fixes{0}, g_frac_vp_fixes{0};
std::atomic<bool> g_frac_vp_on{true};
// [pkp] target_fix = all rounds a fractional target to whole pixels. Matching its authored viewport through the inverse ratio needs the
// same rounding allowance (for example 480x270 -> 168x95 at 672x378 maps back to 480x271.43), in addition to the original 1 px tolerance.
double viewport_tolerance(int table, int render) { return 1.0 + 0.5 * table / std::max(1, render); }
void fix_rect(::Ctx* c, uint64_t rect, uint64_t ctx = 0) {
    State& s = st();
    const int W = s.w.load(std::memory_order_relaxed), H = s.h.load(std::memory_order_relaxed);
    if (!ctx) ctx = c->x[0];
    const int32_t idx = rd<int32_t>(ctx + 0x24);
    const uint64_t pass = idx < 0 ? 0 : rd<uint64_t>(ctx + 0x18) + 616ull * static_cast<uint32_t>(idx);
    if (!pass) return;
    const uint64_t tgt = rd<uint64_t>(pass + 0x50);
    if (!tgt || !mem::is_mapped(tgt + 0x58, 8)) return;
    const int32_t tw = rd<int32_t>(tgt + 0x58), th = rd<int32_t>(tgt + 0x5c);
    int32_t* r = reinterpret_cast<int32_t*>(rect);
    if (r[2] != 0 || r[3] != 0 || tw <= 0 || th <= 0 || (r[0] == tw && r[1] == th)) return;
    const double tolw = viewport_tolerance(kTableW, W), tolh = viewport_tolerance(kTableH, H);
    const auto matches = [&](double kx, double ky) {
        const double ew = static_cast<double>(tw) * kx * kTableW / W, eh = static_cast<double>(th) * ky * kTableH / H;
        return std::fabs(r[0] - ew) <= tolw && std::fabs(r[1] - eh) <= tolh;
    };
    const double kx = g_vp_kx.load(std::memory_order_relaxed), ky = g_vp_ky.load(std::memory_order_relaxed);
    // a part of another shape can be nearly as high as its targets: on an 80x45 target its rect,
    // made from the height, is within a pixel of all of it
    const bool part_of_small = std::fabs(kx - ky) > 0.01 && ky < 1.0 && std::fabs(r[0] - tw * ky) < std::fabs(r[0] - tw);
    if (matches(1.0, 1.0) && !part_of_small) {
        r[0] = tw;
        r[1] = th;
        g_set_vp_fixes.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if ((kx >= 1.0 && ky >= 1.0) || !g_frac_vp_on.load(std::memory_order_relaxed)) return;
    const int32_t nw = static_cast<int32_t>(std::lround(tw * kx)), nh = static_cast<int32_t>(std::lround(th * ky));
    // Phones also accept the height fraction on both sides (matches(ky, ky)): the game derives some scene viewports' width from the
    // height fraction (ky x 1920, cut to whole pixels: 1342 at level 12 on 1920-wide near-square targets, where the part is 1344 wide). On targets
    // whose level heights lose a row to the even rounding (every fourth level at that height, level 0 included) that width misses the kx
    // one by 2 px, past the tolerance: the pass kept its 1080-frame rect (1342x755, the water pass traced on the desktop) and
    // drew a shrunken copy of the scene over the picture, with dashed edges along the geometry.
    // The same width from the height, but in the target's own pixels: it is the part's only while both fractions are the same (scene_pct: not
    // inside the world, where the scene came out half as wide again, drawn out to the right).
    const auto from_height = [&] { return facts::kPhone && std::fabs(kx - ky) > 0.01 && std::fabs(r[0] - tw * ky) <= 2.5 && std::fabs(r[1] - th * ky) <= 2.5; };
    if ((r[0] == nw && r[1] == nh) || !(matches(kx, ky) || (facts::kPhone && matches(ky, ky)) || from_height())) return;
    if (g_frac_vp_fixes.fetch_add(1, std::memory_order_relaxed) == 0)
        NXLOG_I(kTag, "scene viewport: %dx%d (%.3f x %.3f of the 1920x1080 frame) made %dx%d of the %dx%d target", r[0], r[1], kx, ky, nw, nh, tw, th);
    r[0] = nw;
    r[1] = nh;
    g_set_vp_fixes.fetch_add(1, std::memory_order_relaxed);
}
// The targets are 1920x1080 and the scene's part of them keeps their shape: the game's own rects are right.
bool as_authored() {
    const State& s = st();
    return s.w.load(std::memory_order_relaxed) == kTableW && s.h.load(std::memory_order_relaxed) == kTableH &&
           std::fabs(g_vp_kx.load(std::memory_order_relaxed) - g_vp_ky.load(std::memory_order_relaxed)) < 0.01f;
}
int hook_set_viewport(::Ctx* c, uint64_t, void*) {
    if (as_authored()) return 0;
    fix_rect(c, c->x[1]);
    return 0;
}
int hook_set_viewports(::Ctx* c, uint64_t, void*) {
    if (as_authored()) return 0;
    const uint32_t n = static_cast<uint32_t>(c->x[1]);
    for (uint32_t i = 0; i < n && i < 16; ++i) fix_rect(c, c->x[2] + 24ull * i);
    return 0;
}
// Two copies of the scene into smaller targets (the terrain occlusion's, and the half-size one the lights read) take the part they read
// from the height too: one scale, part height / target height, for both sides. fix_rect makes the part they draw the scene's; with
// square pixels their source was still half as wide again, so what they hold lay pushed to the left: ghosts of characters and lamps on
// the ground, and lamps without their light. Each has one caller, which always scales so. Both record their viewport between working out the
// source and using it: the one keeps it as a rect {x0, y0, x1, y1} (x23), the other as texture coordinates (s9 left, s8 right).
void fix_copy_source(::Ctx* c) {
    const float kx = g_vp_kx.load(std::memory_order_relaxed), ky = g_vp_ky.load(std::memory_order_relaxed);
    if (!facts::kPhone || std::fabs(kx - ky) <= 0.01f || !g_frac_vp_on.load(std::memory_order_relaxed)) return;
    const uint64_t from = c->x[30] - st().base;
    if (from == kCopyByRect && mem::is_mapped(c->x[23], 16)) {
        int32_t* r = reinterpret_cast<int32_t*>(c->x[23]);
        for (const int i : {0, 2}) r[i] = static_cast<int32_t>(std::lround(r[i] * kx / ky));
    } else if (from == kCopyByUv) {
        for (const int i : {8, 9}) c->v[i].f32[0] *= kx / ky;
    }
}
int hook_record_viewports(::Ctx* c, uint64_t, void*) {
    if (as_authored()) return 0;
    fix_copy_source(c);
    const uint64_t ctx = c->x[0] - 0x10, rects = c->x[2];
    const uint32_t n = static_cast<uint32_t>(c->x[1]);
    if (!rects || n == 0 || !mem::is_mapped(ctx + 0x18, 16) || !mem::is_mapped(rects, 24ull * std::min<uint32_t>(n, 16))) return 0;
    const uint64_t before = g_set_vp_fixes.load(std::memory_order_relaxed);
    for (uint32_t i = 0; i < n && i < 16; ++i) fix_rect(c, rects + 24ull * i, ctx);
    if (g_set_vp_fixes.load(std::memory_order_relaxed) != before && g_rec_vp_fixes.fetch_add(1, std::memory_order_relaxed) == 0)
        NXLOG_I(kTag, "recorded viewport: 1920x1080-sized rect made the target's size (0x17c0420, screen constants follow)");
    return 0;
}

int hook_replay_viewports(::Ctx* c, uint64_t, void*) {
    State& s = st();
    const int W = s.w.load(std::memory_order_relaxed), H = s.h.load(std::memory_order_relaxed);
    if (W == kTableW && H == kTableH) return 0;
    const uint32_t n = static_cast<uint32_t>(c->x[23]);
    if (n == 0 || n > 16) return 0;
    const uint64_t sp = c->x[31];
    for (uint32_t i = 0; i < n; ++i) {
        float* vp = reinterpret_cast<float*>(sp + 216 + 16 * i);
        const int32_t* sc = reinterpret_cast<const int32_t*>(sp + 24 + 16 * i);
        if (vp[0] != 0.f || vp[1] != 0.f || sc[0] != 0 || sc[1] != 0 || sc[2] <= 0 || sc[3] <= 0) continue;
        const double ew = static_cast<double>(sc[2]) * kTableW / W, eh = static_cast<double>(sc[3]) * kTableH / H;
        if (std::fabs(vp[2] - ew) <= viewport_tolerance(kTableW, W) && std::fabs(vp[3] - eh) <= viewport_tolerance(kTableH, H)) {
            const uint64_t key = (static_cast<uint64_t>(sc[2]) << 32) | static_cast<uint32_t>(sc[3]);
            bool seen = false;
            const uint32_t nk = std::min<uint32_t>(s.vp_shape_n.load(std::memory_order_relaxed), 16);
            for (uint32_t k = 0; k < nk && !seen; ++k) seen = s.vp_shapes[k].load(std::memory_order_relaxed) == key;
            if (!seen) {
                const uint32_t slot = s.vp_shape_n.fetch_add(1, std::memory_order_relaxed);
                if (slot < 16) {
                    s.vp_shapes[slot].store(key, std::memory_order_relaxed);
                    NXLOG_I(kTag, "viewport stretch: %.0fx%.0f -> %dx%d (viewport %u of %u)", vp[2], vp[3], sc[2], sc[3], i, n);
                }
            }
            vp[2] = static_cast<float>(sc[2]);
            vp[3] = static_cast<float>(sc[3]);
            s.vp_fixes.fetch_add(1, std::memory_order_relaxed);
        }
    }
    return 0;
}

// The 16:9 internal size: fixed percentages use the console's 1920x1080 base (the launcher and in-game resolution choices), not the
// window, which can still have its pre-fullscreen size at start. Fixed dimensions and auto use play_display.h internal_size. Unless a
// smaller size was asked for explicitly, keep at least 1920x1080. On a handheld (nxrt/host_device.h) auto is the
// window's size: a Steam Deck held ~40-50 fps in the world at 1920x1080 and shows 1280x800 anyway (Game Mode: a 1280x720 window).
void pick_size(const play::DisplaySettings& d, int window_w, int window_h, int* out_w, int* out_h) {
    int w = kTableW, h = kTableH;
    const bool fixed = d.render_width > 0 && d.render_height > 0;
    const bool percent = !fixed && d.render_scale > 0;
    play::internal_size(d, percent ? kTableW : window_w, percent ? kTableH : window_h, &w, &h);
    h = std::min(h, static_cast<int>(static_cast<int64_t>(w) * 9 / 16));
    if (!fixed && ((d.render_scale <= 0 && !host_is_handheld()) || d.render_scale >= 100)) h = std::max(h, kTableH);
    // Percent presets approximate exact modes (67 = 720p, 133 = 1440p): choose the nearest 32x18 step, not the one below it.
    h = std::clamp((percent ? static_cast<int>(std::lround(h / 18.0)) : h / 18) * 18, 360, 4320);
    *out_w = h * 16 / 9;
    *out_h = h;
}

// Game targets above 1920x1080 need larger graphics pools than the game's fixed ones (pkp_gfx_heap.h): grows them (nothing is hooked at
// 1920x1080 and below) and clamps a size whose pools would not fit, before the targets' size is installed. Only the paths where the game
// itself builds its targets at the new size come here; with render_override off the game keeps 1920x1080 targets (the back end scales them).
void game_target_memory(uint64_t base, int* w, int* h) {
    const GfxHeapPlan plan = gfx_heap_plan(*w, *h);
    if (plan.clamped)
        NXLOG_W(kTag, "render resolution %dx%d needs more graphics memory than the game can load the world with (at most 3840x2160 pixels): using %dx%d", *w, *h,
                plan.w, plan.h);
    *w = plan.w;
    *h = plan.h;
    gfx_heap_install(base, plan, *st().hooks);
}

// The hooks that make the game's screen-relative targets and their viewports follow the render size (both size paths below).
// The terrain occlusion pass's 80x45 copy (0x73d73c calling 0x10f48d8) needs no hook of its own: it takes its source rect from the
// G-buffer pass's recorded viewport (pass +96) times the view's scale, and hook_record_viewports makes that record the target's size.
// Its former mid hook (0x73d824) never changed a rect in eight 2560x1440 runs with the recorder hook in place, though the copy ran
// every frame (the 80x45 targets were drawn 140 times per traced frame).
void install_render_size_hooks(uint64_t base) {
    State& s = st();
    const struct { uint64_t off; SiteHookFn fn; } table[] = {
        {kLevelWidth, hook_level_w}, {kLevelHeight, hook_level_h}, {kFullWidth, hook_full_w}, {kFullHeight, hook_full_h},
        {kCopyParams, hook_copy_params},
    };
    for (const auto& t : table) s.hooks->add_entry(base + t.off, t.fn);
    s.hooks->add_mid(base + kSetViewport, &hook_set_viewport);
    s.hooks->add_mid(base + kSetViewports, &hook_set_viewports);
    s.hooks->add_entry(base + kRecordViewports, &hook_record_viewports);
    s.hooks->add_mid(base + kReplayViewports, &hook_replay_viewports);
    g_frac_vp_on.store(settings::get_bool(settings::Key::SceneViewportFix), std::memory_order_relaxed);
    const TargetFix mode = target_fix_from_config();
    g_target_fix.store(static_cast<uint8_t>(mode), std::memory_order_relaxed);
    s.hooks->add_entry(base + kCreateTarget, &hook_create_target);
    if (s.w.load() != kTableW || s.h.load() != kTableH)
        NXLOG_I(kTag, "render targets with a literal size: %s ([pkp] target_fix)",
                mode == TargetFix::Off   ? "all kept as authored"
                : mode == TargetFix::All ? "screen-size and fractional ones follow the render size"
                                         : "screen-size ones follow the render size");
}

}  // namespace nxrt::games::pkp::play_detail

namespace nxrt::games::pkp {

int phone_res_ceiling() { return play_detail::g_ph_ceiling.load(std::memory_order_relaxed); }
int phone_res_max() { return play_detail::g_ph_max.load(std::memory_order_relaxed); }
settings::Key phone_res_key() {
    static const bool flat = std::getenv("NXRT_HEADSET_WINDOW") != nullptr;   // GameActivity.kt
    return flat ? settings::Key::FlatResolution : settings::Key::Resolution;
}
int phone_res_setting() {
    const int top = phone_res_max(), v = static_cast<int>(settings::get_int(phone_res_key()));
    return std::clamp(v > 0 ? v : top, kPhoneResMin, top);
}
int phone_res_value() { return std::min(phone_res_setting(), phone_res_ceiling()); }
void phone_res_pixels(int pct, int* w, int* h) {
    *w = static_cast<int>(std::lround(play_detail::g_ph_win_w.load(std::memory_order_relaxed) * pct / 100.0)) & ~1;
    *h = static_cast<int>(std::lround(play_detail::g_ph_win_h.load(std::memory_order_relaxed) * pct / 100.0)) & ~1;
}

}  // namespace nxrt::games::pkp
