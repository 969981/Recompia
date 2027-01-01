// SPDX-License-Identifier: GPL-3.0-or-later
// Upscaler hooks of the replay: temporal upscaling (camera block, jitter, the tone-map draw), SMAA at the tone map and the scene upscaler at the
// game's scene stretch draw.
#include "nvn_replay_internal.h"
#include "extras/fsr1_spatial.h"
#include "extras/smaa_scene.h"
#include "extras/sgsr_spatial.h"
#include "extras/framegen.h"
#include "extras/stereo.h"

#include "nxrt/game.h"
#include "nxrt/game_render.h"
#include "nxrt/gfx_tuning.h"
#include "nxrt/platform_facts.h"
#include "nxrt/scene_depth.h"

#include <bit>
#include <cmath>
#include <cstring>
#include <utility>

namespace nxrt::nvn::be::gpu {
namespace replay {
SceneOverride g_su;
TsrBlock g_tsr;
static Ref<Texture> g_tsr_depth;                   // temporal upscaling: the depth target of the G-buffer draw that gave this frame's camera
static bool g_tsr_from_prepass = false;            // ... the camera came from a depth-only draw (temporal_gbuffer_note)
static uint64_t g_tsr_frame = 0;                    // temporal upscaling: tone-map draws so far (the jitter phase of the frame being drawn)
// Temporal upscaling at the frame's scene enlargement (temporal_deferred). g_tsr_stretch_frame: the frame (g_tsr_frame) whose scene
// stretch last enlarged the scene; g_tsr_deferred: this frame's tone map left the temporal pass to that draw.
static uint64_t g_tsr_stretch_frame = 0;
static bool g_tsr_deferred = false;
// Frames without a temporal result since the last one (no camera, or the upscaler failed), and why the draws gave no camera: said in the
// log by tsr_count_result (#1357).
static struct {
    uint32_t frames = 0, next_report = 600;            // frames without a result; the count at which the log says so next
    uint32_t no_gbuffer = 0;                           // since the last report: frames with no G-buffer draw at all ...
    uint32_t no_block = 0, in_flight = 0, rejected = 0;   // ... and draws without the camera block / with a GPU write over it / with no valid camera in it
    uint32_t eval_fail = 0;                            // frames where a camera was found, yet the temporal pass gave no result
    bool gbuffer = false;                              // the frame being drawn has a G-buffer draw
    uint32_t words[kTsrMaxWords] = {};                 // the last block without a valid camera
} g_tsr_miss;
void tsr_resolve() {
    g_tsr.resolved = true;
    const game::CameraBlock* cb = extras::temporal_camera_block();
    if (!cb) return;
    g_tsr.stage = cb->stage;
    g_tsr.slot = cb->slot;
    g_tsr.bytes = extras::temporal_camera_bytes();
    g_tsr.colors = cb->gbuffer_colors;
}
// Temporal upscaling: a copy of the game's camera block with this frame's jitter added (extras::temporal_jitter_block). False: left alone.
bool tsr_jitter(uint32_t* words, size_t n_words) {
    Texture* d = S.depth_tex.get();
    if (!d || !tex_gpu(d)) return false;
    const VkExtent3D e = tex_image_extent(d, 0);
    float fx = 1.0f, fy = 1.0f;
    extras::scene_fraction(&fx, &fy);   // the scene's viewport is that part of the target: half a pixel of it
    const uint32_t w = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(e.width * fx)));
    const uint32_t h = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(e.height * fy)));
    return extras::temporal_jitter_block(words, n_words, w, h, g_tsr_frame);
}

// The temporal pass ran in the frame before (temporal_run gave a result): only then is the camera jittered (tsr_cam_copy), so a frame
// that is shown without the pass (no camera found, the stretch never came, the mode just switched on) is not a raw jittered frame (only the first frame without the pass can be, the one that shows it lost).
static bool g_tsr_live = false;
// The game's jitter decal pass (game::Render::jitter_decal_vs / _fs): drawn with depth test and write before the frame's camera block is
// bound, from a projection block of its own (slot 0 of the vertex stage, a view-projection in floats 0..15). Left unjittered while the
// ground is drawn jittered, the ground won the depth test at some jitter phases and the decal flickered under a temporal upscaler; that
// projection now gets the same frame jitter.
// Only a fallback since the camera is taken from the depth prepass (temporal_gbuffer_note): with the frame's camera known, the decal's
// projection is one of its copies (tsr_other_wanted). Only into the G-buffer: the same shaders also draw a small pass later in the frame.
bool marker_draw(int stage, int slot, uint64_t size) {
    if (stage != kVertex || slot != 0 || size < 64 || !g_tsr_live || !S.stage[kVertex] || !S.stage[kFragment]) return false;
    if (S.ncolor < g_tsr.colors || !S.depth_tex || S.depth_tex->b.width < 256 || S.depth_tex->b.height < 256) return false;
    const game::Render* gr = game::info().render;
    return gr && gr->jitter_decal_vs && gr->jitter_decal_fs && S.stage[kVertex]->hash == gr->jitter_decal_vs &&
           S.stage[kFragment]->hash == gr->jitter_decal_fs && !extras::temporal_camera_ready();
}

bool marker_jitter(float* vp) {
    Texture* depth = S.depth_tex.get();
    if (!g_tsr_live || !depth || !tex_gpu(depth)) return false;
    const VkExtent3D e = tex_image_extent(depth, 0);
    float fx = 1.0f, fy = 1.0f;
    extras::scene_fraction(&fx, &fy);   // the scene's viewport is that part of the target, as for the camera (tsr_jitter)
    const uint32_t w = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(e.width * fx)));
    const uint32_t h = std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(e.height * fy)));
    static bool told = false;
    if (!told) {
        told = true;
        NXLOG_I(kTag, "temporal: the game's decal projection gets the frame jitter too (%ux%u)", w, h);
    }
    return extras::temporal_jitter_matrix(vp, w, h, g_tsr_frame);
}

bool tsr_cam_copy(uint64_t addr, uint32_t* words) {
    if (!g_tsr_live || g_tsr.bytes > kTsrMaxWords * 4 || !gw_settled_fast(addr, g_tsr.bytes) || out_overlaps(addr, g_tsr.bytes)) return false;
    std::memcpy(words, host_ptr(addr), g_tsr.bytes);
    return tsr_jitter(words, g_tsr.bytes / 4);
}

// Copies of the scene camera's view-projection sit in other blocks too (G-buffer passes with their own block layout, the decal
// and lighting passes) and its inverse in the lighting passes (world positions from the depth). Jittering only the camera block made the
// frame inconsistent: some geometry was drawn jittered and some not, and the lighting rebuilt positions from the jittered depth with the
// unjittered inverse, so some faces fell into shade depending on the offset (dark walls, looks switching between frames). Every block bound
// while the frame has a jittered camera is searched once (per stage, slot, fragment program and size) for the frame's unjittered
// view-projection or its inverse; where found, the binding is copied with the jittered matrix (or its inverse) in its place.
namespace {
struct OtherCam { std::vector<std::pair<uint32_t, uint8_t>> at; };   // float offset, 1 view-projection / 2 its inverse
std::unordered_map<uint64_t, OtherCam> g_other;
const OtherCam* g_other_hit = nullptr;   // the bind being prepared (tsr_other_wanted -> tsr_other_patch)
float g_m[4][16];                        // this frame's view-projection, its inverse, jittered, jittered inverse
bool near16(const float* a, const float* b) {
    float mx = 0;
    for (int i = 0; i < 16; ++i) mx = std::max(mx, std::fabs(b[i]));
    for (int i = 0; i < 16; ++i) if (!(std::fabs(a[i] - b[i]) <= 1e-3f * mx)) return false;
    return mx > 0;
}
}  // namespace

