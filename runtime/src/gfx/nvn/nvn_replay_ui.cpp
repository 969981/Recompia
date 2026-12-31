// SPDX-License-Identifier: GPL-3.0-or-later
// The game's 2D left out of the picture while code asks for it (nxrt/ui_layer.h, #572): the textures the game presents, and the draw rule.
// Render thread only (the replay and the present both run there).
#include "nvn_replay_internal.h"
#include "nxrt/extras.h"
#include "nxrt/game.h"
#include "nxrt/game_render.h"
#include "nxrt/ui_layer.h"
#include "nxrt/vr.h"
#include <utility>
#include "extras/dlssg.h"
#include "extras/framegen.h"
#include "extras/stereo.h"

namespace nxrt::nvn::be::gpu {

namespace {
// The last textures presented. The game presents its window textures in turn (two or three), so these are exactly those within a few
// frames. Held by reference so a slot never names a texture object that was freed and made again at the same address.
struct Presented {
    static constexpr size_t kSlots = 4;
    Ref<Texture> tex[kSlots];
    size_t next = 0;
};
Presented g_presented;
}  // namespace

namespace replay {
static int g_masks = 0;        // hud_layer_draw
static int g_odd = 0;          // the same for masks that hud_layer_draw cannot do
CutOut g_cut_out;
const P_DrawElements* g_elements = nullptr;
static Ref<Texture> g_cut_for; // the target of the masked part being made, none: none is
static Target g_cut_at;       // its view
static bool g_cut_drawn = false;   // it has its content
static bool g_cut_none = false;    // the last mask was one of nothing: what is drawn through it does not show
static int g_cut_groups = 0;   // of this frame
static void mask_close();
bool g_stretched = false;
static int g_stretches = 0;    // frames that had one
}  // namespace replay

void replay_note_presented(Texture* t) {
    if (!t) return;
    if (replay::g_cut_for.get()) replay::mask_close();
    replay::g_cut_groups = 0;
    replay::g_cut_none = false;
    if (replay::g_masks) --replay::g_masks;
    if (replay::g_odd) --replay::g_odd;
    replay::piece_frame();
    replay::g_stretches += std::exchange(replay::g_stretched, false) ? 1 : 0;
    for (const Ref<Texture>& r : g_presented.tex)
        if (r.get() == t) return;
    g_presented.tex[g_presented.next++ % Presented::kSlots] = Ref<Texture>::share(t);
}

namespace replay {

// This draw's colour target 0 is one of the textures the game presents.
bool into_presented() {
    if (S.ncolor == 0 || !S.color_tex[0]) return false;
    Texture* target = S.color_tex[0].get();
    for (const Ref<Texture>& r : g_presented.tex)
        if (shares_image(target, r.get())) return true;
    return false;
}

// A headset's HUD layer (extras/stereo.h): after the first 2D draw the presented texture holds the 2D alone, on black, and its alpha how much
// of the picture behind still shows, 1 where nothing was drawn. A draw with destination factor D leaves D of what was there, so the alpha is
// multiplied by D and never takes the source's own: colour + alpha * picture is then what the game's own blending makes.
// Some of the 2D is cut out with a mask the game makes in that alpha: a few draws write the mask, the next ones draw the content through it.
// Such a group goes to an image of its own (g_cut_out), blended as the game does it, and from there over the layer with the mask as its cover
// (extras::stereo::cut_out_over). Inside the world a draw that cannot be done so is left out, in a menu too: nothing there may show the picture behind it. On the big
// screen the big menus, and for masks of another sort any menu, stay as the game draws them: g_masks counts down the frames since a mask was
// seen.
constexpr int kMaskFrames = 20, kMostGroups = 40;
enum class Mask { None, Write, Read, Odd };

static bool masks_done() {
    const bool menu = vr::menu_fills.load(std::memory_order_relaxed), in = vr::inside();
    return in || (!menu && !g_odd);
}

static Mask mask_draw() {
    if (!extras::stereo::active() || !(S.color.blend_enable_mask & 1)) return Mask::None;
    const auto reads = [](int f) { return f == NVN_BLEND_FUNC_DST_ALPHA || f == NVN_BLEND_FUNC_ONE_MINUS_DST_ALPHA; };
    const BlendInfo& b = S.blend[0];
    const bool writes = b.src_rgb == NVN_BLEND_FUNC_ZERO && b.dst_rgb == NVN_BLEND_FUNC_ONE;
    if (!(reads(b.src_rgb) || reads(b.dst_rgb) || writes) || !into_presented()) return Mask::None;
    g_masks = kMaskFrames;
    return writes ? Mask::Write : b.src_rgb == NVN_BLEND_FUNC_DST_ALPHA && b.dst_rgb == NVN_BLEND_FUNC_ONE_MINUS_DST_ALPHA ? Mask::Read : Mask::Odd;
}

static void odd(const char* what, int n) {
    if (!g_odd) NXLOG_I("stereo", "2D with a mask that cannot be done apart: %s %d%s", what, n, vr::menu_fills.load(std::memory_order_relaxed) ? ", a menu" : "");
    g_odd = kMaskFrames;
}

// The masked part made so far goes over the layer.
static void mask_close() {
    Texture* t = g_cut_for.get();
    if (std::exchange(g_cut_drawn, false)) {
        end_pass_full_barrier();
        const auto old = tex_layout(t);
        tex_transition(t, *F, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        extras::stereo::cut_out_over(device(), F->cb, tex_attachment_view(t, g_cut_at.level, g_cut_at.layer, 1, g_cut_at.view_format),
                                      tex_attachment_format(t, g_cut_at.view_format), tex_image_extent(t), g_cut_out.area);
        memory_barrier(F->cb);
        tex_transition(t, *F, old);
        shadow_invalidate();
        if (gpass_on()) gpass_stamp(*F, "a masked part of the HUD", 0);
    }
    g_cut_for = {};
}

// Only the part of the image that the masks cover is emptied, drawn and laid over the 2D, not all of the picture for a few buttons.
// Where a draw of the game's 2D (game::Render::page_vs) lands, in the pixels of t, two more around it; false: not known.
// Its vertex shader: attribute 0 numbers a piece, whose 3 rows of 4 floats begin at block 0's vector 6 + 3 * piece, attribute 3 is the corner; the
// projection's columns are vectors 2 to 5.
static bool by_area() { return extras::stereo::active(); }

static bool ui_area(Texture* t, VkRect2D* out) {
    const game::Render* gr = game::info().render;
    if (!by_area() || !gr || !gr->page_vs || !S.stage[kVertex] || S.stage[kVertex]->hash != gr->page_vs) return false;
    const GState::Bind& u = S.ubo[kVertex][0];
    const P_DrawElements* p = g_elements;
    if (!p || !p->count || p->count > 4096 || p->instance_count > 1 || !u.addr || S.attr_count < 4 || S.nvp != 1 || t->b.width <= 0) return false;
    const VertexAttribInfo &piece = S.attr[0], &corner = S.attr[3];
    const int size = corner.format == 22 ? 2 : corner.format == 34 ? 3 : corner.format == 46 ? 4 : 0;   // floats: NVNformat RG32F, RGB32F, RGBA32F
    const uint8_t* ix = host_ptr(p->index_address);
    if (piece.format != 10 || !size || !ix) return false;   // 10: R32F
    const auto vec = [&](uint64_t i, float* v) { return (i + 1) * 16 <= u.size && (std::memcpy(v, host_ptr(u.addr + i * 16), 16), true); };
    const auto read = [&](const VertexAttribInfo& a, int64_t v, float* to, int n) {
        const GState::Bind& b = S.vtx[a.stream];
        const uint64_t off = static_cast<uint64_t>(v) * static_cast<uint64_t>(S.stream[a.stream].stride) + static_cast<uint64_t>(a.relative_offset);
        return b.addr && v >= 0 && off + 4 * static_cast<uint64_t>(n) <= b.size && (std::memcpy(to, host_ptr(b.addr + off), 4 * static_cast<size_t>(n)), true);
    };
    float col[4][4], lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
    for (uint64_t c = 0; c < 4; ++c) if (!vec(2 + c, col[c])) return false;
    const uint32_t wide = index_size_bytes(static_cast<int>(p->type));
    for (uint32_t i = 0; i < p->count; ++i) {
        uint32_t v = 0;
        std::memcpy(&v, ix + i * wide, wide);
        float n = 0, at[4] = {0, 0, 0, 1}, row[3][4], clip[4], w[3];
        if (!read(piece, int64_t{v} + p->base_vertex, &n, 1) || !read(corner, int64_t{v} + p->base_vertex, at, size) || !(n >= 0 && n < 4096)) return false;
        for (uint64_t r = 0; r < 3; ++r) {
            if (!vec(6 + 3 * static_cast<uint64_t>(n) + r, row[r])) return false;
            w[r] = row[r][0] * at[0] + row[r][1] * at[1] + row[r][2] * at[2] + row[r][3] * at[3];
        }
        for (int k = 0; k < 4; ++k) clip[k] = w[0] * col[0][k] + w[1] * col[1][k] + w[2] * col[2][k] + at[3] * col[3][k];
        if (!(clip[3] > 1e-3f)) return false;
        const bool down = S.window_origin == NVN_WINDOW_ORIGIN_MODE_LOWER_LEFT;
        const float xy[2] = {S.vp[0][0] + (clip[0] / clip[3] + 1) / 2 * S.vp[0][2], S.vp[0][1] + (down ? 1 + clip[1] / clip[3] : 1 - clip[1] / clip[3]) / 2 * S.vp[0][3]};
        for (int k = 0; k < 2; ++k) {
            if (!std::isfinite(xy[k])) return false;
            lo[k] = std::min(lo[k], xy[k]), hi[k] = std::max(hi[k], xy[k]);
        }
    }
    const VkExtent3D e = tex_image_extent(t);
    const float scale = static_cast<float>(e.width) / static_cast<float>(t->b.width);
    const auto px = [scale](float v, int more, uint32_t most) { return static_cast<int32_t>(std::clamp(std::floor(v * scale) + static_cast<float>(more), 0.0f, static_cast<float>(most))); };
    const int32_t x0 = px(lo[0], -2, e.width), y0 = px(lo[1], -2, e.height), x1 = px(hi[0], 3, e.width), y1 = px(hi[1], 3, e.height);
    if (x1 <= x0 || y1 <= y0) *out = {{0, 0}, {1, 1}};   // beside the picture
    else *out = {{x0, y0}, {static_cast<uint32_t>(x1 - x0), static_cast<uint32_t>(y1 - y0)}};
    return true;
}

static VkRect2D around(const VkRect2D& a, const VkRect2D& b) {
    const int32_t x = std::min(a.offset.x, b.offset.x), y = std::min(a.offset.y, b.offset.y);
    const int32_t x1 = std::max(a.offset.x + static_cast<int32_t>(a.extent.width), b.offset.x + static_cast<int32_t>(b.extent.width));
    const int32_t y1 = std::max(a.offset.y + static_cast<int32_t>(a.extent.height), b.offset.y + static_cast<int32_t>(b.extent.height));
    return {{x, y}, {static_cast<uint32_t>(x1 - x), static_cast<uint32_t>(y1 - y)}};
}

void cut_out_widened() {
    if (!P.cut_out) return;
    const VkRect2D a = g_cut_out.area, b = g_cut_out.was;
    const auto end = [](const VkRect2D& r) { return VkOffset2D{r.offset.x + static_cast<int32_t>(r.extent.width), r.offset.y + static_cast<int32_t>(r.extent.height)}; };
    const VkOffset2D ae = end(a), be = end(b);
    VkClearRect r[4];
    uint32_t n = 0;
    const auto add = [&](int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
        if (x1 > x0 && y1 > y0) r[n++] = {{{x0, y0}, {static_cast<uint32_t>(x1 - x0), static_cast<uint32_t>(y1 - y0)}}, 0, 1};
    };
    add(a.offset.x, a.offset.y, ae.x, b.offset.y), add(a.offset.x, be.y, ae.x, ae.y);
    add(a.offset.x, b.offset.y, b.offset.x, be.y), add(be.x, b.offset.y, ae.x, be.y);
    VkClearAttachment c = {VK_IMAGE_ASPECT_COLOR_BIT, 0, {}};
    c.clearValue.color = {{-1.0f, -1.0f, -1.0f, 0.0f}};
    if (n) vkCmdClearAttachments(F->cb, 1, &c, n, r);
    g_cut_out.wider = false;
}

// Before the draw's pass is begun. 0: a draw as ever, 1: into the layer, 2 and 3: writes a mask, draws through it, in g_cut_out; -1: left out.
int hud_layer_draw() {
    const Mask m = mask_draw();
    if (!extras::stereo::apart()) return 0;
    if (m == Mask::None) {
        if (!into_presented()) return 0;
        if (g_cut_for.get()) mask_close();
        return 1;
    }
    if (g_cut_for.get() && (g_cut_for.get() != S.color_tex[0].get() || (m == Mask::Write && g_cut_drawn))) mask_close();
    if (m == Mask::Odd || !masks_done()) {
        if (m == Mask::Odd) odd("blending", S.blend[0].src_rgb * 100 + S.blend[0].dst_rgb);
        return -1;   // on the big screen the frames after this one are left whole
    }
    // a mask that is nothing everywhere, as the game empties the place of the next one: an image just emptied is that already
    const bool nothing = m == Mask::Write && by_area() && S.blend[0].src_a == NVN_BLEND_FUNC_ZERO && S.blend[0].dst_a == NVN_BLEND_FUNC_ZERO;
    if (!g_cut_for.get()) {
        Texture* t = S.color_tex[0].get();
        if (nothing) return g_cut_none = true, -1;
        if (m == Mask::Read && g_cut_none) return -1;
        g_cut_none = false;
        if (m == Mask::Read) return odd("content without a mask", g_cut_groups), -1;
        if (++g_cut_groups > kMostGroups) return odd("groups", g_cut_groups), -1;
        end_pass_full_barrier();
        g_cut_out.view = extras::stereo::cut_out(device(), F->cb, tex_image_extent(t));
        if (!g_cut_out.view) return odd("no image", 0), -1;
        g_cut_out.fresh = true;
        g_cut_out.wider = false;
        const VkExtent3D e = tex_image_extent(t);
        if (!ui_area(t, &g_cut_out.area)) g_cut_out.area = {{0, 0}, {e.width, e.height}};
        g_cut_for = Ref<Texture>::share(t);
        g_cut_at = make_target(t, S.color_view[0], S.color_has_view[0]);
    }
    else if (m == Mask::Write && !nothing) {
        const VkExtent3D e = tex_image_extent(g_cut_for.get());
        VkRect2D a;
        if (!ui_area(g_cut_for.get(), &a)) a = {{0, 0}, {e.width, e.height}};
        a = around(a, g_cut_out.area);
        if (std::memcmp(&a, &g_cut_out.area, sizeof a)) {
            end_pass_full_barrier();
            if (!g_cut_out.fresh) g_cut_out.was = g_cut_out.area, g_cut_out.wider = true;
            g_cut_out.area = a;
        }
    }
    g_cut_drawn |= m == Mask::Read;
    g_cut_out.on = true;
    return m == Mask::Write ? 2 : 3;
}

void hud_layer_blend(GraphicsKey& key, int how) {
    if (how == 2) return;            // the game's own
    if (how == 3) {                  // the content times the mask, the mask stays
        key.blend_dst_rgb[0] = VK_BLEND_FACTOR_ZERO;
        key.blend_src_a[0] = VK_BLEND_FACTOR_ZERO;
        key.blend_dst_a[0] = VK_BLEND_FACTOR_ONE;
        key.blend_op_a[0] = VK_BLEND_OP_ADD;
        return;
    }
    if (!key.blend_enable[0]) {
        key.blend_enable[0] = 1;
        key.blend_src_rgb[0] = VK_BLEND_FACTOR_ONE;
        key.blend_dst_rgb[0] = VK_BLEND_FACTOR_ZERO;
        key.blend_op_rgb[0] = VK_BLEND_OP_ADD;
    }
    key.blend_src_a[0] = VK_BLEND_FACTOR_ZERO;
    key.blend_dst_a[0] = key.blend_dst_rgb[0];
    key.blend_op_a[0] = VK_BLEND_OP_ADD;
    if (key.write_mask[0]) key.write_mask[0] |= VK_COLOR_COMPONENT_A_BIT;
}

bool hud_masks() { return g_masks != 0 && !masks_done(); }

// A menu that covers all of the picture: the game leaves the scene it draws below 100 % where it is, a smaller world in the corner.
// ponytail: only where the stretch's shader is one the game layer names; at 100 % there is none, and the scene is whole anyway
static bool scene_left() {
    float fx = 1.0f, fy = 1.0f;
    extras::scene_fraction(&fx, &fy);
    return (fx < 1.0f || fy < 1.0f) && !g_stretched && g_stretches > 60;
}

void capture_before_ui(const ShaderInfo* vs, bool stretch) {
    const bool dl = extras::dlssg::needs_capture(), fg = extras::framegen::needs_capture(), eyes = g_headset && !stretch && extras::stereo::needs_capture();
    if (!(dl || fg || eyes) || !vs || vs->refl.vertex_inputs().empty() || g_xfb.active || !into_presented()) return;
    auto* t = S.color_tex[0].get();
    end_pass_full_barrier();
    const auto old = tex_layout(t);
    const bool lean = eyes && extras::stereo::take_lean();
    if (dl || fg || !lean) tex_transition(t, *F, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    if (dl) extras::dlssg::capture(device(), F->cb, tex_image(t), tex_present_format(t), tex_image_extent(t));
    if (fg) extras::framegen::capture(device(), F->cb, tex_image(t), tex_present_format(t), tex_image_extent(t));
    if (eyes) {
        if (!lean)   // else nothing to copy: the scene is already the eyes' own
            extras::stereo::capture(device(), F->cb, tex_image(t), tex_present_format(t), tex_image_extent(t));
        if (extras::stereo::take_apart(hud_masks(), scene_left())) {   // from here the texture holds the 2D alone (hud_layer_blend)
            tex_transition(t, *F, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            const VkClearColorValue none = {{0.0f, 0.0f, 0.0f, 1.0f}};
            const VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdClearColorImage(F->cb, tex_image(t), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &none, 1, &all);
        }
    }
    tex_transition(t, *F, old);
    if (gpass_on()) gpass_stamp(*F, "scene before the HUD", 0);
}

bool ui_skip_draw(const ShaderInfo* vs) {
    if (g_headset && vr::inside()) {   // the game's mark of its target, wherever it draws it
        // It is there only while a move is meant and the hand is empty
        const game::Render* gr = game::info().render;
        if (gr && gr->jitter_decal_fs && S.stage[kFragment] && S.stage[kFragment]->hash == gr->jitter_decal_fs &&
            (vr::marked || vr::out_to_place || !(vr::move_meant || vr::far_move))) return true;
    }
    if (!ui_layer::hidden()) return false;
    if (!vs || vs->refl.vertex_inputs().empty() || g_xfb.active) return false;
    return into_presented();
}

bool g_drew_2d = false;

void note_first_2d() {
    if ((S.color.blend_enable_mask & 1) && into_presented()) g_drew_2d = true;
}

void ui_shutdown() { g_presented = Presented(), g_cut_for = {}; }

}  // namespace replay
}  // namespace nxrt::nvn::be::gpu
