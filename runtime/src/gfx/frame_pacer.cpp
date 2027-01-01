// SPDX-License-Identifier: GPL-3.0-or-later
// Shows our generated frames between the real ones: see frame_pacer.h.
#include "frame_pacer.h"

#include <algorithm>
#include <ctime>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>

#include "nxrt/frame_limiter.h"
#include "nxrt/ftrace.h"
#include "nxrt/log.h"
#include "nxrt/vsync_timeline.h"
#include "vk_barrier.h"
#include "vk_gauges.h"

namespace nxrt::gfx {
namespace {
constexpr const char* kTag = "gfx";
std::atomic<uint64_t> g_shown{0};
}  // namespace

uint64_t generated_shown_total() { return g_shown.load(std::memory_order_relaxed); }

bool FramePacer::start(Device& dev, std::function<Shown(uint32_t)> image_of, bool interpolate) {
    interp_ = interpolate;
    dev_ = &dev;
    image_of_ = std::move(image_of);
    VkDevice d = dev.device();
    for (uint32_t i = 0; i < kSlots; ++i) {
        Slot x;
        VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pi.queueFamilyIndex = dev.queue_family();
        if (vkCreateCommandPool(d, &pi, nullptr, &x.pool) != VK_SUCCESS) return false;
        vk_gauge_command_pools().add(1);
        slots_.push_back(x);   // from here on stop() frees what was made
        Slot& s = slots_.back();
        VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = s.pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 2;
        VkCommandBuffer cbs[2];
        if (vkAllocateCommandBuffers(d, &ai, cbs) != VK_SUCCESS) return false;
        s.cmd = cbs[0];
        s.copy = cbs[1];
        vk_gauge_command_buffers().add(2);
        VkFenceCreateInfo fi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if (vkCreateFence(d, &fi, nullptr, &s.fence) != VK_SUCCESS) return false;
        vk_gauge_fences().add(1);
        VkSemaphoreCreateInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if (vkCreateSemaphore(d, &si, nullptr, &s.acquire) != VK_SUCCESS) return false;
        vk_gauge_semaphores().add(1);
    }
    // early_timeline: on Snapdragon 8 Gen 3 / Adreno 750 (cool) real + generated submit to done 21-23.5 ms against 21-29.6 waiting for the
    // real frame's end, input lag median 31 against 33 ms
    for (VkSemaphore* t : {&real_tl_, &gen_tl_, &early_tl_}) {
        VkSemaphoreTypeCreateInfo tci = {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
        tci.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
        VkSemaphoreCreateInfo ci = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, &tci};
        if (vkCreateSemaphore(d, &ci, nullptr, t) != VK_SUCCESS) {
            *t = VK_NULL_HANDLE;
            return false;
        }
        vk_gauge_semaphores().add(1);
    }
    vsync::start();
    th_ = std::thread([this] { loop(); });
    NXLOG_I(kTag, "frame generation: pacer started (%s), generated frames on %s; they wait for the real frame's picture copy, not its output pass and "
            "overlay", interp_ ? "Smooth" : "Fast", dev.frame_queue() ? "their own queue" : "the main queue (no second queue)");
    return true;
}

void FramePacer::stop() {
    if (th_.joinable()) {
        {
            std::lock_guard<std::mutex> lk(mu_);
            stop_ = true;
        }
        cv_.notify_all();
        th_.join();
    }
    if (!dev_) return;
    VkDevice d = dev_->device();
    for (Slot& x : slots_) {
        if (x.acquire) { vkDestroySemaphore(d, x.acquire, nullptr); vk_gauge_semaphores().sub(1); }
        if (x.fence) { vkDestroyFence(d, x.fence, nullptr); vk_gauge_fences().sub(1); }
        if (x.pool) { vkDestroyCommandPool(d, x.pool, nullptr); vk_gauge_command_pools().sub(1); if (x.cmd) vk_gauge_command_buffers().sub(2); }
        if (x.pic) dev_->destroy_image(x.pic);
    }
    slots_.clear();
    for (VkSemaphore* t : {&real_tl_, &gen_tl_, &early_tl_})
        if (*t) { vkDestroySemaphore(d, *t, nullptr); vk_gauge_semaphores().sub(1); *t = VK_NULL_HANDLE; }
    dev_ = nullptr;
}

bool FramePacer::begin(VkFormat format, VkExtent2D extent, Begun* out) {
    if (!running() || !copy_ok_) return false;
    if (!guard_lets()) return false;
    Slot& x = slots_[next_];
    VkDevice d = dev_->device();
    if (vkGetFenceStatus(d, x.fence) != VK_SUCCESS) {   // its last generated frame is still on the GPU
        ++miss_fence_;
        return false;
    }
    if (!x.pic || x.pic.format != format || x.pic.extent.width != extent.width || x.pic.extent.height != extent.height) {
        if (x.pic) dev_->destroy_image(x.pic);   // its last frame is done (the fence above)
        ImageDesc id;
        id.format = format;
        id.width = extent.width;
        id.height = extent.height;
        id.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        id.name = "generated frame";
        id.dedicated = true;   // freed while paused: its own memory goes back to the system
        if (dev_->create_image(id, &x.pic) != VK_SUCCESS) {
            x.pic = {};
            ++miss_pic_;
            return false;
        }
        if (pics_freed_) {
            pics_freed_ = false;
            NXLOG_I(kTag, "frame generation: generated frame pictures made again after the pause (%llu MB each, one per slot as it is used)",
                    static_cast<unsigned long long>(dev_->memory_size(x.pic) >> 20));
        }
    }
    vkResetFences(d, 1, &x.fence);
    x.submitted = false;
    vkResetCommandPool(d, x.pool, 0);
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(x.cmd, &bi);
    static constexpr ImageState kFresh = {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0};   // the fence ordered its last use
    barrier(x.cmd, x.pic.image, kFresh, kColorAtt);
    *out = Begun{next_, x.cmd, x.pic.image, x.pic.view};
    next_ = (next_ + 1) % kSlots;
    return true;
}

bool FramePacer::gen_done(uint64_t value) const {
    uint64_t cur = 0;
    return !gen_tl_ || (vkGetSemaphoreCounterValue(dev_->device(), gen_tl_, &cur) == VK_SUCCESS && cur >= value);
}

bool FramePacer::real_done(uint64_t value) const {
    uint64_t cur = 0;
    return !real_tl_ || (vkGetSemaphoreCounterValue(dev_->device(), real_tl_, &cur) == VK_SUCCESS && cur >= value);
}

void FramePacer::release_pictures() {
    if (!running()) return;
    VkDeviceSize bytes = 0;
    uint32_t n = 0;
    for (Slot& x : slots_) {
        // fence signalled: the slot's last generated frame is done and not queued (begin resets it, its submit signals it); the pacer
        // thread touches pic only for a queued item, before that submit
        if (!x.pic || vkGetFenceStatus(dev_->device(), x.fence) != VK_SUCCESS) continue;
        bytes += dev_->memory_size(x.pic);
        ++n;
        dev_->destroy_image(x.pic);
    }
    if (!n) return;
    pics_freed_ = true;
    NXLOG_I(kTag, "frame generation paused: %u generated frame pictures freed (%llu MB); the swapchain keeps its extra images", n,
            static_cast<unsigned long long>(bytes >> 20));
}

void FramePacer::finish(const Begun& b) {
    barrier(b.cmd, b.image, kColorAtt, kTransferSrc);   // the pacer copies it into a swapchain image
    vkEndCommandBuffer(b.cmd);
}

void FramePacer::push(uint32_t slot, VkSwapchainKHR sc, uint64_t value, bool presented) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        q_.push_back(Item{slot, sc, value, presented});   // its real frame did not go out: neither does it, but its commands run
    }
    cv_.notify_all();
}