bool tsr_other_wanted(int stage, int slot, uint64_t addr, uint64_t size) {
    g_other_hit = nullptr;
    if (!g_tsr_live || size < 64 || !extras::temporal_frame_matrices(g_m[0], g_m[1], g_m[2], g_m[3])) return false;
    const uint64_t prog = reinterpret_cast<uintptr_t>(S.stage[kFragment]);
    const uint64_t key = (prog * 0x9E3779B97F4A7C15ull) ^ (size << 8) ^ (static_cast<uint64_t>(stage) << 4) ^ static_cast<uint64_t>(slot);
    const size_t nf = static_cast<size_t>(std::min<uint64_t>(size, 65536) / 4);
    if (!gw_settled_fast(addr, nf * 4) || out_overlaps(addr, nf * 4)) return false;
    auto it = g_other.find(key);
    if (it == g_other.end()) {   // first time: where this block holds the camera
        OtherCam oc;
        const float* f = reinterpret_cast<const float*>(host_ptr(addr));
        for (size_t o = 0; o + 16 <= nf; o += 4) {
            if (near16(f + o, g_m[0])) oc.at.push_back({static_cast<uint32_t>(o), 1});
            else if (near16(f + o, g_m[1])) oc.at.push_back({static_cast<uint32_t>(o), 2});
        }
        static int told = 0;
        if (!oc.at.empty() && told < 40) {
            ++told;
            NXLOG_I(kTag, "temporal: the camera's %s also at stage %d slot %d float %u (fs %s, %llu-byte block): jittered there too", oc.at[0].second == 1 ? "view-projection"
                    : "inverse view-projection", stage, slot, oc.at[0].first, S.stage[kFragment] ? S.stage[kFragment]->hash.c_str() : "-", static_cast<unsigned long long>(size));
        }
        it = g_other.emplace(key, std::move(oc)).first;
    }
    if (it->second.at.empty()) return false;
    g_other_hit = &it->second;
    return true;
}

void tsr_other_patch(uint8_t* words, size_t bytes) {
    if (!g_other_hit) return;
    for (const auto& a : g_other_hit->at) {
        if ((a.first + 16) * 4 > bytes) continue;
        float* f = reinterpret_cast<float*>(words) + a.first;
        if (a.second == 1 && near16(f, g_m[0])) std::memcpy(f, g_m[2], sizeof g_m[2]);   // still this frame's matrix: the jittered one in its place
        else if (a.second == 2 && near16(f, g_m[1])) std::memcpy(f, g_m[3], sizeof g_m[3]);
    }
    g_other_hit = nullptr;
}

// Scene upscaler (S14, #571, src/gfx/extras/hdr_nvn.h): before the game's scene stretch draw, FSR 1 / NIS enlarge the scene part of its
// input to the target's size and the draw samples that instead, or Nearest gives the input the nearest sampler (scene_stretch_for_draw).
// The override lives until the next draw.
// Temporal upscaling (FSR 3 / DLSS / DLAA, src/gfx/extras/temporal.h): a G-buffer draw (the game's count of colour targets and a depth target)
// offers its binding of the game's camera block; the first valid one of the frame is kept with its depth target. Called only while
// extras::temporal_wanted(), so the game names a block and g_tsr holds it.
// The depth prepass before the G-buffer (no colour target, depth written into a depth-stencil target) binds the same block: taken from
// there, the camera is known before the first draw that binds a valid camera block. Draws before it use copies of the view-projection
// in blocks of their own (decals on the ground, whatever their shaders: game::Render::jitter_decal_vs names one pair only); left
// unjittered they lost the depth test to the jittered prepass at some jitter phases and flickered under a temporal upscaler. Shadow
// maps (depth only) and stencil masks (no depth write) are not taken. A later G-buffer draw into another depth target replaces a camera
// taken from a prepass; a frame with no G-buffer draw at all drops it (temporal_run).
// Tuning::piece: where the piece is in this frame's picture (clip space, left, bottom, right, top), known from the frame's first draw with the
// camera on, for the draws that fill the same viewport until the scene is enlarged. The sides are a few pixels out: filters read past an edge.
static struct { bool on = false; float vp[4], at[4]; } g_piece;
static void piece_note(const float* words) {
    const gfx::Tuning& t = gfx::tuning();
    const game::CameraBlock* cb = extras::temporal_camera_block();
    g_piece.on = false;
    if (!t.piece_on.load(std::memory_order_relaxed) || !cb || !S.nvp || g_stretched) return;
    const float* m = words + cb->view_proj;
    float lo[2] = {1, 1}, hi[2] = {-1, -1};
    for (int i = 0; i < 8; ++i) {
        float p[3], c[4];
        for (int k = 0; k < 3; ++k) p[k] = t.piece[(i >> k & 1) * 3 + k].load(std::memory_order_relaxed);
        for (int r = 0; r < 4; ++r) c[r] = m[r] * p[0] + m[4 + r] * p[1] + m[8 + r] * p[2] + m[12 + r];
        if (c[3] < 10.0f) return;   // a corner beside or behind the eye: all of the picture
        for (int k = 0; k < 2; ++k) lo[k] = std::min(lo[k], c[k] / c[3]), hi[k] = std::max(hi[k], c[k] / c[3]);
    }
    for (int k = 0; k < 2; ++k) g_piece.at[k] = std::max(lo[k] - 0.03f, -1.0f), g_piece.at[2 + k] = std::min(hi[k] + 0.03f, 1.0f);
    std::copy_n(S.vp[0], 4, g_piece.vp);
    g_piece.on = true;
    g_cmd.dirty |= kDynVp;
}
VkRect2D piece_scissor(const VkRect2D& sc, const VkViewport& vp) {
    if (!g_piece.on || g_stretched || !S.nvp || std::memcmp(S.vp[0], g_piece.vp, sizeof g_piece.vp) != 0) return sc;
    // the part of a side, whole pixels outwards, within the scissor
    const auto side = [](float from, float size, float lo, float hi, int32_t off, uint32_t ext, int32_t& a, uint32_t& n) {
        const float p = from + (0.5f + 0.5f * lo) * size, q = from + (0.5f + 0.5f * hi) * size;
        a = std::max(off, static_cast<int32_t>(std::floor(std::min(p, q))));
        n = static_cast<uint32_t>(std::max(0, std::min(off + static_cast<int32_t>(ext), static_cast<int32_t>(std::ceil(std::max(p, q)))) - a));
    };
    VkRect2D out;
    side(vp.x, vp.width, g_piece.at[0], g_piece.at[2], sc.offset.x, sc.extent.width, out.offset.x, out.extent.width);
    side(vp.y, vp.height, g_piece.at[1], g_piece.at[3], sc.offset.y, sc.extent.height, out.offset.y, out.extent.height);
    return out;
}
void piece_frame() { g_piece.on = false; }

