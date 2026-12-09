// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client write wall (pkp_terminal_wall.h).
#include "world/terminal/pkp_terminal_wall.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/dispatch.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "nxrt/write_watch.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::terminal::wall {
namespace {

namespace L = layout;
namespace ww = nxrt::mem::ww;
using proto::kTag;

constexpr uint64_t kPage = 0x1000;
constexpr uint64_t kAllocGran = 0x10000;
constexpr uint64_t kSaveRootSize = 0x171b4e0;   // single contiguous allocation in 0x22f520

constexpr uint64_t kDigSpotReward = 0x980ca0;   // non-A1 side effect inside SetBlock (0x137e20)

thread_local int g_owner_depth = 0;

struct State {
    uint64_t base = 0;
    Mode mode = Mode::Census;
    uint64_t root = 0;
    ww::Region* region = nullptr;
    uint64_t first_page = 0;      // interior pages [first_page, first_page + armed_pages) avoiding unaligned heap boundary pages
    uint64_t armed_pages = 0;
    void* alias_view = nullptr;   // dual-mapped RW private view when heap_has_section()
    uint64_t alias_base_off = 0;  // heap offset of alias_view[0]
    uint64_t alias_size = 0;
    bool is_armed = false;
    std::atomic<uint64_t> violations{0};
    std::mutex log_mu;
    std::unordered_map<uint64_t, uint64_t> seen;  // key = (page << 24) ^ (guest_fn & 0xffffff) -> hit count
    std::vector<uint64_t> written_scratch;
};

State& st() {
    static State s;
    return s;
}

const char* mode_name(Mode m) {
    switch (m) {
        case Mode::Census: return "census (log-only + re-arm)";
        case Mode::HardFail: return "hard-fail (abort)";
        case Mode::DetectLog: return "detect-and-log";
    }
    return "?";
}

const char* domain_of(uint32_t off) {
    for (const L::WorldDomain& d : L::kWorldDomains)
        if (off >= d.from && off < d.to) return d.name;
    if (off >= 0x13d3a60 && off < 0x13d4920) return "m_systemSave";
    return "unmapped";
}

ww::FaultAction on_write_fault(uint64_t addr, uint64_t host_rip, void*) {
    if (g_owner_depth > 0) return ww::FaultAction::Release;
    State& s = st();
    const uint64_t count = s.violations.fetch_add(1, std::memory_order_relaxed) + 1;
    const uint64_t guest_fn = nxrt::guest_function_of(host_rip);
    const uint64_t fn_rel = (guest_fn && s.base && guest_fn >= s.base) ? (guest_fn - s.base) : guest_fn;
    const uint32_t r_off = (s.root && addr >= s.root) ? static_cast<uint32_t>(addr - s.root) : 0;
    const char* dom = domain_of(r_off);

    bool should_log = true;
    uint64_t hits = 1;
    {
        std::lock_guard<std::mutex> lk(s.log_mu);
        const uint64_t key = ((addr >> 12) << 24) ^ (fn_rel & 0xffffffull);
        hits = ++s.seen[key];
        if (s.mode == Mode::DetectLog) should_log = (hits == 1);
        else if (s.mode == Mode::Census) should_log = (hits <= 5 || hits % 100 == 0);
    }

    if (should_log) {
        NXLOG_E(kTag, "write-wall VIOLATION #%llu [%s]: write to R+0x%x (%s, addr 0x%llx) from main+0x%llx (host RIP 0x%llx, hit #%llu)",
                static_cast<unsigned long long>(count), mode_name(s.mode), r_off, dom,
                static_cast<unsigned long long>(addr), static_cast<unsigned long long>(fn_rel),
                static_cast<unsigned long long>(host_rip), static_cast<unsigned long long>(hits));
        if (s.mode == Mode::HardFail) {
            nxrt::log_flush();
            std::abort();
        }
    }

    return s.mode == Mode::HardFail ? ww::FaultAction::Abort : ww::FaultAction::Release;
}

// Non-A1 dig-spot/drop/sound trigger inside SetBlock (0x137e20): never run on terminal client.
int on_dig_spot_reward(::Ctx*, uint64_t, void*) { return 1; }

void tear_down_region() {
    State& s = st();
    if (s.region) {
        ww::set_write_fault_handler(s.region, nullptr, nullptr);
        ww::region_destroy(s.region);
        s.region = nullptr;
    }
    if (s.alias_view) {
        nxrt::mem::heap_private_view_unmap(s.alias_view);
        s.alias_view = nullptr;
        s.alias_base_off = 0;
        s.alias_size = 0;
    }
    s.root = 0;
    s.first_page = 0;
    s.armed_pages = 0;
    s.is_armed = false;
}

void arm_save_root(uint64_t root) {
    State& s = st();
    tear_down_region();
    s.root = root;
    const uint64_t align_rem = root & (kPage - 1);
    const uint64_t end = root + kSaveRootSize;
    const uint64_t end_rem = end & (kPage - 1);

    s.region = ww::region_create(root, kSaveRootSize);
    if (!s.region) {
        NXLOG_W(kTag, "write-wall: region_create(R=0x%llx, size=0x%llx) failed",
                static_cast<unsigned long long>(root), static_cast<unsigned long long>(kSaveRootSize));
        return;
    }
    ww::set_write_fault_handler(s.region, &on_write_fault, nullptr);

    // Map dual-mapped RW alias view on section-backed heaps (Windows/macOS) for zero-churn apply writes.
    if (nxrt::mem::heap_has_section() && root >= nxrt::mem::kHeapBase) {
        nxrt::mem::heap_materialize(root, kSaveRootSize);
        const uint64_t heap_off = root - nxrt::mem::kHeapBase;
        const uint64_t view_off = heap_off & ~(kAllocGran - 1);
        const uint64_t view_end = (heap_off + kSaveRootSize + kAllocGran - 1) & ~(kAllocGran - 1);
        const uint64_t view_sz = view_end - view_off;
        s.alias_view = nxrt::mem::heap_private_view(view_off, view_sz);
        if (s.alias_view) {
            s.alias_base_off = view_off;
            s.alias_size = view_sz;
        }
    }

    // Protect all fully-interior 4 KiB pages of R (skip partial head/tail boundary pages if R is not 4 KiB-aligned).
    const uint64_t reg_base = ww::region_base(s.region);
    const uint64_t first_interior = (root + kPage - 1) & ~(kPage - 1);
    const uint64_t last_interior_end = end & ~(kPage - 1);
    if (last_interior_end > first_interior) {
        s.first_page = (first_interior - reg_base) / kPage;
        s.armed_pages = (last_interior_end - first_interior) / kPage;
        s.is_armed = ww::arm(s.region, s.first_page, s.armed_pages);
    }

    NXLOG_I(kTag, "write-wall: ARMED [%s] on R=0x%llx (R&0xFFF=0x%llx, end&0xFFF=0x%llx, %llu interior pages, alias=%s)",
            mode_name(s.mode), static_cast<unsigned long long>(root), static_cast<unsigned long long>(align_rem),
            static_cast<unsigned long long>(end_rem), static_cast<unsigned long long>(s.armed_pages),
            s.alias_view ? "dual-map RW" : "owner_write fallback");
}

}  // namespace

