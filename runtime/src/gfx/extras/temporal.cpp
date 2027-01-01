// SPDX-License-Identifier: GPL-3.0-or-later
// Temporal upscaling: the camera from the G-buffer uniform block, the input pass (motion vectors, depth and colour copies) and the
// backend call (temporal.h).
#include "extras/stereo.h"
#include "extras/temporal.h"
#include "extras/dlssg.h"
#include "extras/framegen.h"
#include "extras/fsr1_spatial.h"
#include "extras/m4.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "nxrt/config.h"
#include "nxrt/extras.h"
#include "nxrt/game.h"
#include "nxrt/game_render.h"
#include "nxrt/gfx.h"
#include "nxrt/log.h"
#include "nxrt/motion_trace.h"

namespace nxrt::extras {
namespace {

constexpr const char* kTag = "temporal";
constexpr uint32_t kMaxCameraWords = 256;   // a camera block longer than this (1 KiB of floats) is not taken

#include "extras/temporal_shaders.inc"

// The camera of one frame, from the game's camera block in the G-buffer pass (game::CameraBlock, see temporal.h).
struct Camera {
    M4 vpj, vpu, view, proj_u;
    M4 vpx;                      // the view-projection as the game wrote it, before the runtime's jitter (has_x): exact, no float32 round trip
    bool has_x = false;
    double jit[2] = {};          // the projection's jitter in NDC (ndc_jittered = ndc + jit)
    double zsgn = -1;            // sign of the view-space z in front of the camera (-1: right-handed, looking down -z)
    double p22 = 0, p23 = 0, p32 = -1;
    double fwd[3] = {}, pos[3] = {}, right[3] = {}, up[3] = {};
};

stereo::Camera stereo_camera(const Camera& c) {
    stereo::Camera o;
    for (int i = 0; i < 3; ++i) o.pos[i] = c.pos[i], o.right[i] = c.right[i], o.up[i] = c.up[i], o.fwd[i] = c.fwd[i];
    o.tan[0] = 1.0 / std::fabs(c.proj_u.at(0, 0)), o.tan[1] = 1.0 / std::fabs(c.proj_u.at(1, 1));
    o.jitter[0] = c.jit[0] * 0.5, o.jitter[1] = c.jit[1] * (c.proj_u.at(1, 1) > 0 ? -0.5 : 0.5);
    return o;
}

// The block's length in words, every one of them a finite float: the view-projection and the view matrix and whatever lies before them.
uint32_t camera_words(const game::CameraBlock& cb) { return std::max(cb.view_proj, cb.view) + 16; }

bool parse_camera(const game::CameraBlock& cb, const uint32_t* w, size_t n, Camera& cam, const char** why = nullptr) {
    auto fail = [&](const char* r) {
        if (why) *why = r;
        return false;
    };
    const uint32_t words = camera_words(cb);
    if (n < words) return fail("short block");
    float f[kMaxCameraWords];
    std::memcpy(f, w, words * sizeof(float));
    for (uint32_t i = 0; i < 16; ++i)
        if (!std::isfinite(f[cb.view_proj + i]) || !std::isfinite(f[cb.view + i])) return fail("non-finite in view-proj/view");
    for (uint32_t i = 0; i < words; ++i) if (!std::isfinite(f[i])) return fail("non-finite in gap");
    for (int i = 0; i < 16; ++i) cam.vpj.m[i] = f[cb.view_proj + i];
    for (int i = 0; i < 16; ++i) cam.view.m[i] = f[cb.view + i];
    const M4& v = cam.view;
    // the view matrix: an orthonormal rotation, translation, last row 0 0 0 1
    if (std::fabs(v.at(3, 0)) > 1e-4 || std::fabs(v.at(3, 1)) > 1e-4 || std::fabs(v.at(3, 2)) > 1e-4 || std::fabs(v.at(3, 3) - 1.0) > 1e-4)
        return fail("view row 3");
    for (int r = 0; r < 3; ++r) {
        double len = 0;
        for (int c = 0; c < 3; ++c) len += v.at(r, c) * v.at(r, c);
        if (std::fabs(len - 1.0) > 0.02) return fail("view row length");
    }
    M4 vinv;
    if (!inverse(v, vinv)) return fail("singular view");
    const M4 p = mul(cam.vpj, vinv);
    // a perspective projection: w = +-z, no x / y in w, no cross terms between x and y
    if (std::fabs(std::fabs(p.at(3, 2)) - 1.0) > 0.01 || std::fabs(p.at(3, 0)) > 1e-3 || std::fabs(p.at(3, 1)) > 1e-3 || std::fabs(p.at(3, 3)) > 1e-3)
        return fail("proj w row");
    if (std::fabs(p.at(0, 1)) > 1e-3 || std::fabs(p.at(1, 0)) > 1e-3 || p.at(0, 0) < 0.05 || std::fabs(p.at(1, 1)) < 0.05) return fail("proj xy");
    cam.p32 = p.at(3, 2);
    cam.zsgn = cam.p32 > 0 ? 1.0 : -1.0;
    cam.jit[0] = p.at(0, 2) / cam.p32;
    cam.jit[1] = p.at(1, 2) / cam.p32;
    cam.p22 = p.at(2, 2);
    cam.p23 = p.at(2, 3);
    cam.vpu = cam.vpj;
    for (int c = 0; c < 4; ++c) {
        cam.vpu.at(0, c) -= cam.jit[0] * cam.vpj.at(3, c);
        cam.vpu.at(1, c) -= cam.jit[1] * cam.vpj.at(3, c);
    }
    cam.proj_u = mul(cam.vpu, vinv);
    for (int i = 0; i < 3; ++i) {
        cam.right[i] = v.at(0, i);
        cam.up[i] = v.at(1, i);
        cam.fwd[i] = cam.zsgn * v.at(2, i);
        cam.pos[i] = vinv.at(i, 3);
    }
    return true;
}

// ---- state ------------------------------------------------------------------------------------------------------------------------
struct Target {
    gfx::Image img;
    bool ready = false;   // left the UNDEFINED layout
};

struct State {
    std::mutex mu;
    bool have_cam = false;
    Camera cam;                    // this frame's (kept from the first valid G-buffer draw)
    bool have_prev = false;
    Camera prev;
    uint64_t gbuffer_blocks = 0, rejected_blocks = 0;
    const char* last_reject = "none";
    bool logged_cam = false, logged_reject = false, logged_nocam = false, logged_jitter = false, logged_bigjit = false, logged_backend_fail = false;
    uint64_t evaluations = 0, resets = 0, no_cam_frames = 0;
    double last_jit_px[2] = {};
    uint32_t phases = 0;
    double phase_seen[32][2] = {};
    std::chrono::steady_clock::time_point last_eval{};
    UpscaleMode last_mode = UpscaleMode::Off;
    bool last_hdr = true;
    VkExtent2D max_render = {}, last_out = {};
    // GPU objects
    gfx::Device* dev = nullptr;
    bool init_tried = false, init_ok = false;
    VkSampler nearest = VK_NULL_HANDLE;
    VkDescriptorSetLayout set_layout = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipe = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    static constexpr uint32_t kRing = 8;
    VkDescriptorSet sets[kRing] = {};
    uint32_t next = 0;
    Target color, depth, motion, output, sharp;
};
State& st() {
    static State s;
    return s;
}

std::atomic<float> g_game_jit_x{0.0f}, g_game_jit_y{0.0f};
std::atomic<uint32_t> g_jitter_phase_count{8};

struct Push {
    float reproj[16];
    float jitter[2];
    float size[2];
    float zmap[2];
    float pad[2];
};
static_assert(sizeof(Push) == 96, "push block");

void barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access, VkPipelineStageFlags2 dst_stage,
             VkAccessFlags2 dst_access) {
    VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = src_stage;
    b.srcAccessMask = src_access;
    b.dstStageMask = dst_stage;
    b.dstAccessMask = dst_access;
    b.oldLayout = from;
    b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo di = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.imageMemoryBarrierCount = 1;
    di.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cb, &di);
}

