// SPDX-License-Identifier: GPL-3.0-or-later
// Shows our generated frames (extras/framegen.h) between the real ones. The render thread draws a generated picture during a real frame
// into a slot's own image (begin / finish); after that frame's present it is queued here (push). The pacer thread (Fast) waits for the
// real frame's end on the GPU (real_timeline) and sleeps to halfway towards the next real frame's expected end (less its own GPU time),
// or (Smooth) goes at once, acquires a swapchain image (it may wait there; the render thread never does: under FIFO, Android had no image
// free at once 9 times in 10), copies the picture in, submits on Device::frame_queue (else the main queue) and presents. The next real
// present waits until that present is queued (wait), so a generated picture is never shown after a newer real one. Present times are
// asked on the display's vsync grid (Choreographer frame timelines, nxrt/vsync_timeline.h; Android 13+), else from the measured
// call-to-display time. frame_pacer.cpp: slots, queue and presents; frame_pacer_guard.cpp: the GPU guard; frame_pacer_timing.cpp: the
// display timing feedback and the 10 s log lines.
#pragma once
#include <volk.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#include "nxrt/gfx.h"

namespace nxrt::gfx {

// generated frames queued for the display since start, every pacer (the FPS counter's "shown" rate: real FPS plus this per second)
uint64_t generated_shown_total();

class FramePacer {
public:
    struct Shown {   // a swapchain image and the semaphore its present waits on
        VkImage image = VK_NULL_HANDLE;
        VkSemaphore render_done = VK_NULL_HANDLE;
    };
    struct Begun {   // a slot opened by begin: record the picture into image (COLOR_ATTACHMENT_OPTIMAL) with cmd
        uint32_t slot = 0;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkImage image = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
    };
    static constexpr uint32_t kSlots = 3;

    FramePacer() = default;
    FramePacer(const FramePacer&) = delete;
    FramePacer& operator=(const FramePacer&) = delete;
    ~FramePacer() { stop(); }

    // image_of: the swapchain image idx of the live swapchain (called on the pacer thread; the swapchain changes only after drain).
    // interpolate: each generated frame goes out at once, before the real frame it was made with (that present waits for it), not halfway
    bool start(Device& dev, std::function<Shown(uint32_t)> image_of, bool interpolate);
    void stop();   // joins the thread and frees everything (the device is idle or its work on these objects done)
    bool running() const { return th_.joinable(); }
    // timeline: value n + 1 = real frame n finished on the GPU; every real frame's submit signals it
    VkSemaphore real_timeline() const { return real_tl_; }
    // value n + 1 = real frame n's work the generated frame reads is done (the game's batch with the scene copy and splat keys, and
    // framegen::picture(), Renderer::early_cmd), signalled before its output pass and overlay. The generated frame's GPU wait is on this
    // one; the pacing and stale checks stay on real_timeline
    VkSemaphore early_timeline() const { return early_tl_; }
    // the swapchain takes copies (TRANSFER_DST): generated frames can be shown
    void set_copy_ok(bool ok) { copy_ok_ = ok; }

