// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: native audio DSP kernel 6 (3.0.0, AArch64): the reverb / FDN pipeline.
#include "core/pkp_audio_dsp_kernels.h"

namespace nxrt::games::pkp::audio_dsp_detail {

#if PKP_GAME_BUILD == 300 && defined(__aarch64__)

// =================================================================================================
// 6. 0x133b4e0: Reverb / FDN Pipeline (reached via 0x1326730 -> 0x1349e70, 99.4% of calls)
//    Profiled: 79,311 calls (200 Hz, 100% flag79==0), 2.79B blocks across 6 sub-kernels:
//      6a. 0x133d0a0: stereo power downmix (4-wide NEON vld2q + vsqrtq + NaN fallback)
//      6b. 0x133d580: 8-tap early reflections (256-sample L1 tile, direct ring read + 4-wide NEON fmla)
//      6c. 0x133a000 and 0x133db60: 12 damped comb FDN in 3x4 parallel NEON batches, vld4q matrix accumulate
//      6d. 0x133b4e0 0x133bde0/be60/bee0: 3 cascaded allpass diffusers in 4-wide NEON (delay>=4)
//      6e. 0x133e9c0: 2-wide NEON post biquad + contiguous ring copy + 4-wide NEON gain scale
// =================================================================================================
// Ring-buffer contiguous write helper (exact match for wr = (wr + 1 >= cap) ? 0 : wr + 1)
[[gnu::always_inline]] inline uint32_t reverb_ring_write_contig(
    uint64_t ring_buf, uint32_t cap, uint32_t wr, uint64_t src, uint32_t n) noexcept {
    if (cap != 0u && wr < cap && ranges_disjoint(ring_buf, static_cast<uint64_t>(cap) << 2, src, static_cast<uint64_t>(n) << 2)) [[likely]] {
        uint32_t done = 0u;
        while (done < n) {
            uint32_t seg = n - done;
            const uint32_t room = cap - wr;
            if (room < seg) seg = room;
            std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(ring_buf + (static_cast<uint64_t>(wr) << 2))),
                        reinterpret_cast<const void*>(static_cast<uintptr_t>(src + (static_cast<uint64_t>(done) << 2))),
                        static_cast<size_t>(seg) << 2);
            wr += seg;
            if (wr >= cap) wr = 0u;
            done += seg;
        }
        return wr;
    }
    for (uint32_t i = 0u; i < n; ++i) {
        const float v = mem_rd<float>(src + (static_cast<uint64_t>(i) << 2));
        mem_wr<float>(ring_buf + (static_cast<uint64_t>(wr) << 2), v);
        wr = (wr + 1u >= cap) ? 0u : (wr + 1u);
    }
    return wr;
}

// Ring-buffer contiguous read helper (exact match for 0x133b4e0 / d580 / e9c0 wrap memcpy)
[[gnu::always_inline]] inline uint32_t reverb_ring_read_contig(
    uint64_t ring_buf, uint32_t cap, uint32_t rd, uint64_t dst, uint32_t n) noexcept {
    if (cap == 0u || rd >= cap || n > cap) [[unlikely]] {
        for (uint32_t i = 0u; i < n; ++i) {
            mem_wr<float>(dst + (static_cast<uint64_t>(i) << 2),
                          cap ? mem_rd<float>(ring_buf + (static_cast<uint64_t>(rd % cap) << 2)) : 0.0f);
            rd = (cap && rd + 1u < cap) ? (rd + 1u) : 0u;
        }
        return rd;
    }
    const uint32_t end = rd + n;
    if (end < cap) {
        std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(dst)),
                    reinterpret_cast<const void*>(static_cast<uintptr_t>(ring_buf + (static_cast<uint64_t>(rd) << 2))),
                    static_cast<size_t>(n) << 2);
        return end;
    }
    const uint32_t n1 = cap - rd;
    if (n1 != 0u) {
        std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(dst)),
                    reinterpret_cast<const void*>(static_cast<uintptr_t>(ring_buf + (static_cast<uint64_t>(rd) << 2))),
                    static_cast<size_t>(n1) << 2);
    }
    const uint32_t n2 = n - n1;
    if (n2 != 0u) {
        std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(dst + (static_cast<uint64_t>(n1) << 2))),
                    reinterpret_cast<const void*>(static_cast<uintptr_t>(ring_buf)),
                    static_cast<size_t>(n2) << 2);
    }
    return n2;
}