bool init_gpu(State& s, gfx::Device& dev) {
    if (s.init_tried) return s.init_ok;
    s.init_tried = true;
    s.dev = &dev;
    VkDevice d = dev.device();
    VkSamplerCreateInfo sci = {VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sci.magFilter = sci.minFilter = VK_FILTER_NEAREST;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = sci.addressModeV = sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (vkCreateSampler(d, &sci, nullptr, &s.nearest) != VK_SUCCESS) return false;
    const VkDescriptorSetLayoutBinding b[5] = {
        {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {3, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {4, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo li = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount = 5;
    li.pBindings = b;
    if (vkCreateDescriptorSetLayout(d, &li, nullptr, &s.set_layout) != VK_SUCCESS) return false;
    VkPushConstantRange pcr = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo pli = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &s.set_layout;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pcr;
    if (vkCreatePipelineLayout(d, &pli, nullptr, &s.layout) != VK_SUCCESS) return false;
    VkShaderModuleCreateInfo mi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    mi.codeSize = sizeof(kTemporalPrepComp);
    mi.pCode = kTemporalPrepComp;
    VkShaderModule mod = VK_NULL_HANDLE;
    if (vkCreateShaderModule(d, &mi, nullptr, &mod) != VK_SUCCESS) return false;
    VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, mod, "main", nullptr};
    ci.layout = s.layout;
    const VkResult pr = vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &ci, nullptr, &s.pipe);
    vkDestroyShaderModule(d, mod, nullptr);
    if (pr != VK_SUCCESS) return false;
    const VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * State::kRing}, {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 3 * State::kRing}};
    VkDescriptorPoolCreateInfo pci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pci.maxSets = State::kRing;
    pci.poolSizeCount = 2;
    pci.pPoolSizes = ps;
    if (vkCreateDescriptorPool(d, &pci, nullptr, &s.pool) != VK_SUCCESS) return false;
    VkDescriptorSetLayout layouts[State::kRing];
    std::fill(std::begin(layouts), std::end(layouts), s.set_layout);
    VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = s.pool;
    ai.descriptorSetCount = State::kRing;
    ai.pSetLayouts = layouts;
    if (vkAllocateDescriptorSets(d, &ai, s.sets) != VK_SUCCESS) return false;
    s.init_ok = true;
    return true;
}

// (Re)makes a target of the given size and format. The GPU must be idle with the old image (sizes change rarely: wait_idle).
bool ensure(State& s, Target& t, VkExtent2D e, VkFormat fmt, const char* name) {
    if (t.img && t.img.extent.width == e.width && t.img.extent.height == e.height && t.img.format == fmt) return true;
    if (t.img) {
        s.dev->wait_idle();
        s.dev->destroy_image(t.img);
    }
    gfx::ImageDesc d;
    d.format = fmt;
    d.width = e.width;
    d.height = e.height;
    d.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    d.name = name;
    std::string why;
    if (s.dev->create_image(d, &t.img, &why) != VK_SUCCESS) {
        NXLOG_E(kTag, "%s %ux%u: image not made (%s)", name, e.width, e.height, why.c_str());
        t.img = {};
        return false;
    }
    t.ready = false;
    return true;
}

TemporalImage as_input(const Target& t) {
    TemporalImage o;
    o.image = t.img.image;
    o.view = t.img.view;
    o.format = t.img.format;
    o.width = t.img.extent.width;
    o.height = t.img.extent.height;
    o.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    return o;
}

const char* mode_name(UpscaleMode m) {
    switch (m) {
        case UpscaleMode::Fsr3: return "FSR 3";
        case UpscaleMode::Dlss: return "DLSS";
        case UpscaleMode::Dlaa: return "DLAA";
        case UpscaleMode::Sgsr2: return "SGSR 2";
        default: return "?";
    }
}

}  // namespace

