// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: the job workers' idle spin governor, and the idle polls of two queue threads and the rumble thread (phones).
//
// A job worker of the game scans for work while its "work signalled" word has a bit of the classes it serves, and claims a queue
// entry with a compare-and-swap. On phones a class bit sometimes keeps coming back with nothing that worker can claim: the worker then
// re-checks it for the rest of the session without a single SVC, one whole core (about +30 % process CPU) in some long sessions on a
// Tensor G2 phone.
//
// Mid hooks at the scan's head, at a class's re-check and at the waiting-job bitmap's pass (kScanHead, kClassAgain, kBitmapAgain)
// only change the timing of a loop that is already stuck, as a preempting OS would: while the signal bits a worker serves stay the same
// (a claim clears one, new work sets one) from pass to pass for kStuckNs and kMinPasses, the thread yields at every pass, and after
// kSleepAfter yields it sleeps kSleepUs per pass until its bits change. A worker that blocked or left the scan starts over after a gap
// of kGapNs; the governor's own waits are not gaps. Guest state is never written.
#include "core/pkp_job_spin.h"
#include "core/pkp_game_version.h"
#include "core/pkp_guest.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>

#include "nxrt/log.h"
#include "nxrt/platform_facts.h"
#include "nxrt/qpc.h"
#if PKP_GAME_BUILD == 300 && defined(__linux__)
#include <climits>
#include <linux/futex.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "nxrt/dispatch.h"
#include "nxrt/nxmodule.h"
#endif