// 6a. 0x133d0a0: stereo signed-power downmix
[[gnu::noinline]] void reverb_downmix_native(
    uint64_t base, uint32_t nch, uint32_t nsamples,
    uint64_t dst_l, uint64_t dst_r, uint64_t audio_buf, const ReverbMathFns& mf) noexcept {

    const uint64_t l_tbl = base + 0x29934e4ull;
    const uint64_t r_tbl = base + 0x2993504ull;
    float cnt_l = 0.0f;
    float cnt_r = 0.0f;
    for (uint32_t c = 0u; c < nch; ++c) {
        if (mem_rd<float>(l_tbl + (static_cast<uint64_t>(c) << 2)) > 0.0f) cnt_l = f_add(cnt_l, 1.0f);
        if (mem_rd<float>(r_tbl + (static_cast<uint64_t>(c) << 2)) > 0.0f) cnt_r = f_add(cnt_r, 1.0f);
    }
    const float inv_l = (cnt_l > 0.0f) ? f_div(1.0f, cnt_l) : 0.0f;
    const float inv_r = (cnt_r > 0.0f) ? f_div(1.0f, cnt_r) : 0.0f;

    const uint64_t out_bytes = static_cast<uint64_t>(nsamples) << 2;
    if (out_bytes != 0ull) {
        std::memset(reinterpret_cast<void*>(static_cast<uintptr_t>(dst_l)), 0, static_cast<size_t>(out_bytes));
        std::memset(reinterpret_cast<void*>(static_cast<uintptr_t>(dst_r)), 0, static_cast<size_t>(out_bytes));
    }
    if (nsamples == 0u) return;

    auto signed_sqrt_scalar = [&](float acc, float inv) noexcept -> float {
        if (!(acc < 0.0f)) {
            const float v1 = f_mul(inv, acc);
            float r = f_sqrt(v1);
            if (r != r) [[unlikely]] r = mf.sqrtf_fn(v1, mf.user);
            return r;
        }
        const float v1 = f_neg(f_mul(acc, inv));
        float r = f_sqrt(v1);
        if (r != r) [[unlikely]] r = mf.sqrtf_fn(v1, mf.user);
        return f_neg(r);
    };

    const uint64_t in_bytes = (static_cast<uint64_t>(nsamples) * static_cast<uint64_t>(nch)) << 2;
    const bool disjoint = ranges_disjoint(dst_l, out_bytes, dst_r, out_bytes) &&
                          ranges_disjoint(dst_l, out_bytes, audio_buf, in_bytes) &&
                          ranges_disjoint(dst_r, out_bytes, audio_buf, in_bytes);

    uint32_t i = 0u;
    if (nch == 2u && disjoint && (audio_buf & 3ull) == 0ull) [[likely]] {
        const F32x4 vzero = v4_dup(0.0f);
        for (; i + 4u <= nsamples; i += 4u) {
            F32x4 x0, x1;
            v2x4_ld_stereo(audio_buf + (static_cast<uint64_t>(i) << 3), x0, x1);
            const F32x4 p0 = v4_mul_lhs(x0, v4_abs(x0));
            const F32x4 p1 = v4_mul_lhs(x1, v4_abs(x1));
            const F32x4 acc_l = v4_fma_s(v4_add(p0, vzero), p1, 0.0f);
            const F32x4 acc_r = v4_add(p1, v4_fma_s(vzero, p0, 0.0f));
            const F32x4 v1l = v4_neg_if_lt0(v4_mul_s(acc_l, inv_l), acc_l);
            const F32x4 v1r = v4_neg_if_lt0(v4_mul_s(acc_r, inv_r), acc_r);
            const F32x4 rl = v4_sqrt(v1l);
            const F32x4 rr = v4_sqrt(v1r);
            if (!v4_any_nan2(rl, rr)) [[likely]] {
                v4_st(dst_l + (static_cast<uint64_t>(i) << 2), v4_neg_if_lt0(rl, acc_l));
                v4_st(dst_r + (static_cast<uint64_t>(i) << 2), v4_neg_if_lt0(rr, acc_r));
                continue;
            }
            float al[4], ar[4];
            v4_extract(acc_l, al);
            v4_extract(acc_r, ar);
            for (uint32_t k = 0u; k < 4u; ++k) {
                mem_wr<float>(dst_l + (static_cast<uint64_t>(i + k) << 2), signed_sqrt_scalar(al[k], inv_l));
                mem_wr<float>(dst_r + (static_cast<uint64_t>(i + k) << 2), signed_sqrt_scalar(ar[k], inv_r));
            }
        }
    }

    float l_w[8]{}, r_w[8]{};
    for (uint32_t c = 4u; c < nch && c < 8u; ++c) {
        l_w[c] = mem_rd<float>(l_tbl + (static_cast<uint64_t>(c) << 2));
        r_w[c] = mem_rd<float>(r_tbl + (static_cast<uint64_t>(c) << 2));
    }
    for (; i < nsamples; ++i) {
        const uint64_t row = audio_buf + (static_cast<uint64_t>(i * nch) << 2);
        const uint64_t lo = dst_l + (static_cast<uint64_t>(i) << 2);
        const uint64_t ro = dst_r + (static_cast<uint64_t>(i) << 2);
        if (disjoint) {
            float acc_l = 0.0f;
            float acc_r = 0.0f;
            {
                const float x = mem_rd<float>(row);
                const float p = f_mul(x, f_abs(x));
                acc_l = f_add(p, acc_l);
                acc_r = f_fma(p, 0.0f, acc_r);
            }
            if (nch >= 2u) {
                const float x = mem_rd<float>(row + 4ull);
                const float p = f_mul(x, f_abs(x));
                acc_l = f_fma(p, 0.0f, acc_l);
                acc_r = f_add(p, acc_r);
            }
            if (nch >= 3u) {
                const float x = mem_rd<float>(row + 8ull);
                const float p = f_mul(x, f_abs(x));
                acc_l = f_fma(p, 0.5f, acc_l);
                acc_r = f_fma(p, 0.5f, acc_r);
            }
            for (uint32_t c = 4u; c < nch; ++c) {
                const float x = mem_rd<float>(row + (static_cast<uint64_t>(c) << 2));
                const float p = f_mul(x, f_abs(x));
                acc_l = f_fma(p, l_w[c], acc_l);
                acc_r = f_fma(p, r_w[c], acc_r);
            }
            mem_wr<float>(lo, signed_sqrt_scalar(acc_l, inv_l));
            mem_wr<float>(ro, signed_sqrt_scalar(acc_r, inv_r));
        } else {
            // Exact alias-safe fallback
            {
                const float x = mem_rd<float>(row);
                const float p = f_mul(x, f_abs(x));
                mem_wr<float>(lo, f_add(p, mem_rd<float>(lo)));
                mem_wr<float>(ro, f_fma(p, 0.0f, mem_rd<float>(ro)));
            }
            if (nch >= 2u) {
                const float x = mem_rd<float>(row + 4ull);
                const float p = f_mul(x, f_abs(x));
                mem_wr<float>(lo, f_fma(p, 0.0f, mem_rd<float>(lo)));
                mem_wr<float>(ro, f_add(p, mem_rd<float>(ro)));
            }
            if (nch >= 3u) {
                const float x = mem_rd<float>(row + 8ull);
                const float p = f_mul(x, f_abs(x));
                mem_wr<float>(lo, f_fma(p, 0.5f, mem_rd<float>(lo)));
                mem_wr<float>(ro, f_fma(p, 0.5f, mem_rd<float>(ro)));
            }
            for (uint32_t c = 4u; c < nch; ++c) {
                const float x = mem_rd<float>(row + (static_cast<uint64_t>(c) << 2));
                const float p = f_mul(x, f_abs(x));
                mem_wr<float>(lo, f_fma(p, l_w[c], mem_rd<float>(lo)));
                mem_wr<float>(ro, f_fma(p, r_w[c], mem_rd<float>(ro)));
            }
            mem_wr<float>(lo, signed_sqrt_scalar(mem_rd<float>(lo), inv_l));
            mem_wr<float>(ro, signed_sqrt_scalar(mem_rd<float>(ro), inv_r));
        }
    }
}

// 6b. 0x133d580: 8-tap early reflections (direct ring read + tiled 4-wide NEON FMA)
[[gnu::noinline]] void reverb_early_refl_native(
    uint32_t nch, uint32_t nsamples, uint64_t s_er_tmp,
    uint64_t audio_buf, uint64_t er_rings, uint64_t er_gains_ptr) noexcept {

    float gains[8];
    for (int t = 0; t < 8; ++t) gains[t] = mem_rd<float>(er_gains_ptr + (static_cast<uint64_t>(t) << 2));
    const uint64_t audio_bytes = (static_cast<uint64_t>(nch) * static_cast<uint64_t>(nsamples)) << 2;

    // Fast 256-sample tiled NEON path for contiguous L1 accumulation
    auto accum_tile = [](float* __restrict acc, uint64_t ring_buf, uint32_t cap,
                         uint32_t rd, uint32_t len, float g) noexcept -> uint32_t {
        uint32_t n1 = len;
        if (rd + len >= cap) n1 = cap - rd;
        const uint32_t n2 = len - n1;
        uint32_t k = 0u;
        for (; k + 4u <= n1; k += 4u) {
            const F32x4 v = v4_ld(ring_buf + (static_cast<uint64_t>(rd + k) << 2));
            v4_st_ptr(acc + k, v4_fma_s(v4_ld_ptr(acc + k), v, g));
        }
        for (; k < n1; ++k) acc[k] = f_fma(mem_rd<float>(ring_buf + (static_cast<uint64_t>(rd + k) << 2)), g, acc[k]);
        uint32_t j = 0u;
        for (; j + 4u <= n2; j += 4u) {
            const F32x4 v = v4_ld(ring_buf + (static_cast<uint64_t>(j) << 2));
            v4_st_ptr(acc + n1 + j, v4_fma_s(v4_ld_ptr(acc + n1 + j), v, g));
        }
        for (; j < n2; ++j) acc[n1 + j] = f_fma(mem_rd<float>(ring_buf + (static_cast<uint64_t>(j) << 2)), g, acc[n1 + j]);
        return (rd + len < cap) ? (rd + len) : n2;
    };

    if (nch == 2u && (audio_buf & 3ull) == 0ull) [[likely]] {
        const uint64_t r0 = er_rings;
        const uint64_t r1 = er_rings + 80ull;
        const uint64_t b0 = mem_rd<uint64_t>(r0);
        const uint64_t b1 = mem_rd<uint64_t>(r1);
        const uint32_t c0 = mem_rd<uint32_t>(r0 + 44ull);
        const uint32_t c1 = mem_rd<uint32_t>(r1 + 44ull);
        uint32_t rd0[8], rd1[8];
        bool ok = (c0 != 0u && c1 != 0u && nsamples <= c0 && nsamples <= c1 &&
                   ranges_disjoint(audio_buf, audio_bytes, b0, static_cast<uint64_t>(c0) << 2) &&
                   ranges_disjoint(audio_buf, audio_bytes, b1, static_cast<uint64_t>(c1) << 2));
        if (ok) {
            for (int t = 0; t < 8; ++t) {
                rd0[t] = mem_rd<uint32_t>(r0 + 8ull + (static_cast<uint64_t>(t) << 2));
                rd1[t] = mem_rd<uint32_t>(r1 + 8ull + (static_cast<uint64_t>(t) << 2));
                if (rd0[t] >= c0 || rd1[t] >= c1) { ok = false; break; }
            }
        }
        if (ok) [[likely]] {
            alignas(16) float acc0[256];
            alignas(16) float acc1[256];
            for (uint32_t base = 0u; base < nsamples; base += 256u) {
                const uint32_t len = (nsamples - base < 256u) ? (nsamples - base) : 256u;
                std::memset(acc0, 0, static_cast<size_t>(len) << 2);
                std::memset(acc1, 0, static_cast<size_t>(len) << 2);
                for (int t = 0; t < 8; ++t) rd0[t] = accum_tile(acc0, b0, c0, rd0[t], len, gains[t]);
                for (int t = 0; t < 8; ++t) rd1[t] = accum_tile(acc1, b1, c1, rd1[t], len, gains[t]);
                uint32_t k = 0u;
                for (; k + 4u <= len; k += 4u) {
                    v2x4_st_stereo(audio_buf + (static_cast<uint64_t>(base + k) << 3),
                                   v4_ld_ptr(acc0 + k), v4_ld_ptr(acc1 + k));
                }
                for (; k < len; ++k) {
                    mem_wr<float>(audio_buf + (static_cast<uint64_t>(base + k) << 3), acc0[k]);
                    mem_wr<float>(audio_buf + (static_cast<uint64_t>(base + k) << 3) + 4ull, acc1[k]);
                }
            }
            for (int t = 0; t < 8; ++t) {
                mem_wr<uint32_t>(r0 + 8ull + (static_cast<uint64_t>(t) << 2), rd0[t]);
                mem_wr<uint32_t>(r1 + 8ull + (static_cast<uint64_t>(t) << 2), rd1[t]);
            }
            return;
        }
    }

    alignas(16) float acc[256];
    for (uint32_t ch = 0u; ch < nch; ++ch) {
        if (ch == 3u) continue;
        const uint64_t ring = er_rings + static_cast<uint64_t>(ch) * 80ull;
        const uint64_t buf = mem_rd<uint64_t>(ring);
        const uint32_t cap = mem_rd<uint32_t>(ring + 44ull);
        uint32_t rd[8];
        bool ok = (cap != 0u && nsamples <= cap &&
                   ranges_disjoint(audio_buf, audio_bytes, buf, static_cast<uint64_t>(cap) << 2));
        if (ok) {
            for (int t = 0; t < 8; ++t) {
                rd[t] = mem_rd<uint32_t>(ring + 8ull + (static_cast<uint64_t>(t) << 2));
                if (rd[t] >= cap) { ok = false; break; }
            }
        }
        if (ok) {
            for (uint32_t base = 0u; base < nsamples; base += 256u) {
                const uint32_t len = (nsamples - base < 256u) ? (nsamples - base) : 256u;
                std::memset(acc, 0, static_cast<size_t>(len) << 2);
                for (int t = 0; t < 8; ++t) rd[t] = accum_tile(acc, buf, cap, rd[t], len, gains[t]);
                for (uint32_t k = 0u; k < len; ++k)
                    mem_wr<float>(audio_buf + (static_cast<uint64_t>((base + k) * nch + ch) << 2), acc[k]);
            }
            for (int t = 0; t < 8; ++t)
                mem_wr<uint32_t>(ring + 8ull + (static_cast<uint64_t>(t) << 2), rd[t]);
        } else {
            for (int t = 0; t < 8; ++t) {
                const uint32_t r = mem_rd<uint32_t>(ring + 8ull + (static_cast<uint64_t>(t) << 2));
                const uint32_t nr = reverb_ring_read_contig(buf, cap, r, s_er_tmp, nsamples);
                mem_wr<uint32_t>(ring + 8ull + (static_cast<uint64_t>(t) << 2), nr);
                const float g = gains[t];
                for (uint32_t i = 0u; i < nsamples; ++i) {
                    const uint64_t dst_a = audio_buf + (static_cast<uint64_t>(i * nch + ch) << 2);
                    mem_wr<float>(dst_a, f_fma(mem_rd<float>(s_er_tmp + (static_cast<uint64_t>(i) << 2)), g, mem_rd<float>(dst_a)));
                }
            }
        }
    }
}