void temporal_note_game_jitter(float x_ndc, float y_ndc) {
    g_game_jit_x.store(x_ndc, std::memory_order_relaxed);
    g_game_jit_y.store(y_ndc, std::memory_order_relaxed);
}

const game::CameraBlock* temporal_camera_block() {
    static const game::CameraBlock* const cb = [] () -> const game::CameraBlock* {
        const game::Render* gr = game::info().render;
        const game::CameraBlock* c = gr ? gr->camera : nullptr;
        if (!c) return nullptr;
        if (c->stage > 4 || c->slot >= 16 || camera_words(*c) > kMaxCameraWords) {
            NXLOG_W(kTag, "the game's camera block (stage %u, slot %u, %u words) is out of range: temporal upscaling off", c->stage, c->slot,
                    camera_words(*c));
            return nullptr;
        }
        return c;
    }();
    return cb;
}

uint32_t temporal_camera_bytes() {
    const game::CameraBlock* cb = temporal_camera_block();
    return cb ? camera_words(*cb) * 4 : 0;
}

bool temporal_wanted() { return upscale_temporal() && temporal_camera_block(); }

uint32_t temporal_jitter_phase_count() { return g_jitter_phase_count.load(std::memory_order_relaxed); }

namespace {
double radical_inverse(uint32_t i, uint32_t base) {
    double f = 1.0, r = 0.0;
    while (i) {
        f /= base;
        r += f * static_cast<double>(i % base);
        i /= base;
    }
    return r;
}
}  // namespace

// The game's own jitter does not reach the G-buffer camera (see temporal.h), so the runtime jitters it: Halton(2, 3), 8 phases at native
// size and ceil(8 * ratio^2) when upscaling (at most 64), +-0.5 px (see below).
// This frame's jitter on a column-major view-projection (ndc.x += jx, ndc.y += jy): the camera block's, and any other projection the
// frame's scene is drawn with (the marker draws, nvn_replay_upscale.cpp marker_jitter). False: the jitter is off.
bool temporal_jitter_matrix(float* f, uint32_t width, uint32_t height, uint64_t frame) {
    static const int mode = static_cast<int>(config_get_int("upscale", "jitter", 1));
    if (mode == 0 || !f || width < 16 || height < 16) return false;
    const uint32_t phases = temporal_jitter_phase_count();
    const uint32_t idx = static_cast<uint32_t>(frame % phases) + 1;
    // +-0.5 px on both axes. Copies of the camera's view-projection and its inverse sit in other blocks; with only the camera
    // block jittered, some faces switched look with the offset's sign and some fell into shade, so those copies get the same jitter
    // (nvn_replay_upscale.cpp tsr_other_wanted). [upscale] jitter_range = pos keeps the picture's offset in [+0.01, +0.5) px on both axes
    // instead (FSR convention: +x right, +y down), the range that hid the switching before the copies were jittered.
    static const bool one_sided = config_get_str("upscale", "jitter_range", "full") == "pos";
    const double hx = radical_inverse(idx, 2), hy = radical_inverse(idx, 3);
    const double jx = (one_sided ? 0.02 + 0.98 * hx : 2.0 * hx - 1.0) / width, jy = (one_sided ? -(0.02 + 0.98 * hy) : 2.0 * hy - 1.0) / height;
    for (int col = 0; col < 4; ++col) {   // column-major: ndc.x += jx, ndc.y += jy (clip x += jx * w)
        f[col * 4 + 0] = static_cast<float>(f[col * 4 + 0] + jx * f[col * 4 + 3]);
        f[col * 4 + 1] = static_cast<float>(f[col * 4 + 1] + jy * f[col * 4 + 3]);
    }
    static std::atomic<bool> logged{false};
    if (!logged.exchange(true))
        NXLOG_I(kTag, "jitter injected into the scene camera (Halton 2/3, %u phases, %ux%u): first %+.4f %+.4f px", phases, width, height,
                jx * width * 0.5, -jy * height * 0.5);
    return true;
}

bool temporal_jitter_block(uint32_t* words, size_t n_words, uint32_t width, uint32_t height, uint64_t frame) {
    static const int mode = static_cast<int>(config_get_int("upscale", "jitter", 1));   // 0 never, 1 when the projection has no jitter of its own
    const game::CameraBlock* cb = temporal_camera_block();
    if (mode == 0 || !cb || !words || n_words < camera_words(*cb) || width < 16 || height < 16) return false;
    Camera c;
    if (!parse_camera(*cb, words, n_words, c)) return false;
    if (std::fabs(c.jit[0]) * width > 0.01 || std::fabs(c.jit[1]) * height > 0.01) return false;   // already jittered (by the game)
    float f[16];
    std::memcpy(f, words + cb->view_proj, sizeof f);
    if (!temporal_jitter_matrix(f, width, height, frame)) return false;
    std::memcpy(words + cb->view_proj, f, sizeof f);
    return true;
}

