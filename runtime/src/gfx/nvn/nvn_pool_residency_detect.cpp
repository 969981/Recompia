// SPDX-License-Identifier: GPL-3.0-or-later
// Pool residency detector (nvn_pool_residency_detect.h). Log-only: the verdict is logged and written to [nvn] pool_residency_state
// (default pool_residency.state, next to the pipeline cache), and nothing reads it to change what runs.
//
// The evidence gate reads what the runtime counts anyway: the performance report's 10 s periods (perf_report.h set_period_listener: free
// frames, median, GPU-bound verdict) on the hitch monitor's thread, and the copies' bind counters and hot pages (detect_note_pool, render
// thread, with their summary line). A period counts when it had free frames and no loading submission. The PCIe link under load is the
// perf report's own line ("perf: PCIe link under load").
//
// The state file also keeps the in-world median GPU busy time of the verdict (baseline_gpu_busy_ms) and applied (always 0 here). The
// self-check below runs only in a session where auto runs the residency because of an applied verdict (applied = 1), which nothing does
// yet: it compares that session's in-world median GPU busy time with the baseline and writes verdict = off when it is not at least 5%
// lower, when the residency fell back (a bind failed), or when the previous self-check session never finished (selfcheck_pending = 1 left
// in the file: a device loss or a crash).
#include "nvn_pool_residency_detect.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <utility>
#include <vector>

#include "nxrt/config.h"
#include "nxrt/log.h"
#include "nxrt/perf_report.h"
#include "nxrt/platform_facts.h"