// Dedicated leaf helpers for 4-comb parallel NEON inner loops: isolating register allocation from
// reverb_comb_fdn_native eliminates all 9 per-sample stack pointer reloads.
struct Comb4Coeffs {
    F32x4 g_fb, g_out, b0, b1, a1, z_x, z_y;
};

[[gnu::noinline]] void comb4_seg_same_in(
    const float* __restrict rp0, const float* __restrict rp1,
    const float* __restrict rp2, const float* __restrict rp3,
    float* __restrict wp0, float* __restrict wp1,
    float* __restrict wp2, float* __restrict wp3,
    const float* __restrict mod_p, const float* __restrict in_p,
    float* __restrict cb_out, uint32_t seg, Comb4Coeffs& c) noexcept {
    const F32x4 g_fb = c.g_fb, g_out = c.g_out, b0 = c.b0, b1 = c.b1, a1 = c.a1;
    F32x4 z_x = c.z_x, z_y = c.z_y;
    for (uint32_t t = 0u; t < seg; ++t) {
        const F32x4 d = v4_make(rp0[t], rp1[t], rp2[t], rp3[t]);
        const F32x4 dm = v4_mul_s(d, mod_p[t]);
        const F32x4 t1 = v4_mul_lhs(g_fb, dm);
        const F32x4 lp = v4_fma_v(v4_mul_lhs(b1, z_x), t1, b0);
        z_y = v4_fma_v(lp, z_y, a1);
        const F32x4 w = v4_add(v4_dup(in_p[t]), z_y);
        v4_st_4lanes_ptrs(w, wp0 + t, wp1 + t, wp2 + t, wp3 + t);
        v4_st_ptr(cb_out + (t << 2), v4_mul_lhs(g_out, dm));
        z_x = t1;
    }
    c.z_x = z_x;
    c.z_y = z_y;
}

[[gnu::noinline]] void comb4_seg_split_in(
    const float* __restrict rp0, const float* __restrict rp1,
    const float* __restrict rp2, const float* __restrict rp3,
    float* __restrict wp0, float* __restrict wp1,
    float* __restrict wp2, float* __restrict wp3,
    const float* __restrict mod_p, const float* __restrict inl_p, const float* __restrict inr_p,
    float* __restrict cb_out, uint32_t seg, Comb4Coeffs& c) noexcept {
    const F32x4 g_fb = c.g_fb, g_out = c.g_out, b0 = c.b0, b1 = c.b1, a1 = c.a1;
    F32x4 z_x = c.z_x, z_y = c.z_y;
    for (uint32_t t = 0u; t < seg; ++t) {
        const F32x4 d = v4_make(rp0[t], rp1[t], rp2[t], rp3[t]);
        const F32x4 dm = v4_mul_s(d, mod_p[t]);
        const F32x4 t1 = v4_mul_lhs(g_fb, dm);
        const F32x4 lp = v4_fma_v(v4_mul_lhs(b1, z_x), t1, b0);
        z_y = v4_fma_v(lp, z_y, a1);
        const float xl = inl_p[t];
        const float xr = inr_p[t];
        const F32x4 w = v4_add(v4_make(xl, xl, xr, xr), z_y);
        v4_st_4lanes_ptrs(w, wp0 + t, wp1 + t, wp2 + t, wp3 + t);
        v4_st_ptr(cb_out + (t << 2), v4_mul_lhs(g_out, dm));
        z_x = t1;
    }
    c.z_x = z_x;
    c.z_y = z_y;
}