void temporal_note_gbuffer(const uint32_t* words, size_t n_words, const uint32_t* unjittered) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (s.have_cam) return;
    ++s.gbuffer_blocks;
    const game::CameraBlock* cb = temporal_camera_block();
    Camera c;
    const char* why = "no block";
    if (!cb || !words || !parse_camera(*cb, words, n_words, c, &why)) {
        ++s.rejected_blocks;
        s.last_reject = why;
        return;
    }
    // The unjittered view-projection rebuilt from the jittered float32 one differs from the game's by float rounding (1 ULP of ~9000 at
    // camera positions far from the origin), so a still camera never compared still (SGSR 2's still mode). The game's own copy is exact.
    if (Camera u; unjittered && parse_camera(*cb, unjittered, n_words, u) && std::fabs(u.jit[0]) < 1e-7 && std::fabs(u.jit[1]) < 1e-7) {
        c.vpx = u.vpj;
        c.has_x = true;
    }
    s.cam = c;
    s.have_cam = true;
    if (!s.logged_cam) {
        s.logged_cam = true;
        NXLOG_I(kTag, "camera from the G-buffer uniform block (stage %u slot %u: view-projection floats %u..%u, view %u..%u): projection x %.4f y %.4f, "
                      "z %.6g w-term %.4f, jitter %+.6f %+.6f NDC, camera at %.1f %.1f %.1f",
                cb->stage, cb->slot, cb->view_proj, cb->view_proj + 15, cb->view, cb->view + 15,
                c.proj_u.at(0, 0), c.proj_u.at(1, 1), c.p22, c.p23, c.jit[0], c.jit[1], c.pos[0], c.pos[1], c.pos[2]);
    }
}

bool temporal_frame_matrices(float vpu[16], float ivpu[16], float vpj[16], float ivpj[16]) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!s.have_cam || (s.cam.jit[0] == 0.0 && s.cam.jit[1] == 0.0)) return false;
    static M4 last_vpj, inv_u, inv_j;   // the inverses of the last camera asked for (a frame asks many times)
    static bool have = false;
    if (!have || std::memcmp(last_vpj.m, s.cam.vpj.m, sizeof last_vpj.m) != 0) {
        if (!inverse(s.cam.vpu, inv_u) || !inverse(s.cam.vpj, inv_j)) return false;
        last_vpj = s.cam.vpj;
        have = true;
    }
    for (int i = 0; i < 16; ++i) {
        vpu[i] = static_cast<float>(s.cam.vpu.m[i]);
        ivpu[i] = static_cast<float>(inv_u.m[i]);
        vpj[i] = static_cast<float>(s.cam.vpj.m[i]);
        ivpj[i] = static_cast<float>(inv_j.m[i]);
    }
    return true;
}

void temporal_drop_camera() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.have_cam = false;
}

bool temporal_camera_wanted(bool headset) { return (headset || upscale_temporal() || framegen::wanted()) && temporal_camera_block(); }

void temporal_camera_only(void* gfx_device, VkCommandBuffer cb, VkImageView depth, VkImageLayout depth_layout, VkExtent2D render, bool depth_neg_one) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!s.have_cam) return;
    const Camera cur = s.cam;
    s.have_cam = false;
    if (!gfx_device || !depth || !render.width || !render.height) return;
    const auto now = std::chrono::steady_clock::now();
    const double ms = s.have_prev ? std::chrono::duration<double, std::milli>(now - s.last_eval).count() : 1e9;
    bool reset = !s.have_prev || ms > 250.0;   // the same cuts as the temporal pass: menus and loading, a turn, a teleport
    if (s.have_prev) {
        const double dot = cur.fwd[0] * s.prev.fwd[0] + cur.fwd[1] * s.prev.fwd[1] + cur.fwd[2] * s.prev.fwd[2];
        const double dx = cur.pos[0] - s.prev.pos[0], dy = cur.pos[1] - s.prev.pos[1], dz = cur.pos[2] - s.prev.pos[2];
        const game::CameraBlock& block = *temporal_camera_block();
        const double lim = std::max(block.cut_min, ms * block.cut_per_ms);
        if (dot < 0.9 || dx * dx + dy * dy + dz * dz > lim * lim) reset = true;
    }
    const Camera& prev = reset ? cur : s.prev;
    M4 inv_cur;
    if (inverse(cur.vpu, inv_cur)) {
        float reproj[16];
        to_float(mul(prev.vpu, inv_cur), reproj);
        const float jitter[2] = {0.0f, 0.0f};   // no temporal upscaler: the camera is not jittered
        const float zmap[2] = {depth_neg_one ? 2.0f : 1.0f, depth_neg_one ? -1.0f : 0.0f};
        const double a32 = std::fabs(cur.p32);
        const float ab[2] = {static_cast<float>(cur.p22 * cur.zsgn / a32), static_cast<float>(cur.p23 / a32)};
        stereo::scene(*static_cast<gfx::Device*>(gfx_device), cb, depth, depth_layout, render, zmap, ab, stereo_camera(cur));
        const bool inverted = (cur.p22 * cur.zsgn + cur.p23) / a32 > (cur.p22 * cur.zsgn * 1000.0 + cur.p23) / (a32 * 1000.0);
        if (framegen::wanted()) framegen::scene(*static_cast<gfx::Device*>(gfx_device), cb, depth, depth_layout, render, reproj, jitter, zmap, inverted, reset);
    }
    s.prev = cur;
    s.have_prev = true;
    s.last_eval = now;
}

bool temporal_camera_ready() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    return s.have_cam;
}

const char* temporal_last_reject_reason() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    return s.last_reject;
}

