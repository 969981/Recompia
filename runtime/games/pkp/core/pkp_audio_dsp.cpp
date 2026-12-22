// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: bit-exact native AArch64 NEON + O(1) algorithmic replacements for the top six call_indirect audio DSP
// pipelines on guest-122 (game 3.0.0, 30 zero-direct-caller targets), phones only (other hosts keep the lifted code):
//   1. 0x1354ec0: mono biquad IIR filter (hoisted FP coefficients, zero V128 SROA / [sp] spills)
//   2. 0x1355500: multi-channel interleaved biquad IIR (2-wide / 4-wide NEON across channels)
//   3. 0x1388298..0x138967c (13 thunks -> 0x13819e0): float32 linear/nearest resampler (exact 2^-k mul, NEON lerp)
//   4. 0x1335200 (-> 0x1375640): lookahead peak limiter (O(W)->O(1) bit-exact monotonic deque min,
//      lazy loop-invariant silent expf hoist, NEON copy/peak/scale/mix, direct in-place sdk math calls)
//   5. 0x13882a0..0x1389684 (13 thunks -> 0x1382020): int16->float32 resampler (exhaustively exact 0/65536-mismatch
//      fma(x, 0x38000100, x * 0x29000100) replacing 10-cycle scalar fdiv by 32767.0f + 4-wide NEON)
//   6. 0x1326730 (-> 0x1349e70 -> 0x133b4e0): reverb / FDN pipeline (133d0a0 stereo power downmix,
//      133d580 tiled NEON 8-tap early reflections, 3x4 parallel NEON comb FDN + vld4q fused matrix accumulate for
//      133a000+133db60, 4-wide NEON 3-stage allpass diffusers, and 133e9c0 2-wide NEON post biquad + delay + scale)
#include "core/pkp_audio_dsp.h"
#include "core/pkp_audio_dsp_kernels.h"
#include "core/pkp_game_version.h"
#include "core/pkp_guest.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "nxrt/dispatch.h"
#include "nxrt/log.h"
#include "nxrt/nxmodule.h"
#include "nxrt/platform_facts.h"
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace nxrt::games::pkp {

#if PKP_GAME_BUILD == 300 && defined(__aarch64__)

namespace {

using namespace audio_dsp_detail;

std::atomic<bool> g_on{false};
std::atomic<bool> g_resolved{false};
uint64_t g_base = 0;

// Hooked guest addresses (ALL 30 have 0 direct callers -> 100% call_indirect):
//   [0]      0x1354ec0 (mono biquad IIR)
//   [1]      0x1355500 (multi-ch biquad IIR)
//   [2]      0x1335200 (bus dynamics/limiter driver -> 0x1375640)
//   [3]      0x1326730 (reverb/FDN driver -> 0x1349e70 -> 0x133b4e0)
//   [4..16]  13 x 6-line `x0 += 8` thunks calling 0x13819e0 (float32 resampler)
//   [17..29] 13 x 6-line `x0 += 8` thunks calling 0x1382020 (int16->float32 resampler)
constexpr uint64_t kHookOffs[] = {
    0x1354ec0ull,
    0x1355500ull,
    0x1335200ull,
    0x1326730ull,
    0x1388298ull, 0x1388440ull, 0x13885e8ull, 0x1388790ull, 0x1388938ull, 0x1388ae0ull,
    0x1388c88ull, 0x1388e30ull, 0x1388fd8ull, 0x1389180ull, 0x1389328ull, 0x13894d0ull, 0x138967cull,
    0x13882a0ull, 0x1388448ull, 0x13885f0ull, 0x1388798ull, 0x1388940ull, 0x1388ae8ull,
    0x1388c90ull, 0x1388e38ull, 0x1388fe0ull, 0x1389188ull, 0x1389330ull, 0x13894d8ull, 0x1389684ull,
};
constexpr size_t kNumHooks = sizeof(kHookOffs) / sizeof(kHookOffs[0]);
static_assert(kNumHooks == 30u);
GuestFn g_orig[kNumHooks]{};  // never cleared once resolved: a call in flight during remove still has its target

// The sdk's lifted math exports, resolved with nxmodule_find_export -> fn_lookup and called in place on the hook's Ctx
// (no import thunk, no Ctx copy)
GuestFn g_fn_log10f = nullptr;     // sdk export "log10f"
GuestFn g_fn_expf   = nullptr;     // sdk export "expf"
GuestFn g_fn_sqrtf  = nullptr;     // sdk export "sqrtf"

// Lifted game helper functions delegated on non-hot/rare branches
GuestFn g_fn_78454 = nullptr;      // 0x1378454
GuestFn g_fn_39080 = nullptr;      // 0x1339080
GuestFn g_fn_39220 = nullptr;      // 0x1339220
GuestFn g_fn_2a440 = nullptr;      // 0x132a440
GuestFn g_fn_73cc0 = nullptr;      // 0x1373cc0
GuestFn g_fn_6ef40 = nullptr;      // 0x136ef40
GuestFn g_fn_49e70 = nullptr;      // 0x1349e70 (reverb dispatcher fallback for 0.6% non-standard modes)
GuestFn g_fn_82020 = nullptr;      // 0x1382020 (s16 resampler fallback for ch > 8)
GuestFn g_fn_819e0 = nullptr;      // 0x13819e0 (f32 resampler fallback for denom < 1<<shift)

// Direct in-place invocation of pure leaf/direct-call sdk math functions (preserve x19..x29, x31, v8..v15)
[[gnu::always_inline]] inline float call_guest_f1(GuestFn fn, float x, ::Ctx* c) noexcept {
    c->v[0].d[0] = 0ull;
    c->v[0].d[1] = 0ull;
    c->v[0].f[0] = x;
    fn(c);
    return c->v[0].f[0];
}
float guest_log10f(float x, void* u) noexcept { return call_guest_f1(g_fn_log10f, x, static_cast<::Ctx*>(u)); }
float guest_expf(float x, void* u) noexcept   { return call_guest_f1(g_fn_expf,   x, static_cast<::Ctx*>(u)); }
float guest_sqrtf(float x, void* u) noexcept  { return call_guest_f1(g_fn_sqrtf,  x, static_cast<::Ctx*>(u)); }

void hook_biquad_mono(::Ctx* c) {
    biquad_mono_native(c->x[0], c->x[1], static_cast<uint32_t>(c->x[2]));
}

void hook_biquad_multi(::Ctx* c) {
    biquad_multi_native(c->x[0], static_cast<uint32_t>(c->x[1]), c->x[2], static_cast<uint32_t>(c->x[3]));
}

void hook_resampler_thunk(::Ctx* c) {
    const uint64_t st = c->x[0] + 8ull;
    if (!resampler_native(st, c->x[1], static_cast<uint32_t>(c->x[2]), c->x[3],
                          c->x[4], static_cast<uint32_t>(c->x[5]), c->x[6])) [[unlikely]] {
        c->x[0] = st;
        g_fn_819e0(c);
    }
}

void hook_resampler_s16_thunk(::Ctx* c) {
    const uint64_t st = c->x[0] + 8ull;
    if (!resampler_s16_native(st, c->x[1], static_cast<uint32_t>(c->x[2]), c->x[3],
                              c->x[4], static_cast<uint32_t>(c->x[5]), c->x[6])) [[unlikely]] {
        c->x[0] = st;
        g_fn_82020(c);
    }
}

// Native replacement for 0x1335200: delegates minor crossover/meter helpers to the
// original lifted functions while routing 0x1375640 to limiter_native() and NEON-vectorizing
// the band sum loop 0x13357e0.
void hook_bus_dynamics(::Ctx* c) {
    const uint64_t obj = c->x[0];
    const uint64_t ctx19 = mem_rd<uint64_t>(obj + 8ull);
    const uint64_t eng = mem_rd<uint64_t>(ctx19 + 24ull);
    const uint32_t nsamples = mem_rd<uint32_t>(ctx19 + 36ull);
    const uint32_t sample_rate = mem_rd<uint32_t>(eng + 740ull);
    const uint64_t sp_orig = c->x[31];
    const uint64_t lr_orig = c->x[30];
    // Reserve 96 bytes of guest stack for band pointer array [sp+32..88] and helper stack args [sp+0..24]
    const uint64_t sp = sp_orig - 96ull;
    c->x[31] = sp;

    auto call_vfn = [&](uint64_t vfn, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) noexcept {
        c->x[0] = a0; c->x[1] = a1; c->x[2] = a2; c->x[3] = a3;
        dispatch_call(c, vfn);
    };

    if (mem_rd<uint8_t>(obj + 480ull) != 0u) {
        const uint64_t m_obj = mem_rd<uint64_t>(eng + 712ull);
        const uint64_t m_vfn = mem_rd<uint64_t>(mem_rd<uint64_t>(m_obj) + 32ull);
        c->x[0] = m_obj;
        dispatch_call(c, m_vfn);
        const float gain_in = c->v[0].f[0];
        if (mem_rd<uint8_t>(ctx19 + 70ull) != 0u) {
            const uint32_t nb = mem_rd<uint32_t>(obj + 564ull);
            const uint64_t bands = mem_rd<uint64_t>(obj + 584ull);
            for (uint32_t i = 0u; i < nb; ++i) {
                c->x[0] = bands + static_cast<uint64_t>(i) * 136ull;
                c->v[0].d[0] = 0ull; c->v[0].d[1] = 0ull;
                c->v[0].f[0] = gain_in;
                g_fn_78454(c);
            }
        } else {
            c->x[0] = mem_rd<uint64_t>(obj + 584ull);
            c->v[0].d[0] = 0ull; c->v[0].d[1] = 0ull;
            c->v[0].f[0] = gain_in;
            g_fn_78454(c);
        }
    }

    const uint64_t filt_arr = mem_rd<uint64_t>(obj + 552ull);
    const uint64_t audio_buf = mem_rd<uint64_t>(obj + 88ull);
    const uint32_t ch = mem_rd<uint32_t>(obj + 80ull);
    for (uint64_t off : {16ull, 24ull, 32ull, 40ull}) {
        const uint64_t fo = mem_rd<uint64_t>(filt_arr + off);
        const uint64_t vfn = mem_rd<uint64_t>(mem_rd<uint64_t>(fo) + 64ull);
        call_vfn(vfn, fo, ch, audio_buf, nsamples);
    }

    const LimiterMathFns mf{&guest_log10f, &guest_expf, c};
    const uint8_t multiband = mem_rd<uint8_t>(ctx19 + 70ull);
    const uint64_t meter_buf = mem_rd<uint64_t>(obj + 472ull);

    auto rms_normalize = [&](uint64_t arr, uint32_t count) noexcept {
        const float n_f = static_cast<float>(nsamples);
        for (uint32_t k = 0u; k < count; ++k) {
            const float v = mem_rd<float>(arr + (static_cast<uint64_t>(k) << 2));
            if (v > 0.0f) {
                const float q = f_div(v, n_f);
                float r = f_sqrt(q);
                if (r != r) [[unlikely]] r = call_guest_f1(g_fn_sqrtf, q, c);
                mem_wr<float>(arr + (static_cast<uint64_t>(k) << 2), r);
            }
        }
    };

    if (multiband == 0u) {
        const uint64_t p0 = mem_rd<uint64_t>(obj + 584ull);
        const uint64_t st0 = p0 + 40ull;
        const uint32_t mode = mem_rd<uint16_t>(p0) & 0xf000u;
        if (mode == 0x2000u) {
            limiter_native(nsamples, sample_rate, audio_buf, ch, audio_buf, ch, p0, st0, meter_buf, mf);
        } else if (mode == 0x1000u) {
            mem_wr<uint64_t>(sp, meter_buf);
            c->x[0] = nsamples; c->x[1] = sample_rate; c->x[2] = audio_buf; c->x[3] = ch;
            c->x[4] = audio_buf; c->x[5] = ch; c->x[6] = p0; c->x[7] = st0;
            g_fn_73cc0(c);
        } else {
            mem_wr<uint64_t>(sp, st0);
            mem_wr<uint8_t>(sp + 8ull, 0u);
            mem_wr<uint64_t>(sp + 16ull, meter_buf);
            c->x[0] = nsamples; c->x[1] = sample_rate; c->x[2] = audio_buf; c->x[3] = ch;
            c->x[4] = audio_buf; c->x[5] = ch; c->x[6] = p0; c->x[7] = st0;
            g_fn_6ef40(c);
        }
        c->x[30] = lr_orig;
        c->x[31] = sp_orig;
        return;
    }

    // Multi-band path (159,583 profiled calls: 2 calls per 5 ms tick)
    if (meter_buf != 0ull) {
        const uint8_t b0_flags = mem_rd<uint8_t>(mem_rd<uint64_t>(obj + 584ull));
        c->x[0] = ch; c->x[1] = audio_buf; c->x[2] = nsamples; c->x[3] = meter_buf;
        if (b0_flags & 2u) {
            g_fn_39220(c);
            rms_normalize(meter_buf, ch);
        } else {
            g_fn_39080(c);
        }
    }

    const uint32_t stride_el = ch * nsamples;
    const uint64_t bptr0 = audio_buf + (static_cast<uint64_t>(stride_el) << 2);
    const uint64_t bptr1 = audio_buf + (static_cast<uint64_t>(stride_el * 2u) << 2);
    const uint64_t bptr2 = audio_buf + (static_cast<uint64_t>(stride_el * 3u) << 2);
    const uint64_t scratch_b = audio_buf + (static_cast<uint64_t>(stride_el * 4u) << 2);
    const uint64_t out_ptrs = sp + 32ull;
    const uint64_t in_ptrs = sp + 64ull;
    mem_wr<uint64_t>(out_ptrs, bptr0);
    mem_wr<uint64_t>(out_ptrs + 8ull, bptr1);
    mem_wr<uint64_t>(out_ptrs + 16ull, bptr2);
    mem_wr<uint64_t>(in_ptrs, bptr0);
    mem_wr<uint64_t>(in_ptrs + 8ull, bptr1);
    mem_wr<uint64_t>(in_ptrs + 16ull, bptr2);

    c->x[0] = mem_rd<uint64_t>(obj + 576ull);
    c->x[1] = audio_buf;
    c->x[2] = out_ptrs;
    c->x[3] = scratch_b;
    c->x[4] = ch;
    c->x[5] = nsamples;
    c->x[6] = mem_rd<uint32_t>(obj + 564ull);
    g_fn_2a440(c);

    const uint64_t meter2 = mem_rd<uint64_t>(obj + 472ull);
    if (meter2 != 0ull) {
        const uint32_t nb = mem_rd<uint32_t>(obj + 564ull);
        uint32_t m_off = ch;
        if (nb != 0u) {
            const uint8_t b0_flags = mem_rd<uint8_t>(mem_rd<uint64_t>(obj + 584ull));
            for (uint32_t i = 0u; i < nb; ++i) {
                const uint64_t band_in = mem_rd<uint64_t>(in_ptrs + (static_cast<uint64_t>(i) << 3));
                const uint64_t mdst = mem_rd<uint64_t>(obj + 472ull) + (static_cast<uint64_t>(m_off) << 2);
                c->x[0] = ch; c->x[1] = band_in; c->x[2] = nsamples; c->x[3] = mdst;
                if (b0_flags & 2u) {
                    g_fn_39220(c);
                    rms_normalize(mdst, ch);
                } else {
                    g_fn_39080(c);
                }
                m_off += ch;
            }
        }
        const uint32_t max_b = mem_rd<uint32_t>(obj + 560ull);
        if (nb < max_b) {
            const uint32_t cur_ch = mem_rd<uint32_t>(obj + 80ull);
            if (cur_ch != 0u) {
                for (uint32_t b = nb; b < max_b; ++b) {
                    const uint64_t mp = mem_rd<uint64_t>(obj + 472ull);
                    const uint32_t cnt = mem_rd<uint32_t>(obj + 80ull);
                    for (uint32_t k = 0u; k < cnt; ++k)
                        mem_wr<uint32_t>(mp + (static_cast<uint64_t>(m_off + k) << 2), 0u);
                    m_off += cnt;
                }
            }
        }
    }

    const uint64_t zero_bytes = (static_cast<uint64_t>(nsamples) * static_cast<uint64_t>(ch)) << 2;
    if (zero_bytes) std::memset(reinterpret_cast<void*>(static_cast<uintptr_t>(audio_buf)), 0, static_cast<size_t>(zero_bytes));

    const uint32_t nb_final = mem_rd<uint32_t>(obj + 564ull);
    for (uint32_t b = 0u; b < nb_final; ++b) {
        const uint64_t bands = mem_rd<uint64_t>(obj + 584ull);
        const uint64_t bp = bands + static_cast<uint64_t>(b) * 136ull;
        const uint64_t bst = bp + 40ull;
        const uint64_t band_in = mem_rd<uint64_t>(in_ptrs + (static_cast<uint64_t>(b) << 3));
        const uint64_t band_out = mem_rd<uint64_t>(out_ptrs + (static_cast<uint64_t>(b) << 3));
        const uint32_t mode = mem_rd<uint32_t>(bp) & 0xf000u;
        if (mode == 0x2000u) {
            limiter_native(nsamples, sample_rate, band_in, ch, band_out, ch, bp, bst, 0ull, mf);
        } else if (mode == 0x1000u) {
            mem_wr<uint64_t>(sp, 0ull);
            c->x[0] = nsamples; c->x[1] = sample_rate; c->x[2] = band_in; c->x[3] = ch;
            c->x[4] = band_out; c->x[5] = ch; c->x[6] = bp; c->x[7] = bst;
            g_fn_73cc0(c);
        } else {
            mem_wr<uint64_t>(sp, bst);
            mem_wr<uint8_t>(sp + 8ull, 0u);
            mem_wr<uint64_t>(sp + 16ull, 0ull);
            c->x[0] = nsamples; c->x[1] = sample_rate; c->x[2] = band_in; c->x[3] = ch;
            c->x[4] = band_out; c->x[5] = ch; c->x[6] = bp; c->x[7] = bst;
            g_fn_6ef40(c);
        }
        // Sum band_out into audio_buf (0x13357ac..0x1335858)
        if (nsamples != 0u && ch != 0u) {
            const uint32_t total = nsamples * ch;
            uint32_t k = 0u;
            if (ranges_disjoint(audio_buf, static_cast<uint64_t>(total) << 2, band_out, static_cast<uint64_t>(total) << 2)) [[likely]] {
                for (; k + 4u <= total; k += 4u) {
                    const uint64_t off = static_cast<uint64_t>(k) << 2;
                    v4_st(audio_buf + off, v4_add(v4_ld(band_out + off), v4_ld(audio_buf + off)));
                }
            }
            for (; k < total; ++k) {
                const uint64_t off = static_cast<uint64_t>(k) << 2;
                mem_wr<float>(audio_buf + off, f_add(mem_rd<float>(band_out + off), mem_rd<float>(audio_buf + off)));
            }
        }
    }
    c->x[30] = lr_orig;
    c->x[31] = sp_orig;
}

// Native replacement for 0x1326730, the reverb driver: runs reverb_main_native() on the standard-mode path (99.4 % of calls:
// mode 0, the three mode flags clear, flag79 0, 1 to 8 channels, samples > 0), hands every other mode to the lifted 0x1349e70, and
// then makes the same tail call of the reverb's output callback as the original.
void hook_reverb(::Ctx* c) {
    const uint64_t obj = c->x[0];
    const uint64_t lr_orig = c->x[30];
    const uint64_t sp_orig = c->x[31];
    const uint64_t ctx_ptr = mem_rd<uint64_t>(obj + 8ull);
    const uint64_t audio_buf = mem_rd<uint64_t>(obj + 88ull);
    const uint32_t nch = mem_rd<uint32_t>(obj + 80ull);
    const uint32_t nsamples = mem_rd<uint32_t>(ctx_ptr + 36ull);
    const uint64_t rev = obj + 472ull;
    const uint32_t mode = mem_rd<uint32_t>(rev + 520ull);
    const uint8_t f524 = mem_rd<uint8_t>(rev + 524ull);
    const uint8_t f525 = mem_rd<uint8_t>(rev + 525ull);
    const uint8_t f526 = mem_rd<uint8_t>(rev + 526ull);
    const uint64_t params = rev + 48ull;
    const uint64_t state = rev + 448ull;

    if (mode == 0u && f524 != 1u && f525 != 1u && f526 != 1u &&
        nch >= 1u && nch <= 8u && nsamples > 0u && mem_rd<uint8_t>(state + 79ull) == 0u) [[likely]] {
        const ReverbMathFns mf{&guest_sqrtf, c};
        reverb_main_native(g_base, nch, nsamples, audio_buf, params, state, mf);
    } else {
        c->x[0] = rev;
        c->x[1] = nch;
        c->x[2] = nsamples;
        c->x[3] = audio_buf;
        g_fn_49e70(c);
    }

    const uint64_t cb_obj = mem_rd<uint64_t>(obj + 1016ull);
    if (cb_obj != 0ull) [[unlikely]] {
        const uint64_t vt = mem_rd<uint64_t>(cb_obj);
        const uint64_t fn_addr = mem_rd<uint64_t>(vt + 40ull);
        c->x[0] = cb_obj;
        c->x[1] = mem_rd<uint64_t>(obj + 1000ull);
        c->x[2] = audio_buf;
        c->x[3] = fn_addr;
        c->x[8] = vt;
        c->x[30] = lr_orig;
        c->x[31] = sp_orig;
        dispatch_call(c, fn_addr);
        return;
    }
    c->x[0] = 0ull;
    c->x[30] = lr_orig;
    c->x[31] = sp_orig;
}

bool ensure_resolved() {
    if (g_resolved.load(std::memory_order_acquire)) return true;
    if (!g_base) return false;
    const uint64_t a_log10f = nxmodule_find_export("log10f");
    const uint64_t a_expf   = nxmodule_find_export("expf");
    const uint64_t a_sqrtf  = nxmodule_find_export("sqrtf");
    if (!a_log10f || !a_expf || !a_sqrtf) return false;
    g_fn_log10f = fn_lookup(a_log10f);
    g_fn_expf   = fn_lookup(a_expf);
    g_fn_sqrtf  = fn_lookup(a_sqrtf);
    g_fn_78454  = fn_lookup(g_base + 0x1378454ull);
    g_fn_39080  = fn_lookup(g_base + 0x1339080ull);
    g_fn_39220  = fn_lookup(g_base + 0x1339220ull);
    g_fn_2a440  = fn_lookup(g_base + 0x132a440ull);
    g_fn_73cc0  = fn_lookup(g_base + 0x1373cc0ull);
    g_fn_6ef40  = fn_lookup(g_base + 0x136ef40ull);
    g_fn_49e70  = fn_lookup(g_base + 0x1349e70ull);
    g_fn_82020  = fn_lookup(g_base + 0x1382020ull);
    g_fn_819e0  = fn_lookup(g_base + 0x13819e0ull);
    if (!g_fn_log10f || !g_fn_expf || !g_fn_sqrtf || !g_fn_78454 || !g_fn_39080 ||
        !g_fn_39220 || !g_fn_2a440 || !g_fn_73cc0 || !g_fn_6ef40 || !g_fn_49e70 || !g_fn_82020 || !g_fn_819e0)
        return false;
    for (size_t i = 0; i < kNumHooks; ++i) {
        g_orig[i] = fn_lookup(g_base + kHookOffs[i]);
        if (!g_orig[i]) return false;
    }
    g_resolved.store(true, std::memory_order_release);
    return true;
}

void sync_hooks(bool want) {
    if (want == g_on.load(std::memory_order_relaxed)) return;
    if (want) {
        if (!ensure_resolved()) return;
        fn_register(g_base + kHookOffs[0], &hook_biquad_mono);
        fn_register(g_base + kHookOffs[1], &hook_biquad_multi);
        fn_register(g_base + kHookOffs[2], &hook_bus_dynamics);
        fn_register(g_base + kHookOffs[3], &hook_reverb);
        for (size_t i = 4; i < 17; ++i)
            fn_register(g_base + kHookOffs[i], &hook_resampler_thunk);
        for (size_t i = 17; i < kNumHooks; ++i)
            fn_register(g_base + kHookOffs[i], &hook_resampler_s16_thunk);
        g_on.store(true, std::memory_order_release);
        NXLOG_I("pkp", "audio_dsp_fast: native NEON/O(1) guest-122 DSP hooks enabled (30 indirect targets)");
    } else {
        g_on.store(false, std::memory_order_release);
        for (size_t i = 0; i < kNumHooks; ++i)
            if (g_orig[i]) fn_register(g_base + kHookOffs[i], g_orig[i]);
        NXLOG_I("pkp", "audio_dsp_fast: restored original lifted audio DSP targets");
    }
}

void install(const FeatureInstall& in) {
    if (g_base != in.base) {
        g_resolved.store(false, std::memory_order_release);
        g_base = in.base;
    }
}
// The sdk exports resolve once the modules are loaded: the first game frame after that registers the hooks, later frames return at once.
void game_frame(::Ctx*) { sync_hooks(true); }
void remove() { sync_hooks(false); }

}  // namespace

const Feature kAudioDspFeature = {
    .name = "audio_dsp_fast",
    .install = facts::kPhone ? &install : nullptr,
    .remove = facts::kPhone ? &remove : nullptr,
    .game_frame = facts::kPhone ? &game_frame : nullptr,
};

#else  // not build 300 on AArch64: nothing to install
const Feature kAudioDspFeature = {.name = "audio_dsp_fast"};
#endif

}  // namespace nxrt::games::pkp