// 6c. 0x133db60 + 12x 0x133a000: 3 batches of 4 parallel NEON comb filters + fused matrix accumulate
[[gnu::noinline]] void reverb_comb_fdn_native(
    uint64_t base, uint32_t nch, uint32_t nsamples,
    uint64_t in_l, uint64_t in_r, uint64_t s_comb_tmp, uint64_t s_wet,
    uint64_t s_mod, uint64_t combs_base) noexcept {

    // Exact active-channel bitmasks per comb 0..11 from 0x133db60
    static constexpr uint8_t kCombChMask[12] = {
        0xd5u, 0xf6u, 0x61u, 0x96u, 0x31u, 0xe2u, 0xe6u, 0xf1u, 0x92u, 0x65u, 0x32u, 0xd5u
    };

    const uint64_t wet_bytes = (static_cast<uint64_t>(nch) * static_cast<uint64_t>(nsamples)) << 2;
    if (wet_bytes != 0ull)
        std::memset(reinterpret_cast<void*>(static_cast<uintptr_t>(s_wet)), 0, static_cast<size_t>(wet_bytes));

    const uint64_t gain_tbl = base + 0x2993524ull;
    float comb_gains[8][12]{};
    for (uint32_t ch = 0u; ch < nch; ++ch) {
        const uint64_t row = gain_tbl + static_cast<uint64_t>(ch) * 48ull;
        for (int k = 0; k < 12; ++k)
            comb_gains[ch][k] = mem_rd<float>(row + (static_cast<uint64_t>(k) << 2));
    }

    auto run_comb_scalar = [&](int k) noexcept {
        const uint64_t comb = combs_base + static_cast<uint64_t>(k) * 112ull;
        const float g_fb  = mem_rd<float>(comb + 0ull);
        const float g_out = mem_rd<float>(comb + 4ull);
        const float b0    = mem_rd<float>(comb + 8ull);
        const float b1    = mem_rd<float>(comb + 12ull);
        const float a1    = mem_rd<float>(comb + 16ull);
        float z_x         = mem_rd<float>(comb + 20ull);
        float z_y         = mem_rd<float>(comb + 24ull);
        const uint64_t buf = mem_rd<uint64_t>(comb + 32ull);
        uint32_t rd       = mem_rd<uint32_t>(comb + 40ull);
        uint32_t wr       = mem_rd<uint32_t>(comb + 72ull);
        const uint32_t cap = mem_rd<uint32_t>(comb + 76ull);
        const uint64_t in_a = (k < 6) ? in_l : in_r;

        for (uint32_t i = 0u; i < nsamples; ++i) {
            const float d = mem_rd<float>(buf + (static_cast<uint64_t>(rd) << 2));
            rd = (rd + 1u >= cap) ? 0u : (rd + 1u);
            const float m = mem_rd<float>(s_mod + (static_cast<uint64_t>(i) << 2));
            const float dm = f_mul(d, m);
            const float t1 = f_mul(g_fb, dm);
            const float lp = f_fma(t1, b0, f_mul(b1, z_x));
            z_y = f_fma(z_y, a1, lp);
            const float x_in = mem_rd<float>(in_a + (static_cast<uint64_t>(i) << 2));
            mem_wr<float>(buf + (static_cast<uint64_t>(wr) << 2), f_add(x_in, z_y));
            wr = (wr + 1u >= cap) ? 0u : (wr + 1u);
            mem_wr<float>(s_comb_tmp + (static_cast<uint64_t>(i) << 2), f_mul(g_out, dm));
            z_x = t1;
        }
        mem_wr<float>(comb + 20ull, z_x);
        mem_wr<float>(comb + 24ull, z_y);
        mem_wr<uint32_t>(comb + 40ull, rd);
        mem_wr<uint32_t>(comb + 72ull, wr);

        const uint8_t mask = kCombChMask[k];
        for (uint32_t ch = 0u; ch < nch; ++ch) {
            if (((mask >> ch) & 1u) == 0u) continue;
            const float g = comb_gains[ch][k];
            const uint64_t w_ch = s_wet + (static_cast<uint64_t>(ch * nsamples) << 2);
            for (uint32_t i = 0u; i < nsamples; ++i) {
                const uint64_t off = static_cast<uint64_t>(i) << 2;
                mem_wr<float>(w_ch + off, f_fma(mem_rd<float>(s_comb_tmp + off), g, mem_rd<float>(w_ch + off)));
            }
        }
    };

    const uint64_t sig_bytes = static_cast<uint64_t>(nsamples) << 2;
    alignas(16) float cb_interleaved[256 * 4];

    for (int batch = 0; batch < 3; ++batch) {
        const int k0 = batch * 4;
        uint64_t caddr[4], buf[4];
        uint32_t rd[4], wr[4], cap[4];
        bool ok = ((in_l & 3ull) == 0ull && (in_r & 3ull) == 0ull && (s_mod & 3ull) == 0ull);
        for (int j = 0; j < 4 && ok; ++j) {
            caddr[j] = combs_base + static_cast<uint64_t>(k0 + j) * 112ull;
            buf[j] = mem_rd<uint64_t>(caddr[j] + 32ull);
            rd[j]  = mem_rd<uint32_t>(caddr[j] + 40ull);
            wr[j]  = mem_rd<uint32_t>(caddr[j] + 72ull);
            cap[j] = mem_rd<uint32_t>(caddr[j] + 76ull);
            const uint64_t bsz = static_cast<uint64_t>(cap[j]) << 2;
            if (cap[j] == 0u || rd[j] >= cap[j] || wr[j] >= cap[j] || rd[j] == wr[j] || (buf[j] & 3ull) != 0ull ||
                !ranges_disjoint(buf[j], bsz, in_l, sig_bytes) ||
                !ranges_disjoint(buf[j], bsz, in_r, sig_bytes) ||
                !ranges_disjoint(buf[j], bsz, s_mod, sig_bytes) ||
                !ranges_disjoint(buf[j], bsz, s_wet, wet_bytes)) {
                ok = false;
                break;
            }
            for (int p = 0; p < j; ++p) {
                if (!ranges_disjoint(buf[j], bsz, buf[p], static_cast<uint64_t>(cap[p]) << 2)) {
                    ok = false;
                    break;
                }
            }
        }
        if (!ok) [[unlikely]] {
            for (int j = 0; j < 4; ++j) run_comb_scalar(k0 + j);
            continue;
        }

        Comb4Coeffs cc{
            v4_make(mem_rd<float>(caddr[0] + 0ull),  mem_rd<float>(caddr[1] + 0ull),
                    mem_rd<float>(caddr[2] + 0ull),  mem_rd<float>(caddr[3] + 0ull)),
            v4_make(mem_rd<float>(caddr[0] + 4ull),  mem_rd<float>(caddr[1] + 4ull),
                    mem_rd<float>(caddr[2] + 4ull),  mem_rd<float>(caddr[3] + 4ull)),
            v4_make(mem_rd<float>(caddr[0] + 8ull),  mem_rd<float>(caddr[1] + 8ull),
                    mem_rd<float>(caddr[2] + 8ull),  mem_rd<float>(caddr[3] + 8ull)),
            v4_make(mem_rd<float>(caddr[0] + 12ull), mem_rd<float>(caddr[1] + 12ull),
                    mem_rd<float>(caddr[2] + 12ull), mem_rd<float>(caddr[3] + 12ull)),
            v4_make(mem_rd<float>(caddr[0] + 16ull), mem_rd<float>(caddr[1] + 16ull),
                    mem_rd<float>(caddr[2] + 16ull), mem_rd<float>(caddr[3] + 16ull)),
            v4_make(mem_rd<float>(caddr[0] + 20ull), mem_rd<float>(caddr[1] + 20ull),
                    mem_rd<float>(caddr[2] + 20ull), mem_rd<float>(caddr[3] + 20ull)),
            v4_make(mem_rd<float>(caddr[0] + 24ull), mem_rd<float>(caddr[1] + 24ull),
                    mem_rd<float>(caddr[2] + 24ull), mem_rd<float>(caddr[3] + 24ull)),
        };

        const float* __restrict mod_p = reinterpret_cast<const float*>(static_cast<uintptr_t>(s_mod));
        const float* __restrict inl_p = reinterpret_cast<const float*>(static_cast<uintptr_t>(in_l));
        const float* __restrict inr_p = reinterpret_cast<const float*>(static_cast<uintptr_t>(in_r));

        uint32_t done = 0u;
        while (done < nsamples) {
            uint32_t seg = nsamples - done;
            if (seg > 256u) seg = 256u;
            for (int j = 0; j < 4; ++j) {
                const uint32_t dr = cap[j] - rd[j];
                const uint32_t dw = cap[j] - wr[j];
                // Also clamp seg to min(dist(rd,wr), dist(wr,rd)) so [rp, rp+seg) and [wp, wp+seg)
                // are strictly disjoint within buf[j], guaranteeing zero __restrict aliasing UB.
                const uint32_t d_rw = (wr[j] > rd[j]) ? (wr[j] - rd[j]) : (rd[j] - wr[j]);
                if (dr < seg) seg = dr;
                if (dw < seg) seg = dw;
                if (d_rw < seg) seg = d_rw;
            }

            const float* rp0 = reinterpret_cast<const float*>(static_cast<uintptr_t>(buf[0])) + rd[0];
            const float* rp1 = reinterpret_cast<const float*>(static_cast<uintptr_t>(buf[1])) + rd[1];
            const float* rp2 = reinterpret_cast<const float*>(static_cast<uintptr_t>(buf[2])) + rd[2];
            const float* rp3 = reinterpret_cast<const float*>(static_cast<uintptr_t>(buf[3])) + rd[3];
            float* wp0 = reinterpret_cast<float*>(static_cast<uintptr_t>(buf[0])) + wr[0];
            float* wp1 = reinterpret_cast<float*>(static_cast<uintptr_t>(buf[1])) + wr[1];
            float* wp2 = reinterpret_cast<float*>(static_cast<uintptr_t>(buf[2])) + wr[2];
            float* wp3 = reinterpret_cast<float*>(static_cast<uintptr_t>(buf[3])) + wr[3];

            if (batch == 0) {
                comb4_seg_same_in(rp0, rp1, rp2, rp3, wp0, wp1, wp2, wp3, mod_p + done, inl_p + done, cb_interleaved, seg, cc);
            } else if (batch == 1) {
                comb4_seg_split_in(rp0, rp1, rp2, rp3, wp0, wp1, wp2, wp3, mod_p + done, inl_p + done, inr_p + done, cb_interleaved, seg, cc);
            } else {
                comb4_seg_same_in(rp0, rp1, rp2, rp3, wp0, wp1, wp2, wp3, mod_p + done, inr_p + done, cb_interleaved, seg, cc);
            }

            for (int j = 0; j < 4; ++j) {
                rd[j] += seg; if (rd[j] >= cap[j]) rd[j] = 0u;
                wr[j] += seg; if (wr[j] >= cap[j]) wr[j] = 0u;
            }

            // Fused matrix accumulate in exact comb order (k0+0, k0+1, k0+2, k0+3)
            const uint8_t m0 = kCombChMask[k0 + 0], m1 = kCombChMask[k0 + 1];
            const uint8_t m2 = kCombChMask[k0 + 2], m3 = kCombChMask[k0 + 3];
            uint32_t t = 0u;
            for (; t + 4u <= seg; t += 4u) {
                F32x4 o0, o1, o2, o3;
                v4x4_ld_ptr(cb_interleaved + (t << 2), o0, o1, o2, o3);
                for (uint32_t ch = 0u; ch < nch; ++ch) {
                    const uint64_t wa = s_wet + (static_cast<uint64_t>(ch * nsamples + done + t) << 2);
                    const uint32_t bit = 1u << ch;
                    if (((m0 | m1 | m2 | m3) & bit) == 0u) continue;
                    F32x4 acc = v4_ld(wa);
                    if (m0 & bit) acc = v4_fma_s(acc, o0, comb_gains[ch][k0 + 0]);
                    if (m1 & bit) acc = v4_fma_s(acc, o1, comb_gains[ch][k0 + 1]);
                    if (m2 & bit) acc = v4_fma_s(acc, o2, comb_gains[ch][k0 + 2]);
                    if (m3 & bit) acc = v4_fma_s(acc, o3, comb_gains[ch][k0 + 3]);
                    v4_st(wa, acc);
                }
            }
            for (; t < seg; ++t) {
                const float* row4 = cb_interleaved + (t << 2);
                for (uint32_t ch = 0u; ch < nch; ++ch) {
                    const uint32_t bit = 1u << ch;
                    if (((m0 | m1 | m2 | m3) & bit) == 0u) continue;
                    const uint64_t wa = s_wet + (static_cast<uint64_t>(ch * nsamples + done + t) << 2);
                    float acc = mem_rd<float>(wa);
                    if (m0 & bit) acc = f_fma(row4[0], comb_gains[ch][k0 + 0], acc);
                    if (m1 & bit) acc = f_fma(row4[1], comb_gains[ch][k0 + 1], acc);
                    if (m2 & bit) acc = f_fma(row4[2], comb_gains[ch][k0 + 2], acc);
                    if (m3 & bit) acc = f_fma(row4[3], comb_gains[ch][k0 + 3], acc);
                    mem_wr<float>(wa, acc);
                }
            }
            done += seg;
        }

        float zx_out[4], zy_out[4];
        v4_extract(cc.z_x, zx_out);
        v4_extract(cc.z_y, zy_out);
        for (int j = 0; j < 4; ++j) {
            mem_wr<float>(caddr[j] + 20ull, zx_out[j]);
            mem_wr<float>(caddr[j] + 24ull, zy_out[j]);
            mem_wr<uint32_t>(caddr[j] + 40ull, rd[j]);
            mem_wr<uint32_t>(caddr[j] + 72ull, wr[j]);
        }
    }
}