const Sgsr2Keys& sgsr2_keys() {
    static const Sgsr2Keys k = {config_get_bool("upscale", "sgsr2_still", false), config_get_bool("upscale", "sgsr2_rcas", true),
                                config_get_bool("upscale", "sgsr2_rcas_pre", true), config_get_bool("upscale", "sgsr2_fuse", true),
                                config_get_bool("upscale", "sgsr2_direct", false)};
    return k;
}

namespace {
VkImage g_result_image = VK_NULL_HANDLE;                    // the image temporal_evaluate's last view belongs to (its output, or the sharpened copy)
std::atomic<float> g_lod_ratio{0.0f};                        // log2(render / output width) of the last evaluation (0: native)
std::atomic<int64_t> g_lod_eval_ns{0};                       // when it was made
}  // namespace

// The scene's textures are sampled at the render size's mip level; a temporal upscaler rebuilds the output size from several jittered
// frames, so the textures need the output's level: a negative LOD bias of log2(render / output) + 0.5, in quarter steps (the samplers are
// cached per bias), while a temporal mode ran in the last half second. [upscale] lod_bias_auto = false: none.
float temporal_lod_bias() {
    static const bool on = config_get_bool("upscale", "lod_bias_auto", true);
    if (!on || g_lod_eval_ns.load(std::memory_order_relaxed) == 0) return 0.0f;   // no temporal pass has run: no clock read per sampler
    const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (now - g_lod_eval_ns.load(std::memory_order_relaxed) > 500000000) return 0.0f;
    return g_lod_ratio.load(std::memory_order_relaxed);
}

VkImage temporal_output_image() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    return g_result_image ? g_result_image : s.output.img.image;
}