    // render thread
    bool begin(VkFormat format, VkExtent2D extent, Begun* out);   // false: no slot free, no image of its own, or no copies possible
    bool paused() const { return interp_ && guard_.step == kPaused; }   // the GPU guard's paused step (Renderer::extras_paused)
    void note_paused_frame() { if (paused()) guard_lets(); }           // a frame while paused: judged as begin() would (no picture)
    // frame generation paused (any frame, also without a 3D scene): each slot's picture is freed once its fence shows its last generated
    // frame done (polled, never waited for); begin() makes it again. The swapchain's extra images stay: changing them while paused would
    // make the swapchain again and change the pacing
    void release_pictures();
    bool gen_done(uint64_t value) const;   // the generated frame of value (push) is done on the GPU (its gen timeline value reached)
    bool real_done(uint64_t value) const;  // real_timeline reached value: that real frame and all submitted before it on its queue are done
    void finish(const Begun& b);                                 // the picture recorded: ready for the copy
    // submit thread
    // value: the real frame's real_timeline value. Not presented (its swapchain is made again): the picture's commands still run,
    // unshown, so the slot's fence is signalled (a slot begun and never submitted stayed busy for good)
    void push(uint32_t slot, VkSwapchainKHR sc, uint64_t value, bool presented);
    // instead of push when the real frame's submit failed: its early_timeline value is never signalled, so the generated frame is not
    // queued (its GPU wait would never be met and a device wait idle would hang); the slot's fence is signalled by an empty submit
    void abandon(uint32_t slot, uint64_t value);
    // acquires on the swapchain are externally synchronized (Vulkan): the render thread holds this around its own acquire while frame
    // generation runs; the pacer polls with timeout 0 under it and never blocks holding it
    std::mutex& acquire_mutex() { return acquire_mu_; }
    // interpolate: the time asked for the real present after the generated frame of value (CLOCK_MONOTONIC ns, the clock of
    // VK_GOOGLE_display_timing): half a real interval after the generated frame's expected display, less aim_early(). 0: untimed
    uint64_t real_present_at(uint64_t value) const {
        const uint64_t t = real_at_v_.load() == value ? real_at_ns_.load() : 0;
        return t > aim_early() ? t - aim_early() : t;
    }
    uint64_t aim_early() const;   // on the vsync grid half a refresh, else 0 (frame_pacer_timing.cpp)
    void wait(uint64_t value);   // a real present waits for the generated frame after value (0: none); bounded at 150 ms
    void drain();                // every queued generated frame presented: before the swapchain is retired or the surface replaced
    // drain, then every slot's last generated frame done on the GPU: before images its commands read are freed (framegen sizes, shutdown)
    void drain_gpu();

private:
    struct Slot {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;    // render thread: the picture into pic
        VkCommandBuffer copy = VK_NULL_HANDLE;   // pacer: pic into the acquired swapchain image
        VkFence fence = VK_NULL_HANDLE;          // signalled: the slot's last generated frame is done on the GPU
        VkSemaphore acquire = VK_NULL_HANDLE;
        Image pic;                               // the swapchain's format and extent
        bool submitted = false;                  // its fence was handed to a submit since begin (pacer; read after drain)
    };
    struct Item {
        uint32_t slot = 0;
        VkSwapchainKHR sc = VK_NULL_HANDLE;
        uint64_t value = 0;
        bool show = true;
    };
    void loop();
    void poll_timing(VkDevice d, VkSwapchainKHR sc);
    void run(const Item& it);
    void log_maybe();
    // the GPU guard (Smooth, capped, frame_pacer_guard.cpp): frame generation steps down while the GPU is saturated and real frames miss the cap, instead
    // of queueing up latency (Snapdragon 8 Gen 3 / Adreno 750 cap 30 heat-soaked, kgsl ceiling 422 -> 231 MHz at 92-97 % busy: submit
    // to done 32-50 ms, 20.9-27 fps, input lag 51-113 ms; frame generation off held 30 fps at 9-14 ms). Full: a generated picture per real
    // frame. Half: one per two real frames. Paused: none, and frame generation's per-frame work is skipped too (Renderer::extras_paused):
    // real frames, presented untimed, as with frame generation off. Render thread, every begin() (and note_paused_frame while paused):
    // false skips this frame's generated picture (begin_extra fails, framegen counts it as not begun).
    bool guard_lets();
    enum GuardStep : uint8_t { kFull, kHalf, kPaused };
    struct Guard {                               // render thread only (begin)
        GuardStep step = kFull;
        uint64_t last_ns = 0;                    // the previous begin() call
        uint64_t changed_ns = 0, log_ns = 0, tlog_ns = 0;   // last step change, last 10 s line, last transition line
        uint64_t win_ns = 0, sample_ns = 0;      // start of the 1 s judging window, last kgsl sample (every 250 ms)
        uint64_t seq = 0;                        // the last measurement taken from meas_
        bool have = false, went_up = false, flip = false, kgsl = false;   // have: real / gen hold measurements made in this step
        double real = 0, gen = 0;                // EMA (alpha 0.25) of a generated frame's submit to done: the real frame's part, the rest
        int gen_mhz = 0, mhz = 0, max_mhz = 0;   // GPU clock at gen's last update; last kgsl clock and ceiling
        double w_sum = 0, w_max = 0, busy_sum = 0;   // this window: begin() intervals (sum, longest), kgsl busy samples
        int w_n = 0, n_busy = 0;
        double last_iv = 0, last_busy = 0;       // the last window's interval (longest left out) and mean busy (-1: no kgsl)
        int bad = 0, room = 0, bad_secs = 0;     // leaky count of bad seconds; consecutive room seconds; bad seconds this 10 s
        uint32_t backoff = 1;                    // step-up hold multiplier: doubles (to 8) when a step up falls back within 15 s
        double in_step[3] = {}, sum_real = 0, sum_gen = 0, sum_cad = 0, cap = 0, budget = 0;
        uint64_t n_meas = 0, n_cad = 0, skipped = 0, changes = 0, unlogged = 0;
    } guard_;
    // pacer -> guard, per presented Smooth generated frame: (seq << 40) | (real frame's submit to done, us << 20) | (the generated
    // picture's part after it, us); each part clamped to 1.05 s
    std::atomic<uint64_t> meas_{0};
    uint64_t meas_seq_ = 0;                      // pacer thread

