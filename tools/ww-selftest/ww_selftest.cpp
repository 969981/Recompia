// SPDX-License-Identifier: GPL-3.0-or-later
// ww_selftest.cpp: a standalone check of the write tracker's host-page rounding (runtime/src/mem/write_watch.cpp, nvn_pool_track.cpp).
// Like tools/android/fiber-selftest it is in no build: it compiles the real source, and supplies a synthetic OS and
// heap under it. Only the pieces the two sources call are implemented (SRWLOCK, VirtualProtect/VirtualQuery, GetSystemInfo, the VEH
// registration, config/gauge/log/lazy/heap stubs). Nothing here takes a real CPU fault: the "host page" the tracker rounds to is set
// with mem::ww::set_host_pages(), and VirtualProtect updates a guest-granular protection table exactly as the POSIX shim's
// host_page_protect does -- a whole host page is writable as a unit however coarse the request was, so a test can ask whether a CPU write
// to a page would fault (host page read-only -> it faults and the tracker marks it written; host page writable -> it lands silently).
// The 16 KiB cases therefore run on a 4 KiB machine, and a real 16 KiB machine runs the same checks unchanged.
//
// Build and run (from the repository root, any Linux, macOS or ARM machine; the page size is injected):
//   mkdir -p build/ww   (run from the repository root)
//   clang++ -std=c++20 -O1 -pthread \
//       -I runtime/include -I runtime/src/os/compat -I runtime/src/os -I runtime/src/mem -I runtime/src/gfx/nvn \
//       runtime/src/mem/write_watch.cpp runtime/src/gfx/nvn/nvn_pool_track.cpp tools/ww-selftest/ww_selftest.cpp \
//       -o build/ww/ww_selftest
//   build/ww/ww_selftest      # one line per case, "ww selftest: ok" and exit 0, or the failed cases and exit 1
#include <windows.h>

#include "nxrt/write_watch.h"
#include "nxrt/config.h"
#include "nxrt/gauge.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "lazy_commit.h"

#include <pthread.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <vector>

#include "nvn_pool_track.h"

// ---- the nxrt surface the two sources call (stubbed) --------------------------------------------------------------
namespace nxrt {
bool config_get_bool(const char*, const char*, bool def) { return def; }
void gauge_register(const char*, std::function<int64_t()>) {}
void gauge_unregister(const char*) {}
uint64_t hitch_ticks() { return 0; }
void hitch_phase_add(int, uint64_t) {}
bool log_enabled(LogLevel) { return false; }
void logf(LogLevel, const char*, const char*, ...) {}
namespace mem {
bool heap_exists() { return true; }
uint64_t heap_reserved() { return (uint64_t)1 << 30; }
void heap_alias_ranges(std::vector<std::pair<uint64_t, uint64_t>>&) {}
namespace lazy {
void materialize(const void*, uint64_t) {}
}  // namespace lazy
}  // namespace mem
}  // namespace nxrt

// ---- SRWLOCK over pthread_rwlock ---------------------------------------------------------------------------------
namespace {
struct RwImpl { pthread_rwlock_t l; };
pthread_mutex_t g_rw_init = PTHREAD_MUTEX_INITIALIZER;
pthread_rwlock_t* rw_of(SRWLOCK* s) {
    if (!s->impl) {
        pthread_mutex_lock(&g_rw_init);
        if (!s->impl) {
            auto* r = new RwImpl;
            // Writer-preferring: the tracker's contract is that a page's bit and its protection change together, which needs the exclusive
            // holder (arm/owner_write_begin) to actually get the lock beside continuous shared holders (release/faults). glibc's default
            // lets readers starve a writer, which the Windows SRWLOCK does not do here.
            pthread_rwlockattr_t attr;
            pthread_rwlockattr_init(&attr);
#if defined(__linux__) && defined(PTHREAD_RWLOCK_PREFER_WRITER_NONRECURSIVE_NP)
            pthread_rwlockattr_setkind_np(&attr, PTHREAD_RWLOCK_PREFER_WRITER_NONRECURSIVE_NP);
#endif
            pthread_rwlock_init(&r->l, &attr);
            pthread_rwlockattr_destroy(&attr);
            s->impl = r;
        }
        pthread_mutex_unlock(&g_rw_init);
    }
    return &static_cast<RwImpl*>(s->impl)->l;
}
}  // namespace
void InitializeSRWLock(PSRWLOCK) {}
void AcquireSRWLockExclusive(PSRWLOCK s) { pthread_rwlock_wrlock(rw_of(s)); }
void ReleaseSRWLockExclusive(PSRWLOCK s) { pthread_rwlock_unlock(rw_of(s)); }
void AcquireSRWLockShared(PSRWLOCK s) { pthread_rwlock_rdlock(rw_of(s)); }
void ReleaseSRWLockShared(PSRWLOCK s) { pthread_rwlock_unlock(rw_of(s)); }
PVOID AddVectoredExceptionHandler(ULONG, PVECTORED_EXCEPTION_HANDLER) { return reinterpret_cast<PVOID>(1); }   // no real faults here
ULONG RemoveVectoredExceptionHandler(PVOID) { return 0; }