VkImageView temporal_evaluate(void* gfx_device, VkCommandBuffer cb, VkImageView color, VkImageView depth, VkImageLayout depth_layout, VkExtent2D render,
                              VkExtent2D out, bool depth_neg_one, VkExtent2D out_tex, bool hdr, VkImageView direct, VkExtent2D depth_size) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    const UpscaleMode mode = upscale_mode();
    if (!s.have_cam) {
        if (++s.no_cam_frames == 120 && !s.logged_nocam) {
            s.logged_nocam = true;
            NXLOG_W(kTag, "120 tone-map draws without a camera: no G-buffer draw held a valid view-projection + view block (%llu blocks seen, %llu rejected)",
                    static_cast<unsigned long long>(s.gbuffer_blocks), static_cast<unsigned long long>(s.rejected_blocks));
        }
        return VK_NULL_HANDLE;
    }
    const Camera cur = s.cam;
    s.have_cam = false;   // the next frame needs its own
    if (!gfx_device || !color || !depth || !render.width || !render.height || !out.width || !out.height) return VK_NULL_HANDLE;
    // Jitter is injected before this evaluation, so this ratio applies from the next frame. Both backends use the same phase count.
    const double ratio = std::clamp(static_cast<double>(out.width) / render.width, 1.0, 3.0);
    g_jitter_phase_count.store(std::min(64u, static_cast<uint32_t>(std::ceil(8.0 * ratio * ratio))), std::memory_order_relaxed);
    gfx::Device& dev = *static_cast<gfx::Device*>(gfx_device);
    if (!init_gpu(s, dev)) {
        if (!s.logged_backend_fail) {
            s.logged_backend_fail = true;
            NXLOG_E(kTag, "input pass could not be created: temporal upscaling off");
        }
        return VK_NULL_HANDLE;
    }
    TemporalBackend* be = mode == UpscaleMode::Sgsr2 ? temporal_sgsr2(gfx_device) : mode == UpscaleMode::Fsr3 ? temporal_ffx(gfx_device)
                                                                                     : temporal_dlss(gfx_device, mode == UpscaleMode::Dlaa);
    if (!be) return VK_NULL_HANDLE;
    // The render-size images are made at the largest render size so far and used as a sub-rect (the backends take the render size), so a
    // lower render size (dynamic resolution, a Resolution step) neither waits for the GPU nor loses the history.
    const VkExtent2D in_ext{std::max(render.width, s.max_render.width), std::max(render.height, s.max_render.height)};
    const bool sgsr2 = mode == UpscaleMode::Sgsr2;
    const Sgsr2Keys& keys = sgsr2_keys();
    const bool fused = sgsr2 && keys.fuse;   // the input pass folded into SGSR 2's convert: no colour / depth / motion images of ours
    if (!fused && (!ensure(s, s.color, in_ext, VK_FORMAT_R16G16B16A16_SFLOAT, "temporal colour") || !ensure(s, s.depth, in_ext, VK_FORMAT_R32_SFLOAT, "temporal depth") ||
                   !ensure(s, s.motion, in_ext, VK_FORMAT_R16G16_SFLOAT, "temporal motion")))
        return VK_NULL_HANDLE;
    if (!ensure(s, s.output, VkExtent2D{std::max(out.width, out_tex.width), std::max(out.height, out_tex.height)}, VK_FORMAT_R16G16B16A16_SFLOAT, "temporal output"))
        return VK_NULL_HANDLE;

    // jitter: the projection's offset in NDC -> pixels (FSR convention, picture +y down; NDC +y is the top row)
    double jx = cur.jit[0], jy = cur.jit[1];
    double jpx = jx * render.width * 0.5, jpy = -jy * render.height * 0.5;
    if (std::fabs(jpx) > 1.0 || std::fabs(jpy) > 1.0) {   // an off-centre frustum, not a sub-pixel jitter
        if (!s.logged_bigjit) {
            s.logged_bigjit = true;
            NXLOG_W(kTag, "projection offset %.3f %.3f px is not a sub-pixel jitter: treated as none", jpx, jpy);
        }
        jx = jy = jpx = jpy = 0;
    }
    static const int jsign = static_cast<int>(config_get_int("upscale", "jitter_sign", 0));   // debug: bit 0 flips x, bit 1 flips y for the SDK
    const float sdk_jx = static_cast<float>((jsign & 1) ? -jpx : jpx), sdk_jy = static_cast<float>((jsign & 2) ? -jpy : jpy);
    if (!s.logged_jitter && (jpx != 0 || jpy != 0)) {
        s.logged_jitter = true;
        NXLOG_I(kTag, "jitter seen in the projection: %+.4f %+.4f px (render %ux%u); the game's TAA code last stored %+.6f %+.6f NDC", jpx, jpy, render.width,
                render.height, static_cast<double>(g_game_jit_x.load()), static_cast<double>(g_game_jit_y.load()));
    }
    if (s.phases < 32) {
        bool seen = false;
        for (uint32_t i = 0; i < s.phases; ++i) seen |= std::fabs(s.phase_seen[i][0] - jpx) < 1e-3 && std::fabs(s.phase_seen[i][1] - jpy) < 1e-3;
        if (!seen) {
            s.phase_seen[s.phases][0] = jpx;
            s.phase_seen[s.phases][1] = jpy;
            ++s.phases;
        }
    }

    // history: reset on the first frame, an output/mode change, a render size beyond the backend's capacity, or a camera cut. Dynamic-resolution
    // changes within the largest render size already given to the backend keep their history.
    bool reset = !s.have_prev || mode != s.last_mode || hdr != s.last_hdr || render.width > s.max_render.width || render.height > s.max_render.height ||
                 out.width != s.last_out.width || out.height != s.last_out.height;
    const auto now = std::chrono::steady_clock::now();
    double ms = s.evaluations ? std::chrono::duration<double, std::milli>(now - s.last_eval).count() : 16.7;
    const bool setup_reset = reset;
    double camera_dot = 1.0, distance_sq = 0.0, cut_limit = 0.0;
    if (ms > 250.0) reset = true;   // the scene was not drawn for a while (menus, loading)
    if (s.have_prev) {
        camera_dot = cur.fwd[0] * s.prev.fwd[0] + cur.fwd[1] * s.prev.fwd[1] + cur.fwd[2] * s.prev.fwd[2];
        const double dx = cur.pos[0] - s.prev.pos[0], dy = cur.pos[1] - s.prev.pos[1], dz = cur.pos[2] - s.prev.pos[2];
        // A teleport can keep the same facing. Ordinary movement must not cut: the game names the camera speed that is a cut
        // (game::CameraBlock::cut_per_ms, at least cut_min world units).
        const game::CameraBlock& block = *temporal_camera_block();   // non-null: a camera was kept
        cut_limit = std::max(block.cut_min, ms * block.cut_per_ms);
        distance_sq = dx * dx + dy * dy + dz * dz;
        if (camera_dot < 0.9 || distance_sq > cut_limit * cut_limit) reset = true;
    }
    const Camera& prev = reset ? cur : s.prev;
    // SGSR 2: the game's exact unjittered view-projections (Camera::vpx) for the motion and the still test
    const bool sfix = sgsr2 && keys.still && cur.has_x && prev.has_x;
    const M4& cur_u = sfix ? cur.vpx : cur.vpu;
    const M4& prev_u = sfix ? prev.vpx : prev.vpu;
    M4 inv_cur_j, inv_cur_u, inv_prev_u, inv_proj;
    if (!inverse(cur.vpj, inv_cur_j) || !inverse(cur_u, inv_cur_u) || !inverse(prev_u, inv_prev_u) || !inverse(cur.proj_u, inv_proj)) return VK_NULL_HANDLE;
    const M4 reproj = mul(prev_u, inv_cur_j);

    // input pass
    VkDevice d = dev.device();
    const VkPipelineStageFlags2 any = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    const VkAccessFlags2 rw = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    Push pc = {};
    to_float(reproj, pc.reproj);
    pc.jitter[0] = static_cast<float>(jx);
    pc.jitter[1] = static_cast<float>(jy);
    pc.size[0] = static_cast<float>(render.width);
    pc.size[1] = static_cast<float>(render.height);
    pc.zmap[0] = depth_neg_one ? 2.0f : 1.0f;
    pc.zmap[1] = depth_neg_one ? -1.0f : 0.0f;
    {   // frame generation: the depth moved forward half a frame along this camera motion (extras/framegen.h)
        const double ndc_near = (cur.p22 * cur.zsgn + cur.p23) / std::fabs(cur.p32), ndc_far = (cur.p22 * cur.zsgn * 1000.0 + cur.p23) / (std::fabs(cur.p32) * 1000.0);
        framegen::scene(dev, cb, depth, depth_layout, render, pc.reproj, pc.jitter, pc.zmap, ndc_near > ndc_far, reset);
        const float ab[2] = {static_cast<float>(cur.p22 * cur.zsgn / std::fabs(cur.p32)), static_cast<float>(cur.p23 / std::fabs(cur.p32))};
        stereo::scene(dev, cb, depth, depth_layout, render, pc.zmap, ab, stereo_camera(cur));
    }
    if (!fused) {
        for (Target* t : {&s.color, &s.depth, &s.motion}) {
            barrier(cb, t->img.image, t->ready ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED, any, rw, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_SHADER_WRITE_BIT);
            t->ready = true;
        }
        VkDescriptorSet set = s.sets[s.next];
        s.next = (s.next + 1) % State::kRing;
        VkDescriptorImageInfo ii[5] = {{s.nearest, depth, depth_layout},
                                       {s.nearest, color, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                                       {VK_NULL_HANDLE, s.motion.img.view, VK_IMAGE_LAYOUT_GENERAL},
                                       {VK_NULL_HANDLE, s.depth.img.view, VK_IMAGE_LAYOUT_GENERAL},
                                       {VK_NULL_HANDLE, s.color.img.view, VK_IMAGE_LAYOUT_GENERAL}};
        VkWriteDescriptorSet w[5];
        for (uint32_t i = 0; i < 5; ++i) {
            w[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w[i].dstSet = set;
            w[i].dstBinding = i;
            w[i].descriptorCount = 1;
            w[i].descriptorType = i < 2 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            w[i].pImageInfo = &ii[i];
        }
        vkUpdateDescriptorSets(d, 5, w, 0, nullptr);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.pipe);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.layout, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cb, s.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(cb, (render.width + 7) / 8, (render.height + 7) / 8, 1);
        for (Target* t : {&s.color, &s.depth, &s.motion})
            barrier(cb, t->img.image, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT, any, rw);
    }
    const bool fresh_out = !s.output.ready;
    barrier(cb, s.output.img.image, s.output.ready ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED, any, rw, any, rw);
    s.output.ready = true;
    if (fresh_out && (out_tex.width > out.width || out_tex.height > out.height)) {   // a result image larger than out: zero it once (the draw that samples it may touch the texel past out; no NaN from undefined memory)
        const VkClearColorValue zero{};
        const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cb, s.output.img.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &all);
        barrier(cb, s.output.img.image, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, any, rw);
    }

    // the backend
    TemporalFrame f;
    if (fused) {   // the sizes only (SGSR 2 sizes its own render-size images by them)
        f.color.width = f.depth.width = f.motion.width = in_ext.width;
        f.color.height = f.depth.height = f.motion.height = in_ext.height;
        f.fused = true;
        f.raw_color = color;
        f.raw_depth = depth;
        f.raw_depth_layout = depth_layout;
        f.depth_size = depth_size.width ? depth_size : render;
        std::memcpy(f.reproj, pc.reproj, sizeof f.reproj);
        std::memcpy(f.jit_ndc, pc.jitter, sizeof f.jit_ndc);
        std::memcpy(f.zmap, pc.zmap, sizeof f.zmap);
    } else {
        f.color = as_input(s.color);
        f.depth = as_input(s.depth);
        f.motion = as_input(s.motion);
    }
    f.output = as_input(s.output);
    f.render = render;
    f.out = out;
    f.jitter_px[0] = sdk_jx;
    f.jitter_px[1] = sdk_jy;
    f.mv_scale[0] = static_cast<float>(render.width);
    f.mv_scale[1] = static_cast<float>(render.height);
    f.reset = reset;
    f.frame_ms = static_cast<float>(std::clamp(ms, 1.0, 100.0));
    // near / far from the projection: NDC z(t) = (p22 * zsgn * t + p23) / (p32 * zsgn * t) for view distance t
    const double a32 = std::fabs(cur.p32);
    auto ndc_at = [&](double t) { return (cur.p22 * cur.zsgn * t + cur.p23) / (a32 * t); };
    const bool inverted = ndc_at(1.0) > ndc_at(1000.0);
    f.depth_inverted = inverted;
    f.hdr = hdr;
    const double z_near_ndc = inverted ? 1.0 : (depth_neg_one ? -1.0 : 0.0), z_far_ndc = inverted ? (depth_neg_one ? -1.0 : 0.0) : 1.0;
    auto dist_at = [&](double z) {
        const double den = z * a32 - cur.p22 * cur.zsgn;
        const double t = std::fabs(den) > 1e-12 ? cur.p23 / den : 1e9;
        return (t > 0 && std::isfinite(t)) ? t : 1e9;
    };
    f.near_z = static_cast<float>(dist_at(z_near_ndc));
    f.far_z = static_cast<float>(std::min(dist_at(z_far_ndc), 1e9));
    f.fov_y = static_cast<float>(2.0 * std::atan(1.0 / std::fabs(cur.proj_u.at(1, 1))));
    f.meters_per_unit = static_cast<float>(temporal_camera_block()->meters_per_unit);   // non-null: a camera was kept
    f.aspect = static_cast<float>(std::fabs(cur.proj_u.at(1, 1) / cur.proj_u.at(0, 0)));
    f.sharpness = upscale_sharpness();
    f.still_zero_mv = sfix && !reset && std::memcmp(cur.vpx.m, prev.vpx.m, sizeof cur.vpx.m) == 0;
    // SGSR 2's own RCAS (sgsr2_rcas off: the shared FSR 1 RCAS below), into `direct` when the caller gave it or an image of ours
    const bool own_rcas = sgsr2 && f.sharpness > 0.0f && keys.rcas;
    const bool to_direct = own_rcas && direct;
    if (own_rcas) {
        const VkExtent2D res{std::max(out.width, out_tex.width), std::max(out.height, out_tex.height)};
        if (to_direct) {
            f.sharp_out.view = direct;
            f.sharp_out.width = out.width;
            f.sharp_out.height = out.height;
        } else if (ensure(s, s.sharp, res, VK_FORMAT_R16G16B16A16_SFLOAT, "sgsr2 rcas")) {
            const bool fresh = !s.sharp.ready;
            barrier(cb, s.sharp.img.image, fresh ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_GENERAL, any, rw, any, rw);
            s.sharp.ready = true;
            if (fresh && (res.width > out.width || res.height > out.height)) {   // as the output: the texel past out may be read
                const VkClearColorValue zero{};
                const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
                vkCmdClearColorImage(cb, s.sharp.img.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &all);
                barrier(cb, s.sharp.img.image, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, any, rw);
            }
            f.sharp_out = as_input(s.sharp);
        }
        // peak-normalised sqrt space: SDR (and the linear decode of an sRGB scene) in 0..1; a phone HDR scene up to the tone curve's asymptote
        f.rcas_peak = hdr_scene_active() ? std::max(hdr_state().peak_ratio, 4.0f) : 1.0f;
        f.rcas_pre = keys.rcas_pre;
    }
    to_float(cur.proj_u, f.view_to_clip);
    to_float(inv_proj, f.clip_to_view);
    const M4 c2p = mul(prev_u, inv_cur_u);
    M4 p2c;
    if (!inverse(c2p, p2c)) p2c = c2p;
    to_float(c2p, f.clip_to_prev_clip);
    to_float(p2c, f.prev_clip_to_clip);
    for (int i = 0; i < 3; ++i) {
        f.cam_pos[i] = static_cast<float>(cur.pos[i]);
        f.cam_up[i] = static_cast<float>(cur.up[i]);
        f.cam_right[i] = static_cast<float>(cur.right[i]);
        f.cam_fwd[i] = static_cast<float>(cur.fwd[i]);
    }
    if (s.evaluations == 0)
        NXLOG_I(kTag, "%s: render %ux%u -> %ux%u (%s), depth %s, near %.3f far %.1f, vertical fov %.1f deg, motion vectors from depth + camera (camera motion only)",
                be->name(), render.width, render.height, out.width, out.height, hdr ? "HDR scene at the tone map" : "display-referred scene at its enlargement",
                inverted ? "reversed" : "forward", static_cast<double>(f.near_z),
                static_cast<double>(f.far_z), static_cast<double>(f.fov_y) * 57.29578);
    const bool evaluated = be->evaluate(cb, f);
    if (motion::active()) {
        motion::record(dlssg::ready() ? dlssg::render_id() : 0,
                       "camera frame=%llu ms=%.4f pos=%.5f,%.5f,%.5f fwd=%.6f,%.6f,%.6f distance=%.5f limit=%.5f dot=%.6f "
                       "reset=%d setup=%d gap=%d turn=%d move=%d ok=%d",
                       static_cast<unsigned long long>(s.evaluations + 1), ms, cur.pos[0], cur.pos[1], cur.pos[2],
                       cur.fwd[0], cur.fwd[1], cur.fwd[2], std::sqrt(distance_sq), cut_limit, camera_dot,
                       reset, setup_reset, ms > 250.0, camera_dot < 0.9, distance_sq > cut_limit * cut_limit, evaluated);
    }
    if (!evaluated) return VK_NULL_HANDLE;
    barrier(cb, s.output.img.image, VK_IMAGE_LAYOUT_GENERAL, any, VK_ACCESS_2_MEMORY_WRITE_BIT,
            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
    if (f.sharp_out.view && !to_direct)
        barrier(cb, s.sharp.img.image, VK_IMAGE_LAYOUT_GENERAL, any, VK_ACCESS_2_MEMORY_WRITE_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);

    s.resets += reset ? 1 : 0;
    ++s.evaluations;
    if (s.evaluations % 600 == 0)
        NXLOG_I(kTag, "%s: %llu frames, %llu history resets, %u jitter phases seen, last jitter %+.3f %+.3f px", be->name(),
                static_cast<unsigned long long>(s.evaluations), static_cast<unsigned long long>(s.resets), s.phases, jpx, jpy);
    s.last_jit_px[0] = jpx;
    s.last_jit_px[1] = jpy;
    s.last_eval = now;
    s.last_mode = mode;
    s.last_hdr = hdr;
    s.max_render.width = std::max(s.max_render.width, render.width);
    s.max_render.height = std::max(s.max_render.height, render.height);
    s.last_out = out;
    s.prev = cur;
    s.have_prev = true;
    (void)mode_name;
    // half a step short of the output's level: the full step made far detail shimmer at a still camera with little visible gain
    g_lod_ratio.store(static_cast<float>(std::min(0.0, std::floor(std::log2(std::min(1.0, static_cast<double>(render.width) / out.width)) * 4.0 + 0.5) / 4.0 + 0.5)),
                      std::memory_order_relaxed);
    g_lod_eval_ns.store(std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count(), std::memory_order_relaxed);
    g_result_image = s.output.img.image;
    if (f.sharp_out.view) {
        static bool told = false;
        if (!told) {
            told = true;
            NXLOG_I(kTag, "SGSR 2: its own RCAS (sqrt space, peak %.2f, sharpness %.2f)%s", static_cast<double>(f.rcas_peak), static_cast<double>(f.sharpness),
                    to_direct ? ", straight into the scene stretch's target" : "");
        }
        if (to_direct) return direct;
        g_result_image = s.sharp.img.image;
        return s.sharp.img.view;
    }
    // SGSR 2 has no sharpening of its own (SGSR 1 sharpens its edges, FSR 3 has RCAS built in): RCAS on its result, [upscale] sharpness
    if (sgsr2 && f.sharpness > 0.0f) {
        static Fsr1Spatial* const sharp = new Fsr1Spatial();   // lives as long as the device (not destroyed at exit)
        if (!sharp->initialised()) sharp->init(dev);
        if (sharp->initialised()) {
            const VkImageView v = sharp->sharpen(cb, s.output.img.view, out, VkExtent2D{std::max(out.width, out_tex.width), std::max(out.height, out_tex.height)}, hdr,
                                                f.sharpness);
            if (v) {
                g_result_image = sharp->result_image();
                return v;
            }
        }
    }
    return s.output.img.view;
}

}  // namespace nxrt::extras