// 6d. 0x133b4e0 0x133bde0/be60/bee0: 3 cascaded in-place allpass diffusers per channel
[[gnu::noinline]] void reverb_allpass_native(
    uint32_t nch, uint32_t nsamples, uint64_t s_wet, uint64_t ap_base) noexcept {

    const uint64_t y_bytes = static_cast<uint64_t>(nsamples) << 2;
    for (uint32_t ch = 0u; ch < nch; ++ch) {
        if (ch == 3u) continue;
        const uint64_t y_addr = s_wet + (static_cast<uint64_t>(ch * nsamples) << 2);
        const uint64_t ch_ap = ap_base + static_cast<uint64_t>(ch) * 168ull;
        for (int s = 0; s < 3; ++s) {
            const uint64_t ap = ch_ap + static_cast<uint64_t>(s) * 56ull;
            const float g = mem_rd<float>(ap + 0ull);
            const uint64_t buf = mem_rd<uint64_t>(ap + 8ull);
            uint32_t rd = mem_rd<uint32_t>(ap + 16ull);
            uint32_t wr = mem_rd<uint32_t>(ap + 48ull);
            const uint32_t cap = mem_rd<uint32_t>(ap + 52ull);

            if (cap >= 4u && rd < cap && wr < cap &&
                ranges_disjoint(buf, static_cast<uint64_t>(cap) << 2, y_addr, y_bytes)) [[likely]] {
                const uint32_t delay = (wr >= rd) ? (wr - rd) : (cap - rd + wr);
                if (delay == 0u || delay >= 4u) [[likely]] {
                    uint32_t i = 0u;
                    while (i < nsamples) {
                        uint32_t seg = nsamples - i;
                        const uint32_t dr = cap - rd;
                        const uint32_t dw = cap - wr;
                        if (dr < seg) seg = dr;
                        if (dw < seg) seg = dw;
                        uint32_t k = 0u;
                        for (; k + 4u <= seg; k += 4u) {
                            const F32x4 d = v4_ld(buf + (static_cast<uint64_t>(rd + k) << 2));
                            const F32x4 x = v4_ld(y_addr + (static_cast<uint64_t>(i + k) << 2));
                            const F32x4 t = v4_fma_s(x, d, g);
                            const F32x4 o = v4_fma_s(d, v4_neg(t), g);
                            v4_st(buf + (static_cast<uint64_t>(wr + k) << 2), t);
                            v4_st(y_addr + (static_cast<uint64_t>(i + k) << 2), o);
                        }
                        for (; k < seg; ++k) {
                            const float d = mem_rd<float>(buf + (static_cast<uint64_t>(rd + k) << 2));
                            const float x = mem_rd<float>(y_addr + (static_cast<uint64_t>(i + k) << 2));
                            const float t = f_fma(d, g, x);
                            const float o = f_fma(f_neg(t), g, d);
                            mem_wr<float>(buf + (static_cast<uint64_t>(wr + k) << 2), t);
                            mem_wr<float>(y_addr + (static_cast<uint64_t>(i + k) << 2), o);
                        }
                        rd += seg; if (rd >= cap) rd = 0u;
                        wr += seg; if (wr >= cap) wr = 0u;
                        i += seg;
                    }
                    mem_wr<uint32_t>(ap + 16ull, rd);
                    mem_wr<uint32_t>(ap + 48ull, wr);
                    continue;
                }
            }
            for (uint32_t i = 0u; i < nsamples; ++i) {
                const float d = mem_rd<float>(buf + (static_cast<uint64_t>(rd) << 2));
                rd = (rd + 1u >= cap) ? 0u : (rd + 1u);
                const float x = mem_rd<float>(y_addr + (static_cast<uint64_t>(i) << 2));
                const float t = f_fma(d, g, x);
                const float o = f_fma(f_neg(t), g, d);
                mem_wr<float>(buf + (static_cast<uint64_t>(wr) << 2), t);
                wr = (wr + 1u >= cap) ? 0u : (wr + 1u);
                mem_wr<float>(y_addr + (static_cast<uint64_t>(i) << 2), o);
            }
            mem_wr<uint32_t>(ap + 16ull, rd);
            mem_wr<uint32_t>(ap + 48ull, wr);
        }
    }
}