// ---- the synthetic address space: guest pages [0, kPages) above kHeapBase -----------------------------------------
namespace {

using namespace nxrt::mem;
using ww::Region;

constexpr uint64_t kPages = 4096;                 // guest 4 KiB pages the fake heap offers
uint8_t g_guest_prot[kPages];                     // last protection VirtualProtect asked for, per guest page (the shim's guest table)
bool g_guest_committed[kPages];                   // MEM_COMMIT
// The processor checks a page's protection and writes to it in one step. Whoever changes or reads the table above does it under this lock, and
// a simulated write holds it from the check to the store, so no protection change falls between the two.
std::shared_mutex g_mmu;
std::atomic<uint64_t> g_protect_calls{0};         // VirtualProtect calls (tests check protection changes coalesce to host pages)

uint64_t host_n() { return ww::host_pages_now(); }
uint64_t guest_of(uint64_t addr) { return (addr - kHeapBase) / kPage; }
bool writeable_prot(uint8_t p) {
    p &= 0xff;
    return p == PAGE_READWRITE || p == PAGE_WRITECOPY || p == PAGE_EXECUTE_READWRITE || p == PAGE_EXECUTE_WRITECOPY;
}
uint64_t host_first_of(uint64_t g) { const uint64_t n = host_n(); return g & ~(n - 1); }
uint64_t host_len_of(uint64_t g) { const uint64_t n = host_n(); const uint64_t f = host_first_of(g); return std::min<uint64_t>(n, kPages - f); }
// The host protection of a guest page: the union (most permissive) of the committed guest pages on its host page -- what the shim
// actually mprotects. A guest page is writable when its whole host page is, however coarse the VirtualProtect request was.
bool host_writable(uint64_t g) {
    const uint64_t f = host_first_of(g), n = host_len_of(g);
    for (uint64_t q = f; q < f + n; ++q)
        if (g_guest_committed[q] && writeable_prot(g_guest_prot[q])) return true;
    return false;
}

void reset_heap() {
    // Nothing is committed to begin with; the region under test commits exactly its own pages. A host page's writable set is then the
    // committed guest pages on it, so host_writable() models the shim's union without a never-allocated neighbour forcing it writable.
    for (uint64_t g = 0; g < kPages; ++g) { g_guest_committed[g] = false; g_guest_prot[g] = PAGE_READWRITE; }
}
void commit_range(uint64_t npages) {
    for (uint64_t g = 0; g < npages && g < kPages; ++g) g_guest_committed[g] = true;
}
Region* make_region(uint64_t npages) {
    reset_heap();
    commit_range(npages);
    return ww::region_create(kHeapBase, npages * kPage);
}
uint64_t page_addr(uint64_t g) { return kHeapBase + g * kPage; }

// Simulate the CPU writing one guest page: `store` is the write itself. A write faults (and the tracker marks the page written) exactly when the host page is
// read-only, i.e. when the page is genuinely armed: before_os_write goes through the same release_page the fault handler does. A write
// to a host page that is writable lands silently and the tracker is told nothing -- which is the loss the fix must prevent.
template <typename Store> void cpu_write(uint64_t g, Store store) {
    for (;;) {
        {
            std::shared_lock<std::shared_mutex> mmu(g_mmu);
            if (host_writable(g)) {
                store();
                return;
            }
        }
        ww::before_os_write(reinterpret_cast<const void*>(page_addr(g)), kPage);   // the fault; then the instruction runs again
    }
}
void cpu_write(uint64_t g) { cpu_write(g, [] {}); }

int g_failures = 0;
void check(bool ok, const char* what) {
    if (!ok) std::fprintf(stderr, "  FAILED: %s\n", what);
    else std::printf("  ok: %s\n", what);
    if (!ok) ++g_failures;
}
bool reported(const std::vector<uint64_t>& w, uint64_t g) { return std::find(w.begin(), w.end(), g) != w.end(); }

}  // namespace

