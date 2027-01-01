// SPDX-License-Identifier: GPL-3.0-or-later
// Our frame generation (framegen.h): the state shared by its files. framegen.cpp: the API, the per-frame flow and the log;
// framegen_pipelines.cpp: the Vulkan objects (layouts, pipelines, descriptor sets); framegen_passes.cpp: the recorded passes.
#pragma once
#include <volk.h>

#include <chrono>
#include <cstdint>
#include <utility>
#include <vector>

#include "extras/output_pass.h"
#include "nxrt/gfx.h"

namespace nxrt::extras::framegen::detail {
constexpr const char* kTag = "framegen";
// a frame's images: written by frame n, read by its generated frame and (its HUD-less copy and nearness) by the next one's; n + 4
// writes them again. The generated frames run on another queue, so a set is written only once the generated frame that last read it is
// done on the GPU (Set::read_by, checked when the write is recorded); with 4 sets that one finished two real frames earlier in normal play.
// Not 3: set n's last reader is generated frame n + 1 (through `before`), and with 3 frames in flight the CPU records frame n + 3 while
// the GPU can still draw real frame n + 1; Fast submits generated frame n + 1 only half a frame after that one ends. The write would be
// skipped (no generated frame) in most frames of GPU-bound play; a fourth set (40-48 MB at a 2160x1856 screen) keeps it skip-free.
constexpr uint32_t kSets = 4;
constexpr uint32_t kRing = 8;   // descriptor sets per pass (frames in flight <= 3)

// push constants, as gen_framegen_shaders.py declares them
struct SplatPush {
    float reproj[16];
    float jitter[2], size[2], zmap[2];
    float t, reversed;
    float back, pad;   // back: 1 the backward splat (Smooth)
    float unj[2];      // Smooth: the jitter binding 0's depth was rendered with (forward: jitter; backward: the previous frame's)
};
struct MaskPush {
    float rsize[2], psize[2];
    float back;   // 1 / t: the splat's motion times this is a whole frame's
};
struct ResidualPush {
    float rsize[2], lsize[2], fsize[2];   // render size, render / 4, render / 8
};
struct ResolvePush {
    float rsize[2], psize[2];
    float hud, prev, pad[2];
    float enc[4];   // -1: into our own image; else drawn straight into the swapchain image: the output pass mode, paper white, peak
    float dj[4];    // Smooth: (-jitter.x, jitter.y) / 2 of the frames behind bindings 6 / 7 (their texels' unjittered offset, uv)
};

struct Set {
    gfx::Image key, scene, final, dep;   // dep: how near each render pixel is (the splat writes it; the resolve's visibility test)
    gfx::Image key2;                     // Smooth: the splat's background keys over uncovered strips (r32ui, far wins)
    gfx::Image keyp;                     // Smooth: the previous frame's surfaces at the midpoint (r32ui, the key's layout, near wins)
    bool key_ready = false, scene_ready = false, final_ready = false, dep_ready = false, key2_ready = false, keyp_ready = false;
    float jitter[2] = {};                // this frame's jitter (NDC): the next frame's backward splat unjitters this frame's pixels with it
    bool have_scene = false, have_capture = false, have_picture = false;
    bool ts_armed = false;   // its 4 timestamp queries were reset by this frame's scene copy (the picture copy writes 2 of them only then)
    uint64_t read_by = 0;    // the generated frame that last read this set (its FramePacer gen timeline value; 0: none or known done)
    VkExtent2D render = {};
    float t = 0.5f;          // how far this frame's generated picture is moved (Fast: 0.5, less when the camera motion just changed; Smooth -0.5)
};

struct State {
    int wanted = -1;
    bool tried = false, ok = false;
    int small = -1;   // copy_format: B10G11R11 usable for the picture copies (-1: not asked yet)
    VkSampler nearest = VK_NULL_HANDLE, linear = VK_NULL_HANDLE;
    VkDescriptorSetLayout splat_dsl = VK_NULL_HANDLE, mask_dsl = VK_NULL_HANDLE, rf_dsl = VK_NULL_HANDLE, res_dsl = VK_NULL_HANDLE;
    VkPipelineLayout splat_pl = VK_NULL_HANDLE, mask_pl = VK_NULL_HANDLE, rf_pl = VK_NULL_HANDLE, res_pl = VK_NULL_HANDLE;
    VkShaderModule splat_m = VK_NULL_HANDLE, mask_m = VK_NULL_HANDLE, vert_m = VK_NULL_HANDLE, res_m = VK_NULL_HANDLE;
    VkShaderModule rf_lum_m = VK_NULL_HANDLE, rf_flow_m = VK_NULL_HANDLE, rf_ref_m = VK_NULL_HANDLE;
    VkPipeline splat = VK_NULL_HANDLE, mask = VK_NULL_HANDLE, rf_lum = VK_NULL_HANDLE, rf_flow = VK_NULL_HANDLE, rf_ref = VK_NULL_HANDLE;
    std::vector<std::pair<VkFormat, VkPipeline>> resolves;   // one per target format (resolve_pipeline), failures kept as VK_NULL_HANDLE
    VkDescriptorPool pool = VK_NULL_HANDLE;
    uint32_t pool_sets = 0;
    // per ring slot; back_sets and rf_sets in Smooth only
    VkDescriptorSet splat_sets[kRing] = {}, back_sets[kRing] = {}, mask_sets[kRing] = {}, rf_sets[kRing] = {}, res_sets[kRing] = {};
    uint32_t next_splat = 0, next_res = 0;
    Set sets[kSets];
    uint32_t cur = 0;
    gfx::Renderer* rend = nullptr;   // the renderer generate() records into (drain_extras before an image is freed)
    bool prev_ok = false;   // the set before cur holds the last real frame's HUD-less picture at the picture's size (the still-pixel test)
    // while paused (framegen.cpp release_when_idle): the images are freed once the GPU is done with them
    uint64_t last_gen = 0;      // the gen timeline value of the newest generated frame begun (0: none)
    uint64_t pause_from = 0;    // the real timeline value of the first frame of this run of paused frames
    uint64_t last_paused = 0;   // the value of the last paused frame (a gap starts a new run)
    bool released = false;      // freed in this run
    bool tell_made = false;     // freed: the next generated frame logs the memory made again
    // Android's memory warnings (framegen.cpp memory_poll): held paused until mem_until
    std::chrono::steady_clock::time_point mem_poll{}, mem_until{}, avail_poll{}, avail_logged{};
    bool mem_held = false;
    gfx::Image gen;
    gfx::Image still;   // the still mask (render size, rgba8 storage): written by the mask pass, read by the resolve; same queue, in order
    bool still_ready = false;
    // Smooth: the residual motion's render / 4 luma (then the refined motion) and render / 8 block motion (rgba16f)
    gfx::Image rf_lum_img, rf_raw;
    bool rf_lum_ready = false, rf_raw_ready = false;
    // Smooth: per resolve ring slot, the share of moving pixels neither real frame explains (shader atomics on an 8 x 8 grid: bad, seen),
    // read back when the slot comes round again (its fence passed kRing frames ago)
    gfx::Buffer stats[kRing];
    double bad_sum = 0, bad_max = 0;
    uint64_t bad_n = 0;
    // Fast: the camera's screen motion of the last real frame (5 points), to damp the prediction when the motion changes (a reversed pan
    // was predicted the old way: torn, smeared pictures)
    float cam_prev[10] = {};
    bool cam_prev_ok = false;
    uint64_t damped = 0, damp_n = 0;
    uint64_t back_run = 0, back_none = 0;   // Smooth: real frames with the backward splat, and without (no previous frame, a cut, a size change)
    OutputPass op;
    // GPU time per generated picture, from timestamps: per resolve ring slot 4 (start, mask done, resolve done, output done), per set 4
    // (scene copy start / end, picture copy start / end). Read back without waiting when the slot comes round again; logged every 10 s.
    VkQueryPool ts = VK_NULL_HANDLE;
    double ts_ms[5] = {};   // mask, resolve, output, scene copy, picture copy (sums)
    // the least of the window: the generated picture's command buffer runs on its own queue next to the next real frame's work, and
    // ALL_COMMANDS timestamps then count the time shared with it; the minimum is the run with the least overlap (still an upper bound)
    double ts_min[5] = {1e30, 1e30, 1e30, 1e30, 1e30};
    uint64_t ts_n = 0, ts_nc = 0;
    // log: counts since the last line (every 10 s)
    uint64_t generated = 0, no_scene = 0, no_image = 0, repeats = 0, total = 0, with_prev = 0, paused = 0, still_read = 0;
    bool scene_seen = false;   // scene() was called in this frame (a 3D scene): paused_frame() lets the guard judge it
    std::chrono::steady_clock::time_point last_log{};
    bool told_first = false;
};
State& st();

// framegen_pipelines.cpp
bool init_gpu(gfx::Device& dev);                       // once; false: frame generation off (logged)
VkPipeline resolve_pipeline(gfx::Device& dev, VkFormat fmt);   // made on first use per format; VK_NULL_HANDLE: failed (logged once)
void destroy_gpu(gfx::Device& dev);                    // every object init_gpu and the passes made (device idle)
// the images (sets, picture out, still mask, residual), not the pipelines: the bytes freed. No GPU work may still use them; ensure()
// makes each again on its next use
VkDeviceSize free_images(gfx::Device& dev);
VkDeviceSize image_bytes(gfx::Device& dev);   // what those images hold now

// framegen_passes.cpp
void barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to);
// (Re)makes img at this size and format; `ready` (in GENERAL) is cleared when it is made again.
bool ensure(gfx::Device& dev, gfx::Image& img, bool& ready, VkFormat fmt, VkExtent2D e, VkImageUsageFlags usage, const char* name);
void make_general(VkCommandBuffer cb, gfx::Image& img, bool& ready);   // into GENERAL once, after it was made
// the format the copies of a picture of this format are kept in: an RGBA16F picture (the HDR scene pipeline's, scene-linear, 0 and up) as
// B10G11R11, an unsigned float of half the size that keeps values above 1, where the GPU can blit into, sample and draw into it; else its own
VkFormat copy_format(gfx::Device& dev, VkFormat format);
// a copy of a picture image (TRANSFER_SRC_OPTIMAL) into dst (GENERAL afterwards), in copy_format (a blit when that differs)
bool copy_picture(gfx::Device& dev, VkCommandBuffer cb, VkImage image, VkFormat format, VkExtent3D extent, gfx::Image& dst, bool& ready, const char* name);
void ts_write(VkCommandBuffer cb, uint32_t q);
// The splat of this frame's depth into set.key (and set.key2 in Smooth), its nearness into set.dep; with bp (Smooth, a previous frame
// whose nearness prev_dep can be splatted) the backward splat into set.keyp. df / db: the forward and backward descriptor sets.
void record_splat(gfx::Device& dev, VkCommandBuffer cb, const SplatPush& pc, const SplatPush* bp, VkImageView depth, VkImageLayout depth_layout,
                  Set& set, VkImageView prev_dep, VkDescriptorSet df, VkDescriptorSet db);
// One generated picture: the still mask and (Smooth) residual motion passes when use_prev, then the resolve into out
struct Generation {
    const Set* set;
    const Set* before;    // the previous real frame's set (read with use_prev / prev_dep only)
    bool hud;             // set->scene is a HUD-less copy matching set->final
    bool use_prev;        // the still-pixel test: before->scene matches set->scene
    bool prev_dep;        // before->dep matches set->dep
    VkExtent2D pe;        // picture size
    VkImage gen_img;      // the picture's own image (moved into COLOR_ATTACHMENT first); VK_NULL_HANDLE: out is the swapchain image
    VkImageView out;
    VkFormat fmt;         // out's format (the resolve pipeline's)
    float enc[4];         // ResolvePush::enc
    VkDescriptorSet ds, dm, dr;   // resolve, mask, residual
    VkBuffer stats;
    uint32_t tq;          // the slot's first timestamp query (tq + 1 after the mask passes, tq + 2 after the resolve)
};
void record_generation(gfx::Device& dev, VkCommandBuffer cb, const Generation& g);
}  // namespace nxrt::extras::framegen::detail