// 6e. 0x133e9c0: post-reverb biquad IIR + delay ring + output gain scale
[[gnu::noinline]] void reverb_post_biquad_delay_native(
    uint32_t nch, uint32_t nsamples, uint64_t audio_buf, uint64_t s_comb_tmp,
    uint64_t bq_coeff, uint64_t bq_state, uint64_t post_rings, float out_gain) noexcept {

    const uint64_t audio_bytes = (static_cast<uint64_t>(nch) * static_cast<uint64_t>(nsamples)) << 2;

    // Part 1: Biquad across ALL channels 0..nch-1 (including ch==3 if present)
    {
        const bool bq_disjoint = ranges_disjoint(audio_buf, audio_bytes, bq_coeff, 20ull) &&
                                 ranges_disjoint(audio_buf, audio_bytes, bq_state, static_cast<uint64_t>(nch) << 4);
        if (nch == 2u && bq_disjoint) [[likely]] {
            const float b0 = mem_rd<float>(bq_coeff + 0ull);
            const float b1 = mem_rd<float>(bq_coeff + 4ull);
            const float b2 = mem_rd<float>(bq_coeff + 8ull);
            const float a1 = mem_rd<float>(bq_coeff + 12ull);
            const float a2 = mem_rd<float>(bq_coeff + 16ull);
            F32x2 x1 = v2_make(mem_rd<float>(bq_state + 0ull),  mem_rd<float>(bq_state + 16ull));
            F32x2 x2 = v2_make(mem_rd<float>(bq_state + 4ull),  mem_rd<float>(bq_state + 20ull));
            F32x2 y1 = v2_make(mem_rd<float>(bq_state + 8ull),  mem_rd<float>(bq_state + 24ull));
            F32x2 y2 = v2_make(mem_rd<float>(bq_state + 12ull), mem_rd<float>(bq_state + 28ull));
            uint64_t rp = audio_buf;
            uint64_t wp = audio_buf;
            uint32_t pairs = nsamples >> 1;
            while (pairs--) {
                const F32x2 in0 = v2_ld(rp);
                const F32x2 in1 = v2_ld(rp + 8ull);
                rp += 16ull;
                F32x2 t0 = v2_mul_s(x1, b1);
                t0 = v2_fma_s(t0, in0, b0);
                t0 = v2_fma_s(t0, x2, b2);
                t0 = v2_fma_s(t0, y1, a1);
                y2 = v2_fma_s(t0, y2, a2);

                F32x2 t1 = v2_mul_s(in0, b1);
                t1 = v2_fma_s(t1, in1, b0);
                t1 = v2_fma_s(t1, x1, b2);
                t1 = v2_fma_s(t1, y2, a1);
                y1 = v2_fma_s(t1, y1, a2);

                v2_st(wp, y2);
                v2_st(wp + 8ull, y1);
                wp += 16ull;

                x2 = in0;
                x1 = in1;
            }
            const uint64_t p = rp;
            if (nsamples & 1u) {
                const F32x2 in0 = v2_ld(p);
                F32x2 t = v2_mul_s(x1, b1);
                t = v2_fma_s(t, in0, b0);
                t = v2_fma_s(t, x2, b2);
                t = v2_fma_s(t, y1, a1);
                const F32x2 y0 = v2_fma_s(t, y2, a2);
                v2_st(p, y0);
                x2 = x1; x1 = in0; y2 = y1; y1 = y0;
            }
            mem_wr<float>(bq_state + 0ull,  v2_lane0(x1));
            mem_wr<float>(bq_state + 4ull,  v2_lane0(x2));
            mem_wr<float>(bq_state + 8ull,  v2_lane0(y1));
            mem_wr<float>(bq_state + 12ull, v2_lane0(y2));
            mem_wr<float>(bq_state + 16ull, v2_lane1(x1));
            mem_wr<float>(bq_state + 20ull, v2_lane1(x2));
            mem_wr<float>(bq_state + 24ull, v2_lane1(y1));
            mem_wr<float>(bq_state + 28ull, v2_lane1(y2));
        } else
        {
            const float b0 = mem_rd<float>(bq_coeff + 0ull);
            const float b1 = mem_rd<float>(bq_coeff + 4ull);
            const float b2 = mem_rd<float>(bq_coeff + 8ull);
            const float a1 = mem_rd<float>(bq_coeff + 12ull);
            const float a2 = mem_rd<float>(bq_coeff + 16ull);
            for (uint32_t ch = 0u; ch < nch; ++ch) {
                const uint64_t st_a = bq_state + (static_cast<uint64_t>(ch) << 4);
                float x1 = mem_rd<float>(st_a + 0ull);
                float x2 = mem_rd<float>(st_a + 4ull);
                float y1 = mem_rd<float>(st_a + 8ull);
                float y2 = mem_rd<float>(st_a + 12ull);
                for (uint32_t i = 0u; i < nsamples; ++i) {
                    const uint64_t a = audio_buf + (static_cast<uint64_t>(i * nch + ch) << 2);
                    const float x0 = mem_rd<float>(a);
                    const float cb0 = bq_disjoint ? b0 : mem_rd<float>(bq_coeff + 0ull);
                    const float cb1 = bq_disjoint ? b1 : mem_rd<float>(bq_coeff + 4ull);
                    const float cb2 = bq_disjoint ? b2 : mem_rd<float>(bq_coeff + 8ull);
                    const float ca1 = bq_disjoint ? a1 : mem_rd<float>(bq_coeff + 12ull);
                    const float ca2 = bq_disjoint ? a2 : mem_rd<float>(bq_coeff + 16ull);
                    float t = f_mul(x1, cb1);
                    t = f_fma(x0, cb0, t);
                    t = f_fma(x2, cb2, t);
                    t = f_fma(y1, ca1, t);
                    const float y0 = f_fma(y2, ca2, t);
                    mem_wr<float>(a, y0);
                    x2 = x1; x1 = x0; y2 = y1; y1 = y0;
                }
                mem_wr<float>(st_a + 0ull, x1);
                mem_wr<float>(st_a + 4ull, x2);
                mem_wr<float>(st_a + 8ull, y1);
                mem_wr<float>(st_a + 12ull, y2);
            }
        }
    }

    // Part 2: Post-delay ring write + read + out_gain scale (skips ch==3)
    if (nch == 2u && (audio_buf & 3ull) == 0ull) [[likely]] {
        const uint64_t r0 = post_rings;
        const uint64_t r1 = post_rings + 48ull;
        const uint64_t b0 = mem_rd<uint64_t>(r0 + 0ull);
        const uint64_t b1 = mem_rd<uint64_t>(r1 + 0ull);
        uint32_t wr0 = mem_rd<uint32_t>(r0 + 40ull);
        uint32_t wr1 = mem_rd<uint32_t>(r1 + 40ull);
        uint32_t rd0 = mem_rd<uint32_t>(r0 + 8ull);
        uint32_t rd1 = mem_rd<uint32_t>(r1 + 8ull);
        const uint32_t c0 = mem_rd<uint32_t>(r0 + 44ull);
        const uint32_t c1 = mem_rd<uint32_t>(r1 + 44ull);
        if (c0 != 0u && c1 != 0u && wr0 < c0 && wr1 < c1 && rd0 < c0 && rd1 < c1 &&
            nsamples <= c0 && nsamples <= c1 &&
            ranges_disjoint(audio_buf, audio_bytes, b0, static_cast<uint64_t>(c0) << 2) &&
            ranges_disjoint(audio_buf, audio_bytes, b1, static_cast<uint64_t>(c1) << 2) &&
            ranges_disjoint(b0, static_cast<uint64_t>(c0) << 2, b1, static_cast<uint64_t>(c1) << 2)) [[likely]] {
            uint32_t i = 0u;
            while (i < nsamples) {
                uint32_t seg = nsamples - i;
                if (c0 - wr0 < seg) seg = c0 - wr0;
                if (c1 - wr1 < seg) seg = c1 - wr1;
                uint32_t k = 0u;
                for (; k + 4u <= seg; k += 4u) {
                    F32x4 a0, a1;
                    v2x4_ld_stereo(audio_buf + (static_cast<uint64_t>(i + k) << 3), a0, a1);
                    v4_st(b0 + (static_cast<uint64_t>(wr0 + k) << 2), a0);
                    v4_st(b1 + (static_cast<uint64_t>(wr1 + k) << 2), a1);
                }
                for (; k < seg; ++k) {
                    const uint64_t ao = audio_buf + (static_cast<uint64_t>(i + k) << 3);
                    mem_wr<float>(b0 + (static_cast<uint64_t>(wr0 + k) << 2), mem_rd<float>(ao));
                    mem_wr<float>(b1 + (static_cast<uint64_t>(wr1 + k) << 2), mem_rd<float>(ao + 4ull));
                }
                wr0 += seg; if (wr0 >= c0) wr0 = 0u;
                wr1 += seg; if (wr1 >= c1) wr1 = 0u;
                i += seg;
            }
            mem_wr<uint32_t>(r0 + 40ull, wr0);
            mem_wr<uint32_t>(r1 + 40ull, wr1);

            i = 0u;
            while (i < nsamples) {
                uint32_t seg = nsamples - i;
                if (c0 - rd0 < seg) seg = c0 - rd0;
                if (c1 - rd1 < seg) seg = c1 - rd1;
                uint32_t k = 0u;
                for (; k + 4u <= seg; k += 4u) {
                    const F32x4 v0 = v4_mul_s(v4_ld(b0 + (static_cast<uint64_t>(rd0 + k) << 2)), out_gain);
                    const F32x4 v1 = v4_mul_s(v4_ld(b1 + (static_cast<uint64_t>(rd1 + k) << 2)), out_gain);
                    v2x4_st_stereo(audio_buf + (static_cast<uint64_t>(i + k) << 3), v0, v1);
                }
                for (; k < seg; ++k) {
                    const uint64_t ao = audio_buf + (static_cast<uint64_t>(i + k) << 3);
                    mem_wr<float>(ao, f_mul(mem_rd<float>(b0 + (static_cast<uint64_t>(rd0 + k) << 2)), out_gain));
                    mem_wr<float>(ao + 4ull, f_mul(mem_rd<float>(b1 + (static_cast<uint64_t>(rd1 + k) << 2)), out_gain));
                }
                rd0 += seg; if (rd0 >= c0) rd0 = 0u;
                rd1 += seg; if (rd1 >= c1) rd1 = 0u;
                i += seg;
            }
            mem_wr<uint32_t>(r0 + 8ull, rd0);
            mem_wr<uint32_t>(r1 + 8ull, rd1);
            return;
        }
    }
    for (uint32_t ch = 0u; ch < nch; ++ch) {
        if (ch == 3u) continue;
        const uint64_t ring = post_rings + static_cast<uint64_t>(ch) * 48ull;
        const uint64_t buf = mem_rd<uint64_t>(ring + 0ull);
        uint32_t wr = mem_rd<uint32_t>(ring + 40ull);
        const uint32_t cap = mem_rd<uint32_t>(ring + 44ull);
        for (uint32_t i = 0u; i < nsamples; ++i) {
            const float x = mem_rd<float>(audio_buf + (static_cast<uint64_t>(i * nch + ch) << 2));
            mem_wr<float>(buf + (static_cast<uint64_t>(wr) << 2), x);
            wr = (wr + 1u >= cap) ? 0u : (wr + 1u);
        }
        mem_wr<uint32_t>(ring + 40ull, wr);

        const uint32_t rd = mem_rd<uint32_t>(ring + 8ull);
        const uint32_t new_rd = reverb_ring_read_contig(buf, cap, rd, s_comb_tmp, nsamples);
        mem_wr<uint32_t>(ring + 8ull, new_rd);

        for (uint32_t i = 0u; i < nsamples; ++i) {
            const float v = mem_rd<float>(s_comb_tmp + (static_cast<uint64_t>(i) << 2));
            mem_wr<float>(audio_buf + (static_cast<uint64_t>(i * nch + ch) << 2), f_mul(v, out_gain));
        }
    }
}

