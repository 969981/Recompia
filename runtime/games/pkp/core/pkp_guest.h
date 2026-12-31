// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: guest memory and guest-call helpers shared by the game hooks (raw reads and writes, the address check, calls into
// lifted game code, the data-table row lookup). Header only; every helper is the exact code the hook files carried before.
#pragma once
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "core/pkp_game_version.h"
#include "nxrt/dispatch.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"

namespace nxrt::games::pkp::guest {

// Raw guest reads and writes (guest addresses are host addresses). No check: the caller knows the range is mapped.
template <class T> T rd(uint64_t a) { T v; std::memcpy(&v, reinterpret_cast<const void*>(a), sizeof(T)); return v; }
template <class T> void wr(uint64_t a, T v) { std::memcpy(reinterpret_cast<void*>(a), &v, sizeof(T)); }

// The range is above the low 64 GiB (no null-based or small garbage pointer) and mapped.
inline bool ok(uint64_t a, uint64_t n) { return a >= 0x1000000000ull && mem::is_mapped(a, n); }

// Checked reads: false (out untouched) when the range is not ok().
inline bool read(uint64_t a, void* out, size_t n) {
    if (!ok(a, n)) return false;
    std::memcpy(out, reinterpret_cast<const void*>(a), n);
    return true;
}
template <class T> bool read(uint64_t a, T& out) { return read(a, &out, sizeof(T)); }
// The u64 at a when that range is ok(); 0 otherwise (deref(deref(x)) for a two-step pointer).
inline uint64_t deref(uint64_t a) {
    uint64_t p = 0;
    return read(a, p) ? p : 0;
}

// Puts `to` in the slot when it holds `from`. The page may be read-only.
inline bool swap_slot(uint64_t slot, uint64_t from, uint64_t to) {
    if (!ok(slot, 8) || rd<uint64_t>(slot) != from) return false;
    const uint64_t page = slot & ~(mem::kPage - 1);
    const bool read_only = !(mem::vm_query(slot).perm & 2u);
    if (read_only && !mem::protect(page, mem::kPage, mem::Prot::RW)) return false;
    wr<uint64_t>(slot, to);
    if (read_only) mem::protect(page, mem::kPage, mem::Prot::R);
    return true;
}

// Scratch below the game thread's stack, for a call's small by-pointer arguments (free at the frame tick and inside a hook, where
// the game's frame is above it): the value to pass as a call's sp, with the arguments from + 0x10 up (`room` bytes below the stack).
inline uint64_t scratch(::Ctx* c, uint64_t room = 0x100) { return (c->x[31] - room) & ~uint64_t{0xf}; }

namespace detail {

// Counts missing-address calls per call site and logs a periodic summary so a run never goes silent after one noisy caller.
inline void missing_address(void* caller) {
    struct Entry {
        void* at = nullptr;
        uint64_t count = 0;
    };
    struct State {
        std::mutex mu;
        std::array<Entry, 64> sites{};
        size_t used = 0;
        uint64_t total = 0;
        uint64_t overflow = 0;
        std::chrono::steady_clock::time_point last_summary{};
    };
    static State st;

    bool first_hit = false;
    bool overflow_first = false;
    char summary[512];
    summary[0] = '\0';
    {
        std::lock_guard<std::mutex> lk(st.mu);
        ++st.total;
        size_t i = 0;
        for (; i < st.used; ++i)
            if (st.sites[i].at == caller) break;
        if (i < st.used) {
            ++st.sites[i].count;
        } else if (st.used < st.sites.size()) {
            st.sites[st.used++] = {caller, 1};
            first_hit = true;
        } else {
            overflow_first = (++st.overflow == 1);
        }
        const auto now = std::chrono::steady_clock::now();
        if (st.total == 1) st.last_summary = now;
        if (st.total > st.used && (st.total == 40 || now - st.last_summary >= std::chrono::seconds(10))) {
            st.last_summary = now;
            int n = std::snprintf(summary, sizeof summary, "port: missing-address calls (%llu total):", static_cast<unsigned long long>(st.total));
            for (size_t k = 0; k < st.used && n > 0 && static_cast<size_t>(n) < sizeof summary - 32; ++k)
                n += std::snprintf(summary + n, sizeof summary - static_cast<size_t>(n), "%s %p x%llu", k ? "," : "", st.sites[k].at,
                                   static_cast<unsigned long long>(st.sites[k].count));
            if (st.overflow && n > 0 && static_cast<size_t>(n) < sizeof summary - 32)
                std::snprintf(summary + n, sizeof summary - static_cast<size_t>(n), ", +%llu other", static_cast<unsigned long long>(st.overflow));
        }
    }
    if (first_hit)
        NXLOG_E("pkp", "port: a game function without a checked address was asked for, call left out (asked at %p)", caller);
    else if (overflow_first)
        NXLOG_E("pkp", "port: more than %zu call sites asked for a function without a checked address (latest %p)", st.sites.size(), caller);
    if (summary[0]) NXLOG_E("pkp", "%s", summary);
}

}  // namespace detail

// dispatch_call for a function named in pkp_layout.h. On 3.0.0 a function without a checked address there is V300(0, ...), so it comes here
// as the start of main: the call is left out, answers 0 and is named in the log by the place that asked. It must not happen at all: what
// needs such a function is off (core/pkp_port.h).
inline void run(::Ctx* c, uint64_t fn) {
    if constexpr (kGameBuild != 201) {
        if (fn == mem::kMainBase || !fn) [[unlikely]] {
            detail::missing_address(__builtin_return_address(0));
            c->x[0] = 0;
            return;
        }
    }
    dispatch_call(c, fn);
}

// Runs the guest function at `fn` (absolute) on `c` with x0..x(N-1) = args (missing ones 0) and, when sp is nonzero, that stack pointer.
// Registers past x(N-1) keep the caller's values. The whole context is restored afterwards; returns x0.
template <size_t N>
uint64_t call_n(::Ctx* c, uint64_t fn, const std::array<uint64_t, N>& args, uint64_t sp = 0) {
    const ::Ctx saved = *c;
    for (size_t i = 0; i < N; ++i) c->x[i] = args[i];
    if (sp) c->x[31] = sp;
    run(c, fn);
    const uint64_t r = c->x[0];
    *c = saved;
    return r;
}
// As call_n, with s0..s(M-1) = fargs too (the rest of v0..v(M-1) zero), for a function that takes floats. When `after` is given it
// gets the context as the call left it, for a result past x0 (a float in s0, a 16-byte struct in x0:x1).
template <size_t N, size_t M>
uint64_t call_nf(::Ctx* c, uint64_t fn, const std::array<uint64_t, N>& args, const std::array<float, M>& fargs, ::Ctx* after = nullptr,
                 uint64_t sp = 0) {
    const ::Ctx saved = *c;
    for (size_t i = 0; i < N; ++i) c->x[i] = args[i];
    for (size_t i = 0; i < M; ++i) {
        std::memset(&c->v[i], 0, sizeof c->v[i]);
        c->v[i].f[0] = fargs[i];
    }
    if (sp) c->x[31] = sp;
    run(c, fn);
    const uint64_t r = c->x[0];
    if (after) *after = *c;
    *c = saved;
    return r;
}
// The common form: x0..x4.
inline uint64_t call(::Ctx* c, uint64_t fn, uint64_t a0, uint64_t a1 = 0, uint64_t a2 = 0, uint64_t a3 = 0, uint64_t a4 = 0, uint64_t sp = 0) {
    return call_n<5>(c, fn, {a0, a1, a2, a3, a4}, sp);
}

// A row of one of the data-table manager's tables ([0x35618f0] + 0x10 + table offset), as the game looks it up:
// table->vtable[0x38](0)->vtable[0x30](id); 0 if none. N = the argument registers each of the two calls sets (see call_n).
template <size_t N>
uint64_t table_lookup(::Ctx* c, uint64_t table, uint32_t id) {
    const uint64_t rows = table ? call_n<N>(c, rd<uint64_t>(rd<uint64_t>(table) + 0x38), {table, 0}) : 0;
    return rows ? call_n<N>(c, rd<uint64_t>(rd<uint64_t>(rows) + 0x30), {rows, id}) : 0;
}

}  // namespace nxrt::games::pkp::guest