// The ground's draws have the view-projection where the camera's block has it, but no view matrix after it. With nothing else in the picture that has
// one, or one far from the origin whose two matrices do not agree to a thousandth (parse_camera), there is no camera, so no depth, and the headset
// shows the picture flat. The view made of the view-projection (by columns): its last row is the way ahead, the first two are right and up times the lens.
static void view_of(const float* m, float* v) {
    double row[3][4], len[3];
    for (int i = 0; i < 3; ++i) {
        for (int c = 0; c < 4; ++c) row[i][c] = m[4 * c + (i == 2 ? 3 : i)];
        if (i < 2) {   // without a jitter, which leans them ahead
            const double lean = row[i][0] * m[3] + row[i][1] * m[7] + row[i][2] * m[11];
            for (int c = 0; c < 4; ++c) row[i][c] -= lean * m[4 * c + 3];
        }
        len[i] = i < 2 ? std::sqrt(row[i][0] * row[i][0] + row[i][1] * row[i][1] + row[i][2] * row[i][2]) : 1.0;
    }
    const double turned = (row[0][1] * row[1][2] - row[0][2] * row[1][1]) * row[2][0] + (row[0][2] * row[1][0] - row[0][0] * row[1][2]) * row[2][1] +
                          (row[0][0] * row[1][1] - row[0][1] * row[1][0]) * row[2][2];
    if (turned < 0) len[2] = -1.0;   // a rotation, no mirror
    for (int c = 0; c < 4; ++c) {
        for (int i = 0; i < 3; ++i) v[4 * c + i] = static_cast<float>(row[i][c] / len[i]);
        v[4 * c + 3] = c == 3 ? 1.0f : 0.0f;
    }
}
// Only for the Table (piece_on): the camera's block `w` from a draw of the ground; not a camera's matrix: parse_camera says no.
static bool ground_camera(float* w) {
    const game::Render* r = game::info().render;
    const game::CameraBlock* cb = extras::temporal_camera_block();
    if (!r || !r->ground || !cb || !gfx::tuning().piece_on.load(std::memory_order_relaxed) || !extras::stereo::active() || S.ncolor < r->ground->colors) return false;
    bool is = false;
    for (const char* h : r->ground->vs) is = is || (h && S.stage[kVertex] && S.stage[kVertex]->hash == h);
    const GState::Bind& u = S.ubo[g_tsr.stage][g_tsr.slot];
    if (!is || !u.addr || u.size < 64 || !gw_settled_fast(u.addr, 64) || out_overlaps(u.addr, 64)) return false;
    std::memcpy(w + cb->view_proj, host_ptr(u.addr), 64);
    view_of(w + cb->view_proj, w + cb->view);
    return true;
}

void temporal_gbuffer_note() {
    if (!S.depth_tex || !S.stage[g_tsr.stage]) return;
    const bool gbuf = S.ncolor >= g_tsr.colors;
    const bool prepass = !gbuf && S.ncolor == 0 && S.ds.depth_write && S.depth_tex->fmt && S.depth_tex->fmt->aspect == kAspectDepthStencil &&
                         S.depth_tex->b.width >= 256 && S.depth_tex->b.height >= 256;
    if (gbuf) g_tsr_miss.gbuffer = true;
    if (!gbuf && (!prepass || g_tsr_from_prepass)) return;              // (the rest of the prepass once its camera is kept)
    bool replace = false;
    if (extras::temporal_camera_ready()) {
        if (!g_tsr_from_prepass || !gbuf) return;
        if (S.depth_tex.get() == g_tsr_depth.get()) {                    // the G-buffer draws into the prepass's depth: its camera stays
            g_tsr_from_prepass = false;
            return;
        }
        replace = true;
    }
    if (g_tsr_live && !tex_gpu(S.depth_tex.get())) return;               // not attached yet (this draw does it): tsr_jitter would not jitter
    if (float w[kTsrMaxWords] = {}; gbuf && g_tsr.bytes <= sizeof w && ground_camera(w)) {
        if (std::exchange(replace, false)) extras::temporal_drop_camera();
        extras::temporal_note_gbuffer(reinterpret_cast<const uint32_t*>(w), g_tsr.bytes / 4, nullptr);
        if (extras::temporal_camera_ready()) {
            piece_note(w);
            g_tsr_depth = S.depth_tex;
            g_tsr_from_prepass = false;
            return;
        }
    }
    const GState::Bind& u = S.ubo[g_tsr.stage][g_tsr.slot];
    if (!u.addr || u.size < g_tsr.bytes) {
        ++g_tsr_miss.no_block;
        return;
    }
    // guest memory holds the block only when no GPU write is in flight over it (the draw then binds the GPU's copy, unjittered)
    if (!gw_settled_fast(u.addr, g_tsr.bytes) || out_overlaps(u.addr, g_tsr.bytes)) {
        ++g_tsr_miss.in_flight;
        return;
    }
    if (replace) {
        extras::temporal_drop_camera();
        g_tsr_from_prepass = false;
    }
    uint32_t w[kTsrMaxWords], raw[kTsrMaxWords];
    const size_t n = static_cast<size_t>(g_tsr.bytes / 4);
    std::memcpy(w, host_ptr(u.addr), n * 4);
    std::memcpy(raw, w, n * 4);                                           // the game's own, unjittered (exact still-camera test)
    if (g_tsr_live) tsr_jitter(w, n);                                     // the camera as the draw sees it (tsr_cam_copy jitters the bound copy alike)
    extras::temporal_note_gbuffer(w, n, raw);
    if (extras::temporal_camera_ready()) piece_note(reinterpret_cast<const float*>(w));
    if (!extras::temporal_camera_ready()) {
        ++g_tsr_miss.rejected;
        std::memcpy(g_tsr_miss.words, raw, n * 4);
        return;
    }
    g_tsr_depth = S.depth_tex;
    g_tsr_from_prepass = prepass;
    static bool told = false;
    if (prepass && !told) {
        told = true;
        NXLOG_I(kTag, "temporal: the camera taken from the depth prepass (%dx%d depth target), before the G-buffer", S.depth_tex->b.width,
                S.depth_tex->b.height);
    }
}

// [gfx] shadow_half: a hash of the game's camera block as a G-buffer draw binds it (0 when this draw is not one or the block is not
// readable: guest memory holds it only when no GPU write is in flight over it). The camera standing still keeps the shadow cascades still.
uint64_t camera_block_hash() {
    if (!g_tsr.resolved || !g_tsr.bytes || g_tsr.bytes > kTsrMaxWords * 4 || S.ncolor < g_tsr.colors || !S.depth_tex || !S.stage[g_tsr.stage]) return 0;
    const GState::Bind& u = S.ubo[g_tsr.stage][g_tsr.slot];
    if (!u.addr || u.size < g_tsr.bytes || !gw_settled_fast(u.addr, g_tsr.bytes) || out_overlaps(u.addr, g_tsr.bytes)) return 0;
    const uint8_t* p = host_ptr(u.addr);
    uint64_t h = 0xcbf29ce484222325ull;
    for (uint32_t i = 0; i < g_tsr.bytes; ++i) h = (h ^ p[i]) * 0x100000001b3ull;
    return h | 1;
}

// The game's scene covers only part of its targets (extras::scene_fraction, the game's [upscale] scene_scale, #116): the part of a scene
// image of size `scene` that holds it, and the size of the image the draw that reads it then needs, out / fraction, so that its own lookup
// at uv * fraction lands on the upscaled result in that image's top-left out-sized corner. False: the whole image is the scene.
static bool scene_part(VkExtent2D scene, VkExtent2D out, VkExtent2D* part, VkExtent2D* out_tex, const Texture* scene_tex = nullptr) {
    float fx = 1.0f, fy = 1.0f;
    extras::scene_fraction(&fx, &fy);
    if constexpr (facts::kPhone) {
        // the part this frame drew (the published fraction can belong to the next frame: under dynamic resolution one frame per step
        // enlarged the wrong part)
        uint32_t pw = 0, ph = 0;
        if (scene_tex && frame_scene_part(scene_tex, scene.width, scene.height, &pw, &ph)) {
            fx = pw >= scene.width ? 1.0f : static_cast<float>(pw) / static_cast<float>(scene.width);
            fy = ph >= scene.height ? 1.0f : static_cast<float>(ph) / static_cast<float>(scene.height);
        }
    }
    if (fx >= 1.0f && fy >= 1.0f) return false;
    part->width = std::clamp<uint32_t>(static_cast<uint32_t>(std::lround(scene.width * fx)), 1, scene.width);
    part->height = std::clamp<uint32_t>(static_cast<uint32_t>(std::lround(scene.height * fy)), 1, scene.height);
    // rounded down: fraction * out_tex <= out, so the draw's lookups at uv * fraction stay inside the written out-sized corner
    out_tex->width = std::max<uint32_t>(out.width, static_cast<uint32_t>(out.width / fx));
    out_tex->height = std::max<uint32_t>(out.height, static_cast<uint32_t>(out.height / fy));
    static bool told = false;
    if (!told) {
        told = true;
        NXLOG_I(kTag, "scene upscale: the scene covers %ux%u of its %ux%u target (fraction %.3f x %.3f): %ux%u -> %ux%u, handed to the draw in a "
                "%ux%u image", part->width, part->height, scene.width, scene.height, fx, fy, part->width, part->height, out.width, out.height,
                out_tex->width, out_tex->height);
    }
    return true;
}