void install(HookSet& hooks, uint64_t base, Mode mode) {
    State& s = st();
    tear_down_region();
    s.base = base;
    s.mode = mode;
    s.violations.store(0, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lk(s.log_mu);
        s.seen.clear();
    }
    hooks.add_entry(base + kDigSpotReward, &on_dig_spot_reward);
    NXLOG_I(kTag, "write-wall: installed [%s] (0x980ca0 cut)", mode_name(mode));
}

void remove() {
    State& s = st();
    const uint64_t v = s.violations.load(std::memory_order_relaxed);
    if (s.base)
        NXLOG_I(kTag, "write-wall: removed (%llu total violations)", static_cast<unsigned long long>(v));
    tear_down_region();
    s.base = 0;
}

void game_frame(bool stage_up) {
    State& s = st();
    if (!s.base) return;
    const uint64_t root = guest::deref(s.base + L::kSaveRoot);
    if (!stage_up || !root) {
        if (s.region) {
            NXLOG_I(kTag, "write-wall: stage down, disarming R");
            tear_down_region();
        }
        return;
    }
    if (!s.region || s.root != root) {
        arm_save_root(root);
        return;
    }
    if (s.is_armed) {
        s.written_scratch.clear();
        ww::take_written(s.region, s.written_scratch);
        for (uint64_t pg : s.written_scratch) {
            if (pg >= s.first_page && pg < s.first_page + s.armed_pages)
                ww::arm(s.region, pg, 1);
        }
    }
}

OwnerScope::OwnerScope() { ++g_owner_depth; }
OwnerScope::~OwnerScope() { --g_owner_depth; }

bool write_save(uint64_t root, uint32_t off, const void* data, size_t len) {
    State& s = st();
    if (!root || root != s.root || !data || len == 0 || static_cast<uint64_t>(off) + len > kSaveRootSize) return false;
    if (s.alias_view) {
        const uint64_t heap_off = (s.root - nxrt::mem::kHeapBase) + off;
        const uint64_t delta = heap_off - s.alias_base_off;
        if (delta + len <= s.alias_size) {
            std::memcpy(static_cast<uint8_t*>(s.alias_view) + delta, data, len);
            return true;
        }
    }
    if (s.region && s.is_armed) {
        const uint64_t reg_base = ww::region_base(s.region);
        const uint64_t addr = s.root + off;
        const uint64_t p0 = (addr - reg_base) / kPage;
        const uint64_t p1 = (addr + len - 1 - reg_base) / kPage;
        const uint64_t count = p1 - p0 + 1;
        const uint64_t opened = ww::owner_write_begin(s.region, p0, count);
        std::memcpy(reinterpret_cast<void*>(addr), data, len);
        if (opened > 0) ww::owner_write_end(s.region, p0, opened);
        return true;
    }
    std::memcpy(reinterpret_cast<void*>(s.root + off), data, len);
    return true;
}

uint64_t violation_count() { return st().violations.load(std::memory_order_relaxed); }
bool armed() { return st().is_armed; }

}  // namespace nxrt::games::pkp::world::terminal::wall
