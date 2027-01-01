// SPDX-License-Identifier: GPL-3.0-or-later
// [gfx] edge_guard (phones, default on): the edge of a scene part rendered below its targets' size is repeated into a band past it.
//
// With the scene drawn into the top-left part of larger targets (extras::scene_fraction: a phone's Resolution or its dynamic
// resolution), some of the game's passes read past the part: the deferred lighting, for one, samples the quarter-size lighting input
// (480x270, filtered) by screen UV and draws with a viewport one column short of the part (479 of 480 at 25 % of 1920), and its reads
// at the part's edge reach texels that hold whatever that part of the target held before. Enlarged to the screen that is a soft band
// along the right edge of the picture: blue on a phone where the area was never drawn, a stale picture after the camera moved (traced on the desktop at 25 %: the lit scene t446 had its last
// column unlit and a gradient about 8 columns wide; 15 px on a near-square phone screen at Resolution 25 right after a walk). After a pass whose viewport is
// exactly that part of its targets (its top-left fraction, 2.5 px for rounding), the last column and row of every colour target are
// copied into the next kBand columns and rows, so a read past the part finds the part's own edge, as a clamp to the part would give.
// Costs two small copies and two barriers per such pass. Measured on the desktop at 25 % (a near-square window, start below 100 %): the right 8 px
// stood 66 to 75 above the columns 64 to 128 px in (blue minus the mean of red and green), 4 to 6 with the guard. Phones only: elsewhere no pass reaches here (facts::kPhone at the callers).
#include "nvn_replay_internal.h"

#include "nxrt/config.h"

