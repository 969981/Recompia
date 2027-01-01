// SPDX-License-Identifier: GPL-3.0-or-later
// Frame generation's display timing feedback (frame_pacer.h): what the compositor showed when (VK_GOOGLE_display_timing past presentation
// timings), the asked-time offset and the pacer's 10 s log lines.
#include "frame_pacer.h"

#include <algorithm>

#include "nxrt/frame_limiter.h"
#include "nxrt/log.h"
#include "nxrt/vsync_timeline.h"

namespace nxrt::gfx {
namespace {
constexpr const char* kTag = "gfx";
}  // namespace

#if defined(__ANDROID__) || defined(__linux__)
// past presentation timings (under queue_mutex: the swapchain is externally synchronized): what was shown when
void FramePacer::poll_timing(VkDevice d, VkSwapchainKHR sc) {
    VkRefreshCycleDurationGOOGLE rc = {};
    refresh_ms_ = vkGetRefreshCycleDurationGOOGLE(d, sc, &rc) == VK_SUCCESS && rc.refreshDuration ? static_cast<double>(rc.refreshDuration) * 1e-6 : 16.7;
    VkPastPresentationTimingGOOGLE past[16];
    uint32_t np = 16;
    if (vkGetPastPresentationTimingGOOGLE(d, sc, &np, past) < VK_SUCCESS) return;
    for (uint32_t i = 0; i < np; ++i) {
        const VkPastPresentationTimingGOOGLE& p = past[i];
        if (p.presentID & 0x80000000u) {
            gen_shown_at_[p.presentID & 63] = p.actualPresentTime;
            // a present the compositor replaced before it was shown never gets a timing record: gaps in the ids count drops
            if (const uint32_t gid = p.presentID & 0x7fffffffu; gid > last_gen_seen_) {
                if (last_gen_seen_ && gid - last_gen_seen_ < 64) gen_missed_ += gid - last_gen_seen_ - 1;
                last_gen_seen_ = gid;
            }
            // Fast: the generated frame after its real one (the same value)
            if (const uint64_t rs = real_shown_at_[p.presentID & 63]; !interp_ && rs && p.actualPresentTime > rs) {
                dt_gr_sum_ += static_cast<double>(p.actualPresentTime - rs) * 1e-6;
                ++dt_n_;
            }
            // queue depth (log only): each timing record comes once, so nothing is counted twice; slots are rewritten at every present
            if (const uint64_t q = gen_queued_at_[p.presentID & 63]; q && p.actualPresentTime > q && p.actualPresentTime - q < 1000000000ull) {
                const double c2d = static_cast<double>(p.actualPresentTime - q) * 1e-6;
                gen_c2d_sum_ += c2d;
                gen_c2d_max_ = std::max(gen_c2d_max_, c2d);
                ++gen_c2d_n_;
            }
            if (uint64_t& pl = gen_plan_at_[p.presentID & 63]; pl) {
                const double vs = (static_cast<double>(p.actualPresentTime) - static_cast<double>(pl)) * 1e-6;
                if (vs > -1000.0 && vs < 1000.0) {
                    gen_vs_sum_ += vs;
                    gen_vs_max_ = gen_vs_n_ ? std::max(gen_vs_max_, vs) : vs;
                    ++gen_vs_n_;
                }
                pl = 0;
            }
            // how long from the present call to the display: measured, not steered (a delay steered by lateness ran to 50 ms: shows
            // land about a refresh after any time asked, Adreno 750)
            // only frames sent without an asked time: a held one shows when asked, and feeding that back raised the next asked time
            // until the input lag was 97-110 ms; timed without the vsync grid, every 16th generated frame goes untimed to measure
            if (const uint64_t q = gen_queued_at_[p.presentID & 63]; q && !(gen_held_ & (1ull << (p.presentID & 63))) && p.actualPresentTime > q &&
                p.actualPresentTime - q < 100000000ull) {
                const double lag = static_cast<double>(p.actualPresentTime - q) * 1e-6;
                show_lag_ = show_lag_ * 0.9 + lag * 0.1;
                lag_hi_ = std::max(lag, lag_hi_ * 0.98 + show_lag_ * 0.02);
                gen_late_sum_ += lag;
                ++gen_late_n_;
                gen_queued_at_[p.presentID & 63] = 0;
            }
            continue;
        }
        if (p.presentID >= last_real_id_) {
            if (last_real_id_ && p.presentID > last_real_id_ && p.presentID - last_real_id_ < 64) real_missed_ += static_cast<uint32_t>(p.presentID - last_real_id_ - 1);
            last_real_id_ = p.presentID;
            last_real_at_ = p.actualPresentTime;
        }
        const uint64_t g = gen_shown_at_[p.presentID & 63];
        if (interp_ && g && p.actualPresentTime > g) {   // Smooth: the real frame after its generated one
            dt_gr_sum_ += static_cast<double>(p.actualPresentTime - g) * 1e-6;
            ++dt_n_;
            if (p.desiredPresentTime) {
                const double late = (static_cast<double>(p.actualPresentTime) - static_cast<double>(p.desiredPresentTime)) * 1e-6;
                dt_late_sum_ += late;
                real_late_max_ = dt_ln_ ? std::max(real_late_max_, late) : late;
                ++dt_ln_;
            }
        }
        real_shown_at_[p.presentID & 63] = p.actualPresentTime;
    }
}
#endif

uint64_t FramePacer::aim_early() const {
    // asked times go half a refresh before the planned vsync: the compositor holds a timed buffer while its time is at or after the
    // refresh's expected present time, so asking for the refresh itself slipped to the next one on a little jitter (AOSP SurfaceFlinger
    // latch rule; Swappy aims period / 2 early). No vsync grid (older Android, no timeline for 100 ms): the estimate, no offset
    if (vsync::Timeline vt; vsync::latest(&vt)) return static_cast<uint64_t>(vt.period / 2);
    return 0;
}

// pacer thread, after each item: the 10 s lines
void FramePacer::log_maybe() {
    const uint64_t now = FrameLimiter::now_ns();
    if (!log_at_) log_at_ = now;
    if (now - log_at_ >= 10ull * 1000 * 1000 * 1000) {
        const uint64_t w = waits_.exchange(0), wns = wait_ns_.exchange(0), mf = miss_fence_.exchange(0), mp = miss_pic_.exchange(0);
        NXLOG_I(kTag, "frame generation: %llu presented in %.0f s, %llu after the next real frame was done; real frames every %.1f ms, shown %.1f ms after "
                "a real frame's end, submit to done %.2f ms, %.2f ms waited for a swapchain image, present call %.2f ms (queue lock held); %llu real presents waited for one (%.2f ms mean); "
                "dropped: next real frame already done %llu, no swapchain image %llu (last result %d); none begun: slot busy %llu, no image of its own %llu; shown (display timing): the second of a pair %.1f ms after the first (%llu), real %.1f ms after its planned time (%llu), generated shown %.1f ms after its present call (smoothed %.1f), refresh %.2f ms",
                static_cast<unsigned long long>(n_), static_cast<double>(now - log_at_) * 1e-9, static_cast<unsigned long long>(late_), iv_,
                n_ ? ofs_sum_ / static_cast<double>(n_) : 0.0, n_ ? lead_sum_ / static_cast<double>(n_) : 0.0, n_ ? acq_sum_ / static_cast<double>(n_) : 0.0,
                n_ ? pres_sum_ / static_cast<double>(n_) : 0.0, static_cast<unsigned long long>(w),
                w ? static_cast<double>(wns) * 1e-6 / static_cast<double>(w) : 0.0, static_cast<unsigned long long>(stale_),
                static_cast<unsigned long long>(miss_acquire_), miss_result_,
                static_cast<unsigned long long>(mf), static_cast<unsigned long long>(mp),
                dt_n_ ? dt_gr_sum_ / static_cast<double>(dt_n_) : 0.0, static_cast<unsigned long long>(dt_n_), dt_ln_ ? dt_late_sum_ / static_cast<double>(dt_ln_) : 0.0,
                static_cast<unsigned long long>(dt_ln_), gen_late_n_ ? gen_late_sum_ / static_cast<double>(gen_late_n_) : 0.0, show_lag_, refresh_ms_);
        NXLOG_I(kTag, "shown (display timing): generated frame's call-to-display recent high %.1f ms; display refresh %.2f ms (%.1f Hz); vsync grid: %llu "
                "presents asked on the Choreographer timeline", lag_hi_, refresh_ms_, refresh_ms_ > 0.0 ? 1000.0 / refresh_ms_ : 0.0,
                static_cast<unsigned long long>(grid_n_));
        grid_n_ = 0;
        NXLOG_I(kTag, "shown (display timing): dropped by the compositor before display: %u real, %u generated (last 10 s)", real_missed_, gen_missed_);
        // queue depth: a long call to display with the display on plan = frames held by their asked times (a pacer-made queue); display
        // after plan = the GPU or the compositor late. Real frames: display minus their asked time (planned vsync less aim_early)
        NXLOG_I(kTag, "shown (display timing): queue depth: generated frames %.1f ms from present call to display (max %.1f, %llu), %.1f ms after their "
                "planned vsync (max %.1f, %llu timed); real frames %.1f ms after their asked time (max %.1f, %llu); aim early %.1f ms",
                gen_c2d_n_ ? gen_c2d_sum_ / static_cast<double>(gen_c2d_n_) : 0.0, gen_c2d_max_, static_cast<unsigned long long>(gen_c2d_n_),
                gen_vs_n_ ? gen_vs_sum_ / static_cast<double>(gen_vs_n_) : 0.0, gen_vs_max_, static_cast<unsigned long long>(gen_vs_n_),
                dt_ln_ ? dt_late_sum_ / static_cast<double>(dt_ln_) : 0.0, real_late_max_, static_cast<unsigned long long>(dt_ln_),
                static_cast<double>(aim_early()) * 1e-6);
        gen_c2d_sum_ = gen_c2d_max_ = gen_vs_sum_ = gen_vs_max_ = real_late_max_ = 0;
        gen_c2d_n_ = gen_vs_n_ = 0;
        real_missed_ = gen_missed_ = 0;
        gen_late_sum_ = 0;
        gen_late_n_ = 0;
        dt_gr_sum_ = dt_late_sum_ = 0;
        dt_n_ = dt_ln_ = 0;
        n_ = late_ = miss_acquire_ = stale_ = 0;
        acq_sum_ = pres_sum_ = 0;
        lead_sum_ = ofs_sum_ = 0;
        log_at_ = now;
    }
}

}  // namespace nxrt::gfx