namespace nxrt::nvn::be::gpu::pool_detail {
namespace {

constexpr const char* kTag = "nvn.pool";
constexpr uint64_t kMaxVram = 8ull << 30;           // cards of 8 GB report a little under 8 GiB
constexpr double kWorldSeconds = 180.0;             // in-world time before a verdict
constexpr double kGpuBoundShare = 0.5;
constexpr double kMaxFps = 55.0;
constexpr double kHostShare = 0.10;                 // pool reads over all reads the copies could serve
constexpr uint64_t kHotBytes = 16ull << 20;         // hot pages left in host memory
constexpr double kMinGain = 0.95;                   // self-check: GPU busy at most this share of the baseline

struct Detector {
    std::atomic<bool> active{false};
    std::atomic<uint64_t> world_subs{0}, loading_subs{0};
    std::atomic<int64_t> copy_binds{0}, pool_binds{0};
    std::atomic<uint64_t> hot{0}, released{0};
    std::atomic<bool> starved{false};
    // hitch monitor's thread, under mu
    std::mutex mu;
    DetectHw hw;
    std::string state_path;
    uint64_t last_world = 0, last_loading = 0, last_released = 0;
    int64_t last_copy = 0, last_pool = 0;
    double world_s = 0, gpu_s = 0;
    int64_t sum_copy = 0, sum_pool = 0;
    uint64_t hot_max = 0, cap_events = 0;
    std::vector<std::pair<double, uint64_t>> medians;    // (median ms, free frames) per in-world period
    std::vector<std::pair<double, uint64_t>> gpu_ms;     // (GPU busy ms, free frames) per in-world period
    std::string written;                                  // the verdict last written to the state file
    bool self_check = false;                              // this session checks an applied verdict (never yet: see the top)
    double baseline_ms = 0;
    std::string fallback;                                 // detect_note_fallback's reason
};
Detector g_d;

double weighted_median(std::vector<std::pair<double, uint64_t>> v) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    uint64_t total = 0, acc = 0;
    for (const auto& e : v) total += e.second;
    for (const auto& e : v) {
        acc += e.second;
        if (acc * 2 >= total) return e.first;
    }
    return v.back().first;
}

using StateMap = std::vector<std::pair<std::string, std::string>>;

StateMap read_state(const std::string& path) {
    StateMap s;
    std::ifstream f(path, std::ios::binary);
    for (std::string line; f && std::getline(f, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t eq = line.find('=');
        if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
        s.push_back({line.substr(0, eq), line.substr(eq + 1)});
    }
    return s;
}

std::string state_get(const StateMap& s, const char* key) {
    for (const auto& [k, v] : s)
        if (k == key) return v;
    return "";
}

void write_state(const std::string& verdict, const std::string& why, double median_fps, double gpu_busy_ms, double host_share, bool pending = false) {
    const std::string line = verdict + "|" + why + (pending ? "|pending" : "");
    if (line == g_d.written) return;
    g_d.written = line;
    std::ofstream f(g_d.state_path, std::ios::binary | std::ios::trunc);
    if (!f) {
        NXLOG_W(kTag, "pool residency detector: cannot write %s", g_d.state_path.c_str());
        return;
    }
    char b[512];
    std::snprintf(b, sizeof b,
                  "# pool residency detector (log only: nothing reads this to change what runs yet)\nversion=1\ngpu=%s\nvram_mib=%llu\nverdict=%s\nwhy=%s\n"
                  "world_s=%.0f\ngpu_bound_share=%.2f\nmedian_fps=%.1f\nbaseline_gpu_busy_ms=%.2f\nhost_share=%.3f\nhot_max_mib=%llu\ncap_events=%llu\napplied=%d\n"
                  "selfcheck_pending=%d\n",
                  g_d.hw.gpu.c_str(), static_cast<unsigned long long>(g_d.hw.vram >> 20), verdict.c_str(), why.c_str(), g_d.world_s,
                  g_d.world_s > 0 ? g_d.gpu_s / g_d.world_s : 0.0, median_fps, gpu_busy_ms, host_share, static_cast<unsigned long long>(g_d.hot_max >> 20),
                  static_cast<unsigned long long>(g_d.cap_events), g_d.self_check && verdict == "on" ? 1 : 0, pending ? 1 : 0);
    f << b;
    NXLOG_I(kTag, "pool residency detector: verdict '%s' written to %s (log only: the next start does not apply it yet)", verdict.c_str(), g_d.state_path.c_str());
}

void on_period(const perf::Period& p) {
    Detector& d = g_d;
    if (!d.active.load(std::memory_order_relaxed)) return;
    std::lock_guard<std::mutex> lk(d.mu);
    const uint64_t w = d.world_subs.load(std::memory_order_relaxed), l = d.loading_subs.load(std::memory_order_relaxed);
    const uint64_t dw = w - d.last_world, dl = l - d.last_loading;
    d.last_world = w;
    d.last_loading = l;
    const int64_t c = d.copy_binds.load(std::memory_order_relaxed), h = d.pool_binds.load(std::memory_order_relaxed);
    const int64_t dc = std::max<int64_t>(0, c - d.last_copy), dh = std::max<int64_t>(0, h - d.last_pool);
    d.last_copy = c;
    d.last_pool = h;
    const uint64_t rel = d.released.load(std::memory_order_relaxed);
    const uint64_t drel = rel - d.last_released;
    d.last_released = rel;
    const uint64_t hot = d.hot.load(std::memory_order_relaxed);
    const bool starved = d.starved.load(std::memory_order_relaxed);
    const bool world = p.free && dw && !dl;
    const double share = dc + dh ? static_cast<double>(dh) / static_cast<double>(dc + dh) : 0.0;
    if (world) {
        d.world_s += p.seconds;
        if (p.gpu_bound) d.gpu_s += p.seconds;
        d.medians.push_back({p.median_ms, p.free});
        if (p.gpu_ms >= 0) d.gpu_ms.push_back({p.gpu_ms, p.free});
        d.sum_copy += dc;
        d.sum_pool += dh;
        d.hot_max = std::max(d.hot_max, hot);
        if (drel || starved) ++d.cap_events;
    }
    const double med_ms = weighted_median(d.medians), med_fps = med_ms > 0 ? 1000.0 / med_ms : 0.0;
    const double gpu_share = d.world_s > 0 ? d.gpu_s / d.world_s : 0.0;
    const double all_share = d.sum_copy + d.sum_pool ? static_cast<double>(d.sum_pool) / static_cast<double>(d.sum_copy + d.sum_pool) : 0.0;
    const double gpu_med = weighted_median(d.gpu_ms);
    char gpu_txt[32];
    if (p.gpu_ms >= 0) std::snprintf(gpu_txt, sizeof gpu_txt, "%.1f ms", p.gpu_ms);
    else std::snprintf(gpu_txt, sizeof gpu_txt, "n/a");
    if (d.self_check) {     // an applied verdict: keep it only when the GPU got faster and nothing fell back
        std::string verdict = "checking", why;
        if (!d.fallback.empty()) { verdict = "off"; why = "self-check: " + d.fallback; }
        else if (d.world_s >= kWorldSeconds && gpu_med > 0) {
            const bool gain = gpu_med <= d.baseline_ms * kMinGain;
            verdict = gain ? "on" : "off";
            why = gain ? "self-check: GPU busy down from the baseline" : "self-check: no gain over the baseline";
        }
        NXLOG_I(kTag, "pool residency detector: self-check period %.1f s %s (GPU %s); so far in-world %.0f of %.0f s, GPU busy %.2f ms against a baseline of %.2f ms "
                "-> %s%s%s", p.seconds, world ? "in-world" : "not in-world", gpu_txt, d.world_s, kWorldSeconds, gpu_med, d.baseline_ms, verdict.c_str(),
                why.empty() ? "" : ": ", why.c_str());
        if (verdict != "checking") write_state(verdict, why, med_fps, d.baseline_ms, all_share);
        return;
    }
    std::string verdict = "collecting", why;
    if (d.world_s >= kWorldSeconds) {
        const bool host_heavy = all_share >= kHostShare || d.hot_max >= kHotBytes || d.cap_events > 0;
        if (gpu_share < kGpuBoundShare) { verdict = "off"; why = "not GPU-bound most of the time"; }
        else if (med_fps >= kMaxFps) { verdict = "off"; why = "fast enough already"; }
        else if (!host_heavy) { verdict = "off"; why = "the draws read little from host memory"; }
        else { verdict = "on"; why = "GPU-bound, slow, and the draws read host memory"; }
    }
    NXLOG_I(kTag, "pool residency detector: period %.1f s %s (%llu free frames, median %.1f ms, GPU %s, %s; pool reads %.1f%% of %lld, hot %llu KiB, cap events "
            "%llu%s); so far in-world %.0f of %.0f s, GPU-bound %.0f%%, median %.1f fps, GPU busy %.1f ms, pool reads %.1f%%, hot at most %llu MiB, cap events %llu -> "
            "%s%s%s (log only)",
            p.seconds, world ? "in-world" : (dl ? "loading" : (!p.free ? "no free frames" : "not in-world")), static_cast<unsigned long long>(p.free), p.median_ms,
            gpu_txt, p.gpu_bound ? "GPU-bound" : "not GPU-bound",
            share * 100.0, static_cast<long long>(dc + dh), static_cast<unsigned long long>(hot >> 10), static_cast<unsigned long long>(drel), starved ? ", cap used up" : "",
            d.world_s, kWorldSeconds, gpu_share * 100.0, med_fps, gpu_med, all_share * 100.0, static_cast<unsigned long long>(d.hot_max >> 20),
            static_cast<unsigned long long>(d.cap_events), verdict == "on" ? "would turn the residency on at the next start" :
            verdict == "off" ? "would keep it off" : "collecting", why.empty() ? "" : ": ", why.c_str());
    if (verdict != "collecting") write_state(verdict, why, med_fps, gpu_med, all_share);
}

// The hardware gate: empty when it passes, else why not.
std::string hw_gate(const DetectHw& hw) {
    if constexpr (facts::kPhone) return "a phone";
#if defined(__APPLE__)
    return "a Mac (unified memory)";
#endif
    if (!hw.discrete) return "not a discrete GPU";
    if (hw.rebar) return "resizable BAR is on";
    if (hw.vram > kMaxVram) return "over 8 GiB of video memory";
    if (!hw.sparse) return "no sparse buffers (or [nvn] mirror_sparse = off)";
    if (!hw.copies_on) return "the device-local copies are off";
    if (hw.split) return "[nvn] gpu_split is on";
    return "";
}

}  // namespace

void detect_start(const DetectHw& hw, const std::string& setting, bool residency_running) {
    if (setting != "auto") {
        NXLOG_I(kTag, "pool residency detector: skipped ([nvn] pool_residency = %s: the player's setting wins)", setting.c_str());
        return;
    }
    const std::string no = hw_gate(hw);
    if (!no.empty()) {
        NXLOG_I(kTag, "pool residency detector: not eligible: %s (log only)", no.c_str());
        return;
    }
    {
        std::lock_guard<std::mutex> lk(g_d.mu);
        g_d.hw = hw;
        g_d.state_path = config_get_str("nvn", "pool_residency_state", "pool_residency.state");
        const StateMap st = read_state(g_d.state_path);
        const std::string prev = state_get(st, "verdict");
        const bool applied = state_get(st, "applied") == "1" && prev == "on";
        g_d.baseline_ms = std::atof(state_get(st, "baseline_gpu_busy_ms").c_str());
        if (applied && state_get(st, "selfcheck_pending") == "1") {     // the last self-check session never ended: a device loss or a crash
            g_d.fallback = "the previous session with the residency ended before its self-check";
            write_state("off", "self-check: " + g_d.fallback, 0, g_d.baseline_ms, 0);
            NXLOG_W(kTag, "pool residency detector: %s: verdict set back to off", g_d.fallback.c_str());
            return;
        }
        g_d.self_check = applied && residency_running && g_d.baseline_ms > 0;
        if (g_d.self_check) {
            write_state("on", "self-check running", 0, g_d.baseline_ms, 0, true);
            NXLOG_I(kTag, "pool residency detector: self-check of the applied verdict for %.0f s of in-world play against a GPU busy baseline of %.2f ms",
                    kWorldSeconds, g_d.baseline_ms);
        } else {
            NXLOG_I(kTag, "pool residency detector: hardware eligible (%s, %llu MiB of video memory, resizable BAR off, sparse buffers); collecting in-world "
                    "evidence for %.0f s (log only; earlier verdict: %s)", hw.gpu.c_str(), static_cast<unsigned long long>(hw.vram >> 20), kWorldSeconds,
                    prev.empty() ? "none" : prev.c_str());
        }
    }
    g_d.active.store(true, std::memory_order_release);
    perf::set_period_listener(on_period);
}

void detect_note_fallback(const char* why) {
    if (!g_d.active.load(std::memory_order_relaxed)) return;
    std::lock_guard<std::mutex> lk(g_d.mu);
    if (g_d.fallback.empty()) g_d.fallback = why;
}

bool detect_active() { return g_d.active.load(std::memory_order_relaxed); }

void detect_note_submit(bool loading) { (loading ? g_d.loading_subs : g_d.world_subs).fetch_add(1, std::memory_order_relaxed); }

void detect_note_pool(int64_t copy_binds, int64_t pool_binds, uint64_t hot_bytes, uint64_t released, bool starved) {
    g_d.copy_binds.store(copy_binds, std::memory_order_relaxed);
    g_d.pool_binds.store(pool_binds, std::memory_order_relaxed);
    g_d.hot.store(hot_bytes, std::memory_order_relaxed);
    g_d.released.store(released, std::memory_order_relaxed);
    g_d.starved.store(starved, std::memory_order_relaxed);
}

}  // namespace nxrt::nvn::be::gpu::pool_detail