    Device* dev_ = nullptr;
    std::function<Shown(uint32_t)> image_of_;
    std::vector<Slot> slots_;
    uint32_t next_ = 0;
    bool copy_ok_ = false;
    bool pics_freed_ = false;   // render thread: release_pictures freed some; begin() logs when it makes them again
    VkSemaphore real_tl_ = VK_NULL_HANDLE;   // value n + 1 = real frame n finished on the GPU
    VkSemaphore early_tl_ = VK_NULL_HANDLE;  // early_timeline()
    VkSemaphore gen_tl_ = VK_NULL_HANDLE;    // value v = the generated frame after real value v finished on the GPU
    std::atomic<uint64_t> real_at_v_{0}, real_at_ns_{0};
    // display timing feedback (VK_GOOGLE_display_timing past presentation timings): generated ids have bit 31 set, real ids are the value
    uint64_t gen_shown_at_[64] = {};   // by value & 63: when the generated frame of that value was shown (actualPresentTime)
    uint64_t real_shown_at_[64] = {};  // the same for the real frames
    uint64_t last_real_id_ = 0, last_real_at_ = 0;   // the newest real frame known shown
    uint32_t last_gen_seen_ = 0, real_missed_ = 0, gen_missed_ = 0;   // ids missing from the timing records: replaced before display
    uint64_t gen_held_ = 0;            // bit value & 63: that generated frame was sent with an asked time
    uint64_t gen_asked_ = 0;           // this generated frame's asked time (Smooth), for its real frame
    uint64_t gen_queued_at_[64] = {};  // by value & 63: when the generated frame was queued (CLOCK_MONOTONIC ns)
    double show_lag_ = 16.0;           // ms from a generated frame's present call to its display (measured, smoothed)
    double lag_hi_ = 16.0;             // its recent high (jumps up at once, decays 2 % a sample toward show_lag_)
    double refresh_ms_ = 0;            // the panel's refresh (vkGetRefreshCycleDurationGOOGLE), for the log
    double gen_late_sum_ = 0;
    uint64_t gen_late_n_ = 0;
    double dt_gr_sum_ = 0, dt_late_sum_ = 0;
    uint64_t dt_n_ = 0, dt_ln_ = 0;
    // queue depth, every generated frame timed or not (show_lag_ above is fed by untimed ones only, so on the vsync grid it stays at its
    // 16.0 start): present call to display, and display minus the vsync it was planned for (gen_asked_, before aim_early). A deep queue
    // made by asked times shows as a long call to display with the display on plan; a GPU or compositor late shows as display after plan
    uint64_t gen_plan_at_[64] = {};    // by value & 63: the planned vsync of a timed generated frame (0: untimed)
    double gen_c2d_sum_ = 0, gen_c2d_max_ = 0, gen_vs_sum_ = 0, gen_vs_max_ = 0, real_late_max_ = 0;
    uint64_t gen_c2d_n_ = 0, gen_vs_n_ = 0;
    std::mutex mu_;                          // q_, stop_, busy_
    std::mutex acquire_mu_;
    std::condition_variable cv_;
    std::deque<Item> q_;
    bool stop_ = false, busy_ = false;
    std::thread th_;
    std::atomic<uint64_t> done_{0};          // the last value whose generated frame was presented (or dropped)
    bool interp_ = false;   // (start) interpolated: the generated frame goes out at once, before the real frame it was made with
    std::atomic<uint64_t> waits_{0}, wait_ns_{0}, miss_fence_{0}, miss_pic_{0};
    // pacer thread only
    double iv_ = 0, lead_ = 4.0, lead_sum_ = 0, ofs_sum_ = 0, acq_sum_ = 0, pres_sum_ = 0;
    uint64_t last_end_ = 0, last_value_ = 0, n_ = 0, late_ = 0, fail_ = 0, log_at_ = 0, miss_acquire_ = 0, stale_ = 0;
    int miss_result_ = 0;
    uint64_t grid_n_ = 0;   // presents whose asked times came from the vsync grid, since the last log line
};

}  // namespace nxrt::gfx