// ---- the OS calls the tracker makes, over the synthetic table (global scope: write_watch.cpp links against these) --------------
// VirtualProtect records the requested protection per guest page (the shim's guest-granular table, what VirtualQuery then reports); it
// does not apply the host-page union -- host_writable() models what the shim actually mprotects, and cpu_write() faults on that. The
// page size GetSystemInfo reports is 4 KiB, so with set_host_pages(0) the tracker sees host_pages() == 1, as on a 4 KiB machine.
BOOL VirtualProtect(LPVOID addr, SIZE_T size, DWORD protect, PDWORD old_protect) {
    using namespace nxrt::mem;
    g_protect_calls.fetch_add(1, std::memory_order_relaxed);
    std::unique_lock<std::shared_mutex> mmu(g_mmu);
    const uint64_t g0 = guest_of(reinterpret_cast<uint64_t>(addr)), gn = size / kPage;
    if (old_protect) *old_protect = (g0 < kPages) ? g_guest_prot[g0] : PAGE_READWRITE;
    for (uint64_t i = 0; i < gn && g0 + i < kPages; ++i) g_guest_prot[g0 + i] = static_cast<uint8_t>(protect & 0xff);
    return TRUE;
}
SIZE_T VirtualQuery(LPCVOID addr, MEMORY_BASIC_INFORMATION* mbi, SIZE_T len) {
    using namespace nxrt::mem;
    if (len < sizeof *mbi) return 0;
    std::shared_lock<std::shared_mutex> mmu(g_mmu);
    const uint64_t g = guest_of(reinterpret_cast<uint64_t>(addr));
    std::memset(mbi, 0, sizeof *mbi);
    if (g >= kPages) { mbi->BaseAddress = reinterpret_cast<LPVOID>(reinterpret_cast<uintptr_t>(addr)); mbi->State = MEM_FREE; return sizeof *mbi; }
    const uint8_t p = g_guest_prot[g];
    const bool com = g_guest_committed[g];
    uint64_t e = g + 1;   // a run of equal committed/protection guest pages, as the shim coalesces them
    while (e < kPages && g_guest_prot[e] == p && g_guest_committed[e] == com) ++e;
    mbi->BaseAddress = reinterpret_cast<LPVOID>(kHeapBase + g * kPage);
    mbi->AllocationBase = mbi->BaseAddress;
    mbi->AllocationProtect = PAGE_READWRITE;
    mbi->RegionSize = static_cast<SIZE_T>((e - g) * kPage);
    mbi->State = com ? MEM_COMMIT : MEM_FREE;
    mbi->Protect = p;
    mbi->Type = MEM_PRIVATE;
    return sizeof *mbi;
}
void GetSystemInfo(LPSYSTEM_INFO si) { std::memset(si, 0, sizeof *si); si->dwPageSize = 4096; si->dwAllocationGranularity = 4096; }
void GetNativeSystemInfo(LPSYSTEM_INFO si) { GetSystemInfo(si); }
void Sleep(DWORD) {}
ULONGLONG GetTickCount64(void) { return 0; }