namespace nxrt::games::pkp {

namespace {

using guest::rd;

constexpr uint64_t kScanHead = M(0x2135bb4);   // mid: the worker's scan head, x25 = the job system, w27 = the classes it serves
constexpr uint64_t kClassAgain = M(0x2135cc0); // mid: a class's re-check after its queue was found empty (the same registers)
constexpr uint64_t kBitmapAgain = M(0x2135dec); // mid: the bitmap class's pass, which loops back here while its bit is set again
constexpr uint64_t kSignal = 0x2c0;         // the job system's "work signalled" word
constexpr uint64_t kGapNs = 50000000, kStuckNs = 2000000;   // a pass after a 50 ms gap starts over; 2 ms of the same bits is stuck
constexpr uint32_t kMinPasses = 64, kSleepAfter = 256;
constexpr auto kSleepUs = std::chrono::microseconds(500);

// Per guest thread, keyed by its Ctx (stable for the thread's life). note: 64 fixed slots; a full table leaves a thread ungoverned.
struct Spin {
    std::atomic<uintptr_t> key{0};
    uint64_t last_ns = 0, since = 0;
    uint32_t last_signal = 0;
    uint32_t fast = 0, yields = 0;
    bool logged = false;
};
Spin g_spin[64];
std::atomic<uint64_t> g_sleeps{0};

Spin* slot_of(::Ctx* c) {
    const uintptr_t k = reinterpret_cast<uintptr_t>(c);
    const size_t h = (k >> 4) * 0x9E3779B97F4A7C15ull >> 58;
    for (size_t i = 0; i < 64; ++i) {
        Spin& s = g_spin[(h + i) & 63];
        uintptr_t cur = s.key.load(std::memory_order_acquire);
        if (cur == k) return &s;
        if (cur == 0 && s.key.compare_exchange_strong(cur, k, std::memory_order_acq_rel)) return &s;
        if (cur == k) return &s;
    }
    return nullptr;
}

int hook_scan(::Ctx* c, uint64_t, void*) {
    Spin* s = slot_of(c);
    if (!s) return 0;
    const uint64_t obj = c->x[25];
    // only the bits this worker serves: the other workers set and clear theirs in the same word all the time
    const uint32_t signal = (guest::ok(obj + kSignal, 4) ? rd<uint32_t>(obj + kSignal) : 0) & static_cast<uint32_t>(c->x[27]);
    const uint64_t now = qpc::now_ns();
    // A pass with the same bits set as the previous one, within kGapNs of it, continues the streak; a claim or new work changes the
    // bits, and a worker that blocked or left the scan comes back after a gap. How long one pass takes does not matter (a pass over
    // the waiting-job bitmap is long).
    const bool same = signal && signal == s->last_signal && now - s->last_ns < kGapNs;
    s->last_ns = now;
    s->last_signal = signal;
    if (!same) {
        s->since = now;
        s->fast = s->yields = 0;
        return 0;
    }
    if (++s->fast < kMinPasses || now - s->since < kStuckNs) return 0;
    if (s->yields < kSleepAfter) {
        ++s->yields;
        std::this_thread::yield();
    } else {
        if (!s->logged) {
            s->logged = true;
            NXLOG_I("pkp", "job spin: a worker rescans with nothing to claim (signal bits 0x%x): sleeping %lld us per pass until they change", signal,
                    static_cast<long long>(kSleepUs.count()));
        }
        g_sleeps.fetch_add(1, std::memory_order_relaxed);
        std::this_thread::sleep_for(kSleepUs);
    }
    s->last_ns = qpc::now_ns();   // the governor's own wait is not a gap
    return 0;
}

#if PKP_GAME_BUILD == 300 && defined(__linux__)
// Idle polls (3.0.0, phones). Two worker threads poll a queue with SleepThread(1 ms) while it is empty, about 860 wake-ups a second
// each: return address 0x1269db8 (count u64 at x28+8, stop byte at x19+32, mutex at [x27]+16) and 0x12848dc (count s32 at x19+40, stop
// byte at x19+48, mutex at [x19+16]+16). Every producer adds its work under that mutex: pc_unlock (UnlockMutex) bumps the queue's futex
// word after the unlock, and pc_sleep waits on the word (50 ms at most, the stop byte has no producer) instead of sleeping 1 ms. The
// waiter counts itself in `waiters` (seq_cst) before it reads count and stop again, so either the producer sees it and wakes it or it
// sees the work. The rumble thread (return address 0x12768a0) sleeps 100 us after every 5 ms timer tick; that sleep is skipped when the
// last one was 1 ms or more ago (a burst under 1 ms keeps it, so the loop never spins). Bad pointers fall back to the game's sleep.
struct alignas(64) PollQueue {
    std::atomic<uint64_t> mtx{0};
    std::atomic<uint32_t> seq{0};
    std::atomic<uint32_t> waiters{0};
};
PollQueue g_q89, g_q135;
std::atomic<bool> g_pc_on{false};
std::atomic<uint64_t> g_vib_last_ns{0};
uint64_t g_base = 0, g_pc_a[2]{};
GuestFn g_pc_o[2]{};

void poll_queue_wake(PollQueue& q) {
    static_assert(sizeof(std::atomic<uint32_t>) == sizeof(uint32_t) && alignof(std::atomic<uint32_t>) == alignof(uint32_t));
    q.seq.fetch_add(1u, std::memory_order_seq_cst);
    if (q.waiters.load(std::memory_order_seq_cst) != 0u) [[unlikely]]
        ::syscall(SYS_futex, reinterpret_cast<uint32_t*>(&q.seq), FUTEX_WAKE_PRIVATE, INT_MAX, nullptr, nullptr, 0);
}

bool poll_queue_wait(PollQueue& q, uint64_t mtx, uint64_t cnt_addr, bool cnt64, uint64_t stop_addr) {
    const uint64_t align_mask = cnt64 ? 7ull : 3ull;
    if (!mtx || (cnt_addr & align_mask) != 0ull || !guest::ok(cnt_addr, cnt64 ? 8u : 4u) || !guest::ok(stop_addr, 1u)) return false;
    if (q.mtx.load(std::memory_order_relaxed) != mtx) q.mtx.store(mtx, std::memory_order_release);
    auto has_work = [&]() noexcept -> bool {
        if (rd<uint8_t>(stop_addr) != 0u) return true;
        return cnt64 ? (rd<uint64_t>(cnt_addr) != 0ull) : (rd<int32_t>(cnt_addr) > 0);   // the s32 queue's loop sleeps while count <= 0
    };
    if (has_work()) return true;
    const uint32_t s = q.seq.load(std::memory_order_acquire);
    q.waiters.fetch_add(1u, std::memory_order_seq_cst);
    if (!has_work() && g_pc_on.load(std::memory_order_acquire)) {
        const struct timespec ts{0, 50000000L};
        ::syscall(SYS_futex, reinterpret_cast<uint32_t*>(&q.seq), FUTEX_WAIT_PRIVATE, s, &ts, nullptr, 0);
    }
    q.waiters.fetch_sub(1u, std::memory_order_relaxed);
    return true;
}

void pc_unlock(::Ctx* c) {
    const uint64_t m = c->x[0];
    g_pc_o[1](c);
    if (m != 0ull) [[likely]] {
        if (m == g_q89.mtx.load(std::memory_order_relaxed)) [[unlikely]] poll_queue_wake(g_q89);
        else if (m == g_q135.mtx.load(std::memory_order_relaxed)) [[unlikely]] poll_queue_wake(g_q135);
    }
}

void pc_sleep(::Ctx* c) {
    const uint64_t lr = c->x[30];
    if (lr == g_base + 0x1269db8ull) [[unlikely]] {
        const uint64_t holder = guest::ok(c->x[27], 8u) ? rd<uint64_t>(c->x[27]) : 0ull;
        if (poll_queue_wait(g_q89, holder ? holder + 16ull : 0ull, c->x[28] + 8ull, true, c->x[19] + 32ull)) return;
    } else if (lr == g_base + 0x12848dcull) [[unlikely]] {
        const uint64_t holder = guest::ok(c->x[19] + 16ull, 8u) ? rd<uint64_t>(c->x[19] + 16ull) : 0ull;
        if (poll_queue_wait(g_q135, holder ? holder + 16ull : 0ull, c->x[19] + 40ull, false, c->x[19] + 48ull)) return;
    } else if (lr == g_base + 0x12768a0ull) [[unlikely]] {
        const uint64_t now = qpc::now_ns();
        const uint64_t prev = g_vib_last_ns.exchange(now, std::memory_order_relaxed);
        if (prev && now > prev && now - prev >= 1000000ull) return;
    }
    g_pc_o[0](c);
}

void poll_cool_sync(bool want) {
    if (want == g_pc_on.load(std::memory_order_acquire)) return;
    if (want) {
        if (!g_base) return;
        if (!g_pc_a[0]) {
            const uint64_t a0 = nxmodule_find_export("_ZN2nn2os11SleepThreadENS_8TimeSpanE");
            const uint64_t a1 = nxmodule_find_export("_ZN2nn2os11UnlockMutexEPNS0_9MutexTypeE");
            if (!a0 || !a1) return;
            GuestFn o0 = fn_lookup(a0), o1 = fn_lookup(a1);
            if (!o0 || !o1) return;
            g_pc_a[0] = a0; g_pc_a[1] = a1; g_pc_o[0] = o0; g_pc_o[1] = o1;
        }
        g_pc_on.store(true, std::memory_order_release);
        fn_register(g_pc_a[1], &pc_unlock);
        fn_register(g_pc_a[0], &pc_sleep);
    } else {
        g_pc_on.store(false, std::memory_order_release);
        if (g_pc_a[0] && g_pc_o[0]) fn_register(g_pc_a[0], g_pc_o[0]);
        poll_queue_wake(g_q89);
        poll_queue_wake(g_q135);
        if (g_pc_a[1] && g_pc_o[1]) fn_register(g_pc_a[1], g_pc_o[1]);
    }
}

// Registered on the first game frame after the sdk exports resolve; later frames return at once.
void game_frame(::Ctx*) { poll_cool_sync(true); }

void remove() {
    poll_cool_sync(false);
    g_q89.mtx.store(0, std::memory_order_relaxed);
    g_q135.mtx.store(0, std::memory_order_relaxed);
}
#endif

void install(const FeatureInstall& in) {
    if constexpr (facts::kPhone) {
#if PKP_GAME_BUILD == 300 && defined(__linux__)
        g_base = in.base;
#endif
        in.hooks.add_mid(in.base + kScanHead, &hook_scan);
        in.hooks.add_mid(in.base + kClassAgain, &hook_scan);
        in.hooks.add_mid(in.base + kBitmapAgain, &hook_scan);
    }
}

void status_text(char* buf, size_t n) { std::snprintf(buf, n, " jobspin=%llu", static_cast<unsigned long long>(g_sleeps.load())); }

}  // namespace

const Feature kJobSpinFeature = {
    .name = "job_spin",
    .install = &install,
#if PKP_GAME_BUILD == 300 && defined(__linux__)
    .remove = facts::kPhone ? &remove : nullptr,
    .game_frame = facts::kPhone ? &game_frame : nullptr,
#endif
    .status_text = facts::kPhone ? &status_text : nullptr,
};

}  // namespace nxrt::games::pkp