// The temporal pass (extras::temporal_evaluate) on a scene image: `src` (a view of `tex` in its sampled layout) holds the scene in its
// top-left `render` texels; the result is `out` large (in an out_tex image when that is larger). hdr: the image is the scene before the
// tone map (the tone-map draw), else display-referred colour (a scene enlargement after it). Null: nothing recorded.
static VkImageView temporal_run(Texture* tex, VkImageView src, VkExtent2D render, VkExtent2D out, VkExtent2D out_tex, bool hdr, VkImageView direct = VK_NULL_HANDLE) {
    g_tsr_deferred = false;
    g_tsr_live = false;
    if (g_tsr_from_prepass) extras::temporal_drop_camera();   // no G-buffer draw confirmed the prepass camera: no temporal pass
    g_tsr_from_prepass = false;
    Texture* depth = g_tsr_depth.get();
    static bool told_depth = false;
    if (!extras::temporal_camera_ready()) {                              // counts the frames without a camera (warns after 120)
        extras::temporal_evaluate(nullptr, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED, {}, {}, false);
        return VK_NULL_HANDLE;
    }
    if (!tex || !src || !depth || !tex_gpu(depth)) {
        ++g_tsr_miss.eval_fail;
        if (!told_depth) {
            told_depth = true;
            NXLOG_W(kTag, "temporal: camera found but no usable scene image / G-buffer depth texture");
        }
        return VK_NULL_HANDLE;
    }
    const VkExtent3D de = tex_image_extent(depth, 0);
    render.width = std::min(render.width, de.width);
    render.height = std::min(render.height, de.height);
    tex_transition(depth, *F, tex_sampled_layout(depth));
    ViewRequest dr;
    dr.depth_aspect = true;
    VkImageView dv = tex_sampled_view(depth, dr);
    if (!dv) {
        ++g_tsr_miss.eval_fail;
        return VK_NULL_HANDLE;
    }
    VkImageView v = extras::temporal_evaluate(&device(), F->cb, src, dv, tex_sampled_layout(depth), render, out, S.depth_mode == NVN_DEPTH_MODE_NEAR_IS_MINUS_W,
                                              out_tex, hdr, direct, VkExtent2D{de.width, de.height});
    if (!v) ++g_tsr_miss.eval_fail;
    g_tsr_live = v != VK_NULL_HANDLE;
    g_cmd.dirty = kAllDirty;                                                  // the passes bind their own compute state
    shadow_invalidate();
    return v;
}

// Counts the frame's temporal result `v` (null: none). While none comes the log says why after 600 frames and then at growing intervals: the
// first report can fall on the title screen, a later one covers the world.
static VkImageView tsr_count_result(VkImageView v) {
    const bool gbuffer = std::exchange(g_tsr_miss.gbuffer, false);
    if (v) {
        if (g_tsr_miss.frames >= 600) NXLOG_I(kTag, "temporal: a result after %u frames without one", g_tsr_miss.frames);
        g_tsr_miss.frames = g_tsr_miss.no_gbuffer = g_tsr_miss.no_block = g_tsr_miss.in_flight = g_tsr_miss.rejected = g_tsr_miss.eval_fail = 0;
        g_tsr_miss.next_report = 600;
        return v;
    }
    if (!gbuffer) ++g_tsr_miss.no_gbuffer;
    if (++g_tsr_miss.frames < g_tsr_miss.next_report) return v;
    g_tsr_miss.next_report = g_tsr_miss.frames * 2;
    NXLOG_I(kTag, "temporal: %u frames without a result (since the last report: %u frames with no G-buffer draw, %u with camera but no result; draws without the "
            "camera block %u, with a GPU write over it %u, with no valid camera in it %u, last reject: %s)",
            g_tsr_miss.frames, g_tsr_miss.no_gbuffer, g_tsr_miss.eval_fail, g_tsr_miss.no_block, g_tsr_miss.in_flight, g_tsr_miss.rejected,
            extras::temporal_last_reject_reason());
    const game::CameraBlock* cb = extras::temporal_camera_block();
    if (cb && g_tsr_miss.rejected) {
        for (const uint32_t at : {cb->view_proj, cb->view}) {
            float f[16];
            std::memcpy(f, g_tsr_miss.words + at, sizeof f);
            NXLOG_I(kTag, "temporal: the last rejected block, floats %u..%u: %.7g %.7g %.7g %.7g | %.7g %.7g %.7g %.7g | %.7g %.7g %.7g %.7g | %.7g %.7g %.7g %.7g",
                    at, at + 15, f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], f[8], f[9], f[10], f[11], f[12], f[13], f[14], f[15]);
        }
    }
    g_tsr_miss.no_gbuffer = g_tsr_miss.no_block = g_tsr_miss.in_flight = g_tsr_miss.rejected = g_tsr_miss.eval_fail = 0;
    return v;
}

// No temporal upscaler, frame generation on (extras/framegen.h): at the tone map the frame's G-buffer depth and camera are complete; the
// camera motion over that depth goes to frame generation (temporal_camera_only). The camera is never jittered here (g_tsr_live stays
// false). The scene covers scene_fraction of the depth target, as for the jitter (tsr_jitter).
static void framegen_camera_run() {
    if (g_tsr_from_prepass) extras::temporal_drop_camera();   // no G-buffer draw confirmed the prepass camera (as temporal_run)
    g_tsr_from_prepass = false;
    if (!extras::temporal_camera_ready()) {
        static uint32_t without = 0;
        if (gfx::tuning().piece_on.load(std::memory_order_relaxed) && ++without % 200 == 1)
            NXLOG_I(kTag, "the Table: %u pictures without a camera, shown flat; draws without its block %u, not readable %u, refused %u (last: %s)", without, g_tsr_miss.no_block, g_tsr_miss.in_flight,
                    g_tsr_miss.rejected, extras::temporal_last_reject_reason());
        return;
    }
    Texture* depth = g_tsr_depth.get();
    // paused by the GPU guard (extras/framegen.h): no pass break, no depth transition; the camera is used up
    if (!depth || !tex_gpu(depth) || (extras::framegen::wanted() && extras::framegen::scene_skipped())) {
        extras::temporal_camera_only(nullptr, VK_NULL_HANDLE, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED, {}, false);   // the camera is used up
        return;
    }
    const VkExtent3D de = tex_image_extent(depth, 0);
    float fx = 1.0f, fy = 1.0f;
    extras::scene_fraction(&fx, &fy);
    const VkExtent2D render{std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(de.width * fx))), std::max<uint32_t>(1, static_cast<uint32_t>(std::lround(de.height * fy)))};
    end_pass();                                                           // compute work cannot run inside a render pass
    tex_transition(depth, *F, tex_sampled_layout(depth));
    ViewRequest dr;
    dr.depth_aspect = true;
    const VkImageView dv = tex_sampled_view(depth, dr);
    extras::temporal_camera_only(&device(), F->cb, dv, tex_sampled_layout(depth), render, S.depth_mode == NVN_DEPTH_MODE_NEAR_IS_MINUS_W);
    g_cmd.dirty = kAllDirty;                                              // the splat bound its own compute state
    shadow_invalidate();
}