namespace nxrt::nvn::be::gpu {
namespace replay {
namespace {

constexpr uint32_t kBand = 8;   // image pixels past the part: a filtered read of the quarter-size buffer at 4x reaches 1 texel = 4 px
struct Edge { float w = 0.0f, h = 0.0f; bool other = false; };
Edge g_edge;                     // the current pass's viewports (render thread)

bool edge_guard_on() {
    static const bool on = config_get_bool("gfx", "edge_guard", true);
    return on;
}

bool edge_lazy_on() {
    static const bool on = config_get_bool("gfx", "edge_lazy", true);
    return on;
}

struct Guard {
    Ref<Texture> tex;
    TexGpu* g = nullptr;
    Target tg;
    uint32_t vw = 0, vh = 0, W = 0, H = 0;
};
std::vector<Guard> g_lazy;       // [gfx] edge_lazy: guards not recorded yet, one per image
uint64_t g_lazy_saved = 0, g_lazy_done = 0;

// The last column and row of the part (vw x vh) of target tg into the next kBand columns and rows (outside a pass, after a barrier).
// in_general: the image is in GENERAL already (tex_edge_barrier).
void copy_band(Texture* t, const Target& tg, uint32_t vw, uint32_t vh, uint32_t W, uint32_t H, bool in_general = false) {
    if (!in_general) tex_transition(t, *F, VK_IMAGE_LAYOUT_GENERAL);
    const VkImageSubresourceLayers sub{VK_IMAGE_ASPECT_COLOR_BIT, tg.level, tg.layer, tg.layers};
    if (tex_can_blit_self(t)) {           // two stretched regions instead of one copy per column and row
        const int32_t w = static_cast<int32_t>(vw), h = static_cast<int32_t>(vh);
        const int32_t x1 = static_cast<int32_t>(std::min(vw + kBand, W)), y1 = static_cast<int32_t>(std::min(vh + kBand, H));
        const VkImageBlit b[2] = {{sub, {{w - 1, 0, 0}, {w, h, 1}}, sub, {{w, 0, 0}, {x1, h, 1}}},
                                  {sub, {{0, h - 1, 0}, {w, h, 1}}, sub, {{0, h, 0}, {w, y1, 1}}}};
        vkCmdBlitImage(F->cb, tex_image(t), VK_IMAGE_LAYOUT_GENERAL, tex_image(t), VK_IMAGE_LAYOUT_GENERAL, 2, b, VK_FILTER_NEAREST);
        return;
    }
    VkImageCopy r[2 * kBand];
    uint32_t n = 0;
    for (uint32_t k = 0; k < kBand && vw + k < W; ++k)   // the last column into the columns right of the part
        r[n++] = {sub, {static_cast<int32_t>(vw - 1), 0, 0}, sub, {static_cast<int32_t>(vw + k), 0, 0}, {1, vh, 1}};
    for (uint32_t k = 0; k < kBand && vh + k < H; ++k)   // the last row into the rows below it
        r[n++] = {sub, {0, static_cast<int32_t>(vh - 1), 0}, sub, {0, static_cast<int32_t>(vh + k), 0}, {vw, 1, 1}};
    if (n) vkCmdCopyImage(F->cb, tex_image(t), VK_IMAGE_LAYOUT_GENERAL, tex_image(t), VK_IMAGE_LAYOUT_GENERAL, n, r);
}

}  // namespace

void edge_guard_note(float x, float y, float w, float h, const VkRect2D& scissor) {
    if (x != 0.0f || y != 0.0f || scissor.offset.x != 0 || scissor.offset.y != 0) { g_edge.other = true; return; }
    g_edge.w = std::max(g_edge.w, std::min(w, static_cast<float>(scissor.extent.width)));
    g_edge.h = std::max(g_edge.h, std::min(std::fabs(h), static_cast<float>(scissor.extent.height)));
}

// The scene part as this frame drew it, per colour target: the area the last pass into that target covered (its top-left viewport,
// within its scissor). Under dynamic resolution the scene changes size between frames, and the fraction the game layer publishes belongs
// to the frame it is building, which can be a frame ahead of the one replayed: one frame per step enlarged the wrong part.
namespace {
struct FramePart { Ref<Texture> tex; uint32_t w = 0, h = 0, pw = 0, ph = 0; };   // the reference keeps the texture alive
FramePart g_parts[64];   // a frame draws into some 20 to 40 colour targets: fewer slots dropped the stretch input's entry before the stretch
uint32_t g_parts_next = 0;
}  // namespace

void frame_parts_reset() {   // before the textures and the device go (replay_shutdown)
    for (FramePart& f : g_parts) f = FramePart();
    g_parts_next = 0;
    g_lazy.clear();
}

bool frame_scene_part(const Texture* t, uint32_t w, uint32_t h, uint32_t* pw, uint32_t* ph) {
    for (const FramePart& f : g_parts)
        if (f.tex && f.w == w && f.h == h && f.pw && shares_image(f.tex.get(), t)) { *pw = f.pw; *ph = f.ph; return true; }
    return false;
}

void edge_guard_after_pass() {
    const Edge e = g_edge;
    g_edge = Edge();
    if (P.draws > 0 && !e.other && e.w > 0.0f && e.h > 0.0f && P.ncolor > 0 && P.color[0].tex) {   // the frame's scene part per target
        const uint32_t W = P.extent.width, H = P.extent.height;
        const uint32_t pw = std::min(W, static_cast<uint32_t>(std::lround(e.w))), ph = std::min(H, static_cast<uint32_t>(std::lround(e.h)));
        FramePart* slot = nullptr;
        for (FramePart& f : g_parts) if (f.tex.get() == P.color[0].tex) slot = &f;
        if (!slot) slot = &g_parts[g_parts_next++ % 64];
        *slot = {Ref<Texture>::share(P.color[0].tex), W, H, pw, ph};
    }
    if (float ax = 1.0f, ay = 1.0f; g_headset && P.draws > 0 && !e.other && (extras::scene_fraction(&ax, &ay), std::fabs(ax - ay) > 0.01f)) {   // A pass that does not keep to the part
        const float W = static_cast<float>(P.extent.width), H = static_cast<float>(P.extent.height);
        static uint32_t seen[12], n = 0;
        const uint32_t key = P.extent.width << 16 ^ static_cast<uint32_t>(e.w) << 4 ^ static_cast<uint32_t>(e.h);
        if (n < 12 && std::fabs(e.h - ay * H) <= 2.5f && std::fabs(e.w - ax * W) > 2.5f && std::find(seen, seen + n, key) == seen + n) {
            seen[n++] = key;
            NXLOG_I(kTag, "scene part: a pass drew %.0fx%.0f of its %ux%u target, the part is %.0fx%.0f", e.w, e.h, P.extent.width, P.extent.height, ax * W, ay * H);
        }
    }
    if (!edge_guard_on() || P.draws == 0 || e.other || P.ncolor == 0) return;
    // the published fraction, and the one before it: the frame being replayed can still be one drawn at the previous size
    static float cur_x = 1.0f, cur_y = 1.0f, prev_x = 1.0f, prev_y = 1.0f;
    float fx = 1.0f, fy = 1.0f;
    extras::scene_fraction(&fx, &fy);
    if (fx != cur_x || fy != cur_y) { prev_x = cur_x; prev_y = cur_y; cur_x = fx; cur_y = fy; }
    if (fx >= 1.0f && fy >= 1.0f && prev_x >= 1.0f && prev_y >= 1.0f) return;
    const uint32_t W = P.extent.width, H = P.extent.height;
    const uint32_t vw = static_cast<uint32_t>(std::ceil(e.w - 0.01f)), vh = static_cast<uint32_t>(std::ceil(e.h - 0.01f));
    if (vw < 2 || vh < 2 || vw >= W || vh >= H) return;
    const auto near = [&](float x, float y) { return std::fabs(e.w - x * static_cast<float>(W)) <= 2.5f && std::fabs(e.h - y * static_cast<float>(H)) <= 2.5f; };
    if (!near(fx, fy) && !near(prev_x, prev_y)) return;
    static bool told = false;
    if (!told) {
        told = true;
        NXLOG_I(kTag, "edge guard: the scene part's last column and row repeated %u px past it (first: %ux%u of a %ux%u target; [gfx] edge_guard)",
                kBand, vw, vh, W, H);
    }
    if (edge_lazy_on()) {    // [gfx] edge_lazy: wait until the target is used another way (see edge_touch)
        for (uint32_t i = 0; i < P.ncolor && i < 8; ++i) {
            Texture* t = P.color[i].tex;
            if (!t || !tex_gpu(t) || tex_is_depth(t)) continue;
            Guard gd{Ref<Texture>::share(t), tex_gpu(t), P.color[i], vw, vh, W, H};
            bool replaced = false;
            for (Guard& o : g_lazy) if (o.g == gd.g) { o = gd; replaced = true; ++g_lazy_saved; }
            if (!replaced) g_lazy.push_back(gd);
        }
        touch_hook_sync();
        return;
    }
    const BarrierBatchPause pause(F->cb);   // a pass ended inside a barrier batch: its barrier first, then the copies
    memory_barrier(F->cb);
    g_bar.pending.clear();
    for (uint32_t i = 0; i < P.ncolor && i < 8; ++i) {
        const Target& tg = P.color[i];
        Texture* t = tg.tex;
        if (!t || !tex_gpu(t) || tex_is_depth(t)) continue;
        copy_band(t, tg, vw, vh, W, H);
    }
    memory_barrier(F->cb);
}

// ---- [gfx] edge_lazy (phones, default on) ---------------------------------------------------------------------------------------
// The guard of a target is recorded when the target is next used another way (a layout change: sampled, copied, cleared on its own, its
// image remade; g_tex_touch_hook), before a pass that may write past its part (edge_before_begin), or at the end of the command buffer,
// instead of after every pass into it. A target drawn by several passes in a row (the G-buffer, the lighting buffers) is then guarded
// once, after the last of them, without the two full barriers and the layout changes in between. Same result: a pass that keeps to the
// part (every draw's viewport and scissor inside it; one that does not is ended there) cannot write the band, and every reader of the
// band comes after the guard.
bool edge_lazy_pending() { return !g_lazy.empty(); }

// A waiting guard's copies get barriers on their own images only (tex_edge_barrier), from the stages of their last use to the copies and
// from the copies to the stages of their next use, instead of two full barriers. Same copies and same final layouts; the hazards the full
// barriers covered:
// - the copies after the image's earlier writes and reads (the passes into it, a carried clear, any other use): the enter barrier waits for
//   the stages of the layout the image was last used in (attachment output, or all commands for any other layout), as a layout change of
//   the image would; a carried clear of the image is recorded before it, as a layout change of the image records it (touch hook);
// - every later use after the copies: the image is in `to` with the barrier for that use's stages (as image_barrier's narrow masks), or in
//   GENERAL after all commands; any other use changes its layout first, and that barrier waits for the stages of `to`;
// - other images and buffers are not touched by the copies: their pass writes stay in g_bar.pending and the GPU work record keeps its kinds
//   (only the transfer kind these copies added is taken back), so the next barrier they need still comes as before.
// Returns true when every image of the list is in `to` now (never for UNDEFINED, which leaves them in GENERAL).
static bool run_guards(std::vector<Guard>& list, VkImageLayout to) {
    if (list.empty()) return false;
    std::vector<Guard> run;
    run.swap(list);                       // before the transitions below: their touch hook must not see these again
    touch_hook_sync();
    const BarrierBatchPause pause(F->cb);   // from a layout change inside a barrier batch: the copies after its barriers, not before
    std::vector<Texture*> ts;
    for (const Guard& gd : run)
        if (tex_gpu(gd.tex.get()) == gd.g) {
            pending_clears_take(gd.g);    // [nvn] clear_carry: a carried clear of the image first, in its attachment layout
            ts.push_back(gd.tex.get());
        }
    g_lazy_done += run.size();
    if (ts.empty()) return false;
    const uint32_t kinds_before = gfx::work_kinds().load(std::memory_order_acquire);
    tex_edge_barrier(*F, ts.data(), ts.size(), VK_IMAGE_LAYOUT_GENERAL, true);
    for (const Guard& gd : run)
        if (tex_gpu(gd.tex.get()) == gd.g) copy_band(gd.tex.get(), gd.tg, gd.vw, gd.vh, gd.W, gd.H, true);
    tex_edge_barrier(*F, ts.data(), ts.size(), to, false);
    // The copies' transfer work is complete before every later use of their images (the barrier above): no full barrier is owed for it.
    // Kept while a one-shot submission is in flight (its copies mark the record too), as work_reset does.
    if (!(kinds_before & gfx::kWorkTransfer) && gfx::work_inflight().load(std::memory_order_acquire) == 0) {
        gfx::work_kinds().fetch_and(~gfx::kWorkTransfer, std::memory_order_acq_rel);
        if (gfx::work_inflight().load(std::memory_order_acquire) > 0) gfx::work_mark(gfx::kWorkAll);
    }
    // The guarded images' pass writes are covered by the enter barrier; an entry whose image changed layout since was covered by that change.
    std::erase_if(g_bar.pending, [&](const PendingWrite& w) {
        Texture* pt = w.tex.get();
        TexGpu* p = (pt && pt->gpu) ? tex_gpu(pt) : nullptr;   // only an image that exists: never create one here
        return !p || tex_layout(pt) != w.layout || std::any_of(run.begin(), run.end(), [&](const Guard& gd) { return gd.g == p; });
    });
    return to != VK_IMAGE_LAYOUT_UNDEFINED;
}

bool edge_touch(TexGpu* g, VkImageLayout to) {
    std::vector<Guard> due;
    for (size_t k = 0; k < g_lazy.size();) {
        if (g_lazy[k].g == g) { due.push_back(g_lazy[k]); g_lazy.erase(g_lazy.begin() + static_cast<std::ptrdiff_t>(k)); }
        else ++k;
    }
    return run_guards(due, to);
}

// After the pass of a draw ended (prepare_textures): the waiting guards of the colour textures it samples, current on the GPU (an upload
// would replace the image's contents first: those keep the guard at their own layout change), all in one run that leaves them sampled.
void edge_touch_batch(const std::vector<Texture*>& need) {
    if (g_lazy.empty()) return;
    std::vector<Guard> due;
    for (Texture* t : need) {
        if (!t || t->cpu_dirty.load() || !tex_current_on_gpu(t) || tex_is_depth(t) || tex_sampled_layout(t) != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) continue;
        TexGpu* g = tex_gpu(t);
        for (size_t k = 0; k < g_lazy.size();) {
            if (g_lazy[k].g == g) { due.push_back(g_lazy[k]); g_lazy.erase(g_lazy.begin() + static_cast<std::ptrdiff_t>(k)); }
            else ++k;
        }
    }
    run_guards(due, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

void edge_flush_all() { run_guards(g_lazy, VK_IMAGE_LAYOUT_UNDEFINED); }

bool edge_before_begin(Texture* t, const VkRect2D& area, bool known, VkRect2D* keep, bool clears, VkImageLayout to) {
    if (g_lazy.empty() || !t) return false;
    TexGpu* g = tex_gpu(t);
    for (size_t k = 0; k < g_lazy.size(); ++k) {
        const Guard& gd = g_lazy[k];
        if (gd.g != g) continue;
        if (clears) {                     // the pass clears the whole target, band included: the guard has nothing left to do
            g_lazy.erase(g_lazy.begin() + static_cast<std::ptrdiff_t>(k));
            touch_hook_sync();
            return false;
        }
        const VkRect2D part{{0, 0}, {gd.vw, gd.vh}};
        if (known && area.offset.x >= 0 && area.offset.y >= 0 && area.offset.x + area.extent.width <= gd.vw && area.offset.y + area.extent.height <= gd.vh) {
            if (!keep->extent.width) *keep = part;   // the pass keeps to the part: the guard can wait
            else *keep = {{0, 0}, {std::min(keep->extent.width, gd.vw), std::min(keep->extent.height, gd.vh)}};
            return false;
        }
        edge_touch(g, to);
        return true;
    }
    return false;
}

void edge_lazy_stats(uint64_t* saved, uint64_t* done) {
    *saved = g_lazy_saved;
    *done = g_lazy_done;
    g_lazy_saved = g_lazy_done = 0;
}

}  // namespace replay
}  // namespace nxrt::nvn::be::gpu
