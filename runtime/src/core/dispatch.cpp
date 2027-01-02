// SPDX-License-Identifier: GPL-3.0-or-later
// Function table + HLE thunks. Pattern from smo-recomp runtime/core/hostrt.c (open-addressing hash, hostfn thunks) and
// SuperMarioWonderRecomp runtime/src/loader.cpp (thunks, logging stub for unknown imports).
#include "nxrt/dispatch.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "nxrt/ftrace.h"
#include "nxrt/config.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "nxrt/platform_facts.h"
#include "../diag/hle_census.h"

extern "C" NXRT_ABI_EXPORT const void* nx_fn_slots;

namespace nxrt {
namespace {

// ---- function hash: open addressing, power of two, load < 1/2. Readers never lock; a writer publishes the fn first and the
// address last (release), so a reader that sees the address sees the function. Growth builds a new table and swaps the
// pointer; retired tables stay allocated until fn_clear because a reader may still be walking one.
struct Slot {
    std::atomic<uint64_t> addr{0};
    std::atomic<GuestFn> fn{nullptr};
};
struct Table {
    explicit Table(size_t n) : mask(n - 1), slots(new Slot[n]) {}
    size_t mask;
    std::unique_ptr<Slot[]> slots;
    size_t used = 0;
};

std::mutex g_write;
std::atomic<Table*> g_table{nullptr};

// Per-thread direct-mapped cache in front of the function hash (S34). Indirect calls (virtual calls, function pointers) are the most
// frequent thing the guest does, and the hash table of 138,000 functions is 4 MiB: a lookup is a cache miss. The same few hundred
// targets repeat, so a 1,024-entry table per thread (16 KiB) answers most of them. A cache holds only functions that were found; a
// registration that replaces a function, and fn_clear, bump the epoch and every thread drops its cache before the next lookup.
std::atomic<uint32_t> g_fn_epoch{0};
struct FnCacheEntry {
    uint64_t addr;
    GuestFn fn;
};
constexpr size_t kFnCache = 1024;
#if !defined(__ANDROID__)
thread_local FnCacheEntry t_fn_cache[kFnCache];
thread_local uint32_t t_fn_epoch = 0;
#endif
// Phones (facts::kPhone): the same cache, found from the guest context instead of a thread_local. The runtime is a dlopened library
// there, so every thread_local access is a call of the dynamic linker's TLSDESC resolver: two per indirect call, 2.7 % of all the
// game's CPU time outdoors on a Tensor G2 (Mali-G710). A context claims a slot (hash of its address) the first time it makes an indirect call and
// keeps it; a context used by one thread at a time (a guest thread's, a host temporary on a stack) is the only one that touches it. A
// context whose slot another one holds uses the thread_local cache as before. 1024 slots of 16 KiB (16 MiB of .bss): pages are
// touched only by the slots in use (a few dozen guest threads and the host's temporary contexts), and many slots keep collisions rare.
struct alignas(64) CtxCache {
    std::atomic<const ::Ctx*> owner{nullptr};
    uint32_t epoch = 0;
    FnCacheEntry e[kFnCache]{};
};
constexpr size_t kCtxCaches = 1024;   // the top 10 bits of the hash below pick one
template <bool kOn = facts::kPhone>   // a template: a build without the fact emits neither the function nor its slots
CtxCache* ctx_cache(const ::Ctx* c) {
    constinit static CtxCache slots[kCtxCaches];   // zero: in .bss
    // up to 4 neighbouring slots: with a few hundred contexts some hashes collide, and a context with no slot took the thread_local
    // cache (two TLSDESC resolver calls per indirect call)
    const size_t h = (reinterpret_cast<uintptr_t>(c) * 0x9E3779B97F4A7C15ull) >> 54;
    for (size_t k = 0; k < 4; ++k) {
        CtxCache& s = slots[(h + k) & (kCtxCaches - 1)];
        const ::Ctx* o = s.owner.load(std::memory_order_relaxed);
        if (o == c) return &s;
        if (o == nullptr && s.owner.compare_exchange_strong(o, c, std::memory_order_relaxed)) return &s;
        if (o == c) return &s;
    }
    return nullptr;
}
std::vector<std::unique_ptr<Table>> g_all_tables;   // owns current + retired tables
std::atomic<size_t> g_fn_count{0};
// Phones: one shared 2-way cache in front of the context cache for lifted functions, so a hit needs no context slot and no epoch
// check. An entry is one 64-bit word: a 31-bit tag of the guest address (bit 31 set, so 0 is empty) over the host function as a 32-bit
// offset from g_fast_fn_base (bit 0 clear) or from dispatch_call (bit 0 set: functions the runtime registers, such as game hooks).
// g_fast_fn_base is the first function registered in the main module's range, moved off the runtime library when a hook came first.
// A replaced function, fn_clear and a base move clear the whole cache; a miss that raced one clears it again (Dekker on g_fn_epoch).
constexpr size_t kFastIcSets = 2048;
struct alignas(16) FastIcSet { std::atomic<uint64_t> w[2]; };
[[maybe_unused]] FastIcSet g_fast_ic[kFastIcSets];   // 32 KiB
[[maybe_unused]] std::atomic<intptr_t> g_fast_fn_base{0};
// The leading fence pairs with the miss path's fence (store entry, fence, load epoch): with a fence on
// both sides, either the miss path sees the new epoch or this clear lands after its store.
[[maybe_unused]] void fast_ic_clear() { std::atomic_thread_fence(std::memory_order_seq_cst); for (auto& s : g_fast_ic) { s.w[0].store(0, std::memory_order_relaxed); s.w[1].store(0, std::memory_order_relaxed); } }

inline size_t hash_addr(uint64_t a) { return static_cast<size_t>(((a >> 2) * 0x9E3779B97F4A7C15ull) >> 24); }

Table* table_for_write() {
    Table* t = g_table.load(std::memory_order_relaxed);
    if (t && (t->used + 1) * 2 <= t->mask + 1) return t;
    size_t n = t ? (t->mask + 1) * 2 : 4096;
    auto nt = std::make_unique<Table>(n);
    if (t) {
        for (size_t i = 0; i <= t->mask; i++) {
            uint64_t a = t->slots[i].addr.load(std::memory_order_relaxed);
            if (!a) continue;
            size_t h = hash_addr(a) & nt->mask;
            while (nt->slots[h].addr.load(std::memory_order_relaxed)) h = (h + 1) & nt->mask;
            nt->slots[h].fn.store(t->slots[i].fn.load(std::memory_order_relaxed), std::memory_order_relaxed);
            nt->slots[h].addr.store(a, std::memory_order_relaxed);
            nt->used++;
        }
    }
    Table* raw = nt.get();
    g_all_tables.push_back(std::move(nt));
    g_table.store(raw, std::memory_order_release);
    __atomic_store_n(&nx_fn_slots, reinterpret_cast<const void*>(raw->slots.get()), __ATOMIC_RELEASE);
    return raw;
}

// host-address order for guest_function_of: rebuilt lazily when the table changed
struct ByHost {
    std::vector<std::pair<uint64_t, uint64_t>> v;   // (host fn address, guest address) sorted by host address
    size_t built_for = ~size_t(0);
};
std::mutex g_byhost_lock;
ByHost g_byhost;

// ---- HLE thunks
struct Thunk {
    std::string name;
    HleFn fn = nullptr;       // null: logging stub
    std::atomic<uint64_t> calls{0};  // calls while it was a logging stub (the only calls anything reports; handlers are not counted)
    std::atomic<int> ft_zone{-1};   // frame trace zone ("hle:<name>"), registered on the first slow call
    std::atomic<bool> leaf{false};  // hle_mark_leaf: an import call runs fn directly (no count, trace or import bookkeeping)
    std::atomic<bool> direct{false};   // hle_mark_direct: phones run fn straight from the context's function cache
};
std::mutex g_hle_lock;
std::vector<std::unique_ptr<Thunk>> g_thunks;        // index = (addr - kHleBase) / 16
std::atomic<size_t> g_thunk_count{0};                // published size (thunks are never removed outside hle_clear)
std::unordered_map<std::string, size_t> g_thunk_by_name;
thread_local const char* t_hle_name = nullptr;

// [hle] trace = <name prefix> (env NXRT_HLE_TRACE): every call of an HLE thunk whose name starts with the prefix is logged in order
// ("hle-trace #seq name(x0..x3) lr"), up to [hle] trace_limit calls (default 20000). Diagnostics for the boot: the order in which a
// game calls an API (NVN).
struct HleTrace {
    std::string prefix;
    int64_t limit = 0;
    std::atomic<int64_t> seq{0};
};
HleTrace g_hle_trace;   // written once by hle_trace_init() before any guest code runs, read-only after
HleTrace& hle_trace() { return g_hle_trace; }
// Phones: the handler of each thunk marked direct (hle_mark_direct), by thunk index, so dispatch_call reaches one with a single load
// (the NVN command recording thunks, about 26,000 calls a frame). nullptr while the census or [hle] trace wants to see every call.
constexpr size_t kFastDirect = 4096;
[[maybe_unused]] std::atomic<HleFn> g_direct_fn[kFastDirect];
[[maybe_unused]] void direct_sync(size_t i, const Thunk& t) {
    const bool ok = t.direct.load(std::memory_order_relaxed) && t.fn && g_hle_trace.prefix.empty() && !diag::census::on();
    if (i < kFastDirect) g_direct_fn[i].store(ok ? t.fn : nullptr, std::memory_order_release);
}

constexpr size_t kMaxThunks = mem::kHleSize / 16;

size_t thunk_index(uint64_t addr) { return static_cast<size_t>((addr - mem::kHleBase) / 16); }

}  // namespace

void fn_register(uint64_t guest_addr, GuestFn fn) {
    if (!guest_addr || !fn) return;
    std::lock_guard<std::mutex> lk(g_write);
    Table* t = table_for_write();
    size_t h = hash_addr(guest_addr) & t->mask;
    for (;;) {
        uint64_t a = t->slots[h].addr.load(std::memory_order_relaxed);
        if (a == guest_addr) {
            t->slots[h].fn.store(fn, std::memory_order_release);
            g_fn_epoch.fetch_add(1, std::memory_order_seq_cst);      // a replaced function: the per-thread caches may hold the old one
            // and so may g_fast_ic and the import stubs (nx_import_leaf hands them lifted functions)
            if constexpr (facts::kPhone) { import_epoch<true>().fetch_add(1, std::memory_order_release); fast_ic_clear(); }
            return;
        }
        if (!a) break;
        h = (h + 1) & t->mask;
    }
    t->slots[h].fn.store(fn, std::memory_order_relaxed);
    t->slots[h].addr.store(guest_addr, std::memory_order_release);
    t->used++;
    if constexpr (facts::kPhone) {
        // The encoding base moves only while the main module registers, before game threads run:
        // a reader decodes entries without a lock and must never see a base change under it.
        if (guest_addr - mem::kMainBase < 0x20000000ull) {
            const intptr_t cur = g_fast_fn_base.load(std::memory_order_relaxed);
            const uintptr_t rt = reinterpret_cast<uintptr_t>(&dispatch_call), fp = reinterpret_cast<uintptr_t>(fn);
            const bool cur_near_rt = cur && (static_cast<uintptr_t>(cur) - rt + 0x04000000ull) < 0x08000000ull;
            const bool fp_near_rt = (fp - rt + 0x04000000ull) < 0x08000000ull;
            if (!cur || (cur_near_rt && !fp_near_rt)) {
                g_fast_fn_base.store(reinterpret_cast<intptr_t>(fn), std::memory_order_release);
                if (cur) { g_fn_epoch.fetch_add(1, std::memory_order_seq_cst); fast_ic_clear(); }
            }
        }
    }
    g_fn_count.fetch_add(1, std::memory_order_relaxed);
}

GuestFn fn_lookup(uint64_t guest_addr) {
    Table* t = g_table.load(std::memory_order_acquire);
    if (!t) return nullptr;
    size_t h = hash_addr(guest_addr) & t->mask;
    for (;;) {
        uint64_t a = t->slots[h].addr.load(std::memory_order_acquire);
        if (a == guest_addr) return t->slots[h].fn.load(std::memory_order_acquire);
        if (!a) return nullptr;
        h = (h + 1) & t->mask;
    }
}

size_t fn_count() { return g_fn_count.load(std::memory_order_relaxed); }

}  // namespace nxrt

