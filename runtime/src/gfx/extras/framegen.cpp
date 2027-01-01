// SPDX-License-Identifier: GPL-3.0-or-later
// Our frame generation: see framegen.h. This file: the API, the per-frame flow over the image sets and the log.
#include "extras/framegen.h"
#include "extras/framegen_internal.h"

#include <algorithm>
#include <cmath>
#include <new>

#include "extras/dlssg.h"
#include "extras/m4.h"
#include "extras/output_pass.h"
#include "extras/temporal.h"
#include "nxrt/extras.h"
#include "nxrt/host_device.h"
#include "nxrt/log.h"
#include "../../os/os_android_memory.h"

namespace nxrt::extras::framegen {
namespace detail {
State& st() {
    static State s;
    return s;
}
}  // namespace detail

namespace {
using namespace detail;

bool ts_read(gfx::Device& dev, uint32_t q, uint32_t n, uint64_t* out) {
    State& s = st();
    return s.ts && vkGetQueryPoolResults(dev.device(), s.ts, q, n, n * sizeof(uint64_t), out, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS;
}
double ts_ms(gfx::Device& dev, uint64_t a, uint64_t b) { return b > a ? static_cast<double>(b - a) * dev.properties().limits.timestampPeriod * 1e-6 : 0.0; }

// Fast: the camera's screen motion of this frame (5 points at mid depth, where they were in the previous frame) against the last one's:
// steady motion keeps t, slowing lowers it, a reversed or turned camera brings the generated picture close to the real one
float damp_fast(const float reproj[16], const float zmap[2], float t) {
    State& s = st();
    float m[10];
    const float px[5] = {0.0f, -0.5f, 0.5f, -0.5f, 0.5f}, py[5] = {0.0f, -0.5f, -0.5f, 0.5f, 0.5f};
    const float z = 0.5f * zmap[0] + zmap[1];
    bool ok = true;
    for (int i = 0; i < 5; ++i) {
        const float v[4] = {px[i], py[i], z, 1.0f};
        float h[4] = {};
        for (int row = 0; row < 4; ++row)
            for (int col = 0; col < 4; ++col) h[row] += reproj[col * 4 + row] * v[col];   // column-major, as the shader's mat4
        if (std::abs(h[3]) < 1e-6f) { ok = false; break; }
        m[2 * i] = h[0] / h[3] - px[i];
        m[2 * i + 1] = h[1] / h[3] - py[i];
    }
    if (ok && s.cam_prev_ok) {
        float ab = 0, aa = 0;
        for (int i = 0; i < 10; ++i) ab += m[i] * s.cam_prev[i], aa += m[i] * m[i];
        if (aa > 1e-6f) {
            const float c = std::clamp(ab / aa, 0.0f, 1.0f);
            if (c < 0.95f) ++s.damped;
            t = std::max(0.1f, t * c);
        }
        ++s.damp_n;
    }
    std::copy(m, m + 10, s.cam_prev);
    s.cam_prev_ok = ok;
    return t;
}

void log_maybe() {
    State& s = st();
    const auto now = std::chrono::steady_clock::now();
    if (s.last_log.time_since_epoch().count() == 0) s.last_log = now;
    if (now - s.last_log < std::chrono::seconds(10)) return;
    const double secs = std::chrono::duration<double>(now - s.last_log).count();
    NXLOG_I(kTag, "%llu generated of %llu real frames in %.0f s (%.1f per s), %llu with the still-pixel test; none: no 3D scene %llu, not begun %llu, "
            "picture shown again %llu, paused (GPU guard or memory warning) %llu, image set still read by a generated frame %llu",
            static_cast<unsigned long long>(s.generated), static_cast<unsigned long long>(s.total), secs, static_cast<double>(s.generated) / secs,
            static_cast<unsigned long long>(s.with_prev), static_cast<unsigned long long>(s.no_scene), static_cast<unsigned long long>(s.no_image),
            static_cast<unsigned long long>(s.repeats), static_cast<unsigned long long>(s.paused), static_cast<unsigned long long>(s.still_read));
    if (s.ts_n || s.ts_nc) {
        NXLOG_I(kTag, "GPU per generated picture: mask %.2f ms, resolve %.2f ms, output %.2f ms (%llu read back); per real frame: scene copy %.2f ms, "
                "picture copy %.2f ms (%llu)", s.ts_n ? s.ts_ms[0] / s.ts_n : 0.0, s.ts_n ? s.ts_ms[1] / s.ts_n : 0.0, s.ts_n ? s.ts_ms[2] / s.ts_n : 0.0,
                static_cast<unsigned long long>(s.ts_n), s.ts_nc ? s.ts_ms[3] / s.ts_nc : 0.0, s.ts_nc ? s.ts_ms[4] / s.ts_nc : 0.0,
                static_cast<unsigned long long>(s.ts_nc));
        auto least = [&](int i) { return s.ts_min[i] < 1e29 ? s.ts_min[i] : 0.0; };
        NXLOG_I(kTag, "GPU least in the window (least overlap with the real frame's work): mask %.2f ms, resolve %.2f ms, output %.2f ms; scene copy "
                "%.2f ms, picture copy %.2f ms", least(0), least(1), least(2), least(3), least(4));
    }
    if (s.bad_n)
        NXLOG_I(kTag, "Smooth: unexplained moving pixels %.2f %% mean, %.2f %% worst (%llu frames)", 100.0 * s.bad_sum / static_cast<double>(s.bad_n),
                100.0 * s.bad_max, static_cast<unsigned long long>(s.bad_n));
    if (s.damp_n)
        NXLOG_I(kTag, "Fast: %llu of %llu generated pictures moved less than half a frame (the camera motion changed since the last real frame)",
                static_cast<unsigned long long>(s.damped), static_cast<unsigned long long>(s.damp_n));
    if (s.back_run || s.back_none)
        NXLOG_I(kTag, "Smooth: previous frame splatted to the midpoint in %llu real frames, not in %llu (no previous scene, a cut or a size change)",
                static_cast<unsigned long long>(s.back_run), static_cast<unsigned long long>(s.back_none));
    s.back_run = s.back_none = 0;
    s.damped = s.damp_n = 0;
    s.bad_sum = s.bad_max = 0;
    s.bad_n = 0;
    for (double& x : s.ts_ms) x = 0;
    for (double& x : s.ts_min) x = 1e30;
    s.ts_n = s.ts_nc = 0;
    s.generated = s.total = s.no_scene = s.no_image = s.repeats = s.with_prev = s.paused = s.still_read = 0;
    s.last_log = now;
}

// what the slot's last resolve left unexplained (Smooth; its fence passed before the slot came round), then the block zeroed for this use
void stats_take(gfx::Device& dev, VkCommandBuffer cb, gfx::Buffer& sb) {
    State& s = st();
    dev.invalidate_buffer(sb);
    const uint32_t* v = static_cast<const uint32_t*>(sb.mapped);
    if (v[1] >= 64) {
        const double share = static_cast<double>(v[0]) / static_cast<double>(v[1]);
        s.bad_sum += share;
        s.bad_max = std::max(s.bad_max, share);
        ++s.bad_n;
    }
    vkCmdFillBuffer(cb, sb.buffer, 0, VK_WHOLE_SIZE, 0);
    VkBufferMemoryBarrier2 bb = {VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
    bb.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    bb.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    bb.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    bb.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    bb.srcQueueFamilyIndex = bb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    bb.buffer = sb.buffer;
    bb.size = VK_WHOLE_SIZE;
    VkDependencyInfo di = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.bufferMemoryBarrierCount = 1;
    di.pBufferMemoryBarriers = &bb;
    vkCmdPipelineBarrier2(cb, &di);
}

// The generated frame that last read the set (on Device::frame_queue) is done on the GPU, so this frame may write the set. Checked when
// a write is recorded: done then, it is done before the write runs. Not done: nothing is written into the set in this frame and its
// flags stay false, so nothing is generated from it. (A GPU wait for it in the real frame's submit was not used: the writes ride in the
// game's batches, which may be submitted before the present, and with no second queue a wait for a generated frame submitted later on
// the same queue would never be met. In normal play the reader finished two real frames before, so the check passes.)
bool writable(Set& set) {
    State& s = st();
    if (set.read_by && s.rend && s.rend->extra_done(set.read_by)) set.read_by = 0;
    return set.read_by == 0;
}

// Android's memory warnings (os_android_memory.h), polled every 250 ms at the present, also without a 3D scene (a load): RUNNING_LOW or
// worse, onLowMemory and the background levels pause frame generation, so paused_frame frees its images (Android's low-memory killer
// closed the game in the foreground during a fast-travel load), and hold it paused until 60 s pass with no further warning. UI_HIDDEN
// (the app merely hidden) and RUNNING_MODERATE do not. After the hold the GPU guard goes on from the step it was at.
void memory_poll() {
    using namespace std::chrono_literals;
    State& s = st();
    const auto now = std::chrono::steady_clock::now();
    if (now - s.mem_poll < 250ms) return;
    s.mem_poll = now;
    if (const int level = os::memory::take_warning()) {
        const bool hold = level >= os::memory::kRunningLow && level != os::memory::kUiHidden;
        NXLOG_I(kTag, "Android memory warning: %s (%d): %s", os::memory::warning_name(level), level,
                !hold ? "kept on" : s.mem_held ? "kept paused 60 s more" : "paused for 60 s, its images freed once the GPU is done with them");
        if (hold) {
            s.mem_held = true;
            s.mem_until = now + 60s;
        }
    }
    // Android 14+ sends no RUNNING_ levels: the system's own free memory, read once a second, holds it the same way below 768 MB
    // (normal play on a 12 GB Snapdragon 8 Gen 3 / Adreno 750 phone leaves about 1 GB; the low-memory killer was closing other apps first)
    if (now - s.avail_poll >= 1s) {
        s.avail_poll = now;
        constexpr unsigned long long kLowAvail = 768ull << 20;
        const unsigned long long avail = os::memory::available();
        if (avail && avail < kLowAvail) {
            // one line on entry, then one every 30 s while it stays low (the reading repeats every second)
            if (!s.mem_held || now - s.avail_logged >= 30s) {
                s.avail_logged = now;
                NXLOG_I(kTag, "system memory low: %llu MB available (under %llu MB): %s", avail >> 20, kLowAvail >> 20,
                        s.mem_held ? "still low, kept paused" : "paused for 60 s, its images freed once the GPU is done with them");
            }
            s.mem_held = true;
            s.mem_until = now + 60s;
        }
    }
    if (s.mem_held && now >= s.mem_until) {
        s.mem_held = false;
        NXLOG_I(kTag, "no memory warning for 60 s: the hold ends, images made again on the next generated frame");
    }
}

bool same_size(const gfx::Image& a, const gfx::Image& b) {
    return a && b && a.format == b.format && a.extent.width == b.extent.width && a.extent.height == b.extent.height;
}
}  // namespace

bool wanted() {
    State& s = st();
    if (s.wanted < 0) {
        // phones only (desktop keeps [upscale] frame_generation for DLSS Frame Generation alone)
        s.wanted = settings().upscale.frame_generation && host_is_phone() && !temporal_dlss_started() && !dlssg::ready();
        if (s.wanted)
            NXLOG_I(kTag, "on (%s): one picture between two real frames, moved along the camera motion over the scene depth (any upscaler; the "
                    "camera comes from the G-buffer draws)", settings().upscale.frame_generation_smooth ? "Smooth" : "Fast");
    }
    return s.wanted == 1;
}

bool interpolated() {
    static const bool i = settings().upscale.frame_generation_smooth;
    return wanted() && i;
}

bool paused() {
    const State& s = st();
    return s.mem_held || (s.rend && s.rend->extras_paused());
}

bool scene_skipped() {
    if (!wanted()) return true;
    st().scene_seen = true;
    return paused();
}

bool needs_capture() { return wanted() && !paused() && !st().sets[st().cur].have_capture && writable(st().sets[st().cur]); }

void capture(gfx::Device& dev, VkCommandBuffer cb, VkImage image, VkFormat format, VkExtent3D extent) {
    State& s = st();
    Set& set = s.sets[s.cur];
    const uint32_t q = kRing * 4 + s.cur * 4;
    uint64_t t[4];
    if (ts_read(dev, q, 4, t) && t[1] > t[0] && t[3] > t[2]) {
        const double a = ts_ms(dev, t[0], t[1]), b = ts_ms(dev, t[2], t[3]);
        s.ts_ms[3] += a;
        s.ts_ms[4] += b;
        s.ts_min[3] = std::min(s.ts_min[3], a);
        s.ts_min[4] = std::min(s.ts_min[4], b);
        ++s.ts_nc;
    }
    if (s.ts) vkCmdResetQueryPool(cb, s.ts, q, 4);
    set.ts_armed = s.ts != VK_NULL_HANDLE;
    ts_write(cb, q);
    set.have_capture = copy_picture(dev, cb, image, format, extent, set.scene, set.scene_ready, "framegen scene");
    ts_write(cb, q + 1);
}

void scene(gfx::Device& dev, VkCommandBuffer cb, VkImageView depth, VkImageLayout depth_layout, VkExtent2D render, const float reproj[16],
           const float jitter[2], const float zmap[2], bool reversed, bool reset) {
    if (scene_skipped() || !init_gpu(dev) || !depth || !render.width || !render.height) return;
    State& s = st();
    Set& set = s.sets[s.cur];
    set.have_scene = false;
    if (reset || !writable(set)) return;
    const bool smooth = interpolated();
    constexpr VkImageUsageFlags ku = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!ensure(dev, set.key, set.key_ready, VK_FORMAT_R32_UINT, render, ku, "framegen key") ||
        !ensure(dev, set.dep, set.dep_ready, VK_FORMAT_R32_SFLOAT, render, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, "framegen nearness"))
        return;
    make_general(cb, set.key, set.key_ready);
    make_general(cb, set.dep, set.dep_ready);
    // Smooth: the background keys and key_prev, cleared every frame (also when no backward splat can run: the resolve then finds no landing)
    if (smooth) {
        if (!ensure(dev, set.key2, set.key2_ready, VK_FORMAT_R32_UINT, render, ku, "framegen background key") ||
            !ensure(dev, set.keyp, set.keyp_ready, VK_FORMAT_R32_UINT, render, ku, "framegen previous key"))
            return;
        make_general(cb, set.key2, set.key2_ready);
        make_general(cb, set.keyp, set.keyp_ready);
    }
    set.render = render;
    SplatPush pc = {};
    std::copy(reproj, reproj + 16, pc.reproj);
    pc.jitter[0] = pc.unj[0] = set.jitter[0] = jitter[0];
    pc.jitter[1] = pc.unj[1] = set.jitter[1] = jitter[1];
    pc.size[0] = static_cast<float>(render.width);
    pc.size[1] = static_cast<float>(render.height);
    pc.zmap[0] = zmap[0];
    pc.zmap[1] = zmap[1];
    // Smooth: this frame moved half a frame back, and what it does not show (uncovered behind an edge, behind the still character) taken
    // from the previous frame moved half a frame on. Fast: half a frame ahead, less when the camera motion just changed
    set.t = smooth ? -0.5f : damp_fast(reproj, zmap, 0.5f);
    pc.t = set.t;
    pc.reversed = reversed ? 1.0f : 0.0f;
    // Smooth: the previous real frame's pixels (its nearness, written by its own splat in an earlier command buffer on this queue and
    // followed by a barrier; rewritten only kSets frames later) moved halfway to this frame. reproj maps this frame's jittered NDC to the
    // previous frame's unjittered clip space; its inverse maps the previous frame's unjittered clip space to this frame's jittered NDC, so
    // the previous pixel is unjittered first (its own jitter) and the result after (this frame's): previous jittered NDC -> this frame's
    // unjittered clip, the shader's dn then being previous minus current (minus the motion), hence t mirrored. The previous set's splat ran
    // only if prev_ok (it had a scene and was no cut); zmap and reversed are the projection's, the same for both frames.
    const Set& before = s.sets[(s.cur + kSets - 1) % kSets];
    SplatPush bp = pc;
    bool can_back = false;
    if (smooth && s.prev_ok && before.dep && before.dep.extent.width == render.width && before.dep.extent.height == render.height) {
        M4 r, ir;
        for (int i = 0; i < 16; ++i) r.m[i] = reproj[i];
        can_back = inverse(r, ir);
        if (can_back) {
            auto unjitter = [](const float j[2]) {
                M4 t;
                for (int i = 0; i < 4; ++i) t.at(i, i) = 1.0;
                t.at(0, 3) = -j[0];   // x - j * w: after the divide, x / w - j
                t.at(1, 3) = -j[1];
                return t;
            };
            to_float(mul(unjitter(jitter), mul(ir, unjitter(before.jitter))), bp.reproj);
            // the previous texel unjittered by its own jitter lands at its unjittered place, so the key points at the unjittered previous picture
            bp.unj[0] = before.jitter[0];
            bp.unj[1] = before.jitter[1];
            bp.t = 1.0f + set.t;   // the previous frame moves forward to the generated instant: 0.5 = -t at the midpoint
            bp.back = 1.0f;
        }
    }
    if (smooth) ++(can_back ? s.back_run : s.back_none);
    const uint32_t slot = s.next_splat;
    s.next_splat = (s.next_splat + 1) % kRing;
    record_splat(dev, cb, pc, can_back ? &bp : nullptr, depth, depth_layout, set, can_back ? before.dep.view : VK_NULL_HANDLE, s.splat_sets[slot],
                 s.back_sets[slot]);
    set.have_scene = true;
}

void picture(gfx::Device& dev, VkCommandBuffer cb, VkImage image, VkFormat format, VkExtent3D extent) {
    if (!wanted()) return;
    State& s = st();
    Set& set = s.sets[s.cur];
    const uint32_t q = kRing * 4 + s.cur * 4;
    if (!writable(set)) {
        ++s.still_read;
        set.have_picture = set.ts_armed = false;
        return;
    }
    if (set.ts_armed) ts_write(cb, q + 2);
    set.have_picture = copy_picture(dev, cb, image, format, extent, set.final, set.final_ready, "framegen picture");
    if (set.ts_armed) ts_write(cb, q + 3);
    set.ts_armed = false;
}

void generate(gfx::Device& dev, gfx::Renderer& rend, const OutputParams& prm, bool again) {
    if (!wanted()) return;
    State& s = st();
    s.rend = &rend;
    Set& set = s.sets[s.cur];
    // the still-pixel test reads the previous set's HUD-less picture: valid when that frame had one and it matches this one
    Set& before = s.sets[(s.cur + kSets - 1) % kSets];
    const bool prev = s.prev_ok && same_size(before.scene, set.scene);
    struct Next {   // whatever happens, the next frame writes the next set
        State& s;
        Set& set;
        ~Next() {
            s.prev_ok = set.have_capture && set.have_scene;   // a cut (no splat: reset) leaves no previous frame to compare with
            set.have_scene = set.have_capture = set.have_picture = false;
            s.scene_seen = false;
            s.cur = (s.cur + 1) % kSets;
            log_maybe();
        }
    } next{s, set};
    ++s.total;
    memory_poll();
    if (s.mem_held) { ++s.paused; return; }   // a warning now: from the next frame on, paused_frame frees the images
    if (again) { ++s.repeats; return; }
    // the HUD-less copy must match the picture (a copy from another target of another size is no use)
    const bool hud = set.have_capture && same_size(set.scene, set.final);
    if (!set.have_scene || !set.have_picture || !s.ok) { ++s.no_scene; return; }
    // everything that can fail comes before begin_extra: a begun generated frame is always presented
    const VkExtent2D pe{set.final.extent.width, set.final.extent.height};
    bool gen_ready = false;
    constexpr VkImageUsageFlags su = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    if (!ensure(dev, s.gen, gen_ready, set.final.format, pe, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, "framegen picture out") ||
        !ensure(dev, s.still, s.still_ready, VK_FORMAT_R8G8B8A8_UNORM, set.render, su, "framegen still mask"))
        return;
    if (interpolated()) {
        const VkExtent2D le{(set.render.width + 3) / 4, (set.render.height + 3) / 4}, fe{(set.render.width + 7) / 8, (set.render.height + 7) / 8};
        if (!ensure(dev, s.rf_lum_img, s.rf_lum_ready, VK_FORMAT_R16G16B16A16_SFLOAT, le, su, "framegen residual luma") ||
            !ensure(dev, s.rf_raw, s.rf_raw_ready, VK_FORMAT_R16G16B16A16_SFLOAT, fe, su, "framegen residual motion"))
            return;
    }
    // either target format: the direct draw is decided after begin_extra
    if (!resolve_pipeline(dev, set.final.format) || !resolve_pipeline(dev, rend.format())) return;
    gfx::FrameInfo x;
    if (!rend.begin_extra(&x)) { ++s.no_image; return; }
    // the output pass would only encode (no picture controls or matrix, same size, no flip, no crop, no upscale, a UNORM target): the
    // resolve then draws straight into the swapchain image with that encode, and the output pass is skipped (a full-screen pass less per
    // generated frame: 0.7-1.9 ms on Adreno 750 / Mali-G710 at the screen size)
    const bool srgb = x.format == VK_FORMAT_R8G8B8A8_SRGB || x.format == VK_FORMAT_B8G8R8A8_SRGB || x.format == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
    const int mode = prm.out == OutputKind::Hdr10 ? 2 : prm.out == OutputKind::ScRgb ? 3 : prm.src_linear ? 1 : 0;
    const bool direct = !prm.picture && !prm.color_matrix && !prm.flip_y && !srgb &&
                        (prm.crop[2] <= 0 || (prm.crop[0] == 0 && prm.crop[1] == 0 && prm.crop[2] >= static_cast<int32_t>(pe.width) &&
                                              prm.crop[3] >= static_cast<int32_t>(pe.height))) &&
                        x.extent.width == pe.width && x.extent.height == pe.height;
    const bool drawn_direct = direct && x.format == rend.format();
    VkCommandBuffer cb = x.cmd;
    make_general(cb, s.still, s.still_ready);
    if (interpolated()) {
        make_general(cb, s.rf_lum_img, s.rf_lum_ready);
        make_general(cb, s.rf_raw, s.rf_raw_ready);
    }
    const uint32_t slot = s.next_res, tq = slot * 4;
    s.next_res = (s.next_res + 1) % kRing;
    {
        uint64_t t[4];
        if (ts_read(dev, tq, 4, t) && t[3] > t[0]) {
            for (int i = 0; i < 3; ++i) {
                const double d = ts_ms(dev, t[i], t[i + 1]);
                s.ts_ms[i] += d;
                if (d > 0.0) s.ts_min[i] = std::min(s.ts_min[i], d);   // 0: the pass did not run (no mask without a previous frame, direct draw)
            }
            ++s.ts_n;
        }
        if (s.ts) vkCmdResetQueryPool(cb, s.ts, tq, 4);
        ts_write(cb, tq);
    }
    stats_take(dev, cb, s.stats[slot]);
    const bool use_prev = prev && hud;
    s.with_prev += use_prev ? 1 : 0;
    // what this generated frame reads (record_generation reads before only with use_prev): not written again before it is done
    set.read_by = x.frame_number + 1;   // its gen timeline value (Renderer::begin_extra: the real frame's value)
    s.last_gen = set.read_by;
    if (use_prev) before.read_by = set.read_by;
    Generation g = {};
    g.set = &set;
    g.before = &before;
    g.hud = hud;
    g.use_prev = use_prev;
    g.prev_dep = use_prev && before.dep && before.dep.extent.width == set.dep.extent.width && before.dep.extent.height == set.dep.extent.height;
    g.pe = pe;
    g.gen_img = drawn_direct ? VK_NULL_HANDLE : s.gen.image;
    g.out = drawn_direct ? x.view : s.gen.view;
    g.fmt = drawn_direct ? rend.format() : set.final.format;
    g.enc[0] = drawn_direct ? static_cast<float>(mode) : -1.0f;
    g.enc[1] = prm.paper_white_nits;
    g.enc[2] = prm.peak_nits;
    g.ds = s.res_sets[slot];
    g.dm = s.mask_sets[slot];
    g.dr = s.rf_sets[slot];
    g.stats = s.stats[slot].buffer;
    g.tq = tq;
    record_generation(dev, cb, g);
    if (!drawn_direct) {
        barrier(cb, s.gen.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        OutputParams p = prm;
        p.src = s.gen.view;
        p.src_extent = pe;
        s.op.record(cb, x.view, x.format, x.extent, p);
    }
    ts_write(cb, tq + 3);
    ++s.generated;
    if (s.tell_made) {
        s.tell_made = false;
        NXLOG_I(kTag, "images made again after the pause: %llu MB in use (the sets fill up over the next real frames)",
                static_cast<unsigned long long>(image_bytes(dev) >> 20));
    }
    if (!s.told_first) {
        s.told_first = true;
        NXLOG_I(kTag, "output pass on generated pictures: out %d, linear %d, picture %d, matrix %d, flip %d, crop %d,%d %dx%d, target format %d (renderer %d)",
                static_cast<int>(prm.out), prm.src_linear, prm.picture, prm.color_matrix, prm.flip_y, prm.crop[0], prm.crop[1], prm.crop[2], prm.crop[3],
                static_cast<int>(x.format), static_cast<int>(rend.format()));
        NXLOG_I(kTag, "first generated picture: %ux%u (format %d) from render %ux%u, HUD-less copy %s, on a %ux%u screen (format %d, %s), %s", pe.width, pe.height,
                static_cast<int>(set.final.format), set.render.width, set.render.height, hud ? "yes" : "no (the whole picture moves)", x.extent.width,
                x.extent.height, static_cast<int>(x.format), drawn_direct ? "drawn straight into it" : "through the output pass",
                interpolated() ? "Smooth (halfway between the last two real frames, shown before the newer one)" : "Fast (the newest real frame moved ahead)");
    }
}

void paused_frame(gfx::Device& dev, gfx::Renderer& rend, uint64_t value, bool again) {
    State& s = st();
    s.rend = &rend;
    if (s.scene_seen && !again) rend.note_paused_frame();   // the frames begin_extra would have judged
    // nothing of this frame was recorded (needs_capture, scene and the present skip it): the first frame after the pause has no previous
    // one (no still-pixel test, no backward splat, no Fast damping from a motion seen before the pause)
    s.prev_ok = s.cam_prev_ok = s.scene_seen = false;
    ++s.total;
    ++s.paused;
    memory_poll();
    // Paused, the images are freed: 324 MB (Fast) to 357 MB (Smooth) at a 2160x1856 screen, that a phone short of memory needs back
    // (Android's low-memory killer closed the game in the foreground with frame generation paused and all of it still held). Freed once the
    // GPU is done with them, polled here every paused frame and never waited for: the real frames up to the first one of this run of
    // paused frames (it may have recorded a splat or copy before the pause began mid-frame; the game's batches before a frame's submit
    // are on the same queue, so its timeline value covers them) and the newest generated frame. The first generated frame after the pause
    // makes them again (ensure) and starts with no previous frame (prev_ok above).
    if (value != s.last_paused + 1) {   // a new run (a frame that was not paused in between)
        s.pause_from = value;
        s.released = false;
    }
    s.last_paused = value;
    if (!s.released && rend.frame_done(s.pause_from) && rend.extra_done(s.last_gen)) {
        s.released = true;
        if (const VkDeviceSize b = free_images(dev)) {
            s.tell_made = true;
            NXLOG_I(kTag, "paused: images freed (%llu MB), made again when frame generation steps back up", static_cast<unsigned long long>(b >> 20));
        }
    }
    rend.release_extras();   // the pacer's pictures, each once its generated frame is done
    log_maybe();
}

void shutdown(gfx::Device& dev) {
    State& s = st();
    if (!s.tried) return;
    dev.wait_idle();
    destroy_gpu(dev);
    const int w = s.wanted;
    s.~State();
    new (&s) State();
    s.wanted = w;
}
}  // namespace nxrt::extras::framegen