// 6. Full 0x133b4e0 native driver (1 <= nch <= 8, nsamples > 0, flag79 == 0)
[[gnu::noinline]] void reverb_main_native(
    uint64_t base, uint32_t nch, uint32_t nsamples,
    uint64_t audio_buf, uint64_t params, uint64_t state, const ReverbMathFns& mf) noexcept {

    const uint64_t base_s = mem_rd<uint64_t>(state + 64ull);
    const uint64_t stride_b = static_cast<uint64_t>(nsamples) << 2;
    const uint64_t s_mod      = base_s + stride_b;
    const uint64_t s_comb_tmp = base_s + stride_b * 2ull;
    const uint64_t s_down_l   = base_s + stride_b * 3ull;
    const uint64_t s_down_r   = base_s + stride_b * 4ull;
    const uint64_t s_er_tmp   = base_s + stride_b * 5ull;
    const uint64_t s_wet      = base_s + stride_b * 6ull;

    // 6a. Downmix audio_buf -> s_down_l, s_down_r (0x133d0a0)
    reverb_downmix_native(base, nch, nsamples, s_down_l, s_down_r, audio_buf, mf);

    // Write audio_buf into per-channel ER delay rings (0x133b5cc..0x133b704, skipping ch==3)
    {
        const uint64_t er_rings = mem_rd<uint64_t>(state + 0ull);
        bool done_stereo_er = false;
        if (nch == 2u && (audio_buf & 3ull) == 0ull) [[likely]] {
            const uint64_t r0 = er_rings;
            const uint64_t r1 = er_rings + 80ull;
            const uint64_t b0 = mem_rd<uint64_t>(r0 + 0ull);
            const uint64_t b1 = mem_rd<uint64_t>(r1 + 0ull);
            uint32_t wr0 = mem_rd<uint32_t>(r0 + 40ull);
            uint32_t wr1 = mem_rd<uint32_t>(r1 + 40ull);
            const uint32_t c0 = mem_rd<uint32_t>(r0 + 44ull);
            const uint32_t c1 = mem_rd<uint32_t>(r1 + 44ull);
            const uint64_t audio_bytes = static_cast<uint64_t>(nsamples) << 3;
            if (c0 != 0u && c1 != 0u && wr0 < c0 && wr1 < c1 &&
                ranges_disjoint(b0, static_cast<uint64_t>(c0) << 2, audio_buf, audio_bytes) &&
                ranges_disjoint(b1, static_cast<uint64_t>(c1) << 2, audio_buf, audio_bytes) &&
                ranges_disjoint(b0, static_cast<uint64_t>(c0) << 2, b1, static_cast<uint64_t>(c1) << 2)) [[likely]] {
                uint32_t i = 0u;
                while (i < nsamples) {
                    uint32_t seg = nsamples - i;
                    if (c0 - wr0 < seg) seg = c0 - wr0;
                    if (c1 - wr1 < seg) seg = c1 - wr1;
                    uint32_t k = 0u;
                    for (; k + 4u <= seg; k += 4u) {
                        F32x4 a0, a1;
                        v2x4_ld_stereo(audio_buf + (static_cast<uint64_t>(i + k) << 3), a0, a1);
                        v4_st(b0 + (static_cast<uint64_t>(wr0 + k) << 2), a0);
                        v4_st(b1 + (static_cast<uint64_t>(wr1 + k) << 2), a1);
                    }
                    for (; k < seg; ++k) {
                        const uint64_t ao = audio_buf + (static_cast<uint64_t>(i + k) << 3);
                        mem_wr<float>(b0 + (static_cast<uint64_t>(wr0 + k) << 2), mem_rd<float>(ao));
                        mem_wr<float>(b1 + (static_cast<uint64_t>(wr1 + k) << 2), mem_rd<float>(ao + 4ull));
                    }
                    wr0 += seg; if (wr0 >= c0) wr0 = 0u;
                    wr1 += seg; if (wr1 >= c1) wr1 = 0u;
                    i += seg;
                }
                mem_wr<uint32_t>(r0 + 40ull, wr0);
                mem_wr<uint32_t>(r1 + 40ull, wr1);
                done_stereo_er = true;
            }
        }
        if (!done_stereo_er) {
            for (uint32_t ch = 0u; ch < nch; ++ch) {
                if (ch == 3u) continue;
                const uint64_t ring = er_rings + static_cast<uint64_t>(ch) * 80ull;
                const uint64_t buf = mem_rd<uint64_t>(ring + 0ull);
                uint32_t wr = mem_rd<uint32_t>(ring + 40ull);
                const uint32_t cap = mem_rd<uint32_t>(ring + 44ull);
                if (cap != 0u && wr < cap &&
                    ranges_disjoint(buf, static_cast<uint64_t>(cap) << 2, audio_buf, (static_cast<uint64_t>(nch) * nsamples) << 2)) {
                    uint32_t i = 0u;
                    while (i < nsamples) {
                        uint32_t seg = nsamples - i;
                        const uint32_t room = cap - wr;
                        if (room < seg) seg = room;
                        for (uint32_t k = 0u; k < seg; ++k)
                            mem_wr<float>(buf + (static_cast<uint64_t>(wr + k) << 2),
                                          mem_rd<float>(audio_buf + (static_cast<uint64_t>((i + k) * nch + ch) << 2)));
                        wr += seg;
                        if (wr >= cap) wr = 0u;
                        i += seg;
                    }
                } else {
                    for (uint32_t i = 0u; i < nsamples; ++i) {
                        mem_wr<float>(buf + (static_cast<uint64_t>(wr) << 2),
                                      mem_rd<float>(audio_buf + (static_cast<uint64_t>(i * nch + ch) << 2)));
                        wr = (wr + 1u >= cap) ? 0u : (wr + 1u);
                    }
                }
                mem_wr<uint32_t>(ring + 40ull, wr);
            }
        }
    }

    // Zero audio_buf and accumulate 8-tap early reflections (0x133d580)
    std::memset(reinterpret_cast<void*>(static_cast<uintptr_t>(audio_buf)), 0,
                static_cast<size_t>(nch * nsamples) << 2);
    reverb_early_refl_native(nch, nsamples, s_er_tmp, audio_buf,
                             mem_rd<uint64_t>(state + 0ull), params + 32ull);

    // Pre-delay rings for L and R (0x133b740..0x133bc9c)
    {
        const uint64_t pd = mem_rd<uint64_t>(state + 24ull);
        const uint64_t buf_l = mem_rd<uint64_t>(pd + 0ull);
        const uint32_t cap_l = mem_rd<uint32_t>(pd + 44ull);
        mem_wr<uint32_t>(pd + 40ull, reverb_ring_write_contig(buf_l, cap_l, mem_rd<uint32_t>(pd + 40ull), s_down_l, nsamples));
        mem_wr<uint32_t>(pd + 8ull,  reverb_ring_read_contig(buf_l, cap_l, mem_rd<uint32_t>(pd + 8ull), s_down_l, nsamples));

        const uint64_t buf_r = mem_rd<uint64_t>(pd + 120ull);
        const uint32_t cap_r = mem_rd<uint32_t>(pd + 164ull);
        mem_wr<uint32_t>(pd + 160ull, reverb_ring_write_contig(buf_r, cap_r, mem_rd<uint32_t>(pd + 160ull), s_down_r, nsamples));
        mem_wr<uint32_t>(pd + 128ull, reverb_ring_read_contig(buf_r, cap_r, mem_rd<uint32_t>(pd + 128ull), s_down_r, nsamples));
    }

    // Build s_mod modulation ramp (0x133bc9c..0x133bd44)
    {
        constexpr float kRampStep = std::bit_cast<float>(0x3b0893b8u);
        float m = mem_rd<float>(state + 40ull);
        uint32_t i = 0u;
        for (; i < nsamples; ++i) {
            m = f_minnm(f_add(m, kRampStep), 1.0f);
            mem_wr<float>(s_mod + (static_cast<uint64_t>(i) << 2), m);
            if (m == 1.0f) { ++i; break; }
        }
        const F32x4 vones = v4_dup(1.0f);
        for (; i + 4u <= nsamples; i += 4u) v4_st(s_mod + (static_cast<uint64_t>(i) << 2), vones);
        for (; i < nsamples; ++i) mem_wr<float>(s_mod + (static_cast<uint64_t>(i) << 2), 1.0f);
    }

    // 6c. 12 damped comb filters + matrix accumulate into s_wet (0x133db60 + 12x 0x133a000)
    reverb_comb_fdn_native(base, nch, nsamples, s_down_l, s_down_r, s_comb_tmp, s_wet,
                           s_mod, mem_rd<uint64_t>(state + 8ull));

    // 6d. 3 cascaded allpass diffusers in-place on s_wet (0x133bde0/be60/bee0)
    reverb_allpass_native(nch, nsamples, s_wet, mem_rd<uint64_t>(state + 16ull));

    // Mix wet into audio_buf (0x133bf38..0x133c040, skipping ch==3)
    {
        const float wet_gain = mem_rd<float>(params + 380ull);
        const uint64_t audio_bytes = (static_cast<uint64_t>(nch) * nsamples) << 2;
        if (nch == 2u && (audio_buf & 3ull) == 0ull && ranges_disjoint(audio_buf, audio_bytes, s_wet, audio_bytes)) [[likely]] {
            const uint64_t w0 = s_wet;
            const uint64_t w1 = s_wet + stride_b;
            uint32_t i = 0u;
            for (; i + 4u <= nsamples; i += 4u) {
                F32x4 a0, a1;
                v2x4_ld_stereo(audio_buf + (static_cast<uint64_t>(i) << 3), a0, a1);
                a0 = v4_fma_s(a0, v4_ld(w0 + (static_cast<uint64_t>(i) << 2)), wet_gain);
                a1 = v4_fma_s(a1, v4_ld(w1 + (static_cast<uint64_t>(i) << 2)), wet_gain);
                v2x4_st_stereo(audio_buf + (static_cast<uint64_t>(i) << 3), a0, a1);
            }
            for (; i < nsamples; ++i) {
                const uint64_t ao = audio_buf + (static_cast<uint64_t>(i) << 3);
                mem_wr<float>(ao, f_fma(mem_rd<float>(w0 + (static_cast<uint64_t>(i) << 2)), wet_gain, mem_rd<float>(ao)));
                mem_wr<float>(ao + 4ull, f_fma(mem_rd<float>(w1 + (static_cast<uint64_t>(i) << 2)), wet_gain, mem_rd<float>(ao + 4ull)));
            }
        } else
        {
            for (uint32_t ch = 0u; ch < nch; ++ch) {
                if (ch == 3u) continue;
                const uint64_t w_ch = s_wet + (static_cast<uint64_t>(ch * nsamples) << 2);
                for (uint32_t i = 0u; i < nsamples; ++i) {
                    const uint64_t dst_a = audio_buf + (static_cast<uint64_t>(i * nch + ch) << 2);
                    mem_wr<float>(dst_a, f_fma(mem_rd<float>(w_ch + (static_cast<uint64_t>(i) << 2)), wet_gain, mem_rd<float>(dst_a)));
                }
            }
        }
    }

    // 6e. Post-reverb biquad + post-delay + gain scale (0x133e9c0)
    {
        const float out_gain = f_mul(mem_rd<float>(params + 388ull), mem_rd<float>(params + 392ull));
        reverb_post_biquad_delay_native(nch, nsamples, audio_buf, s_comb_tmp,
                                        mem_rd<uint64_t>(state + 48ull),
                                        mem_rd<uint64_t>(state + 56ull),
                                        mem_rd<uint64_t>(state + 32ull),
                                        out_gain);
    }

    // Final state updates (0x133c070..0x133c0a4)
    mem_wr<float>(state + 40ull, mem_rd<float>(s_comb_tmp - 4ull));
    const uint64_t pd = mem_rd<uint64_t>(state + 24ull);
    mem_wr<uint32_t>(pd + 80ull, mem_rd<uint32_t>(pd + 8ull) << 4);
    mem_wr<uint32_t>(pd + 200ull, mem_rd<uint32_t>(pd + 128ull) << 4);
}

#endif

}  // namespace nxrt::games::pkp::audio_dsp_detail