void FramePacer::abandon(uint32_t slot, uint64_t value) {
    Slot& x = slots_[slot];
    const bool own = dev_->frame_queue() != VK_NULL_HANDLE;
    VkSubmitInfo2 si = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2};   // nothing but the fence
    VkResult r;
    {
        std::lock_guard<std::mutex> lk(own ? dev_->frame_queue_mutex() : dev_->queue_mutex());
        r = vkQueueSubmit2(own ? dev_->frame_queue() : dev_->queue(), 1, &si, x.fence);
    }
    x.submitted = r == VK_SUCCESS;
    NXLOG_W(kTag, "frame generation: the real frame's submit failed: its generated frame dropped (value %llu, fence submit %d)",
            static_cast<unsigned long long>(value), static_cast<int>(r));
    {
        std::lock_guard<std::mutex> lk(mu_);
        done_.store(std::max(done_.load(), value));
    }
    cv_.notify_all();
}

void FramePacer::wait(uint64_t v) {
    if (!v || done_.load() >= v) return;
    const uint64_t t0 = FrameLimiter::now_ns();
    {
        NXFT("present.framegen_wait");
        std::unique_lock<std::mutex> lk(mu_);
        if (!cv_.wait_for(lk, std::chrono::milliseconds(150), [&] { return done_.load() >= v || stop_; }))
            NXLOG_W(kTag, "frame generation: a real present waited 150 ms for the generated frame before it (value %llu, done %llu)",
                    static_cast<unsigned long long>(v), static_cast<unsigned long long>(done_.load()));
    }
    // (interpolated: the real present queues right behind the generated one, the display's FIFO shows them a refresh apart; sleeping half a
    // frame here held the render thread: 20 -> 13 real fps, Tensor G2 / Mali-G710 cap 20)
    waits_.fetch_add(1);
    wait_ns_.fetch_add(FrameLimiter::now_ns() - t0);
}