// Where the frame's temporal pass runs: at the draw that enlarges the scene, so the result is upscaled once, straight to the size it is
// shown at (#232: at the tone map, a scene part was upscaled, then drawn back into the part by the tone map and stretched bilinearly by
// the game's own stretch: every temporal mode looked like Off). That draw is the game's scene stretch (scene_stretch_for_draw: the copy of
// a scene part over its targets, or the composite into the window texture under a render scale with [gfx] ui_native; the replay treats
// both as the frame's first enlarging stretch). True: a scene part, or the stretch enlarged the scene in the frame before; false: nothing
// enlarges the scene, the tone map runs it (native anti-aliasing on the HDR scene).
static bool temporal_deferred() {
    if (g_tsr_stretch_frame && g_tsr_stretch_frame + 1 >= g_tsr_frame) return true;
    float fx = 1.0f, fy = 1.0f;
    extras::scene_fraction(&fx, &fy);
    return fx < 1.0f || fy < 1.0f;
}

// The tone-map draw with a temporal mode: the largest 2D colour input is the HDR scene; the result (target size) replaces it for this draw.
static void temporal_for_draw(const ProgLayout& pl) {
    Texture* target = S.color_tex[0].get();
    static bool told_intercept = false, told_input = false;
    if (!told_intercept) {
        told_intercept = true;
        NXLOG_I(kTag, "temporal: tone-map draw %s intercepted (target %ux%u)", S.stage[kFragment]->hash.c_str(), target ? target->b.width : 0,
                target ? target->b.height : 0);
    }
    if (!tex_gpu(target)) return;
    Texture* depth = g_tsr_depth.get();
    const BindingDesc* best = nullptr;
    TexResolved best_r{};
    uint64_t best_area = 0;
    for (const BindingDesc& d : pl.bindings) {
        if (d.type != VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) continue;
        const DescriptorBinding& b = d.shader->refl.bindings[d.index];
        if (b.nvn.source != NvnSource::SamplerBinding && b.nvn.source != NvnSource::HandleInUniform) continue;
        if (view_type_for(b) != VK_IMAGE_VIEW_TYPE_2D) continue;
        TexResolved r = resolve_texture(d);
        if (!r.tex || !tex_gpu(r.tex) || tex_is_depth(r.tex) || (depth && shares_image(r.tex, depth))) continue;
        const VkExtent3D e = tex_image_extent(r.tex, 0);
        const uint64_t area = static_cast<uint64_t>(e.width) * e.height;
        if (area > best_area) { best_area = area; best = &d; best_r = r; }
    }
    if (!best) {
        if (!told_input) {
            told_input = true;
            NXLOG_W(kTag, "temporal: the tone-map draw samples no 2D colour texture to use as the scene");
        }
        tsr_count_result(temporal_run(nullptr, VK_NULL_HANDLE, {}, {}, {}, true));
        return;
    }
    const DescriptorBinding& b = best->shader->refl.bindings[best->index];
    const VkExtent3D ce = tex_image_extent(best_r.tex, 0), te = tex_image_extent(target, 0);
    VkExtent2D render{ce.width, ce.height}, out_tex{};
    if (VkExtent2D part{}; scene_part(render, VkExtent2D{te.width, te.height}, &part, &out_tex)) render = part;
    end_pass();                                                           // compute work cannot run inside a render pass
    tex_ensure_current(best_r.tex, *F);
    tex_transition(best_r.tex, *F, tex_sampled_layout(best_r.tex));
    VkImageView src = tex_sampled_view(best_r.tex, make_request(b, best_r));
    VkImageView out = tsr_count_result(temporal_run(best_r.tex, src, render, VkExtent2D{te.width, te.height}, out_tex, true));
    if (out) {
        g_su.tex = best_r.tex;
        g_su.view = out;
    }
}

// SMAA ([upscale] aa): the HDR scene the tone-map draw reads goes through extras::SmaaScene and the draw reads the result, so only the 3D picture is
// filtered (the HUD and the menus are drawn after the tone map). The scene is the first 2D colour input that is a float image (RGBA16F or R11G11B10F) of the target's size.
static void smaa_scene_for_draw(const ProgLayout& pl, VkExtent3D te, extras::AaMode aa) {
    struct Seen { uint32_t w, h; VkFormat f; } tried[8];
    uint32_t tried_n = 0;
    for (const BindingDesc& d : pl.bindings) {
        if (d.type != VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) continue;
        const DescriptorBinding& b = d.shader->refl.bindings[d.index];
        if (b.nvn.source != NvnSource::SamplerBinding && b.nvn.source != NvnSource::HandleInUniform) continue;
        if (view_type_for(b) != VK_IMAGE_VIEW_TYPE_2D || b.image.depth) continue;
        TexResolved r = resolve_texture(d);
        if (!r.tex || !tex_gpu(r.tex) || tex_is_depth(r.tex) || shares_image(r.tex, S.depth_tex.get())) continue;
        const VkExtent3D se = tex_image_extent(r.tex, 0);
        const VkFormat sf = tex_vk_format(r.tex);
        if (static_cast<int>(tried_n) < 8) tried[tried_n++] = {se.width, se.height, sf};
        if (se.width != te.width || se.height != te.height || (sf != VK_FORMAT_R16G16B16A16_SFLOAT && sf != VK_FORMAT_B10G11R11_UFLOAT_PACK32)) continue;
        extras::SmaaScene* sm = extras::scene_smaa(&device());
        if (!sm) return;
        end_pass();                                                           // the passes cannot run inside a render pass
        tex_ensure_current(r.tex, *F);
        tex_transition(r.tex, *F, tex_sampled_layout(r.tex));
        VkImageView src = tex_sampled_view(r.tex, make_request(b, r));
        if (!src) return;
        VkImageView out = sm->apply(F->cb, src, VkExtent2D{se.width, se.height}, aa);
        shadow_invalidate();
        if (out) {
            g_su.tex = r.tex;
            g_su.view = out;
        }
        static bool told = false;
        if (!told) {
            told = true;
            NXLOG_I(kTag, "scene anti-aliasing: SMAA on the %ux%u scene (texture %llu)", se.width, se.height, static_cast<unsigned long long>(r.tex->id));
        }
        return;
    }
    static bool warned = false;
    if (!warned) {
        warned = true;
        NXLOG_W(kTag, "scene anti-aliasing: no float scene input the size of the tone-map target (%ux%u): SMAA skipped", te.width, te.height);
        for (uint32_t i = 0; i < tried_n; ++i) NXLOG_W(kTag, "  tone-map input %u: %ux%u format %d", i, tried[i].w, tried[i].h, static_cast<int>(tried[i].f));
    }
}

// The scene's depth for whoever asked (nxrt/scene_depth.h): the target the frame's G-buffer draws write, copied each time a run of them
// ends. Glass and water come after the last run and write depth too: at the tone map a window would hide what is seen through it.
static struct {
    Ref<Texture> depth;          // written by the G-buffer draws since the last copy
    gfx::Buffer buf;             // the last copy
    VkExtent2D part{};
    bool d32 = false, minus_w = false;
} g_asked;

