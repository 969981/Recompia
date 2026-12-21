// SPDX-License-Identifier: GPL-3.0-or-later
// The early wake of the game's sync polls ([kernel] early_wake, nxrt/early_wake.h). A game thread that waits for the GPU polls a sync
// with timeout 0 (nvnSyncWait) and sleeps a short time when it is not signaled. sync_wake_want arms that sleep; the wake fires when the
// completed serial advances (complete_serial, nvn_gpu.cpp). A poll only reads the timeline, so somebody has to be waiting on it for the
// advance to be seen when it happens and not at the next poll: the nvn-sync-wake thread here, while polls keep asking. It waits for the
// next value after the completed one, so any submission that completes ends the sleeps; a thread whose sync is a later one polls again,
// finds it unsignaled and arms again.
#include <atomic>
#include <chrono>
#include <thread>

#include "nxrt/early_wake.h"
#include "nxrt/gauge.h"
#include "nxrt/log.h"
#include "nvn_gpu_internal.h"

namespace nxrt::nvn::be::gpu {

namespace {
// One timeline wait. A completion ends it at once; while early-wake sleepers remain after a timeout the watcher waits again without a new
// request. Below the 50 ms of a pool land wait.
constexpr uint64_t kSliceNs = 32ull * 1000 * 1000;

std::thread g_th;                     // started and stopped with the back end (install / tear_down, under its install lock)
std::atomic<bool> g_run{false};
std::atomic<uint32_t> g_want{0};      // 0: idle; else (early_wake_token << 1) | 1: the newest generation a poll waits past
std::atomic<uint64_t> g_seen{0};      // completions the watcher saw first

GaugeHook gauge_seen("nvn.sync_wake.seen", [] { return static_cast<int64_t>(g_seen.load(std::memory_order_relaxed)); });

bool gen31_older(uint32_t a, uint32_t b) { return static_cast<int32_t>((a - b) << 1) < 0; }   // 31-bit wrapping compare

void watch_loop() {
    log_set_thread_name("nvn-sync-wake");
    bool timed_out = false;
    for (;;) {
        if (!g_run.load(std::memory_order_seq_cst)) return;
        if (!(timed_out && kernel::early_wake_has_sleepers())) {
            g_want.wait(0);
            if (!g_run.load(std::memory_order_seq_cst)) return;
        }
        g_want.store(0, std::memory_order_seq_cst);
        timed_out = false;
        const auto t0 = std::chrono::steady_clock::now();
        if (timeline_wait(completed_serial() + 1, kSliceNs)) {
            g_seen.fetch_add(1, std::memory_order_relaxed);
            poll_completed();   // GPU writes land, then the serial is published: complete_serial fires the wake
            // A request from before the wake just fired is answered: dropped, so the next round sleeps until a new poll asks.
            const uint32_t cur_gen = kernel::early_wake_token();
            uint32_t cur = g_want.load(std::memory_order_seq_cst);
            while (cur != 0 && g_run.load(std::memory_order_seq_cst) && gen31_older(cur >> 1, cur_gen)) {
                if (g_want.compare_exchange_weak(cur, 0, std::memory_order_seq_cst, std::memory_order_seq_cst)) break;
            }
        } else if (std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(1)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));   // not a timeout (device lost, an error): no busy loop while polls go on
        } else {
            timed_out = true;
        }
    }
}
}  // namespace

void sync_wake_start() {
    if (!kernel::early_wake_enabled() || g_th.joinable()) return;
    g_want.store(0);
    g_run.store(true);
    g_th = std::thread(watch_loop);
    NXLOG_I("nvn", "sync wake: sync polls arm the kernel's early wake; the nvn-sync-wake thread waits on the timeline while they poll");
}

void sync_wake_stop() {
    if (!g_th.joinable()) return;
    g_run.store(false, std::memory_order_seq_cst);
    g_want.store(1, std::memory_order_seq_cst);
    g_want.notify_all();
    g_th.join();
}

void sync_wake_want(uint32_t token) {
    if (!g_run.load(std::memory_order_relaxed)) return;
    kernel::early_wake_arm(token);
    // Keeps the newest generation asked for; only the change from idle wakes the watcher.
    const uint32_t want = (token << 1) | 1u;
    uint32_t cur = g_want.load(std::memory_order_relaxed);
    while (cur == 0 || gen31_older(cur >> 1, token)) {
        if (g_want.compare_exchange_weak(cur, want, std::memory_order_seq_cst, std::memory_order_relaxed)) {
            if (cur == 0) g_want.notify_one();
            return;
        }
    }
}

}  // namespace nxrt::nvn::be::gpu