void FramePacer::drain() {
    if (!running()) return;
    // one item takes at most ~0.25 s (real frame end) + half a frame + the acquire (until the next real frame) + 0.1 s: 3 s covers a queue
    std::unique_lock<std::mutex> lk(mu_);
    if (!cv_.wait_for(lk, std::chrono::seconds(3), [&] { return q_.empty() && !busy_; }))
        NXLOG_W(kTag, "frame generation: the pacer did not finish its %zu queued frames in 3 s (swapchain retired anyway)", q_.size());
}

void FramePacer::drain_gpu() {
    if (!running()) return;
    drain();
    for (Slot& x : slots_)   // a slot begun this frame and not yet pushed is unsignalled: skipped (its commands are recorded after this)
        if (x.submitted && vkGetFenceStatus(dev_->device(), x.fence) == VK_NOT_READY) vkWaitForFences(dev_->device(), 1, &x.fence, VK_TRUE, 1000000000ull);
}

void FramePacer::loop() {
    log_set_thread_name("framegen-pace");
    for (;;) {
        Item it;
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait(lk, [&] { return stop_ || !q_.empty(); });
            if (q_.empty()) return;
            it = q_.front();
            q_.pop_front();
            busy_ = true;
        }
        run(it);
        {
            std::lock_guard<std::mutex> lk(mu_);
            busy_ = false;
            done_.store(std::max(done_.load(), it.value));
        }
        cv_.notify_all();
    }
}