static void scene_depth_copy() {
    const Ref<Texture> depth = std::exchange(g_asked.depth, {});
    if (!tex_gpu(depth.get())) return;
    const VkFormat format = tex_vk_format(depth.get());
    const bool d32 = format == VK_FORMAT_D32_SFLOAT || format == VK_FORMAT_D32_SFLOAT_S8_UINT;
    if (!d32 && format != VK_FORMAT_D24_UNORM_S8_UINT && format != VK_FORMAT_X8_D24_UNORM_PACK32) return;
    const VkExtent3D full = tex_image_extent(depth.get(), 0);
    VkExtent2D part{full.width, full.height}, unused{};
    scene_part(part, part, &part, &unused, depth.get());
    if (g_asked.buf && (part.width != g_asked.part.width || part.height != g_asked.part.height))
        F->defer([old = std::exchange(g_asked.buf, {})]() mutable { device().destroy_buffer(old); });
    if (!g_asked.buf && device().create_buffer(VkDeviceSize{part.width} * part.height * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, gfx::MemoryUse::Readback, &g_asked.buf, "scene depth") != VK_SUCCESS) return;
    g_asked.part = part;
    g_asked.d32 = d32;
    g_asked.minus_w = S.depth_mode == NVN_DEPTH_MODE_NEAR_IS_MINUS_W;
    end_pass_full_barrier();
    const VkImageLayout old = tex_layout(depth.get());
    tex_transition(depth.get(), *F, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy r = {};
    r.imageSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
    r.imageExtent = {part.width, part.height, 1};
    vkCmdCopyImageToBuffer(F->cb, tex_image(depth.get()), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, g_asked.buf.buffer, 1, &r);
    VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(F->cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    tex_transition(depth.get(), *F, old);
}

void scene_depth_note() {
    if (S.ncolor == 0 || !g_tsr.colors || !S.depth_tex) return;
    if (S.ncolor >= g_tsr.colors) g_asked.depth = S.depth_tex;
    else if (g_asked.depth) scene_depth_copy();
}

void scene_depth_shutdown() {
    if (g_asked.buf) device().destroy_buffer(g_asked.buf);
    g_asked = {};
}

// The tone map: the frame's G-buffer is complete, the last copy is the answer.
static void scene_depth_answer() {
    if (g_asked.depth) scene_depth_copy();
    if (!g_asked.buf) return;   // no 3D in this frame: the next one answers
    F->defer([asked = scene_depth::take(), buf = std::exchange(g_asked.buf, {}), part = g_asked.part, d32 = g_asked.d32, minus_w = g_asked.minus_w]() mutable {
        if (asked) {
            device().invalidate_buffer(buf);
            asked->z.resize(size_t{part.width} * part.height);
            for (size_t i = 0; i < asked->z.size(); ++i) {
                uint32_t v;
                std::memcpy(&v, static_cast<const uint8_t*>(buf.mapped) + i * 4, 4);
                const float d = d32 ? std::bit_cast<float>(v) : static_cast<float>(v & 0xffffff) / 16777215.0f;
                asked->z[i] = minus_w ? d * 2.0f - 1.0f : d;
            }
            asked->width = part.width;
            asked->height = part.height;
            asked->ready.store(true, std::memory_order_release);
        }
        device().destroy_buffer(buf);
    });
}

void tonemap_for_draw(const ProgLayout& pl) {
    if (scene_depth::wanted()) scene_depth_answer();
    g_su.clear();
    g_su.stretch_armed = true;                                            // the frame's scene stretch comes after its tone map
    g_su.chain = nullptr;
    if (S.ncolor == 0 || !S.color_tex[0]) return;
    if (extras::temporal_wanted()) {
        ++g_tsr_frame;                                                    // one tone-map draw per frame: the next frame's jitter phase
        if (g_tsr_deferred) {                                             // last frame's stretch never came: its camera is stale
            extras::temporal_drop_camera();
            g_tsr_live = false;
            g_tsr_from_prepass = false;
        }
        if (temporal_deferred()) {
            g_tsr_deferred = true;                                        // the scene stretch runs it
            return;
        }
        temporal_for_draw(pl);
        return;
    }
    g_tsr_live = false;
    if (extras::framegen::wanted() || extras::stereo::active()) {
        framegen_camera_run();
        if (gpass_on()) gpass_stamp(*F, "eyes' depth", 0);
    }
    const extras::AaMode aa = extras::aa_mode();
    // SMAA runs when the scene is shown at its own size (an upscaled scene part keeps its upscaler; SMAA does not read a part of an image)
    if (aa != extras::AaMode::Off && (!extras::scene_upscale_wanted() || extras::upscale_scene_scale() >= 100)) {
        Texture* tgt = S.color_tex[0].get();
        if (tex_gpu(tgt)) smaa_scene_for_draw(pl, tex_image_extent(tgt, 0), aa);
    }
}

// A phone: what the frame rate counter's resolution line shows (gfx::Tuning::res_*): the scene part, the output, the upscaler.
static void publish_res(VkExtent2D scene, VkExtent2D out, int upscaler) {
    gfx::Tuning& tu = gfx::tuning();
    tu.res_scene_px.store((scene.width << 16) | (scene.height & 0xffff), std::memory_order_relaxed);
    tu.res_out_px.store((out.width << 16) | (out.height & 0xffff), std::memory_order_relaxed);
    tu.res_upscaler.store(upscaler, std::memory_order_relaxed);
}

// Adreno 7xx and later keep an image's compression when it gets storage usage; older ones and Mali lose it, which the passes that draw into the
// image afterwards would pay for.
static bool storage_keeps_compression() {
    static const bool keeps = [] {
        const VkPhysicalDeviceProperties& p = device().properties();
        const char* n = p.vendorID == 0x5143 ? std::strstr(p.deviceName, "(TM) ") : nullptr;
        return n && std::atoi(n + 5) >= 700;
    }();
    return keeps;
}

// The scene upscale writes the stretch's target itself, without an image in between and the blit out of it. Only into an RGBA16F target, the
// upscaler's output format; false (nothing recorded that the blit path minds) otherwise. No pass is open and every earlier pass is
// synchronized (end_pass).
static bool upscale_into_target(extras::SgsrSpatial& up, Texture* target, VkImageView src, VkExtent2D part, VkExtent2D in, VkExtent2D out, bool hdr) {
    constexpr VkFormat kOut = VK_FORMAT_R16G16B16A16_SFLOAT;
    if (!storage_keeps_compression() || tex_vk_format(target) != kOut || target->b.target != NVN_TEXTURE_TARGET_2D || !tex_enable_storage(target, *F)) return false;
    const VkImageView dst = tex_sampled_view(target, ViewRequest{.level_count = 1, .layer_count = 1, .format = kOut});
    if (!dst) return false;
    tex_transition(target, *F, VK_IMAGE_LAYOUT_GENERAL);
    up.upscale_into(F->cb, src, dst, part, in, out, hdr);
    shadow_invalidate();
    memory_barrier(F->cb);
    tex_mark_gpu_written(target, 0);
    static bool told = false;
    if (!told) {
        told = true;
        NXLOG_I(kTag, "scene upscale: %s, %ux%u -> %ux%u, straight into the scene stretch's target (the draw is skipped)", extras::scene_upscale_name(), part.width, part.height,
                out.width, out.height);
    }
    return true;
}

// The game's scene stretch (game::SceneStretch, #571): the first such draw after the tone map that enlarges, its one 2D colour input no
// larger than its target. Copies of the same shader that shrink (the game's own reductions) and later copies are left alone.
// Nearest (#232): the input is sampled with the nearest sampler (clamp to edge), so the stretch shows the scene's own pixels.
// FSR 1 / NIS: the scene part of the input (scene_part) goes through the upscaler to the target's size, and the draw reads the result in an
// image sized so that its own lookup at uv * fraction lands on it. The input is display-referred colour in [0,1] (8-bit sRGB, read linear).
void scene_stretch_for_draw(const ProgLayout& pl) {
    g_su.clear();
    // [gfx] scene_upscale (sgsr / bicubic, live through scene_upscale_watch) also serves this stretch: under the game's dynamic resolution
    // (a scene percent below 100) the scene part is enlarged here, not at the composite (scene_sharpen_for_draw)
    extras::SgsrSpatial* cheap = extras::scene_cheap_upscaler(&device());
    const bool tsr = extras::temporal_wanted();
    if constexpr (facts::kPhone) {
        if (g_su.stretch_armed && !extras::scene_upscale_wanted() && !cheap && !tsr && S.ncolor > 0 && S.color_tex[0] && tex_gpu(S.color_tex[0].get())) {
            float fx = 1.0f, fy = 1.0f;   // no upscaler: the game's own stretch enlarges the scene part of a target-sized image
            extras::scene_fraction(&fx, &fy);
            const VkExtent3D e = tex_image_extent(S.color_tex[0].get(), 0);
            publish_res(VkExtent2D{static_cast<uint32_t>(std::lround(e.width * fx)), static_cast<uint32_t>(std::lround(e.height * fy))},
                        VkExtent2D{e.width, e.height}, 0);
        }
    }
    if (!g_su.stretch_armed || (!extras::scene_upscale_wanted() && !cheap && !tsr) || S.ncolor == 0 || !S.color_tex[0]) return;
    Texture* target = S.color_tex[0].get();
    if (!tex_gpu(target)) return;
    const VkExtent3D te = tex_image_extent(target, 0);    // image sizes: with a render scale the upscaler works on the real pixels
    for (const BindingDesc& d : pl.bindings) {
        if (d.type != VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) continue;
        const DescriptorBinding& b = d.shader->refl.bindings[d.index];
        if (b.nvn.source != NvnSource::SamplerBinding && b.nvn.source != NvnSource::HandleInUniform) continue;
        if (view_type_for(b) != VK_IMAGE_VIEW_TYPE_2D || b.image.depth) continue;
        TexResolved r = resolve_texture(d);
        if (!r.tex || !tex_gpu(r.tex) || tex_is_depth(r.tex)) continue;
        const VkExtent3D se = tex_image_extent(r.tex, 0);
        if (se.width > te.width || se.height > te.height) return;          // a reduction, not the stretch
        if (g_su.chain && r.tex != g_su.chain) {                            // re-armed by a 1:1 copy: only an enlargement of that copy is the stretch
            g_su.stretch_armed = false;
            g_su.chain = nullptr;
            return;
        }
        g_su.chain = nullptr;
        g_su.stretch_armed = false;
        float fx = 1.0f, fy = 1.0f;
        extras::scene_fraction(&fx, &fy);
        if (tsr) {   // the temporal pass: the scene (part), straight to this target's size (temporal_deferred)
            VkExtent2D part{se.width, se.height}, out_tex{};
            const VkExtent2D out{te.width, te.height};
            scene_part(part, out, &part, &out_tex, r.tex);   // the part this frame drew (the published fraction can be the next frame's)
            if (part.width >= out.width && part.height >= out.height) {      // a 1:1 copy: a later stretch may still enlarge the scene
                g_su.stretch_armed = true;
                g_su.chain = target;                                          // ... read from this copy
                return;
            }
            g_tsr_stretch_frame = g_tsr_frame;
            if (!g_tsr_deferred) return;                                      // the tone map ran it this frame; from the next frame on, here
            end_pass();                                                       // compute work cannot run inside a render pass
            tex_ensure_current(r.tex, *F);
            tex_transition(r.tex, *F, tex_sampled_layout(r.tex));
            VkImageView src = tex_sampled_view(r.tex, make_request(b, r));
            // A phone: the result at the target's size, blitted 1:1 into the target with the game's draw skipped (as the spatial path below):
            // the draw reads its input at uv x fraction, which needed an image of out / fraction (at 15 % on a near-square phone screen: 1.4 GB)
            const bool blit = facts::kPhone && (out_tex.width > out.width || out_tex.height > out.height);
            // FSR 3: an HDR scene here (values past 1: a phone's HDR output, or desktop HDR below 100 % Scene Resolution) needs its HDR input mode (tone
            // map + RCAS limits); SGSR 2 keeps its display-referred path
            const bool fsr3 = extras::upscale_mode() == extras::UpscaleMode::Fsr3;
            // SGSR 2's own RCAS writes the target itself ([upscale] sgsr2_direct, as upscale_into_target for SGSR 1): no image in
            // between and no blit out of it. Same conditions as SGSR 1's (an Adreno 7xx RGBA16F 2D target, storage keeps its compression).
            VkImageView direct = VK_NULL_HANDLE;
            constexpr VkFormat kOut = VK_FORMAT_R16G16B16A16_SFLOAT;
            if (blit && extras::upscale_mode() == extras::UpscaleMode::Sgsr2 && extras::upscale_sharpness() > 0.0f && storage_keeps_compression() &&
                extras::sgsr2_keys().rcas && extras::sgsr2_keys().direct && !shares_image(r.tex, target) &&
                tex_vk_format(target) == kOut && target->b.target == NVN_TEXTURE_TARGET_2D && tex_enable_storage(target, *F)) {
                direct = tex_sampled_view(target, ViewRequest{.level_count = 1, .layer_count = 1, .format = kOut});
                if (direct) tex_transition(target, *F, VK_IMAGE_LAYOUT_GENERAL);
            }
            VkImageView up = tsr_count_result(temporal_run(r.tex, src, part, out, blit ? out : out_tex, fsr3 && extras::hdr_scene_active(), direct));
            if constexpr (facts::kPhone) publish_res(part, out, up ? (fsr3 ? 4 : 3) : 0);
            if (up && direct && up == direct) {
                shadow_invalidate();
                memory_barrier(F->cb);
                tex_mark_gpu_written(target, 0);
                g_su.skip_draw = true;
                static bool told_direct = false;
                if (!told_direct) {
                    told_direct = true;
                    NXLOG_I(kTag, "temporal: %ux%u -> %ux%u, SGSR 2's RCAS straight into the scene stretch's target (the draw is skipped)", part.width, part.height,
                            out.width, out.height);
                }
                return;
            }
            if (blit) {
                if (up) {
                    memory_barrier(F->cb);
                    if (tex_blit_from(target, *F, extras::temporal_output_image(), VK_FORMAT_R16G16B16A16_SFLOAT, out)) {
                        memory_barrier(F->cb);
                        g_su.skip_draw = true;
                        static bool told_blit = false;
                        if (!told_blit) {
                            told_blit = true;
                            NXLOG_I(kTag, "temporal: %ux%u -> %ux%u written into the scene stretch's target (the draw is skipped)", part.width, part.height,
                                    out.width, out.height);
                        }
                    }
                }
                return;   // without the blit the game's own stretch draws
            }
            if (up) {
                g_su.tex = r.tex;
                g_su.view = up;
            }
            return;
        }
        if (!cheap && extras::upscale_mode() == extras::UpscaleMode::Nearest) {
            const bool smaller = se.width < te.width || se.height < te.height;
            // a scene_scale below 100 always puts the scene in the top-left of full-size targets, published fraction or not
            if (!smaller && fx >= 1.0f && fy >= 1.0f && extras::upscale_scene_scale() >= 100) return;   // a 1:1 copy
            g_su.near[g_su.near_n++] = r.tex;
            static Texture* told = nullptr;
            if (told != r.tex) {
                told = r.tex;
                NXLOG_I(kTag, "scene upscale: nearest on the scene stretch %s (%ux%u input, fraction %.3f x %.3f, scene_scale %d%%, target %ux%u)",
                        S.stage[kFragment]->hash.c_str(), se.width, se.height, fx, fy, extras::upscale_scene_scale(), te.width, te.height);
            }
            return;
        }
        // the scene is either a smaller image or the top-left part of a full-size one (scene_part)
        VkExtent2D part{se.width, se.height}, out_tex{};
        const VkExtent2D out{te.width, te.height};
        const bool eyes = extras::stereo::wants_enlarge();   // at 100 % too: its outlines pass belongs to it
        if (!scene_part(part, out, &part, &out_tex, r.tex) && se.width >= te.width && se.height >= te.height && !eyes) {
            if constexpr (facts::kPhone) publish_res(VkExtent2D{se.width, se.height}, out, 0);
            static bool told_whole = false;
            if (!told_whole) {
                told_whole = true;
                NXLOG_I(kTag, "scene upscale: the scene stretch reads its whole %ux%u input at the target's size: nothing to upscale", se.width, se.height);
            }
            return;
        }
        if (part.width >= te.width && part.height >= te.height && !eyes) return;
        if constexpr (facts::kPhone) publish_res(part, out, cheap ? (std::string(extras::scene_upscale_name()) == "sgsr" ? 1 : 2) : 0);
        if (eyes) {   // a headset's view inside the world has its own; the game's draw then serves the HUD only
            end_pass();
            tex_ensure_current(r.tex, *F);
            tex_transition(r.tex, *F, tex_sampled_layout(r.tex));
            const VkFormat pf = tex_present_format(r.tex);
            extras::stereo::enlarge(device(), F->cb, tex_present_view(r.tex), tex_sampled_layout(r.tex), pf == VK_FORMAT_R8G8B8A8_SRGB || pf == VK_FORMAT_B8G8R8A8_SRGB, part, VkExtent2D{se.width, se.height});
            shadow_invalidate();
            if (gpass_on()) gpass_stamp(*F, "scene upscaler", 0);
            if constexpr (facts::kPhone) g_su.skip_draw = !hud_masks() && !extras::framegen::needs_capture() && extras::stereo::lean_next();
            return;
        }
        const bool extended_input = cheap && extras::hdr_scene_active();
        extras::SpatialUpscaler* su = cheap ? static_cast<extras::SpatialUpscaler*>(cheap) : extras::scene_upscaler(&device(), part, out);
        if (!su) return;
        end_pass();                                                           // compute work cannot run inside a render pass
        tex_ensure_current(r.tex, *F);
        tex_transition(r.tex, *F, tex_sampled_layout(r.tex));
        VkImageView src = tex_sampled_view(r.tex, make_request(b, r));
        if (!src) return;
        if constexpr (facts::kPhone) {
            // A phone: SGSR / bicubic enlarge the scene part straight into the stretch's target and the game's draw is skipped. The draw reads
            // its input at uv x fraction, so handing it the result needed an image of out / fraction (at 15 %: an RGBA16F image 6.7 times the screen per side, 1.4 GB,
            // made when the Resolution was lowered: a phone was killed for memory); this needs one of the target's size.
            if (cheap && (part.width < se.width || part.height < se.height)) {
                if (gpass_on()) gpass_stamp(*F, "gap", 0);
                if (!shares_image(r.tex, target) && upscale_into_target(*cheap, target, src, part, VkExtent2D{se.width, se.height}, out, extended_input)) {
                    g_su.skip_draw = true;
                    return;
                }
                VkImageView up = cheap->upscale(F->cb, src, part, VkExtent2D{se.width, se.height}, out, extended_input, 1.0f, 0.0f, out);
                shadow_invalidate();
                memory_barrier(F->cb);
                if (up && tex_blit_from(target, *F, cheap->image(), VK_FORMAT_R16G16B16A16_SFLOAT, out)) {
                    memory_barrier(F->cb);
                    g_su.skip_draw = true;
                    static bool told_phone = false;
                    if (!told_phone) {
                        told_phone = true;
                        NXLOG_I(kTag, "scene upscale: %s on the scene stretch %s, %ux%u -> %ux%u, written into its target (the draw is skipped)%s",
                                extras::scene_upscale_name(), S.stage[kFragment]->hash.c_str(), part.width, part.height, out.width, out.height, extended_input ? " (HDR input)" : "");
                    }
                }
                if (gpass_on()) gpass_stamp(*F, "scene upscaler", 0);
                return;   // without the blit the game's own stretch draws (bilinear)
            }
        }
        VkImageView up = su->upscale(F->cb, src, part, VkExtent2D{se.width, se.height}, out, extended_input, 1.0f,
                                     extras::upscale_sharpness(), out_tex);
        shadow_invalidate();
        if (up) {
            g_su.tex = r.tex;
            g_su.view = up;
        }
        static bool told = false;
        if (!told) {
            told = true;
            NXLOG_I(kTag, "scene upscale: %s on the scene stretch %s, %ux%u -> %ux%u%s", cheap ? extras::scene_upscale_name()
                    : extras::upscale_mode() == extras::UpscaleMode::Nis ? "NIS" : "FSR 1", S.stage[kFragment]->hash.c_str(), part.width, part.height, out.width, out.height, extended_input ? " (HDR input)" : "");
        }
        return;
    }
}

// [gfx] scene_sharpen at the game's draw that enlarges the scene into the window texture (SceneStretch::into_window): its one 2D colour
// input, when smaller than the target, is enlarged by a bilinear blit to the target's size and sharpened with RCAS, and the draw reads that
// (it samples by normalized coordinates, so a draw into a corner of the target is served too). The input is display-referred (after the
// tone map). Key off, or an input not smaller: the draw is left as the game made it.
void scene_sharpen_for_draw(const ProgLayout& pl) {
    g_su.clear();
    extras::SgsrSpatial* cheap = extras::scene_cheap_upscaler(&device());   // [gfx] scene_upscale = sgsr / bicubic: one pass instead
    if (!cheap && extras::scene_sharpen() <= 0.0f) return;
    Texture* target = S.color_tex[0].get();
    if (!tex_gpu(target)) return;
    const VkExtent3D te = tex_image_extent(target, 0);
    for (const BindingDesc& d : pl.bindings) {
        if (d.type != VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) continue;
        const DescriptorBinding& b = d.shader->refl.bindings[d.index];
        if (b.nvn.source != NvnSource::SamplerBinding && b.nvn.source != NvnSource::HandleInUniform) continue;
        if (view_type_for(b) != VK_IMAGE_VIEW_TYPE_2D || b.image.depth) continue;
        TexResolved r = resolve_texture(d);
        if (!r.tex || !tex_gpu(r.tex) || tex_is_depth(r.tex)) continue;
        const VkExtent3D se = tex_image_extent(r.tex, 0);
        if (se.width >= te.width || se.height >= te.height) return;      // not enlarged (ui_native off, or a render scale of 1)
        if (cheap) {
            end_pass();                                                   // compute work cannot run inside a render pass
            tex_ensure_current(r.tex, *F);
            tex_transition(r.tex, *F, tex_sampled_layout(r.tex));
            VkImageView src = tex_sampled_view(r.tex, make_request(b, r));
            if (!src) return;
            const VkExtent2D in{se.width, se.height}, out{te.width, te.height};
            VkImageView v = cheap->upscale(F->cb, src, in, in, out, extras::hdr_scene_active(), 1.0f, 0.0f);
            shadow_invalidate();
            if (!v) return;
            g_su.tex = r.tex;
            g_su.view = v;
            static bool told_cheap = false;
            if (!told_cheap) {
                told_cheap = true;
                NXLOG_I(kTag, "scene upscale: %s, %ux%u -> %ux%u at %s ([gfx] scene_upscale)", extras::scene_upscale_name(), in.width, in.height, out.width,
                        out.height, S.stage[kFragment]->hash.c_str());
            }
            return;
        }
        extras::Fsr1Spatial* sh = extras::scene_sharpener(&device());
        if (!sh) return;
        end_pass();                                                       // a blit and compute work cannot run inside a render pass
        tex_ensure_current(r.tex, *F);
        tex_transition(r.tex, *F, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        const VkExtent2D in{se.width, se.height}, out{te.width, te.height};
        VkImageView v = sh->sharpen_enlarged(F->cb, tex_image(r.tex), in, out, false, 1.0f, extras::scene_sharpen());
        shadow_invalidate();
        if (!v) return;
        g_su.tex = r.tex;
        g_su.view = v;
        static bool told = false;
        if (!told) {
            told = true;
            NXLOG_I(kTag, "scene sharpen: %ux%u -> %ux%u, bilinear then RCAS (sharpness %.2f) at %s", in.width, in.height, out.width, out.height,
                    extras::scene_sharpen(), S.stage[kFragment]->hash.c_str());
        }
        return;
    }
}

}  // namespace replay

}  // namespace nxrt::nvn::be::gpu