// ---- cases -------------------------------------------------------------------------------------------------------
namespace {

// (1) write page 1, arm page 0: page 1 stays not valid and its write is still reported.
void case_neighbor_not_validated() {
    ww::set_host_pages(4);                       // pretend a 16 KiB host page = 4 guest pages
    Region* r = make_region(8);
    check(r != nullptr, "neighbor: region created");

    check(ww::arm(r, 0, 4), "neighbor: arm all four pages");   // owner copied all four
    cpu_write(1);                                             // the CPU writes guest page 1 (faults: host read-only)
    std::vector<uint64_t> w;
    ww::take_written(r, w);
    check(reported(w, 1), "neighbor: page 1 write reported");

    // The owner re-copies and re-arms only guest page 0. Guest page 1 shares its host page; arming page 0 must not make page 1 valid
    // again -- nobody copied it since it was written.
    check(ww::arm(r, 0, 1), "neighbor: arm page 0 again");
    check(ww::page_valid(r, 0), "neighbor: page 0 valid after its own arm");
    check(!ww::page_valid(r, 1), "neighbor: page 1 NOT valid (armed a neighbour, not it)");
    // its write must still be reported: page 1 was written and not re-copied, and a fresh write must not be swallowed by the neighbour arm.
    cpu_write(1);
    ww::take_written(r, w);
    check(reported(w, 1), "neighbor: page 1 write still reported after arming the neighbour");

    ww::region_destroy(r);
    ww::set_host_pages(0);
}

// (2) arm two separate pages of one host page: both current, the untouched ones not, one host page protected.
void case_two_pages_one_host() {
    ww::set_host_pages(4);
    Region* r = make_region(8);
    const uint64_t calls0 = g_protect_calls.load();
    check(ww::arm(r, 0, 1), "two-pages: arm page 0");
    check(ww::arm(r, 2, 1), "two-pages: arm page 2");
    check(ww::page_valid(r, 0) && ww::page_valid(r, 2), "two-pages: pages 0 and 2 valid");
    check(!ww::page_valid(r, 1) && !ww::page_valid(r, 3), "two-pages: pages 1 and 3 not valid");
    // The whole host page is armed (read-only): its other guest pages cannot be writable while a page on it is valid.
    check(ww::all_armed(r, 0, 4), "two-pages: whole host page armed");
    // Coalescing: re-arming the second page of an already read-only host page does not multiply protection changes.
    check(g_protect_calls.load() - calls0 <= 4, "two-pages: few protection changes for one host page");

    ww::region_destroy(r);
    ww::set_host_pages(0);
}

// (3) a write during a landing to a neighbour of the landed page: never lost through a stale currentness.
void case_landing_neighbour() {
    ww::set_host_pages(4);
    Region* r = make_region(8);
    check(ww::arm(r, 0, 4), "landing: arm all four pages");
    // The landing wants to keep the first two pages current. Guest pages 2 and 3 share that host page and the landing does not compare
    // them, so owner_write_begin must not leave the host page writable with pages 2 and 3 still armed and valid.
    const uint64_t n = ww::owner_write_begin(r, 0, 2);
    if (n) {
        // it made a run writable: the whole host page is writable now, so no page of it (0..3) may still be valid.
        bool none_valid = !ww::page_valid(r, 0) && !ww::page_valid(r, 1) && !ww::page_valid(r, 2) && !ww::page_valid(r, 3);
        check(none_valid, "landing: no page of the writable host page left valid");
        check(!host_writable(0) || !ww::page_valid(r, 2), "landing: neighbour not armed while host writable");
    } else {
        // it refused: the caller takes the ordinary before_os_write path, which releases the whole host page and counts it written.
        ww::before_os_write(reinterpret_cast<const void*>(page_addr(0)), 2 * kPage);
        check(!host_writable(0) || (!ww::page_valid(r, 2) && !ww::page_valid(r, 3)), "landing: refused run leaves no valid page writable");
    }
    // A CPU write to the neighbour lands either way and is not lost: it faults if the host page is read-only, or the neighbour was already
    // counted written by the begin.
    cpu_write(2);
    std::vector<uint64_t> w;
    ww::take_written(r, w);
    check(reported(w, 2), "landing: neighbour write during the window reported");
    ww::owner_write_end(r, 0, n ? n : 1);   // re-arm whatever the run was (a 0-length run re-arms one page harmlessly)
    ww::region_destroy(r);
    ww::set_host_pages(0);
}

// (4) guards beside armed pages: guarding one host page leaves the neighbour alone, and an arm() that reaches a guarded host page fails
// as a whole without arming or validating anything.
void case_guards_beside_armed() {
    ww::set_host_pages(4);
    Region* r = make_region(8);
    check(ww::arm(r, 0, 4), "guard: arm host page A (0..3)");
    check(ww::arm(r, 4, 4), "guard: arm host page B (4..7)");
    check(ww::guard(r, 4, 4), "guard: guard host page B (armed)");
    // A stays armed and valid: guarding B must not reach across the host-page boundary into it.
    check(ww::all_armed(r, 0, 4) && ww::page_valid(r, 0) && ww::page_valid(r, 3), "guard: A untouched by guarding B");
    // An arm of a run that rounds into the guarded host page B fails entirely (B is NOACCESS, not read-write), and changes nothing.
    check(!ww::arm(r, 2, 4), "guard: arm spanning guarded B fails");
    check(ww::page_valid(r, 0) && ww::page_valid(r, 1), "guard: failed span left A valid (unchanged)");
    check(ww::all_armed(r, 0, 4), "guard: failed span left A armed (unchanged)");
    ww::unguard(r, 4, 4);
    ww::region_destroy(r);
    ww::set_host_pages(0);
}

// (5) a host page that is only partly in the region: the guest pages outside stay writable, so the whole host page does, and a CPU write to
// a page of the region would not fault. The tracker must not claim such a page; its owner copies it at every use.
void case_region_end_cuts_host() {
    ww::set_host_pages(4);
    reset_heap();
    commit_range(16);                            // the memory after the region is somebody else's, committed and writable
    Region* r = ww::region_create(kHeapBase, 6 * kPage);   // pages 0..5: the second host page holds only 4 and 5 of it
    check(r != nullptr, "end-cut: region created");
    ww::arm(r, 4, 2);
    cpu_write(4);
    check(!ww::page_valid(r, 4), "end-cut: a written page on the cut host page is not current");
    check(!ww::arm(r, 4, 1) && !ww::page_valid(r, 4), "end-cut: a page on the cut host page cannot be armed");
    check(ww::arm(r, 0, 4) && ww::page_valid(r, 3), "end-cut: the whole host page before it can");
    ww::region_destroy(r);
    auto* trk = nxrt::nvn::be::gpu::ptrack_create(reinterpret_cast<const uint8_t*>(kHeapBase), 6 * kPage);
    uint32_t gens[6];
    nxrt::nvn::be::gpu::ptrack_before_copy(trk, 0, 6, 1, gens);
    check(gens[0] && gens[3], "end-cut: ptrack tracks the pages it can");
    check(!gens[4] && !gens[5], "end-cut: ptrack copies the cut ones at every use");
    nxrt::nvn::be::gpu::ptrack_destroy(trk);
    ww::set_host_pages(0);
}

// (8) a region that does not start on a host page: groups are real host pages, not multiples counted from the region's start.
void case_region_starts_inside_host() {
    ww::set_host_pages(4);
    reset_heap();
    commit_range(16);
    Region* r = ww::region_create(kHeapBase + kPage, 8 * kPage);   // region page p is guest page p + 1: host pages {-,0,1,2} {3,4,5,6} {7,-,-,-}
    check(ww::arm(r, 3, 1), "start-cut: arm region page 3 (first of a whole host page)");
    check(!host_writable(4) && ww::all_armed(r, 3, 4), "start-cut: its real host page is read-only and armed");
    check(host_writable(1) && host_writable(8), "start-cut: the host pages beside it are not");
    check(ww::page_valid(r, 3) && !ww::page_valid(r, 4), "start-cut: only the armed page is valid");
    cpu_write(6);                                // region page 5: same host page
    check(!ww::page_valid(r, 3), "start-cut: a write to its neighbour releases it");
    std::vector<uint64_t> w;
    ww::take_written(r, w);
    check(reported(w, 5), "start-cut: and is reported");
    ww::arm(r, 0, 3);
    cpu_write(2);
    check(!ww::page_valid(r, 1), "start-cut: pages on the cut first host page are never current");
    ww::region_destroy(r);
    ww::set_host_pages(0);
}

// (9) read guards: the owner's newer bytes of one guest page keep the whole host page inaccessible, and whoever needs a neighbour brings them
// home first.
Region* g_guard_region = nullptr;
std::vector<uint64_t> g_fetched;
void guard_handler(uint64_t addr) {
    const uint64_t g = guest_of(addr);
    g_fetched.push_back(g);
    ww::unguard(g_guard_region, g, 1);
}
void case_guard_neighbours() {
    ww::set_host_pages(4);
    Region* r = make_region(8);
    g_guard_region = r;
    ww::set_guard_handler(guard_handler);
    const auto noaccess = [](uint64_t g) { return g_guest_prot[g] == PAGE_NOACCESS; };
    ww::arm(r, 0, 4);
    check(ww::guard(r, 1, 1) && ww::guard(r, 2, 1), "guards: guard pages 1 and 2");
    check(noaccess(0) && noaccess(3), "guards: their whole host page is inaccessible");
    ww::unguard(r, 1, 1);
    check(noaccess(1), "guards: and stays so while page 2 is guarded");
    g_fetched.clear();
    ww::before_os_read(reinterpret_cast<const void*>(page_addr(3)), kPage);   // the OS reads page 3
    check(g_fetched.size() == 1 && g_fetched[0] == 2, "guards: a read of page 3 fetches page 2");
    check(!noaccess(3) && !host_writable(3), "guards: then the host page is readable, still armed");
    ww::guard(r, 1, 1);
    check(ww::owner_write_begin(r, 3, 1) == 0, "guards: a landing beside a guarded page takes the ordinary way");
    check(noaccess(1), "guards: and leaves the guard in place");
    g_fetched.clear();
    ww::forget(page_addr(3), kPage, false);      // page 3 changes its mapping
    check(g_fetched.size() == 1 && g_fetched[0] == 1, "guards: a mapping change beside a guarded page fetches it, not drops it");
    check(!ww::page_valid(r, 3) && host_writable(3), "guards: the changed page is forgotten");
    ww::set_guard_handler(nullptr);
    ww::region_destroy(r);
    ww::set_host_pages(0);
}


// (5b) on a 4 KiB host page (host_pages() == 1) nothing rounds: arming a page never touches a neighbour and costs exactly one protection
// change per distinct run, so the fix adds no extra work on the machine the tracker was written for.
void case_4kib_no_regression() {
    ww::set_host_pages(1);
    Region* r = make_region(8);
    const uint64_t calls0 = g_protect_calls.load();
    check(ww::arm(r, 0, 1), "4KiB: arm page 0");
    check(ww::arm(r, 2, 1), "4KiB: arm page 2");
    check(ww::page_valid(r, 0) && ww::page_valid(r, 2), "4KiB: armed pages valid");
    check(!ww::page_valid(r, 1) && !ww::page_valid(r, 3), "4KiB: neighbours untouched");
    // Each arm() of a distinct guest page is its own host page: exactly one VirtualProtect each, no rounding to a larger group.
    check(g_protect_calls.load() - calls0 == 2, "4KiB: one protection change per arm (no extra work)");
    ww::region_destroy(r);
    ww::set_host_pages(0);
}

// (6) pool-track view: after a hot page's host neighbour is armed, a page the CPU wrote must not look current. This is the exact path
// that breaks the picture ~1890 frames in (hot pages cool after 1800 presents and are armed again).
void case_ptrack_rearm() {
    ww::set_host_pages(4);
    reset_heap();
    commit_range(8);
    auto* trk = nxrt::nvn::be::gpu::ptrack_create(reinterpret_cast<const uint8_t*>(kHeapBase), 8 * kPage);
    check(trk != nullptr, "ptrack: created");
    if (trk) {
        using namespace nxrt::nvn::be::gpu;
        uint32_t gens[4];
        ptrack_before_copy(trk, 0, 4, 10, gens);   // copy + arm the whole host page (0..3)
        const uint32_t g1 = gens[1];               // the shadow's stored generation for page 1
        cpu_write(1);                              // the CPU writes page 1: faults, releases the host page (0..3 no longer valid)
        // The owner re-copies and re-arms page 0 only. Page 1 shares the host page and must not look current to page 1's own shadow.
        uint32_t g0[1];
        ptrack_before_copy(trk, 0, 1, 11, g0);
        check(!ptrack_current(trk, 1, g1), "ptrack: neighbour page 1 not current after arming page 0");
        ptrack_destroy(trk);
    }
    ww::set_host_pages(0);
}

// (7) two threads writing and arming for a few seconds; compare the owner's copies with memory at the end.
void case_two_threads() {
    ww::set_host_pages(4);
    constexpr uint64_t kNP = 64;                                   // 16 host pages
    Region* r = make_region(kNP);

    std::vector<std::atomic<uint64_t>> val(kNP), copy(kNP);
    for (uint64_t i = 0; i < kNP; ++i) { val[i].store(0); copy[i].store(0); }
    std::atomic<bool> stop_writers{false}, stop_owner{false};

    auto writer = [&](uint64_t seed) {
        uint64_t x = seed * 6364136223846793005ull + 1442695040888963407ull;
        while (!stop_writers.load(std::memory_order_relaxed)) {
            x = x * 6364136223846793005ull + 1442695040888963407ull;
            const uint64_t g = (x >> 33) % kNP;
            cpu_write(g, [&] { val[g].store(x); });    // faults (marks written) if the host page is read-only, then puts the value there
        }
    };
    auto owner = [&]() {
        std::vector<uint64_t> w;
        while (!stop_owner.load(std::memory_order_relaxed)) {
            w.clear();
            ww::take_written(r, w);                    // pages written since last time
            for (uint64_t g : w) {
                ww::arm(r, g, 1);                      // arm first (page read-only), then read: a write after this faults and clears valid
                copy[g].store(val[g].load(std::memory_order_relaxed));
            }
        }
    };

    // The owner keeps the whole pool armed (its copy of every page is current at the start); a real back end arms a page as it first copies
    // it. Seeding this is what makes a later CPU write fault: with nothing armed, an unarmed host page is writable and a write lands
    // silently, so nothing is ever marked written and the owner never has a reason to arm -- the model would never get going.
    ww::arm(r, 0, kNP);
    for (uint64_t g = 0; g < kNP; ++g) copy[g].store(0);
    std::thread t1(writer, 1), t2(writer, 2), t3(writer, 3), own(owner);
    std::this_thread::sleep_for(std::chrono::seconds(2));
    // Quiesce the writers, then let the owner run on alone briefly: with nobody left to release them, it re-arms the backlog and those pages
    // stay valid (their host pages read-only). Stopping the owner at once would leave it mid-contention, where a just-armed page is
    // released by a last write, and the region would end with nothing valid -- which says nothing about the invariant under test.
    stop_writers.store(true);
    t1.join(); t2.join(); t3.join();
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    stop_owner.store(true);
    own.join();
    {
        std::vector<uint64_t> w;
        ww::take_written(r, w);                        // drain anything written after the owner's last pass
        for (uint64_t g : w) { ww::arm(r, g, 1); copy[g].store(val[g].load(std::memory_order_relaxed)); }
    }

    // At rest, every page the tracker still reports valid must have an owner copy equal to memory: a CPU write to a valid page always
    // faulted (its host page was read-only) and cleared its valid bit, so a valid page was never written since it was copied.
    uint64_t valid_count = 0, stale = 0;
    for (uint64_t g = 0; g < kNP; ++g) {
        if (!ww::page_valid(r, g)) continue;
        ++valid_count;
        if (copy[g].load(std::memory_order_relaxed) != val[g].load(std::memory_order_relaxed)) ++stale;
    }
    std::fprintf(stderr, "  (ended with %llu valid pages)\n", static_cast<unsigned long long>(valid_count));
    check(valid_count > 0, "two-threads: some pages ended valid");
    check(stale == 0, "two-threads: no valid page has a stale owner copy (no write lost)");
    ww::region_destroy(r);
    ww::set_host_pages(0);
}

}  // namespace

int main() {
    std::printf("host page geometry is injectable; default = %llu guest pages (this machine)\n",
                static_cast<unsigned long long>(host_n()));
    case_neighbor_not_validated();
    case_two_pages_one_host();
    case_landing_neighbour();
    case_guards_beside_armed();
    case_region_end_cuts_host();
    case_4kib_no_regression();
    case_ptrack_rearm();
    case_region_starts_inside_host();
    case_guard_neighbours();
    case_two_threads();
    if (g_failures) {
        std::fprintf(stderr, "ww selftest: %d FAILED\n", g_failures);
        return 1;
    }
    std::printf("ww selftest: ok\n");
    return 0;
}