// The lifted code's per-call-site caches (Android: recomp/native/nx_native_call.h): the slot index of a function in the current table
// (+1; 0 = none). A cached index is checked against the slot's address on every use, so a table that grew, or a replaced function
// (written in place), never runs the wrong code.
extern "C" NXRT_ABI_EXPORT const void* nx_fn_slots = nullptr;
extern "C" NXRT_ABI_EXPORT uint32_t nx_fn_index(uint64_t guest_addr) {
    using namespace nxrt;
    Table* t = g_table.load(std::memory_order_acquire);
    if (!t) return 0;
    size_t h = hash_addr(guest_addr) & t->mask;
    for (;;) {
        uint64_t a = t->slots[h].addr.load(std::memory_order_acquire);
        if (a == guest_addr) return static_cast<uint32_t>(h + 1);
        if (!a) return 0;
        h = (h + 1) & t->mask;
    }
}

namespace nxrt {

void fn_clear() {
    std::lock_guard<std::mutex> lk(g_write);
    __atomic_store_n(&nx_fn_slots, static_cast<const void*>(nullptr), __ATOMIC_RELEASE);
    g_table.store(nullptr);
    g_fn_epoch.fetch_add(1, std::memory_order_seq_cst);
    if constexpr (facts::kPhone) { import_epoch<true>().fetch_add(1, std::memory_order_release); g_fast_fn_base.store(0, std::memory_order_relaxed); fast_ic_clear(); }
    g_all_tables.clear();
    g_fn_count = 0;
    std::lock_guard<std::mutex> l2(g_byhost_lock);
    g_byhost = {};
}

uint64_t guest_function_of(uint64_t host_rip) {
    std::lock_guard<std::mutex> lk(g_byhost_lock);
    size_t n = g_fn_count.load(std::memory_order_relaxed);
    if (g_byhost.built_for != n) {
        g_byhost.v.clear();
        Table* t = g_table.load(std::memory_order_acquire);
        if (t)
            for (size_t i = 0; i <= t->mask; i++) {
                uint64_t a = t->slots[i].addr.load(std::memory_order_acquire);
                GuestFn f = a ? t->slots[i].fn.load(std::memory_order_acquire) : nullptr;
                if (f) g_byhost.v.emplace_back(reinterpret_cast<uint64_t>(f), a);
            }
        std::sort(g_byhost.v.begin(), g_byhost.v.end());
        g_byhost.built_for = n;
    }
    auto& v = g_byhost.v;
    auto it = std::upper_bound(v.begin(), v.end(), std::make_pair(host_rip, ~uint64_t(0)));
    if (it == v.begin()) return 0;
    --it;
    if (host_rip - it->first > 0x400000) return 0;
    return it->second;
}

// ---- HLE thunks -----------------------------------------------------------------------------------------------------

uint64_t hle_register(const char* name, HleFn fn) {
    std::lock_guard<std::mutex> lk(g_hle_lock); ImportEpochBump<> bump;   // after the change, under the lock
    if (g_thunks.capacity() < kMaxThunks) g_thunks.reserve(kMaxThunks);   // never reallocates: dispatch reads without the lock
    auto it = g_thunk_by_name.find(name);
    size_t i;
    if (it != g_thunk_by_name.end()) {
        i = it->second;
    } else {
        if (g_thunks.size() >= kMaxThunks) {
            NXLOG_E("dispatch", "out of HLE thunks (%zu)", kMaxThunks);
            return 0;
        }
        i = g_thunks.size();
        g_thunks.push_back(std::make_unique<Thunk>());
        g_thunks[i]->name = name;
        g_thunk_by_name.emplace(name, i);
        g_thunk_count.store(g_thunks.size(), std::memory_order_release);
    }
    Thunk& t = *g_thunks[i];
    const bool cached = t.fn != fn && t.direct.load(std::memory_order_relaxed);
    t.fn = fn;
    if constexpr (facts::kPhone) direct_sync(i, t);
    if (cached) g_fn_epoch.fetch_add(1, std::memory_order_release);   // the per-context caches may hold the old handler
    return mem::kHleBase + i * 16;
}

uint64_t hle_address(const char* name) {
    {
        std::lock_guard<std::mutex> lk(g_hle_lock);
        auto it = g_thunk_by_name.find(name);
        if (it != g_thunk_by_name.end()) return mem::kHleBase + it->second * 16;
    }
    return hle_register(name, nullptr);   // no handler: a logging stub
}

HleFn hle_lookup(const char* name) {
    std::lock_guard<std::mutex> lk(g_hle_lock);
    auto it = g_thunk_by_name.find(name);
    return it == g_thunk_by_name.end() ? nullptr : g_thunks[it->second]->fn;
}

void hle_mark_leaf(const char* name) {
    std::lock_guard<std::mutex> lk(g_hle_lock); ImportEpochBump<> bump;   // after the change, under the lock
    auto it = g_thunk_by_name.find(name);
    if (it != g_thunk_by_name.end() && g_thunks[it->second]->fn) g_thunks[it->second]->leaf.store(true, std::memory_order_release);
}

void hle_mark_direct(const char* name) {
    std::lock_guard<std::mutex> lk(g_hle_lock);
    auto it = g_thunk_by_name.find(name);
    if (it != g_thunk_by_name.end() && g_thunks[it->second]->fn) {
        g_thunks[it->second]->direct.store(true, std::memory_order_release);
        if constexpr (facts::kPhone) direct_sync(it->second, *g_thunks[it->second]);
    }
}

HleFn hle_leaf_fn(uint64_t addr) {
    if (!hle_is_thunk(addr)) return nullptr;
    const Thunk& t = *g_thunks[thunk_index(addr)];
    return t.leaf.load(std::memory_order_acquire) ? t.fn : nullptr;
}

bool hle_is_thunk(uint64_t addr) {
    return addr - mem::kHleBase < mem::kHleSize && thunk_index(addr) < g_thunk_count.load(std::memory_order_acquire);
}

const char* hle_name_at(uint64_t addr) {
    if (!hle_is_thunk(addr)) return nullptr;
    return g_thunks[thunk_index(addr)]->name.c_str();
}

size_t hle_count() { return g_thunk_count.load(std::memory_order_acquire); }

std::vector<HleInfo> hle_list() {
    std::lock_guard<std::mutex> lk(g_hle_lock);
    std::vector<HleInfo> v;
    for (auto& t : g_thunks) v.push_back({t->name, t->calls.load(), t->fn == nullptr});
    return v;
}

void hle_clear() {
    std::lock_guard<std::mutex> lk(g_hle_lock); ImportEpochBump<> bump;   // after the change, under the lock
    g_thunk_count.store(0);
    g_fn_epoch.fetch_add(1, std::memory_order_release);
    if constexpr (facts::kPhone) for (auto& p : g_direct_fn) p.store(nullptr, std::memory_order_release);
    g_thunks.clear();
    g_thunk_by_name.clear();
}

void hle_trace_init() {
    std::lock_guard<std::mutex> lk(g_hle_lock);
    g_hle_trace.prefix = config_get_str("hle", "trace", "");
    g_hle_trace.limit = config_get_int("hle", "trace_limit", 20000);
    if constexpr (facts::kPhone) if (!g_hle_trace.prefix.empty()) for (auto& p : g_direct_fn) p.store(nullptr, std::memory_order_release);
}

const char* hle_current_name() { return t_hle_name; }
void hle_restore_current(const char* name) { t_hle_name = name; }

namespace {
thread_local uint32_t t_host_cb_flags = 0;
}
uint32_t host_callback_flags() { return t_host_cb_flags; }
void host_callback_restore(uint32_t flags) { t_host_cb_flags = flags; }

// ---- dispatch ---------------------------------------------------------------------------------------------------------

void trap(const char* what, uint64_t addr) {
    NXLOG_E("guest", "GUEST TRAP: %s (0x%llx)", what, static_cast<unsigned long long>(addr));
    log_flush();
    RaiseException(0xE0000001, EXCEPTION_NONCONTINUABLE, 0, nullptr);
    TerminateProcess(GetCurrentProcess(), 2);
    for (;;) {}
}

namespace {
// An HLE thunk's call: its handler, or the logging stub's answer.
void call_thunk(::Ctx* c, Thunk& t) {
    const char* saved = t_hle_name;
    t_hle_name = t.name.c_str();
    // The same name on the context: another thread (the crash report, the freeze watchdog) can read it while this host
    // function is blocked, which is how a hang inside an HLE handler gets named without suspending the thread.
    const char* saved_ctx_name = c->in_import;
    c->in_import = t.name.c_str();
    // [hle] trace: the line is written after the handler ran, so it carries the result (x0) next to the arguments
    const HleTrace& tr = hle_trace();
    const bool traced = !tr.prefix.empty() && t.name.compare(0, tr.prefix.size(), tr.prefix) == 0;
    uint64_t targs[4] = {};
    int64_t tseq = 0;
    if (traced) {
        tseq = const_cast<HleTrace&>(tr).seq.fetch_add(1, std::memory_order_relaxed) + 1;
        for (int i = 0; i < 4; i++) targs[i] = reg(c, i);
    }
    if (t.fn) {
        if (ft::on()) {
            // frame trace: HLE calls (services, NVN entry points) of at least 100 us. Timed with the TSC: a frame makes thousands of
            // these calls (most of them NVN, on one game thread) and two QueryPerformanceCounter reads with their conversion to ns
            // cost several times more. 100 us is at least 100,000 ticks of any TSC of 1 GHz or more, so a shorter call (nearly all)
            // costs two TSC reads and nothing else; a longer one gets the event in the trace's clock, ending now.
            const uint64_t c0 = ft::tsc();
            t.fn(c);
            const uint64_t dc = ft::tsc() - c0;
            if (dc >= 100000) {
                const uint64_t d = ft::tsc_to_ns(dc), t1 = ft::now_ns();
                if (d >= 100000) {
                    int z = t.ft_zone.load(std::memory_order_relaxed);
                    if (z < 0) { z = ft::zone_id(("hle:" + t.name).c_str()); t.ft_zone.store(z, std::memory_order_relaxed); }
                    ft::event(static_cast<uint16_t>(z), t1 - d, t1, 0);
                }
            }
        } else {
            t.fn(c);
        }
    } else {
        // No handler: the console would fault on an unresolved import. A silent 0 is a fake answer, so say so (every
        // call up to 20, then every 1000th) and return 0.
        const uint64_t n = t.calls.fetch_add(1, std::memory_order_relaxed) + 1;
        if (n <= 20 || n % 1000 == 0)
            NXLOG_W("hle", "UNIMPLEMENTED import %s called (call #%llu, lr=0x%llx, x0=0x%llx x1=0x%llx): returning 0",
                    t.name.c_str(), static_cast<unsigned long long>(n), static_cast<unsigned long long>(lr(c)),
                    static_cast<unsigned long long>(reg(c, 0)), static_cast<unsigned long long>(reg(c, 1)));
        reg(c, 0) = 0;
    }
    if (traced && tseq <= tr.limit)
        NXLOG_I("hle-trace", "#%lld %s(x0=0x%llx x1=0x%llx x2=0x%llx x3=0x%llx) lr=0x%llx -> 0x%llx", static_cast<long long>(tseq), t.name.c_str(),
                static_cast<unsigned long long>(targs[0]), static_cast<unsigned long long>(targs[1]), static_cast<unsigned long long>(targs[2]),
                static_cast<unsigned long long>(targs[3]), static_cast<unsigned long long>(lr(c)), static_cast<unsigned long long>(reg(c, 0)));
    t_hle_name = saved;
    c->in_import = saved_ctx_name;
}

}  // namespace

namespace {
// The whole lookup: desktop builds run it inline in dispatch_call, phones out of line (dispatch_slow) behind the context cache. HLE thunks
// live in their own address range, away from every lifted function: no hash lookup for them.
[[gnu::always_inline]] inline void dispatch_body(::Ctx* c, uint64_t addr) {
    const bool in_hle_range = addr - mem::kHleBase < mem::kHleSize;
    if (!in_hle_range) {
#if !defined(__ANDROID__)
        const uint32_t ep = g_fn_epoch.load(std::memory_order_acquire);
        if (t_fn_epoch != ep) {
            std::memset(t_fn_cache, 0, sizeof t_fn_cache);
            t_fn_epoch = ep;
        }
        FnCacheEntry& e = t_fn_cache[((addr >> 2) ^ (addr >> 12)) & (kFnCache - 1)];
        // An empty entry is {0, nullptr}: without the fn test a guest call to address 0 would "hit" it and jump to host address 0.
        if (e.fn && e.addr == addr) {
            e.fn(c);
            return;
        }
        if (GuestFn fn = fn_lookup(addr)) {
            e.addr = addr;
            e.fn = fn;
            fn(c);
            return;
        }
#else
        // Phones already sit behind g_fast_ic + ctx_cache(c); dropping the 16 KiB thread_local fallback shrinks PT_TLS and avoids
        // TLSDESC on the rare slow path.
        if (GuestFn fn = fn_lookup(addr)) {
            fn(c);
            return;
        }
#endif
    }
    if (hle_is_thunk(addr)) {
        const size_t i = thunk_index(addr);
        if (diag::census::on()) [[unlikely]] {   // [diag] hle_census
            diag::census::Scope scope(diag::census::key(diag::census::kHle, static_cast<uint32_t>(i)));
            return call_thunk(c, *g_thunks[i]);
        }
        return call_thunk(c, *g_thunks[i]);
    }
    trap("indirect call to an address that is not a known function", addr);
}
[[gnu::noinline, maybe_unused]] void dispatch_slow(::Ctx* c, uint64_t addr) { dispatch_body(c, addr); }

// The handler of a thunk marked direct. nullptr for every thunk while a diagnostic wants to see each call: the census, [hle] trace or [prof]
// trace (init turns them on, before any guest code runs, so no context has cached a handler by then).
[[maybe_unused]] HleFn hle_direct_fn(uint64_t addr) {
    if (!hle_is_thunk(addr) || diag::census::on() || ft::on() || !hle_trace().prefix.empty()) return nullptr;
    const Thunk& t = *g_thunks[thunk_index(addr)];
    return t.direct.load(std::memory_order_acquire) ? t.fn : nullptr;
}

// Phones: a miss in the context's cache (out of line, so that a hit needs no stack frame and ends in a tail call). The cache holds lifted
// functions and the direct thunks; any other thunk takes the full path every time.
template <bool kOn = facts::kPhone>
[[gnu::noinline]] void dispatch_miss(::Ctx* c, uint64_t addr, CtxCache* cc) {
    const uint32_t ep = g_fn_epoch.load(std::memory_order_acquire);
    if (cc->epoch != ep) {
        std::memset(cc->e, 0, sizeof cc->e);
        cc->epoch = ep;
    }
    FnCacheEntry& e = cc->e[((addr >> 2) ^ (addr >> 12)) & (kFnCache - 1)];
    if (GuestFn fn = addr - mem::kHleBase < mem::kHleSize ? hle_direct_fn(addr) : fn_lookup(addr)) {
        e.addr = addr;
        e.fn = fn;
        return fn(c);
    }
    return dispatch_slow(c, addr);
}
// Phones: a thunk with no entry in g_direct_fn (not direct, or a diagnostic is on), out of line so the direct hit is a tail call.
template <bool kOn = facts::kPhone>
[[gnu::noinline]] void dispatch_hle_slow(::Ctx* c, uint64_t addr) {
    if (hle_is_thunk(addr)) {
        const size_t i = thunk_index(addr);
        if (diag::census::on()) [[unlikely]] { diag::census::Scope sc(diag::census::key(diag::census::kHle, static_cast<uint32_t>(i))); return call_thunk(c, *g_thunks[i]); }
        return call_thunk(c, *g_thunks[i]);
    }
    trap("indirect call to an address that is not a known function", addr);
}
// Phones: a miss in g_fast_ic. Fills an empty way, else the way picked by a cheap hash. A function too far from both bases for a 32-bit
// offset is not cached (it takes this path every call). The entry is written only if the epoch and the base it was encoded against still
// hold; the fence and the epoch read after the store catch a fn_register that cleared the cache in between.
template <bool kOn = facts::kPhone>
[[gnu::noinline]] void dispatch_fast_miss(::Ctx* c, uint64_t addr, size_t idx, uint32_t tag, intptr_t base) {
    const uint32_t ep = g_fn_epoch.load(std::memory_order_acquire);
    if (GuestFn fn = fn_lookup(addr)) {
        const intptr_t fp = reinterpret_cast<intptr_t>(fn), rt = reinterpret_cast<intptr_t>(&dispatch_call);
        intptr_t d = fp - base;
        uint32_t sel = 0;
        if ((d & 3) != 0 || d != static_cast<int32_t>(d)) { d = fp - rt; sel = 1; }
        if ((d & 3) == 0 && d == static_cast<int32_t>(d) && g_fn_epoch.load(std::memory_order_acquire) == ep &&
            g_fast_fn_base.load(std::memory_order_relaxed) == base) {
            const uint64_t ent = (static_cast<uint64_t>(tag) << 32) | (static_cast<uint32_t>(static_cast<int32_t>(d)) | sel);
            auto& s = g_fast_ic[idx];
            const uint64_t c0 = s.w[0].load(std::memory_order_relaxed);
            if (!c0) s.w[0].store(ent, std::memory_order_relaxed);
            else if (c0 != ent) {
                const uint64_t c1 = s.w[1].load(std::memory_order_relaxed);
                if (!c1) s.w[1].store(ent, std::memory_order_relaxed);
                else if (c1 != ent) s.w[((reinterpret_cast<uintptr_t>(c) >> 6) ^ (addr >> 2) ^ (c0 >> 3)) & 1u].store(ent, std::memory_order_relaxed);
            }
            std::atomic_thread_fence(std::memory_order_seq_cst);
            if (g_fn_epoch.load(std::memory_order_seq_cst) != ep) fast_ic_clear();
        }
        return fn(c);
    }
    trap("indirect call to an address that is not a known function", addr);
}
}  // namespace

void dispatch_call(::Ctx* c, uint64_t addr) {
    if constexpr (facts::kPhone) {
        const uint64_t off = addr - mem::kHleBase;
        if (off < mem::kHleSize) {
            const size_t i = static_cast<size_t>(off >> 4);
            if ((off & 15u) == 0 && i < kFastDirect && !ft::on()) [[likely]]
                if (HleFn fn = g_direct_fn[i].load(std::memory_order_relaxed)) [[likely]] return fn(c);
            return dispatch_hle_slow(c, addr);
        }
        const uint64_t rel = addr - mem::kGuestBase;
        const intptr_t base = g_fast_fn_base.load(std::memory_order_relaxed);
        if (base && rel < 0x800000000ull && (rel & 0xe0000003ull) == 0) [[likely]] {
            const uint32_t tag = 0x80000000u | (static_cast<uint32_t>(rel >> 32) << 27) | static_cast<uint32_t>((rel >> 2) & 0x07ffffffu);
            const size_t idx = ((rel >> 2) ^ (rel >> 13)) & (kFastIcSets - 1);
            const auto& s = g_fast_ic[idx];
            auto run = [&](uint64_t v) {
                const intptr_t b = (v & 1u) ? reinterpret_cast<intptr_t>(&dispatch_call) : base;
                return reinterpret_cast<GuestFn>(b + static_cast<int32_t>(static_cast<uint32_t>(v) & ~3u))(c);
            };
            const uint64_t e0 = s.w[0].load(std::memory_order_relaxed);
            if (static_cast<uint32_t>(e0 >> 32) == tag) [[likely]] return run(e0);
            const uint64_t e1 = s.w[1].load(std::memory_order_relaxed);
            if (static_cast<uint32_t>(e1 >> 32) == tag) [[likely]] return run(e1);
            return dispatch_fast_miss(c, addr, idx, tag, base);
        }
        if (CtxCache* cc = ctx_cache(c)) {
            const FnCacheEntry& e = cc->e[((addr >> 2) ^ (addr >> 12)) & (kFnCache - 1)];
            // An empty entry is {0, nullptr}: without the fn test a guest call to address 0 would "hit" it and jump to host address 0.
            if (cc->epoch == g_fn_epoch.load(std::memory_order_acquire) && e.fn && e.addr == addr) [[likely]] return e.fn(c);
            return dispatch_miss(c, addr, cc);
        }
        return dispatch_slow(c, addr);   // out of line, so the hit above needs no stack frame (a tail call)
    }
    dispatch_body(c, addr);
}


}  // namespace nxrt