void FramePacer::run(const Item& it) {
    VkDevice d = dev_->device();
    VkSemaphoreWaitInfo wi = {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    wi.semaphoreCount = 1;
    wi.pSemaphores = &real_tl_;
    wi.pValues = &it.value;
    // the real frame's end on the GPU. Interpolated: not waited for here: the copy's submit waits for it on the GPU (waits[0]) and the
    // presents keep their queue order, so the real present right behind this one no longer holds the render thread for its own frame's
    // GPU time (GPU-bound, Tensor G2 / Mali-G710 cap 30 res 35: real presents waited 50 ms, 16.6 real fps vs 18.3 extrapolated)
    if (!interp_) vkWaitSemaphores(d, &wi, 250ull * 1000 * 1000);
    const uint64_t end = FrameLimiter::now_ns();
    if (last_end_ && end > last_end_ && it.value > last_value_) {   // per real frame: items are further apart at the guard's half step
        const double d = static_cast<double>(end - last_end_) * 1e-6 / static_cast<double>(it.value - last_value_);
        if (d > 4.0 && d < 250.0) iv_ = iv_ > 0 ? iv_ * 0.9 + d * 0.1 : d;
    }
    last_end_ = end;
    last_value_ = it.value;
    // halfway to the next real frame's expected end, less the time this one takes on the GPU
    // (interpolated: at once, the real frame waits behind it)
    const double ofs = interp_ ? 0.0 : std::max(0.0, iv_ * 0.5 - lead_);
    uint64_t now_v = 0;
    vkGetSemaphoreCounterValue(d, real_tl_, &now_v);
    if (now_v <= it.value) {
        const uint64_t at = end + static_cast<uint64_t>(ofs * 1e6), t = FrameLimiter::now_ns();
        if (at > t) {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait_for(lk, std::chrono::nanoseconds(at - t), [&] { return stop_; });
        }
    }
    const Slot& xs = slots_[it.slot];
    // a swapchain image, waited for until the next real frame's expected end at most (none: the picture is dropped, its commands
    // still run so the slot's fence is signalled)
    // the next real frame already done on the GPU: this one would only hold its present back (uncapped and GPU-bound), not shown
    vkGetSemaphoreCounterValue(d, real_tl_, &now_v);
    bool stale = now_v > it.value || !it.show;   // (not shown: its real frame did not go out)
    const uint64_t a0 = FrameLimiter::now_ns(), a_end = end + static_cast<uint64_t>(std::max(iv_, 20.0) * 1e6);
    uint32_t idx = 0;
    VkResult r = VK_NOT_READY;
    while (!stale) {   // polled: the render thread's own acquire may hold the lock while it waits for an image
        {
            std::lock_guard<std::mutex> lk(acquire_mu_);
            r = vkAcquireNextImageKHR(d, it.sc, 0, xs.acquire, VK_NULL_HANDLE, &idx);
        }
        if ((r != VK_NOT_READY && r != VK_TIMEOUT) || FrameLimiter::now_ns() >= a_end) break;
        // the next real frame finished while this one waited for an image: shown now it would only hold that frame back (dropped)
        vkGetSemaphoreCounterValue(d, real_tl_, &now_v);
        if (now_v > it.value) {
            stale = true;
            break;
        }
        FrameLimiter::sleep_until(FrameLimiter::now_ns() + 500000);
    }
    const bool img = r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR;
    if (img) {
        acq_sum_ += static_cast<double>(FrameLimiter::now_ns() - a0) * 1e-6;
    } else if (stale) {
        ++stale_;
    } else {
        ++miss_acquire_;
        miss_result_ = static_cast<int>(r);
    }
    const Shown shown = img ? image_of_(idx) : Shown{};   // the swapchain changes only after drain (recreate)
    const Shown* t = img ? &shown : nullptr;
    if (img) {
        VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(xs.copy, &bi);
        static const ImageState kAcquired = {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TRANSFER_BIT, 0};   // the acquire is waited at transfer
        barrier(xs.copy, t->image, kAcquired, kTransferDst);
        VkImageCopy c = {};
        c.srcSubresource = c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        c.extent = xs.pic.extent;
        vkCmdCopyImage(xs.copy, xs.pic.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
        barrier(xs.copy, t->image, kTransferDst, kPresent);
        vkEndCommandBuffer(xs.copy);
    }
    VkSemaphoreSubmitInfo waits[2] = {{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}, {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}};
    waits[0].semaphore = early_tl_;   // signalled with the real_timeline value, before the real frame's output pass
    waits[0].value = it.value;
    waits[0].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    waits[1].semaphore = xs.acquire;
    waits[1].stageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    VkSemaphoreSubmitInfo sigs[2] = {{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}, {VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO}};
    sigs[0].semaphore = gen_tl_;
    sigs[0].value = it.value;
    sigs[0].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    if (img) {
        sigs[1].semaphore = t->render_done;
        sigs[1].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    }
    VkCommandBufferSubmitInfo cbi[2] = {{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO}, {VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO}};
    cbi[0].commandBuffer = xs.cmd;
    cbi[1].commandBuffer = xs.copy;
    VkSubmitInfo2 si = {VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    si.waitSemaphoreInfoCount = img ? 2 : 1;
    si.pWaitSemaphoreInfos = waits;
    si.commandBufferInfoCount = img ? 2 : 1;
    si.pCommandBufferInfos = cbi;
    si.signalSemaphoreInfoCount = img ? 2 : 1;
    si.pSignalSemaphoreInfos = sigs;
    const bool own = dev_->frame_queue() != VK_NULL_HANDLE;
    VkQueue q = own ? dev_->frame_queue() : dev_->queue();
    const uint64_t t0 = FrameLimiter::now_ns();
    slots_[it.slot].submitted = true;   // before the submit: once the fence signals, begin() on the render thread may reset it
    {
        std::lock_guard<std::mutex> lk(own ? dev_->frame_queue_mutex() : dev_->queue_mutex());
        r = vkQueueSubmit2(q, 1, &si, xs.fence);
        if (r != VK_SUCCESS) {
            // the same waits and signals with no command buffers: the acquire is consumed, the acquired image goes back to the display
            // (its old picture shown once) instead of staying acquired for good, gen_tl_ and the slot's fence still move on
            if (fail_++ < 4) NXLOG_E(kTag, "frame generation: vkQueueSubmit2 failed (%d): the generated picture is dropped", static_cast<int>(r));
            si.commandBufferInfoCount = 0;
            si.pCommandBufferInfos = nullptr;
            r = vkQueueSubmit2(q, 1, &si, xs.fence);
        }
    }
    if (r != VK_SUCCESS) {
        slots_[it.slot].submitted = false;
        // nothing signals this value now: moved on from the host, so nothing waits for it (signals only rise: this is the newest)
        VkSemaphoreSignalInfo ss = {VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO};
        ss.semaphore = gen_tl_;
        ss.value = it.value;
        uint64_t cur = 0;
        if (vkGetSemaphoreCounterValue(d, gen_tl_, &cur) == VK_SUCCESS && cur < it.value) vkSignalSemaphore(d, &ss);
        if (fail_++ < 4) NXLOG_E(kTag, "frame generation: the empty submit failed too (%d)", static_cast<int>(r));
        return;
    }
    if (!img) return;
    VkPresentInfoKHR pi = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &t->render_done;
    pi.swapchainCount = 1;
    pi.pSwapchains = &it.sc;
    pi.pImageIndices = &idx;
#if defined(__ANDROID__) || defined(__linux__)
    uint64_t gen_mono = 0;
    // the vsync grid: the timeline of this present (grid: one was there), the first vsync the generated frame can make (its present
    // call plus the copy's submit-to-done time, against each vsync's deadline) and snap: a time moved to the nearest vsync after the call
    vsync::Timeline vt;
    bool grid = false;
    uint64_t vg = 0;
    const auto snap = [&](uint64_t t) { return grid && t ? static_cast<uint64_t>(vsync::nearest_present(vt, static_cast<int64_t>(t), static_cast<int64_t>(gen_mono))) : t; };
    VkPresentTimeGOOGLE gtime = {};
    VkPresentTimesInfoGOOGLE gtimes = {VK_STRUCTURE_TYPE_PRESENT_TIMES_INFO_GOOGLE, nullptr, 1, &gtime};
#endif
    {   // presents of the swapchain stay apart from the real frames' (those hold queue_mutex)
        std::lock_guard<std::mutex> lk(dev_->queue_mutex());
#if defined(__ANDROID__) || defined(__linux__)
        // display timing (VK_GOOGLE_display_timing): every present carries an id (generated: bit 31) so the past timings say what was
        // shown when. Smooth: the real present is asked for half a real interval after the generated one's expected display (its present
        // call + show_lag_, the measured call-to-display time). Back to back they went out one refresh apart on a 120 Hz panel, 8 / 25 ms
        // instead of 17 / 17 (Snapdragon 8 Gen 3 / Adreno 750, cap 30); an estimate without the compositor's ~2 refreshes made the real
        // one due at once and the generated one was dropped (20 shown per s at cap 20, Tensor G2 / Mali-G710)
        if (dev_->features().display_timing) {
            poll_timing(d, it.sc);
            timespec ts;
            clock_gettime(CLOCK_MONOTONIC, &ts);
            const uint64_t mono = static_cast<uint64_t>(ts.tv_sec) * 1000000000ull + static_cast<uint64_t>(ts.tv_nsec);
            gen_queued_at_[it.value & 63] = mono;
            gen_mono = mono;   // the generated frame goes out at once (asked times dropped held generated frames, Fast)
            grid = vsync::latest(&vt);
            if (grid) {
                vg = static_cast<uint64_t>(vsync::first_reachable(vt, static_cast<int64_t>(mono + static_cast<uint64_t>(lead_ * 1e6))));
                ++grid_n_;
            }
        }
        gtime = {static_cast<uint32_t>(it.value) | 0x80000000u, 0};
        // Smooth: the generated frame asked half an interval after the previous real frame's asked time, so a generated frame queued
        // early cannot overtake a held real one (untimed: 136-171 of 200 pairs shown, 9-16 % gaps over 40 ms, Tensor G2 / Mali-G710 cap
        // 20; timed: gaps over 40 ms 19 % -> 1.6-3.5 %, lag about +5 ms)
        gen_asked_ = 0;
        gen_held_ &= ~(1ull << (it.value & 63));
        // every rate: above 2 refreshes a half interval the untimed generated frames queued behind the held real ones, their
        // call-to-display time grew (34-49 ms) and asked the next real one later still: 28 of 300 pairs shown, 30 per s on a 120 Hz
        // panel (Snapdragon 8 Gen 3 / Adreno 750, cap 30)
        if (interp_ && gen_mono && refresh_ms_ > 0.0) {
            // half an interval after the previous real frame's asked time (the real one is asked from the call-to-display time of the
            // untimed generated frames only, so a hold does not feed the next one)
            // (fed by held frames too: pairs 196-198 of 200, gaps over 40 ms 2.6 %, but the input lag rose to 97-110 ms. Bounding it by
            // the compositor's delay alone asked too early: 30.7 shown per s)
            // never before it could show (call + the untimed call-to-display time); more than an interval later: start again from there
            const uint64_t ra = real_at_ns_.load(), half = static_cast<uint64_t>(iv_ * 0.5 * 1e6);
            const uint64_t earliest = grid ? vg : gen_mono + static_cast<uint64_t>(show_lag_ * 1e6), want = ra ? ra + half : earliest;
            // every 16th one goes untimed to measure the call-to-display time, but only once the previous real frame is past its time:
            // an untimed one sent while a real frame was still held replaced it before display (one real frame in 16 dropped, a
            // generated pair shown back to back: 16-19 per 10 s on Snapdragon 8 Gen 3 / Adreno 750). The vsync grid needs no probe
            const bool probe = (it.value & 15) == 0 && !grid && (!ra || ra + static_cast<uint64_t>(refresh_ms_ * 1e6) < gen_mono);
            gen_asked_ = snap(probe ? 0 : want < earliest || want > earliest + 2 * half ? earliest : want);
            gtime.desiredPresentTime = gen_asked_ > aim_early() ? gen_asked_ - aim_early() : gen_asked_;
            if (gen_asked_) gen_held_ |= 1ull << (it.value & 63); else gen_held_ &= ~(1ull << (it.value & 63));
        }
        gen_plan_at_[it.value & 63] = gen_asked_;   // (log only) 0: untimed
        if (dev_->features().display_timing) pi.pNext = &gtimes;
#endif
        std::unique_lock<std::mutex> lk2(dev_->frame_queue_mutex(), std::defer_lock);
        if (own) lk2.lock();
        const uint64_t p0 = FrameLimiter::now_ns();
        r = vkQueuePresentKHR(q, &pi);
        pres_sum_ += static_cast<double>(FrameLimiter::now_ns() - p0) * 1e-6;
    }
    if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) g_shown.fetch_add(1, std::memory_order_relaxed);
#if defined(__ANDROID__) || defined(__linux__)
    // only where half a real interval spans two refreshes or more (120 Hz at cap 30): at 60 Hz and cap 30 back to back is one refresh
    // apart already, 17 / 17 (Tensor G2 / Mali-G710), and asking a time there dropped generated frames (the call-to-display time
    // jumps 39-73 ms with FIFO's deep queue)
    if (interp_ && gen_mono && refresh_ms_ > 0.0 && (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR)) {
        // the real frame half an interval after the generated one: presented back to back they went out one refresh apart on a 120 Hz
        // panel, 8 / 25 ms instead of 17 / 17 (Snapdragon 8 Gen 3 / Adreno 750, cap 30). Below 2 refreshes a half interval, at least one
        // refresh after the generated frame's latest likely display: untimed, both finished on the GPU in the same refresh (the generated
        // one 25-32 ms after its submit on Mali-G710) and the compositor showed only the real one: 18 of 40 pictures a second
        // (the recent high of the call-to-display time: less lag with its mean, but more drops)
        const double after = iv_ * 0.5 >= 2.0 * refresh_ms_ - 0.5 ? show_lag_ + iv_ * 0.5 : lag_hi_ + refresh_ms_;
        uint64_t real_at = gen_asked_ ? gen_asked_ + static_cast<uint64_t>(iv_ * 0.5 * 1e6) : gen_mono + static_cast<uint64_t>(after * 1e6);
        if (grid) {   // whole refreshes after the generated frame's vsync (asked, else the first it can make), at least one
            const uint64_t base = gen_asked_ ? gen_asked_ : vg;
            const int64_t steps = std::max<int64_t>(1, std::llround(iv_ * 0.5 * 1e6 / static_cast<double>(vt.period)));
            real_at = static_cast<uint64_t>(vsync::nearest_present(vt, static_cast<int64_t>(base) + steps * vt.period, static_cast<int64_t>(base)));
        }
        real_at_ns_.store(real_at);
        real_at_v_.store(it.value);
    }
#endif
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR && fail_++ < 4) NXLOG_W(kTag, "frame generation: vkQueuePresentKHR %d", static_cast<int>(r));
    {   // queued for the display: the next real present may follow (it waited for the GPU end too and held real frames back ~50 ms)
        std::lock_guard<std::mutex> lk(mu_);
        done_.store(std::max(done_.load(), it.value));
    }
    cv_.notify_all();
    vkGetSemaphoreCounterValue(d, real_tl_, &now_v);
    if (now_v > it.value) ++late_;   // the next real frame was done before this one went out
    // Smooth: when the real frame finished on the GPU (the copy and the generated picture waited for it there), so the guard can split
    // the submit to done time into the real frame's part and the generated picture's (both done by the gen_tl_ wait below in any case)
    uint64_t t_real = 0;
    if (interp_) {
        vkWaitSemaphores(d, &wi, 100ull * 1000 * 1000);
        t_real = FrameLimiter::now_ns();
    }
    wi.pSemaphores = &gen_tl_;
    vkWaitSemaphores(d, &wi, 100ull * 1000 * 1000);
    const uint64_t t_gen = FrameLimiter::now_ns();
    if (t_real) {
        const uint64_t ru = std::min<uint64_t>((t_real - t0) / 1000, 0xFFFFF), gu = std::min<uint64_t>((t_gen - t_real) / 1000, 0xFFFFF);
        meas_.store((++meas_seq_ << 40) | (ru << 20) | gu, std::memory_order_relaxed);
    }
    const double lead = static_cast<double>(t_gen - t0) * 1e-6;
    lead_ = std::clamp(lead_ * 0.9 + lead * 0.1, 0.5, 20.0);
    ++n_;
    lead_sum_ += lead;
    ofs_sum_ += ofs;
    log_maybe();
}

}  // namespace nxrt::gfx
