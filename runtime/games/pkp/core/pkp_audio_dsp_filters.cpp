// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: native audio DSP kernels 1 to 5 (3.0.0, AArch64): biquad filters, float32 and int16 resamplers, lookahead limiter.
#include "core/pkp_audio_dsp_kernels.h"

namespace nxrt::games::pkp::audio_dsp_detail {

#if PKP_GAME_BUILD == 300 && defined(__aarch64__)

// =================================================================================================
// 1. 0x1354ec0: Mono Biquad IIR filter
//    x0 = BiquadFilter*, x1 = float* buf, w2 = nsamples
// =================================================================================================
[[gnu::noinline]] void biquad_mono_native(uint64_t self, uint64_t buf, uint32_t nsamples) noexcept {
    const uint64_t x_base = self + 36ull;
    const uint32_t nch0 = mem_rd<uint32_t>(self + 28ull);
    const uint64_t y_base = x_base + (static_cast<uint64_t>(nch0) << 3);
    float xh0 = mem_rd<float>(x_base);
    float xh1 = mem_rd<float>(x_base + 4ull);
    float yh0 = mem_rd<float>(y_base);
    float yh1 = mem_rd<float>(y_base + 4ull);

    uint32_t nch_after = nch0;
    if (nsamples != 0u) {
        const uint64_t buf_bytes = static_cast<uint64_t>(nsamples) << 2;
        if (ranges_disjoint(buf, buf_bytes, self + 8ull, 20ull)) [[likely]] {
            const float b0 = mem_rd<float>(self + 8ull);
            const float b1 = mem_rd<float>(self + 12ull);
            const float b2 = mem_rd<float>(self + 16ull);
            const float a1 = mem_rd<float>(self + 20ull);
            const float a2 = mem_rd<float>(self + 24ull);
            uint64_t rp = buf;
            uint64_t wp = buf;
            uint32_t pairs = nsamples >> 1;
            while (pairs--) {
                const float in0 = mem_rd<float>(rp);
                const float in1 = mem_rd<float>(rp + 4ull);
                rp += 8ull;
                float acc0 = f_mul(xh0, b1);
                acc0 = f_fma(in0, b0, acc0);
                acc0 = f_fma(xh1, b2, acc0);
                acc0 = f_fma(yh0, a1, acc0);
                yh1 = f_fma(yh1, a2, acc0);

                float acc1 = f_mul(in0, b1);
                acc1 = f_fma(in1, b0, acc1);
                acc1 = f_fma(xh0, b2, acc1);
                acc1 = f_fma(yh1, a1, acc1);
                yh0 = f_fma(yh0, a2, acc1);

                mem_wr<float>(wp, yh1);
                mem_wr<float>(wp + 4ull, yh0);
                wp += 8ull;

                xh1 = in0;
                xh0 = in1;
            }
            const uint64_t p = rp;
            if (nsamples & 1u) {
                const float in0 = mem_rd<float>(p);
                float acc0 = f_mul(xh0, b1);
                acc0 = f_fma(in0, b0, acc0);
                acc0 = f_fma(xh1, b2, acc0);
                acc0 = f_fma(yh0, a1, acc0);
                const float out0 = f_fma(yh1, a2, acc0);
                mem_wr<float>(p, out0);
                xh1 = xh0;
                xh0 = in0;
                yh1 = yh0;
                yh0 = out0;
            }
        } else {
            uint64_t p = buf;
            uint32_t n = nsamples;
            do {
                const float x2 = xh1;
                xh1 = xh0;
                xh0 = mem_rd<float>(p);
                const float b0 = mem_rd<float>(self + 8ull);
                const float b1 = mem_rd<float>(self + 12ull);
                float acc = f_mul(xh1, b1);
                acc = f_fma(xh0, b0, acc);
                const float b2 = mem_rd<float>(self + 16ull);
                const float a1 = mem_rd<float>(self + 20ull);
                acc = f_fma(x2, b2, acc);
                const float y2 = yh0;
                const float a2 = mem_rd<float>(self + 24ull);
                acc = f_fma(y2, a1, acc);
                yh0 = f_fma(yh1, a2, acc);
                yh1 = y2;
                mem_wr<float>(p, yh0);
                p += 4ull;
            } while (--n != 0u);
        }
        nch_after = mem_rd<uint32_t>(self + 28ull);
    }

    mem_wr<float>(x_base, xh0);
    mem_wr<float>(x_base + 4ull, xh1);
    mem_wr<float>(y_base, yh0);
    mem_wr<float>(y_base + 4ull, yh1);

    if (nch_after >= 2u) {
        for (uint32_t ch = 1u; ch < nch_after; ++ch) {
            mem_wr<uint64_t>(x_base + (static_cast<uint64_t>(ch) << 3), 0ull);
            mem_wr<uint64_t>(y_base + (static_cast<uint64_t>(ch) << 3), 0ull);
        }
    }
}

// =================================================================================================
// 2. 0x1355500: Multi-channel interleaved Biquad IIR filter
//    x0 = BiquadFilter*, w1 = num_ch, x2 = float* buf, w3 = nsamples
// =================================================================================================
[[gnu::noinline]] void biquad_multi_native(uint64_t self, uint32_t num_ch, uint64_t buf, uint32_t nsamples) noexcept {
    const uint32_t max_ch0 = mem_rd<uint32_t>(self + 28ull);
    const uint64_t x_base = self + 36ull;
    const uint64_t y_base = x_base + (static_cast<uint64_t>(max_ch0) << 3);

    if (num_ch == 1u) {
        biquad_mono_native(self, buf, nsamples);
        return;
    }

    const uint32_t active_ch = std::min(max_ch0, num_ch);
    uint32_t max_ch_after = max_ch0;
    if (active_ch != 0u && nsamples != 0u) {
        const uint64_t total_bytes = static_cast<uint64_t>(nsamples) * static_cast<uint64_t>(num_ch) * 4ull;
        const uint64_t state_end = y_base + (static_cast<uint64_t>(active_ch) << 3);
        const bool no_alias = ranges_disjoint(buf, total_bytes, self + 8ull, state_end - (self + 8ull));

        if (no_alias) [[likely]] {
            const float b0 = mem_rd<float>(self + 8ull);
            const float b1 = mem_rd<float>(self + 12ull);
            const float b2 = mem_rd<float>(self + 16ull);
            const float a1 = mem_rd<float>(self + 20ull);
            const float a2 = mem_rd<float>(self + 24ull);
            const uint64_t stride = static_cast<uint64_t>(num_ch) << 2;

            uint32_t ch = 0u;
            // 4-wide NEON across 4 contiguous interleaved channels
            for (; ch + 4u <= active_ch; ch += 4u) {
                F32x4 x0v = v4_make(mem_rd<float>(x_base + (static_cast<uint64_t>(ch + 0u) << 3)),
                                    mem_rd<float>(x_base + (static_cast<uint64_t>(ch + 1u) << 3)),
                                    mem_rd<float>(x_base + (static_cast<uint64_t>(ch + 2u) << 3)),
                                    mem_rd<float>(x_base + (static_cast<uint64_t>(ch + 3u) << 3)));
                F32x4 x1v = v4_make(mem_rd<float>(x_base + (static_cast<uint64_t>(ch + 0u) << 3) + 4ull),
                                    mem_rd<float>(x_base + (static_cast<uint64_t>(ch + 1u) << 3) + 4ull),
                                    mem_rd<float>(x_base + (static_cast<uint64_t>(ch + 2u) << 3) + 4ull),
                                    mem_rd<float>(x_base + (static_cast<uint64_t>(ch + 3u) << 3) + 4ull));
                F32x4 y0v = v4_make(mem_rd<float>(y_base + (static_cast<uint64_t>(ch + 0u) << 3)),
                                    mem_rd<float>(y_base + (static_cast<uint64_t>(ch + 1u) << 3)),
                                    mem_rd<float>(y_base + (static_cast<uint64_t>(ch + 2u) << 3)),
                                    mem_rd<float>(y_base + (static_cast<uint64_t>(ch + 3u) << 3)));
                F32x4 y1v = v4_make(mem_rd<float>(y_base + (static_cast<uint64_t>(ch + 0u) << 3) + 4ull),
                                    mem_rd<float>(y_base + (static_cast<uint64_t>(ch + 1u) << 3) + 4ull),
                                    mem_rd<float>(y_base + (static_cast<uint64_t>(ch + 2u) << 3) + 4ull),
                                    mem_rd<float>(y_base + (static_cast<uint64_t>(ch + 3u) << 3) + 4ull));
                uint64_t p = buf + (static_cast<uint64_t>(ch) << 2);
                uint32_t pairs = nsamples >> 1;
                while (pairs--) {
                    const F32x4 in0 = v4_ld(p);
                    const F32x4 in1 = v4_ld(p + stride);
                    F32x4 acc0 = v4_mul_s(x0v, b1);
                    acc0 = v4_fma_s(acc0, in0, b0);
                    acc0 = v4_fma_s(acc0, x1v, b2);
                    acc0 = v4_fma_s(acc0, y0v, a1);
                    y1v = v4_fma_s(acc0, y1v, a2);
                    v4_st(p, y1v);

                    F32x4 acc1 = v4_mul_s(in0, b1);
                    acc1 = v4_fma_s(acc1, in1, b0);
                    acc1 = v4_fma_s(acc1, x0v, b2);
                    acc1 = v4_fma_s(acc1, y1v, a1);
                    y0v = v4_fma_s(acc1, y0v, a2);
                    v4_st(p + stride, y0v);

                    x1v = in0;
                    x0v = in1;
                    p += stride * 2ull;
                }
                if (nsamples & 1u) {
                    const F32x4 in0 = v4_ld(p);
                    F32x4 acc0 = v4_mul_s(x0v, b1);
                    acc0 = v4_fma_s(acc0, in0, b0);
                    acc0 = v4_fma_s(acc0, x1v, b2);
                    acc0 = v4_fma_s(acc0, y0v, a1);
                    const F32x4 out0 = v4_fma_s(acc0, y1v, a2);
                    v4_st(p, out0);
                    x1v = x0v;
                    x0v = in0;
                    y1v = y0v;
                    y0v = out0;
                }
                float sx0[4], sx1[4], sy0[4], sy1[4];
                v4_extract(x0v, sx0); v4_extract(x1v, sx1); v4_extract(y0v, sy0); v4_extract(y1v, sy1);
                for (uint32_t k = 0u; k < 4u; ++k) {
                    mem_wr<float>(x_base + (static_cast<uint64_t>(ch + k) << 3), sx0[k]);
                    mem_wr<float>(x_base + (static_cast<uint64_t>(ch + k) << 3) + 4ull, sx1[k]);
                    mem_wr<float>(y_base + (static_cast<uint64_t>(ch + k) << 3), sy0[k]);
                    mem_wr<float>(y_base + (static_cast<uint64_t>(ch + k) << 3) + 4ull, sy1[k]);
                }
            }
            // 2-wide NEON across stereo pair (100% of profiled calls)
            for (; ch + 2u <= active_ch; ch += 2u) {
                F32x2 x0v = v2_make(mem_rd<float>(x_base + (static_cast<uint64_t>(ch + 0u) << 3)),
                                    mem_rd<float>(x_base + (static_cast<uint64_t>(ch + 1u) << 3)));
                F32x2 x1v = v2_make(mem_rd<float>(x_base + (static_cast<uint64_t>(ch + 0u) << 3) + 4ull),
                                    mem_rd<float>(x_base + (static_cast<uint64_t>(ch + 1u) << 3) + 4ull));
                F32x2 y0v = v2_make(mem_rd<float>(y_base + (static_cast<uint64_t>(ch + 0u) << 3)),
                                    mem_rd<float>(y_base + (static_cast<uint64_t>(ch + 1u) << 3)));
                F32x2 y1v = v2_make(mem_rd<float>(y_base + (static_cast<uint64_t>(ch + 0u) << 3) + 4ull),
                                    mem_rd<float>(y_base + (static_cast<uint64_t>(ch + 1u) << 3) + 4ull));
                uint64_t p = buf + (static_cast<uint64_t>(ch) << 2);
                uint32_t pairs = nsamples >> 1;
                while (pairs--) {
                    const F32x2 in0 = v2_ld(p);
                    const F32x2 in1 = v2_ld(p + stride);
                    F32x2 acc0 = v2_mul_s(x0v, b1);
                    acc0 = v2_fma_s(acc0, in0, b0);
                    acc0 = v2_fma_s(acc0, x1v, b2);
                    acc0 = v2_fma_s(acc0, y0v, a1);
                    y1v = v2_fma_s(acc0, y1v, a2);
                    v2_st(p, y1v);

                    F32x2 acc1 = v2_mul_s(in0, b1);
                    acc1 = v2_fma_s(acc1, in1, b0);
                    acc1 = v2_fma_s(acc1, x0v, b2);
                    acc1 = v2_fma_s(acc1, y1v, a1);
                    y0v = v2_fma_s(acc1, y0v, a2);
                    v2_st(p + stride, y0v);

                    x1v = in0;
                    x0v = in1;
                    p += stride * 2ull;
                }
                if (nsamples & 1u) {
                    const F32x2 in0 = v2_ld(p);
                    F32x2 acc0 = v2_mul_s(x0v, b1);
                    acc0 = v2_fma_s(acc0, in0, b0);
                    acc0 = v2_fma_s(acc0, x1v, b2);
                    acc0 = v2_fma_s(acc0, y0v, a1);
                    const F32x2 out0 = v2_fma_s(acc0, y1v, a2);
                    v2_st(p, out0);
                    x1v = x0v;
                    x0v = in0;
                    y1v = y0v;
                    y0v = out0;
                }
                mem_wr<float>(x_base + (static_cast<uint64_t>(ch + 0u) << 3), v2_lane0(x0v));
                mem_wr<float>(x_base + (static_cast<uint64_t>(ch + 0u) << 3) + 4ull, v2_lane0(x1v));
                mem_wr<float>(x_base + (static_cast<uint64_t>(ch + 1u) << 3), v2_lane1(x0v));
                mem_wr<float>(x_base + (static_cast<uint64_t>(ch + 1u) << 3) + 4ull, v2_lane1(x1v));
                mem_wr<float>(y_base + (static_cast<uint64_t>(ch + 0u) << 3), v2_lane0(y0v));
                mem_wr<float>(y_base + (static_cast<uint64_t>(ch + 0u) << 3) + 4ull, v2_lane0(y1v));
                mem_wr<float>(y_base + (static_cast<uint64_t>(ch + 1u) << 3), v2_lane1(y0v));
                mem_wr<float>(y_base + (static_cast<uint64_t>(ch + 1u) << 3) + 4ull, v2_lane1(y1v));
            }
            for (; ch < active_ch; ++ch) {
                float x0s = mem_rd<float>(x_base + (static_cast<uint64_t>(ch) << 3));
                float x1s = mem_rd<float>(x_base + (static_cast<uint64_t>(ch) << 3) + 4ull);
                float y0s = mem_rd<float>(y_base + (static_cast<uint64_t>(ch) << 3));
                float y1s = mem_rd<float>(y_base + (static_cast<uint64_t>(ch) << 3) + 4ull);
                uint64_t p = buf + (static_cast<uint64_t>(ch) << 2);
                for (uint32_t s = 0u; s < nsamples; ++s) {
                    const float in0 = mem_rd<float>(p);
                    float acc = f_mul(x0s, b1);
                    acc = f_fma(in0, b0, acc);
                    acc = f_fma(x1s, b2, acc);
                    acc = f_fma(y0s, a1, acc);
                    const float out0 = f_fma(y1s, a2, acc);
                    mem_wr<float>(p, out0);
                    x1s = x0s; x0s = in0;
                    y1s = y0s; y0s = out0;
                    p += stride;
                }
                mem_wr<float>(x_base + (static_cast<uint64_t>(ch) << 3), x0s);
                mem_wr<float>(x_base + (static_cast<uint64_t>(ch) << 3) + 4ull, x1s);
                mem_wr<float>(y_base + (static_cast<uint64_t>(ch) << 3), y0s);
                mem_wr<float>(y_base + (static_cast<uint64_t>(ch) << 3) + 4ull, y1s);
            }
        } else {
            const uint64_t stride = static_cast<uint64_t>(num_ch) << 2;
            for (uint32_t ch = 0u; ch < active_ch; ++ch) {
                float x0s = mem_rd<float>(x_base + (static_cast<uint64_t>(ch) << 3));
                float x1s = mem_rd<float>(x_base + (static_cast<uint64_t>(ch) << 3) + 4ull);
                float y0s = mem_rd<float>(y_base + (static_cast<uint64_t>(ch) << 3));
                float y1s = mem_rd<float>(y_base + (static_cast<uint64_t>(ch) << 3) + 4ull);
                uint64_t p = buf + (static_cast<uint64_t>(ch) << 2);
                for (uint32_t s = 0u; s < nsamples; ++s) {
                    const float in0 = mem_rd<float>(p);
                    const float b0 = mem_rd<float>(self + 8ull);
                    const float b1 = mem_rd<float>(self + 12ull);
                    float acc = f_mul(x0s, b1);
                    acc = f_fma(in0, b0, acc);
                    const float b2 = mem_rd<float>(self + 16ull);
                    const float a1 = mem_rd<float>(self + 20ull);
                    acc = f_fma(x1s, b2, acc);
                    const float a2 = mem_rd<float>(self + 24ull);
                    acc = f_fma(y0s, a1, acc);
                    const float out0 = f_fma(y1s, a2, acc);
                    mem_wr<float>(p, out0);
                    x1s = x0s; x0s = in0;
                    y1s = y0s; y0s = out0;
                    p += stride;
                }
                mem_wr<float>(x_base + (static_cast<uint64_t>(ch) << 3), x0s);
                mem_wr<float>(x_base + (static_cast<uint64_t>(ch) << 3) + 4ull, x1s);
                mem_wr<float>(y_base + (static_cast<uint64_t>(ch) << 3), y0s);
                mem_wr<float>(y_base + (static_cast<uint64_t>(ch) << 3) + 4ull, y1s);
            }
        }
        max_ch_after = mem_rd<uint32_t>(self + 28ull);
    }

    if (max_ch_after > active_ch) {
        for (uint32_t ch = active_ch; ch < max_ch_after; ++ch) {
            mem_wr<uint64_t>(x_base + (static_cast<uint64_t>(ch) << 3), 0ull);
            mem_wr<uint64_t>(y_base + (static_cast<uint64_t>(ch) << 3), 0ull);
        }
    }
}

// =================================================================================================
// 3. 0x13819e0: Linear / nearest sample-rate & pitch resampler
//    x0 = Resampler*, x1 = float* dst, w2 = dst_frames, x3 = u32* out_dst,
//    x4 = const float* src, w5 = src_frames, x6 = u32* out_src
// =================================================================================================
[[gnu::noinline]] bool resampler_native(uint64_t st, uint64_t dst, uint32_t dst_frames, uint64_t out_dst_ptr,
                                        uint64_t src, uint32_t src_frames, uint64_t out_src_ptr) noexcept {
    const float src_rate = mem_rd<float>(st + 12ull);
    const float dst_rate = mem_rd<float>(st + 16ull);
    uint32_t src_pos = mem_rd<uint32_t>(st + 20ull);
    uint32_t dst_pos = mem_rd<uint32_t>(st + 24ull);
    const uint32_t init_src_pos = src_pos;
    const uint32_t init_dst_pos = dst_pos;

    auto finish = [&](uint32_t sp, uint32_t dp) noexcept {
        if (out_dst_ptr) mem_wr<uint32_t>(out_dst_ptr, dp - init_dst_pos);
        if (out_src_ptr) mem_wr<uint32_t>(out_src_ptr, sp - init_src_pos);
        mem_wr<uint32_t>(st + 20ull, sp);
        mem_wr<uint32_t>(st + 24ull, dp);
    };

    const uint32_t mode = mem_rd<uint32_t>(st + 4ull);
    // 1:1 copy fast path when src_rate == dst_rate (ordered equal)
    if (src_rate == dst_rate) {
        if (src_pos == dst_pos || mode == 0u || mode == 1u) {
            const uint32_t ch = mem_rd<uint32_t>(st + 8ull);
            const uint32_t n = std::min(dst_frames, src_frames);
            const uint64_t nbytes = static_cast<uint64_t>(static_cast<uint32_t>(ch * n)) << 2;
            if (nbytes) std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(dst)),
                                    reinterpret_cast<const void*>(static_cast<uintptr_t>(src)),
                                    static_cast<size_t>(nbytes));
            mem_wr<uint32_t>(st + 20ull, src_pos + n);
            mem_wr<uint32_t>(st + 24ull, dst_pos + n);
            if (out_dst_ptr) mem_wr<uint32_t>(out_dst_ptr, n);
            if (out_src_ptr) mem_wr<uint32_t>(out_src_ptr, n);
            if (src_pos != dst_pos && mode == 1u)
                mem_wr<uint32_t>(st + 28ull, mem_rd<uint32_t>(st + 32ull));
            return true;
        }
        // mode != 0 && mode != 1 && src_pos != dst_pos: fall through to finish(0 written)
        finish(src_pos, dst_pos);
        return true;
    }

    const uint32_t ch = mem_rd<uint32_t>(st + 8ull);
    const uint64_t prev_addr = st + 44ull;

    if (mode == 1u) {
        if (src_frames == 0u) {
            finish(src_pos, dst_pos);
            return true;
        }
        uint32_t phase = mem_rd<uint32_t>(st + 28ull);
        const uint32_t denom = mem_rd<uint32_t>(st + 32ull);
        const uint32_t step = mem_rd<uint32_t>(st + 36ull);
        const uint32_t shift = mem_rd<uint32_t>(st + 40ull) & 31u;
        if (denom < (1u << shift)) return false;  // guard: adv=(phase-1)>>shift >= 1 whenever phase > denom
        const float denom_f = static_cast<float>(denom);
        // Bit-exact optimization: for any uint32_t phase and power-of-2 denom = 2^k (k in 0..31),
        // (float)phase / (float)(2^k) == (float)phase * (1.0f / (float)(2^k)) bit for bit
        const bool pow2_denom = (denom != 0u) && ((denom & (denom - 1u)) == 0u);
        const float inv_denom = pow2_denom ? f_div(1.0f, denom_f) : 0.0f;

        if (ch == 1u) {
            float prev = mem_rd<float>(prev_addr);
            float cur = mem_rd<float>(src);
            uint32_t idx = 0u;
            const uint32_t dst_end = dst_pos + dst_frames;
            for (;;) {
                if (phase > denom) {
                    const uint32_t adv = (phase - 1u) >> shift;
                    const uint32_t next_idx = idx + adv;
                    if (next_idx >= src_frames) {
                        const uint32_t rem = src_frames - idx;
                        prev = mem_rd<float>(src + (static_cast<uint64_t>(src_frames - 1u) << 2));
                        src_pos += rem;
                        phase -= (rem << shift);
                        break;
                    }
                    cur = mem_rd<float>(src + (static_cast<uint64_t>(next_idx) << 2));
                    prev = mem_rd<float>(src + (static_cast<uint64_t>(next_idx - 1u) << 2));
                    src_pos += adv;
                    phase -= (adv << shift);
                    idx = next_idx;
                }
                if (dst_frames == 0u) {
                    dst_pos = dst_end;
                    break;
                }
                const float diff = f_sub(cur, prev);
                if (pow2_denom) [[likely]] {
                    do {
                        const float t = f_mul(static_cast<float>(phase), inv_denom);
                        mem_wr<float>(dst, f_fma(diff, t, prev));
                        dst += 4ull;
                        ++dst_pos;
                        --dst_frames;
                        phase += step;
                    } while (phase <= denom && dst_frames != 0u);
                } else {
                    do {
                        const float t = f_div(static_cast<float>(phase), denom_f);
                        mem_wr<float>(dst, f_fma(diff, t, prev));
                        dst += 4ull;
                        ++dst_pos;
                        --dst_frames;
                        phase += step;
                    } while (phase <= denom && dst_frames != 0u);
                }
            }
            mem_wr<float>(prev_addr, prev);
            mem_wr<uint32_t>(st + 28ull, phase);
            finish(src_pos, dst_pos);
            return true;
        }

        // Multi-channel linear interpolation (ch != 1)
        const uint64_t ch_bytes = static_cast<uint64_t>(ch) << 2;
        const uint32_t dst_end = dst_pos + dst_frames;
        uint32_t idx = 0u;
        if (ch == 2u) {
            F32x2 prev2 = v2_ld(prev_addr);
            for (;;) {
                if (phase > denom) {
                    const uint32_t adv = (phase - 1u) >> shift;
                    const uint32_t next_idx = idx + adv;
                    if (next_idx >= src_frames) {
                        const uint32_t rem = src_frames - idx;
                        prev2 = v2_ld(src + (static_cast<uint64_t>((src_frames - 1u) * 2u) << 2));
                        src_pos += rem;
                        phase -= (rem << shift);
                        break;
                    }
                    prev2 = v2_ld(src + (static_cast<uint64_t>((next_idx - 1u) * 2u) << 2));
                    src_pos += adv;
                    phase -= (adv << shift);
                    idx = next_idx;
                }
                if (dst_frames == 0u) {
                    dst_pos = dst_end;
                    break;
                }
                const F32x2 cur2 = v2_ld(src + (static_cast<uint64_t>(idx * 2u) << 2));
                const F32x2 diff2 = v2_sub(cur2, prev2);
                if (pow2_denom) [[likely]] {
                    do {
                        const float t = f_mul(static_cast<float>(phase), inv_denom);
                        v2_st(dst, v2_fma_s(prev2, diff2, t));
                        dst += 8ull;
                        ++dst_pos;
                        --dst_frames;
                        phase += step;
                    } while (phase <= denom && dst_frames != 0u);
                } else {
                    do {
                        const float t = f_div(static_cast<float>(phase), denom_f);
                        v2_st(dst, v2_fma_s(prev2, diff2, t));
                        dst += 8ull;
                        ++dst_pos;
                        --dst_frames;
                        phase += step;
                    } while (phase <= denom && dst_frames != 0u);
                }
            }
            v2_st(prev_addr, prev2);
            mem_wr<uint32_t>(st + 28ull, phase);
            finish(src_pos, dst_pos);
            return true;
        }

        // General multi-channel (ch == 0 or ch >= 2)
        float small_prev[16];
        std::vector<float> heap_prev;
        float* prev_buf = small_prev;
        if (ch > 16u) {
            heap_prev.resize(ch);
            prev_buf = heap_prev.data();
        }
        if (ch_bytes) std::memcpy(prev_buf, reinterpret_cast<const void*>(static_cast<uintptr_t>(prev_addr)), static_cast<size_t>(ch_bytes));
        for (;;) {
            if (phase > denom) {
                const uint32_t adv = (phase - 1u) >> shift;
                const uint32_t next_idx = idx + adv;
                if (next_idx >= src_frames) {
                    const uint32_t rem = src_frames - idx;
                    if (ch_bytes) {
                        const uint64_t off = static_cast<uint64_t>(static_cast<uint32_t>((src_frames - 1u) * ch)) << 2;
                        std::memcpy(prev_buf, reinterpret_cast<const void*>(static_cast<uintptr_t>(src + off)), static_cast<size_t>(ch_bytes));
                    }
                    src_pos += rem;
                    phase -= (rem << shift);
                    break;
                }
                if (ch_bytes) {
                    const uint64_t off = static_cast<uint64_t>(static_cast<uint32_t>((next_idx - 1u) * ch)) << 2;
                    std::memcpy(prev_buf, reinterpret_cast<const void*>(static_cast<uintptr_t>(src + off)), static_cast<size_t>(ch_bytes));
                }
                src_pos += adv;
                phase -= (adv << shift);
                idx = next_idx;
            }
            if (dst_frames == 0u) {
                dst_pos = dst_end;
                break;
            }
            if (ch != 0u) {
                const float t = pow2_denom ? f_mul(static_cast<float>(phase), inv_denom)
                                           : f_div(static_cast<float>(phase), denom_f);
                const uint64_t cur_p = src + (static_cast<uint64_t>(static_cast<uint32_t>(idx * ch)) << 2);
                uint32_t c = 0u;
                for (; c + 4u <= ch; c += 4u) {
                    const F32x4 pv = v4_ld_ptr(prev_buf + c);
                    const F32x4 cv = v4_ld(cur_p + (static_cast<uint64_t>(c) << 2));
                    v4_st(dst + (static_cast<uint64_t>(c) << 2), v4_fma_s(pv, v4_sub(cv, pv), t));
                }
                for (; c < ch; ++c) {
                    const float pv = prev_buf[c];
                    const float cv = mem_rd<float>(cur_p + (static_cast<uint64_t>(c) << 2));
                    mem_wr<float>(dst + (static_cast<uint64_t>(c) << 2), f_fma(f_sub(cv, pv), t, pv));
                }
            }
            dst += ch_bytes;
            ++dst_pos;
            --dst_frames;
            phase += step;
        }
        if (ch_bytes) std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(prev_addr)), prev_buf, static_cast<size_t>(ch_bytes));
        mem_wr<uint32_t>(st + 28ull, phase);
        finish(src_pos, dst_pos);
        return true;
    }

    if (mode == 0u) {
        const uint32_t q24_step = mem_rd<uint32_t>(st + 28ull);
        const bool downsample = !(src_rate < dst_rate);  // nx_cc_fcmp(F, 5) = PL (!(a < b))
        if (!downsample) {
            // Upsample / sample-hold (0x1381ae0 / 0x1381e00)
            if (ch == 1u) {
                float held = mem_rd<float>(prev_addr);
                const uint32_t dst_end = dst_pos + dst_frames;
                while (dst_frames != 0u) {
                    const uint32_t target_src = static_cast<uint32_t>((static_cast<uint64_t>(q24_step) * static_cast<uint64_t>(dst_pos)) >> 24);
                    if (src_pos <= target_src) {
                        if (src_frames == 0u) break;
                        held = mem_rd<float>(src);
                        src += 4ull;
                        ++src_pos;
                        --src_frames;
                    }
                    ++dst_pos;
                    --dst_frames;
                    mem_wr<float>(dst, held);
                    dst += 4ull;
                    if (dst_frames == 0u) dst_pos = dst_end;
                }
                mem_wr<float>(prev_addr, held);
            } else if (dst_frames != 0u) {
                const uint64_t ch_bytes = static_cast<uint64_t>(ch) << 2;
                const uint32_t dst_end = dst_pos + dst_frames;
                while (dst_frames != 0u) {
                    const uint32_t target_src = static_cast<uint32_t>((static_cast<uint64_t>(q24_step) * static_cast<uint64_t>(dst_pos)) >> 24);
                    if (src_pos <= target_src) {
                        if (src_frames == 0u) break;
                        if (ch_bytes) std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(prev_addr)),
                                                  reinterpret_cast<const void*>(static_cast<uintptr_t>(src)),
                                                  static_cast<size_t>(ch_bytes));
                        src += ch_bytes;
                        ++src_pos;
                        --src_frames;
                    }
                    if (ch_bytes) std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(dst)),
                                              reinterpret_cast<const void*>(static_cast<uintptr_t>(prev_addr)),
                                              static_cast<size_t>(ch_bytes));
                    ++dst_pos;
                    --dst_frames;
                    dst += ch_bytes;
                    if (dst_frames == 0u) dst_pos = dst_end;
                }
            }
        } else {
            // Downsample / skip (0x1381c00 / 0x1381e88)
            if (ch == 1u) {
                while (dst_frames != 0u) {
                    const uint32_t target_src = static_cast<uint32_t>((static_cast<uint64_t>(q24_step) * static_cast<uint64_t>(dst_pos)) >> 24);
                    const uint32_t delta = target_src - src_pos;
                    if (src_frames <= delta) {
                        src_pos += src_frames;
                        break;
                    }
                    src += static_cast<uint64_t>(delta) << 2;
                    ++dst_pos;
                    --dst_frames;
                    src_frames -= delta;
                    src_pos = target_src;
                    mem_wr<float>(dst, mem_rd<float>(src));
                    dst += 4ull;
                }
                mem_wr<float>(prev_addr, mem_rd<float>(src));
            } else {
                const uint64_t ch_bytes = static_cast<uint64_t>(ch) << 2;
                while (dst_frames != 0u) {
                    const uint32_t target_src = static_cast<uint32_t>((static_cast<uint64_t>(q24_step) * static_cast<uint64_t>(dst_pos)) >> 24);
                    const uint32_t delta = target_src - src_pos;
                    if (src_frames <= delta) {
                        src_pos += src_frames;
                        break;
                    }
                    if (target_src != src_pos) {
                        const uint32_t off_el = delta * ch;
                        src += static_cast<uint64_t>(off_el) << 2;
                    }
                    if (ch_bytes) std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(dst)),
                                              reinterpret_cast<const void*>(static_cast<uintptr_t>(src)),
                                              static_cast<size_t>(ch_bytes));
                    ++dst_pos;
                    --dst_frames;
                    dst += ch_bytes;
                    src_frames -= delta;
                    src_pos = target_src;
                }
                if (ch_bytes) std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(prev_addr)),
                                          reinterpret_cast<const void*>(static_cast<uintptr_t>(src)),
                                          static_cast<size_t>(ch_bytes));
            }
        }
    }

    finish(src_pos, dst_pos);
    return true;
}

// =================================================================================================
// 4. 0x1375640: Lookahead Peak Limiter (the hottest audio function in the PGO profile)
//    O(W) -> O(1) bit-exact monotonic deque sliding-window minimum + lazy loop-invariant expf hoist
//    + NEON channel copy/peak/scale.
// =================================================================================================
struct MinDequeEntry {
    int32_t pos;
    float val;
};

// Bit-exact max(|x|) matching 0x13759ac: starts at 0.0f, updates when fabs(x) >= acc (nx_cc_fcmp 10 GE).
[[gnu::always_inline]] inline float peak_abs_row(uint64_t ptr, uint32_t n) noexcept {
    if (n == 2u) {
        const float a0 = f_abs(mem_rd<float>(ptr));
        const float a1 = f_abs(mem_rd<float>(ptr + 4ull));
        float acc = (a0 >= 0.0f) ? a0 : 0.0f;
        if (a1 >= acc) acc = a1;
        return acc;
    }
    float acc = 0.0f;
    uint32_t i = 0u;
    if (n >= 4u) {
        F32x4 vmax = v4_dup(0.0f);
        bool any_nan = false;
        for (; i + 4u <= n; i += 4u) {
            const F32x4 a = v4_abs(v4_ld(ptr + (static_cast<uint64_t>(i) << 2)));
            if (v4_any_nan(a)) {
                any_nan = true;
                break;
            }
            // No NaNs and all lanes >= +0.0f: vmax is bit-identical to scalar `a >= acc ? a : acc`
            vmax = v4_max(vmax, a);
        }
        if (!any_nan) {
            acc = v4_hmax(vmax);
        } else {
            acc = 0.0f;
            i = 0u;
        }
    }
    for (; i < n; ++i) {
        const float v = f_abs(mem_rd<float>(ptr + (static_cast<uint64_t>(i) << 2)));
        if (v >= acc) acc = v;
    }
    return acc;
}

// Inline per-sample audio row copy (avoids PLT bl memcpy + caller-save register spills inside the 240-sample loop).
[[gnu::always_inline]] inline void copy_row_inline(uint64_t dst, uint64_t src, uint32_t ch) noexcept {
    if (ch == 2u) {
        mem_wr<uint64_t>(dst, mem_rd<uint64_t>(src));
        return;
    }
    if (ch == 4u) {
        v4_st(dst, v4_ld(src));
        return;
    }
    if (ch == 6u) {
        v4_st(dst, v4_ld(src));
        mem_wr<uint64_t>(dst + 16ull, mem_rd<uint64_t>(src + 16ull));
        return;
    }
    if (ch == 1u) {
        mem_wr<uint32_t>(dst, mem_rd<uint32_t>(src));
        return;
    }
    uint32_t i = 0u;
    for (; i + 4u <= ch; i += 4u)
        v4_st(dst + (static_cast<uint64_t>(i) << 2), v4_ld(src + (static_cast<uint64_t>(i) << 2)));
    for (; i < ch; ++i)
        mem_wr<uint32_t>(dst + (static_cast<uint64_t>(i) << 2), mem_rd<uint32_t>(src + (static_cast<uint64_t>(i) << 2)));
}

[[gnu::noinline]] static float eval_silent_gain_cold(float silent_arg, const LimiterMathFns& mf) noexcept {
    return mf.expf_fn(silent_arg, mf.user);
}

[[gnu::noinline]] static float eval_soft_knee_gain_cold(float pk, float knee_lo_db, float neg_knee_lo_db,
                                                        float knee_inv_slope, const LimiterMathFns& mf) noexcept {
    constexpr float kLn10Over20 = 0.11512925464970228f;
    const float l10 = mf.log10f_fn(pk, mf.user);
    const float diff_db = f_fma(l10, 20.0f, neg_knee_lo_db);
    const float mid_db = f_add(knee_lo_db, f_mul(diff_db, 0.5f));
    const float base = mf.expf_fn(f_mul(mid_db, kLn10Over20), mf.user);
    const float w = f_fma(knee_inv_slope, diff_db, 1.0f);
    const float y = f_fma(f_sub(pk, base), w, base);
    return f_div(y, pk);
}

// Exact fallback for 0x1375b48 when NaN is present in gain_ring.
static void scan_window_min_exact(uint64_t gain_ring, uint32_t rd_idx, uint32_t win_len, uint32_t cap,
                                  float& out_min, uint32_t& out_rel) noexcept {
    float cur_min = mem_rd<float>(gain_ring + (static_cast<uint64_t>(rd_idx) << 2));
    uint32_t rel = 0u;
    if (win_len > 1u) {
        uint32_t idx = rd_idx;
        for (uint32_t k = 0u; k < win_len; ++k) {
            const float v = mem_rd<float>(gain_ring + (static_cast<uint64_t>(idx) << 2));
            const uint32_t r = idx >= rd_idx ? (idx - rd_idx) : (idx - rd_idx + cap);
            if (cur_min > v) {
                cur_min = v;
                rel = r;
            }
            idx = (idx + 1u >= cap) ? 0u : (idx + 1u);
        }
    }
    out_min = cur_min;
    out_rel = rel;
}

[[gnu::noinline]] void limiter_native(uint32_t nsamples, uint32_t sample_rate,
                                      uint64_t sc_in, uint32_t sc_ch,
                                      uint64_t audio_inout, uint32_t audio_ch,
                                      uint64_t params, uint64_t state,
                                      uint64_t out_peaks_ptr,
                                      const LimiterMathFns& mf) noexcept {
    constexpr float kLn10Over20 = 0.11512925464970228f;  // 0x3debc8e3
    constexpr float kSilenceFloor = 1.0e-5f;              // 0x3727c5ac

    const float sr_f = static_cast<float>(sample_rate);
    const float raw_out_scale = mem_rd<float>(state + 88ull);
    const float eff_scale = (raw_out_scale > 0.0f) ? raw_out_scale : 1.0f;

    const float thresh = mem_rd<float>(params + 4ull);
    const float ratio_f = mem_rd<float>(params + 8ull);
    const float knee_db = mem_rd<float>(params + 12ull);
    const float lookahead_s = mem_rd<float>(params + 16ull);
    const float release_s = mem_rd<float>(params + 20ull);
    const float makeup = mem_rd<float>(params + 28ull);
    const uint8_t bypass = mem_rd<uint8_t>(params + 0ull) & 1u;

    const uint32_t ring_cap = mem_rd<uint32_t>(state + 60ull);
    if (ring_cap == 0u) [[unlikely]] return;
    uint32_t wr_idx = mem_rd<uint32_t>(state + 52ull);
    float cur_gain = mem_rd<float>(state + 32ull);
    const float saved_36 = mem_rd<float>(state + 36ull);
    float target_gain = mem_rd<float>(state + 40ull);
    const float saved_44 = mem_rd<float>(state + 44ull);
    float gain_slope = mem_rd<float>(state + 48ull);
    uint32_t in_attack = mem_rd<uint8_t>(state + 56ull);
    const uint64_t gain_ring = mem_rd<uint64_t>(state + 72ull);
    const uint64_t audio_ring = gain_ring + (static_cast<uint64_t>(ring_cap) << 2);

    const float thresh_eff = f_div(thresh, eff_scale);
    const uint32_t raw_win = f_to_u32_trunc(f_mul(lookahead_s, sr_f));
    uint32_t win_len = (ring_cap < raw_win) ? ring_cap : raw_win;
    if (raw_win == 0u) win_len = 1u;
    const uint32_t win_m1 = win_len - 1u;
    uint32_t rd_start = (wr_idx - win_len) + (wr_idx < win_m1 ? ring_cap : 0u);
    uint32_t atk_end = rd_start + 1u;  // x21 in the lifted code

    const float log10_thresh = mf.log10f_fn(thresh_eff, mf.user);

    float knee_lo_lin, knee_hi_lin, knee_lo_db, knee_inv_slope;
    if (!(knee_db > 0.0f)) {
        knee_lo_lin = thresh_eff;
        knee_hi_lin = thresh_eff;
        knee_lo_db = f_mul(log10_thresh, 20.0f);
        knee_inv_slope = 0.0f;
    } else {
        const float half_k = f_mul(knee_db, 0.5f);
        knee_lo_db = f_fma(log10_thresh, 20.0f, f_neg(half_k));
        knee_lo_lin = mf.expf_fn(f_mul(knee_lo_db, kLn10Over20), mf.user);
        const float knee_hi_db = f_fma(log10_thresh, 20.0f, half_k);
        knee_hi_lin = mf.expf_fn(f_mul(knee_hi_db, kLn10Over20), mf.user);
        knee_inv_slope = f_div(f_add(ratio_f, -1.0f), knee_db);
    }

    // Channel peak scratch buffer on stack (x29-104 in lifted code: up to 16 channels; dynamically backed if >16)
    float ch_peaks_small[16];
    std::vector<float> ch_peaks_heap;
    float* ch_peaks = ch_peaks_small;
    const uint32_t peaks_n = std::max(sc_ch, std::max(audio_ch, 4u));
    if (peaks_n > 16u) {
        ch_peaks_heap.resize(peaks_n);
        ch_peaks = ch_peaks_heap.data();
    }
    std::memset(ch_peaks, 0, sizeof(float) * peaks_n);

    float min_gain_seen = 1.0f;
    uint32_t out_in_attack = in_attack;

    if (!bypass) {
        if (nsamples != 0u) {
            const float rel_step = f_div(1.0f, f_mul(release_s, sr_f));
            const float neg_knee_lo_db = f_neg(knee_lo_db);
            const float silent_arg = f_mul(f_add(knee_lo_db, 100.0f), kLn10Over20);
            bool silent_gain_ready = false;
            float silent_gain = 0.0f;

            uint32_t rd_idx = atk_end;
            const float win_f = static_cast<float>(win_len);
            const uint64_t audio_row_bytes = static_cast<uint64_t>(audio_ch) << 2;
            const uint64_t sc_row_bytes = static_cast<uint64_t>(sc_ch) << 2;

            // Bit-exact O(1) monotonic deque for sliding-window minimum of gain_ring[rd_idx .. wr_idx].
            // Pre-load the W - 1 elements already in gain_ring at positions [-(W-1) .. -1].
            MinDequeEntry dq_small[512];
            std::vector<MinDequeEntry> dq_heap;
            const uint32_t dq_cap = win_len + 2u;
            uint32_t dq_mask = 511u;
            MinDequeEntry* dq = dq_small;
            if (dq_cap > 512u) {
                uint32_t sz = 512u;
                while (sz < dq_cap) sz <<= 1;
                dq_heap.resize(sz);
                dq = dq_heap.data();
                dq_mask = sz - 1u;
            }
            uint32_t dq_head = 0u, dq_tail = 0u;
            bool has_nan = false;
            if (win_len > 1u) {
                uint32_t k_idx = rd_idx;
                for (uint32_t k = 0u; k + 1u < win_len; ++k) {
                    const float v = mem_rd<float>(gain_ring + (static_cast<uint64_t>(k_idx) << 2));
                    if (v != v) {
                        has_nan = true;
                        break;
                    }
                    while (dq_tail != dq_head && dq[(dq_tail - 1u) & dq_mask].val > v) --dq_tail;
                    dq[dq_tail & dq_mask] = {static_cast<int32_t>(k) - static_cast<int32_t>(win_len - 1u), v};
                    ++dq_tail;
                    k_idx = (k_idx + 1u >= ring_cap) ? 0u : (k_idx + 1u);
                }
            }
            uint32_t fallback_countdown = 0u;
            float fallback_min = 1.0f;

            uint64_t a_rd = audio_inout;
            uint64_t a_wr = audio_inout;
            uint64_t sc_p = sc_in;
            const bool out_scale_disjoint =
                ranges_disjoint(audio_inout, static_cast<uint64_t>(nsamples) * audio_row_bytes, state + 88ull, 4ull);

            for (uint32_t s = 0u; s < nsamples; ++s) {
                // 1. Copy input audio row into delay ring (inline copy)
                if (audio_ch != 0u) {
                    const uint64_t dst_row = audio_ring + (static_cast<uint64_t>(wr_idx * audio_ch) << 2);
                    copy_row_inline(dst_row, a_rd, audio_ch);
                    a_rd += audio_row_bytes;
                }

                // 2. Sidechain peak across sc_ch channels & target gain curve
                float new_gain;
                if (sc_ch == 0u) [[unlikely]] {
                    if (!silent_gain_ready) [[unlikely]] {
                        silent_gain = eval_silent_gain_cold(silent_arg, mf);
                        silent_gain_ready = true;
                    }
                    new_gain = silent_gain;
                } else {
                    const float pk = peak_abs_row(sc_p, sc_ch);
                    sc_p += sc_row_bytes;
                    if (pk < kSilenceFloor) {
                        if (!silent_gain_ready) [[unlikely]] {
                            silent_gain = eval_silent_gain_cold(silent_arg, mf);
                            silent_gain_ready = true;
                        }
                        new_gain = silent_gain;
                    } else if (pk < knee_lo_lin) {
                        new_gain = f_div(knee_lo_lin, pk);
                    } else if (!(pk < knee_hi_lin)) {
                        const float y = f_fma(f_sub(pk, thresh_eff), ratio_f, thresh_eff);
                        new_gain = f_div(y, pk);
                    } else [[unlikely]] {
                        new_gain = eval_soft_knee_gain_cold(pk, knee_lo_db, neg_knee_lo_db, knee_inv_slope, mf);
                    }
                }
                mem_wr<float>(gain_ring + (static_cast<uint64_t>(wr_idx) << 2), new_gain);

                // 3. Sliding-window minimum over gain_ring[rd_idx .. wr_idx] (monotonic deque, O(1) per sample, exact)
                float win_min;
                if (!has_nan && new_gain == new_gain) [[likely]] {
                    const int32_t win_lo = static_cast<int32_t>(s) - static_cast<int32_t>(win_len - 1u);
                    if (dq_head != dq_tail && dq[dq_head & dq_mask].pos < win_lo) ++dq_head;
                    while (dq_tail != dq_head && dq[(dq_tail - 1u) & dq_mask].val > new_gain) --dq_tail;
                    dq[dq_tail & dq_mask] = {static_cast<int32_t>(s), new_gain};
                    ++dq_tail;
                    win_min = dq[dq_head & dq_mask].val;
                } else {
                    has_nan = true;
                    if (fallback_countdown == 0u) {
                        scan_window_min_exact(gain_ring, rd_idx, win_len, ring_cap, fallback_min, fallback_countdown);
                    } else if (fallback_min > new_gain) {
                        fallback_min = new_gain;
                        fallback_countdown = win_m1;
                    } else {
                        --fallback_countdown;
                    }
                    win_min = fallback_min;
                }

                // 4. Attack / release envelope state machine (0x1375be0..0x1375cd8)
                if (!(cur_gain > win_min)) {
                    // Release / steady path (0x1375c40)
                    target_gain = ((in_attack & 0xffu) != 0u) ? 1.0f : target_gain;
                    in_attack = 0u;
                    gain_slope = f_mul(rel_step, f_sub(win_min, cur_gain));
                    cur_gain = f_add(cur_gain, gain_slope);
                    if (cur_gain >= target_gain) {
                        gain_slope = 0.0f;
                        cur_gain = target_gain;
                    }
                } else {
                    // Attack path (0x1375be8..0x1375cd8)
                    const uint32_t active_atk = (s == 0u) ? 0u : in_attack;
                    const uint32_t base_idx = ((active_atk & 0xffu) == 0u) ? rd_idx : atk_end;
                    const uint32_t rel_dist = (rd_idx > atk_end ? ring_cap : 0u) + atk_end - rd_idx;
                    if ((active_atk & 0xffu) != 0u && rel_dist != 0u) {
                        const float cand_slope = f_div(f_sub(new_gain, cur_gain), win_f);
                        if (cand_slope < gain_slope) {
                            atk_end = base_idx;
                            target_gain = new_gain;
                            gain_slope = cand_slope;
                        }
                    } else {
                        // Rescan steepest attack slope across lookahead window (0x1375c6c..0x1375e98)
                        gain_slope = 0.0f;
                        const uint32_t end_raw = base_idx + win_len;
                        atk_end = end_raw - (end_raw > ring_cap ? ring_cap : 0u);
                        target_gain = cur_gain;
                        if (win_len >= 2u) {
                            uint32_t idx = (base_idx + 1u >= ring_cap) ? 0u : (base_idx + 1u);
                            float line_val = cur_gain;
                            for (uint32_t step_k = 1u; step_k <= win_m1; ++step_k) {
                                const float gv = mem_rd<float>(gain_ring + (static_cast<uint64_t>(idx) << 2));
                                line_val = f_add(gain_slope, line_val);
                                if (gv < line_val) {
                                    target_gain = gv;
                                    line_val = gv;
                                    atk_end = idx;
                                    gain_slope = f_div(f_sub(gv, cur_gain), static_cast<float>(step_k));
                                }
                                idx = (idx + 1u >= ring_cap) ? 0u : (idx + 1u);
                            }
                        }
                    }
                    cur_gain = f_add(cur_gain, gain_slope);
                    in_attack = ((active_atk & 0xfeu) != 0u) ? (active_atk & 0xffu) : 1u;
                    if (!(cur_gain > target_gain)) {
                        gain_slope = 0.0f;
                        cur_gain = target_gain;
                    }
                }
                if (cur_gain < min_gain_seen) min_gain_seen = cur_gain;

                // 5. Scale delayed audio row by (makeup * cur_gain * raw_out_scale) and track per-channel peaks
                if (audio_ch != 0u) {
                    const float cur_scale = out_scale_disjoint ? raw_out_scale : mem_rd<float>(state + 88ull);
                    const float out_g = f_mul(f_mul(makeup, cur_gain), cur_scale);
                    const uint64_t src_row = audio_ring + (static_cast<uint64_t>(rd_idx * audio_ch) << 2);
                    uint32_t c = 0u;
                    if (audio_ch == 2u) {
                        const F32x2 x = v2_ld(src_row);
                        const F32x2 ax = v2_abs(x);
                        v2_st_ptr(ch_peaks, v2_ge_sel(ax, v2_ld_ptr(ch_peaks)));
                        v2_st(a_wr, v2_mul_lhs(v2_dup(out_g), x));
                        c = 2u;
                    } else {
                        if (audio_ch >= 4u) {
                            const F32x4 gv = v4_dup(out_g);
                            for (; c + 4u <= audio_ch; c += 4u) {
                                const F32x4 x = v4_ld(src_row + (static_cast<uint64_t>(c) << 2));
                                const F32x4 ax = v4_abs(x);
                                v4_st_ptr(ch_peaks + c, v4_ge_sel(ax, v4_ld_ptr(ch_peaks + c)));
                                v4_st(a_wr + (static_cast<uint64_t>(c) << 2), v4_mul_lhs(gv, x));
                            }
                        }
                        if (c + 2u <= audio_ch) {
                            const F32x2 x = v2_ld(src_row + (static_cast<uint64_t>(c) << 2));
                            const F32x2 ax = v2_abs(x);
                            v2_st_ptr(ch_peaks + c, v2_ge_sel(ax, v2_ld_ptr(ch_peaks + c)));
                            v2_st(a_wr + (static_cast<uint64_t>(c) << 2), v2_mul_lhs(v2_dup(out_g), x));
                            c += 2u;
                        }
                    }
                    for (; c < audio_ch; ++c) {
                        const float x = mem_rd<float>(src_row + (static_cast<uint64_t>(c) << 2));
                        const float ax = f_abs(x);
                        if (ax >= ch_peaks[c]) ch_peaks[c] = ax;
                        mem_wr<float>(a_wr + (static_cast<uint64_t>(c) << 2), f_mul(out_g, x));
                    }
                    a_wr += audio_row_bytes;
                }

                wr_idx = (wr_idx + 1u >= ring_cap) ? 0u : (wr_idx + 1u);
                rd_idx = (rd_idx + 1u >= ring_cap) ? 0u : (rd_idx + 1u);
            }
            out_in_attack = in_attack;
        }
    } else {
        // Bypass branch (0x1375e9c..0x1376228)
        gain_slope = 0.0f;
        if (nsamples != 0u) {
            const float neg_knee_lo_db = f_neg(knee_lo_db);
            const float silent_arg = f_mul(f_add(knee_lo_db, 100.0f), kLn10Over20);
            bool silent_gain_ready = false;
            float silent_gain = 0.0f;
            uint32_t rd_idx = atk_end;
            const uint64_t audio_row_bytes = static_cast<uint64_t>(audio_ch) << 2;
            const uint64_t sc_row_bytes = static_cast<uint64_t>(sc_ch) << 2;
            uint64_t a_rd = audio_inout;
            uint64_t a_wr = audio_inout;
            uint64_t sc_p = sc_in;

            for (uint32_t s = 0u; s < nsamples; ++s) {
                if (audio_ch != 0u) {
                    const uint64_t dst_row = audio_ring + (static_cast<uint64_t>(wr_idx * audio_ch) << 2);
                    std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(dst_row)),
                                reinterpret_cast<const void*>(static_cast<uintptr_t>(a_rd)),
                                static_cast<size_t>(audio_row_bytes));
                    a_rd += audio_row_bytes;
                }
                float new_gain;
                if (sc_ch == 0u) {
                    if (!silent_gain_ready) {
                        silent_gain = mf.expf_fn(silent_arg, mf.user);
                        silent_gain_ready = true;
                    }
                    new_gain = silent_gain;
                } else {
                    const float pk = peak_abs_row(sc_p, sc_ch);
                    sc_p += sc_row_bytes;
                    if (pk < kSilenceFloor) {
                        if (!silent_gain_ready) {
                            silent_gain = mf.expf_fn(silent_arg, mf.user);
                            silent_gain_ready = true;
                        }
                        new_gain = silent_gain;
                    } else if (pk < knee_lo_lin) {
                        new_gain = f_div(knee_lo_lin, pk);
                    } else if (!(pk < knee_hi_lin)) {
                        const float y = f_fma(f_sub(pk, thresh_eff), ratio_f, thresh_eff);
                        new_gain = f_div(y, pk);
                    } else {
                        const float l10 = mf.log10f_fn(pk, mf.user);
                        const float diff_db = f_fma(l10, 20.0f, neg_knee_lo_db);
                        const float mid_db = f_add(knee_lo_db, f_mul(diff_db, 0.5f));
                        const float base = mf.expf_fn(f_mul(mid_db, kLn10Over20), mf.user);
                        const float w = f_fma(knee_inv_slope, diff_db, 1.0f);
                        const float y = f_fma(f_sub(pk, base), w, base);
                        new_gain = f_div(y, pk);
                    }
                }
                mem_wr<float>(gain_ring + (static_cast<uint64_t>(wr_idx) << 2), new_gain);
                if (audio_ch != 0u) {
                    const uint64_t src_row = audio_ring + (static_cast<uint64_t>(rd_idx * audio_ch) << 2);
                    for (uint32_t c = 0u; c < audio_ch; ++c) {
                        const float x = mem_rd<float>(src_row + (static_cast<uint64_t>(c) << 2));
                        const float ax = f_abs(x);
                        if (ax >= ch_peaks[c]) ch_peaks[c] = ax;
                        mem_wr<float>(a_wr + (static_cast<uint64_t>(c) << 2), x);
                    }
                    a_wr += audio_row_bytes;
                }
                wr_idx = (wr_idx + 1u >= ring_cap) ? 0u : (wr_idx + 1u);
                rd_idx = (rd_idx + 1u >= ring_cap) ? 0u : (rd_idx + 1u);
            }
        }
        out_in_attack = 0u;
        target_gain = 1.0f;
        min_gain_seen = 1.0f;
        cur_gain = 1.0f;
    }

    // Exit peak summary (0x1376230..0x13763fc): surround (6/8/10/12 ch) separates LFE ch[3]
    const uint32_t rot = (audio_ch >> 1) | (audio_ch << 31);
    const bool has_lfe = ((rot - 3u) < 2u) || (rot == 6u);  // audio_ch in {6, 8, 12}
    float peak_main = 0.0f;
    if (has_lfe) {
        peak_main = f_maxnm(ch_peaks[0], 0.0f);
        if (ch_peaks[1] > peak_main) peak_main = ch_peaks[1];
        if (ch_peaks[2] > peak_main) peak_main = ch_peaks[2];
        for (uint32_t c = 4u; c < audio_ch; ++c)
            if (ch_peaks[c] > peak_main) peak_main = ch_peaks[c];
    } else if (audio_ch != 0u) {
        for (uint32_t c = 0u; c < audio_ch; ++c)
            if (ch_peaks[c] > peak_main) peak_main = ch_peaks[c];
    }
    const float peak_lfe = has_lfe ? ch_peaks[3] : 0.0f;

    mem_wr<float>(state + 48ull, gain_slope);
    mem_wr<uint32_t>(state + 52ull, wr_idx);
    mem_wr<uint8_t>(state + 56ull, static_cast<uint8_t>(out_in_attack));
    mem_wr<float>(state + 8ull, min_gain_seen);
    mem_wr<float>(state + 12ull, min_gain_seen);
    mem_wr<float>(state + 32ull, cur_gain);
    mem_wr<float>(state + 36ull, saved_36);
    mem_wr<float>(state + 40ull, target_gain);
    mem_wr<float>(state + 44ull, saved_44);
    mem_wr<float>(state + 0ull, peak_main);
    mem_wr<float>(state + 4ull, peak_lfe);

    if (out_peaks_ptr != 0ull && sc_ch != 0u) {
        std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(out_peaks_ptr)),
                    ch_peaks, static_cast<size_t>(sc_ch) * sizeof(float));
    }
}


// =================================================================================================
// 5. 0x1382020: int16 -> float32 Audio Resampler (reached via 13 x `x0 += 8` thunks 0x13882a0..0x1389684)
//    Profiled: 1,054,806 calls, 310.62M interpolated output samples + 208.83M input advances.
//    Replaces 10-cycle scalar fdiv(scvtf(s16), 32767.0f) with exhaustively proven 0/65,536-mismatch
//    fma(x, 0x38000100, x * 0x29000100), eliminates 20 emulated flag/bitfield instructions per sample,
//    and vectorizes 1:1 and multi-channel conversions 4-wide in NEON.
//    Returns true if handled; returns false only on degenerate ch > 8 multi-ch linear (caller delegates).
// =================================================================================================
[[gnu::noinline]] bool resampler_s16_native(
    uint64_t st, uint64_t dst, uint32_t out_frames, uint64_t out_done_ptr,
    uint64_t src, uint32_t in_frames, uint64_t in_done_ptr) noexcept {

    auto convert_s16_block = [](uint64_t d, uint64_t s, uint32_t total) noexcept {
        uint32_t k = 0u;
        if (total >= 4u && ranges_disjoint(d, static_cast<uint64_t>(total) << 2, s, static_cast<uint64_t>(total) << 1)) [[likely]] {
            for (; k + 4u <= total; k += 4u) {
                v4_st(d + (static_cast<uint64_t>(k) << 2), v4_s16_to_f32_exact(s + (static_cast<uint64_t>(k) << 1)));
            }
        }
        for (; k < total; ++k) {
            const int32_t v = static_cast<int32_t>(mem_rd<int16_t>(s + (static_cast<uint64_t>(k) << 1)));
            mem_wr<float>(d + (static_cast<uint64_t>(k) << 2), s16_to_f32_exact(v));
        }
    };

    const float r0 = mem_rd<float>(st + 12ull);
    const float r1 = mem_rd<float>(st + 16ull);
    uint32_t in_pos = mem_rd<uint32_t>(st + 20ull);
    uint32_t out_pos = mem_rd<uint32_t>(st + 24ull);

    if (r0 == r1) {
        if (in_pos == out_pos) {
            const uint32_t ch = mem_rd<uint32_t>(st + 8ull);
            const uint32_t n = (out_frames < in_frames) ? out_frames : in_frames;
            const uint32_t total = ch * n;
            uint32_t cur_in = in_pos;
            uint32_t cur_out = in_pos;
            if (total != 0u) {
                convert_s16_block(dst, src, total);
                cur_in = mem_rd<uint32_t>(st + 20ull);
                cur_out = mem_rd<uint32_t>(st + 24ull);
            }
            mem_wr<uint32_t>(st + 20ull, cur_in + n);
            mem_wr<uint32_t>(st + 24ull, cur_out + n);
            if (out_done_ptr != 0ull) mem_wr<uint32_t>(out_done_ptr, n);
            if (in_done_ptr != 0ull) mem_wr<uint32_t>(in_done_ptr, n);
            return true;
        }
        const uint32_t mode = mem_rd<uint32_t>(st + 4ull);
        if (mode == 0u || mode == 1u) {
            const uint32_t ch = mem_rd<uint32_t>(st + 8ull);
            const uint32_t n = (out_frames < in_frames) ? out_frames : in_frames;
            const uint32_t total = ch * n;
            if (total != 0u) {
                convert_s16_block(dst, src, total);
                in_pos = mem_rd<uint32_t>(st + 20ull);
                out_pos = mem_rd<uint32_t>(st + 24ull);
            }
            mem_wr<uint32_t>(st + 20ull, in_pos + n);
            mem_wr<uint32_t>(st + 24ull, out_pos + n);
            if (out_done_ptr != 0ull) mem_wr<uint32_t>(out_done_ptr, n);
            if (in_done_ptr != 0ull) mem_wr<uint32_t>(in_done_ptr, n);
            if (mode == 1u) mem_wr<uint32_t>(st + 28ull, mem_rd<uint32_t>(st + 32ull));
            return true;
        }
    }

    const uint32_t mode = mem_rd<uint32_t>(st + 4ull);
    const uint32_t ch = mem_rd<uint32_t>(st + 8ull);
    const uint64_t prev_ptr = st + 44ull;

    if (mode == 1u) {
        if (in_frames != 0u) {
            const uint32_t step = mem_rd<uint32_t>(st + 36ull);
            const uint32_t sh = mem_rd<uint32_t>(st + 40ull) & 31u;
            uint32_t phase = mem_rd<uint32_t>(st + 28ull);
            const uint32_t frac_one = mem_rd<uint32_t>(st + 32ull);
            if (frac_one < (1u << sh)) return false;  // guard: ensures adv = (phase-1)>>sh >= 1 whenever phase > frac_one

            if (ch == 1u) {
                // Hottest path: 100.0% of profiled s16 resampler samples (310.62M samples)
                int32_t prev = static_cast<int32_t>(f32_to_s16_exact(mem_rd<float>(prev_ptr)));
                int32_t cur = static_cast<int32_t>(mem_rd<int16_t>(src));
                uint32_t idx = 0u;
                uint32_t rem_out = out_frames;
                const bool disjoint = ranges_disjoint(dst, static_cast<uint64_t>(out_frames) << 2,
                                                      src, static_cast<uint64_t>(in_frames) << 1);
                if (disjoint && (src & 1ull) == 0ull && (dst & 3ull) == 0ull) [[likely]] {
                    const int16_t* __restrict sp = reinterpret_cast<const int16_t*>(static_cast<uintptr_t>(src));
                    float* __restrict dp = reinterpret_cast<float*>(static_cast<uintptr_t>(dst));
                    float k_hi = kInv32767Hi;
                    float k_lo = kInv32767Lo;
                    __asm__("" : "+w"(k_hi), "+w"(k_lo));
                    for (;;) {
                        if (phase > frac_one) {
                            const uint32_t adv = (phase - 1u) >> sh;
                            const uint32_t next_idx = idx + adv;
                            if (next_idx >= in_frames) {
                                const uint32_t rem = in_frames - idx;
                                prev = static_cast<int32_t>(sp[in_frames - 1u]);
                                in_pos += rem;
                                phase -= (rem << sh);
                                break;
                            }
                            cur = static_cast<int32_t>(sp[next_idx]);
                            prev = static_cast<int32_t>(sp[next_idx - 1u]);
                            phase -= (adv << sh);
                            in_pos += adv;
                            idx = next_idx;
                        }
                        if (rem_out == 0u) break;
                        const int32_t diff = cur - prev;
                        const int32_t prod = static_cast<int32_t>(static_cast<uint32_t>(diff) * phase);
                        const int32_t interp = static_cast<int32_t>(static_cast<int16_t>(
                            static_cast<uint32_t>(prev) + static_cast<uint32_t>(prod >> sh)));
                        const float xf = static_cast<float>(interp);
                        *dp++ = f_fma(xf, k_hi, f_mul(xf, k_lo));
                        --rem_out;
                        phase += step;
                    }
                    out_pos += (out_frames - rem_out);
                } else {
                    for (;;) {
                        if (phase > frac_one) {
                            const uint32_t adv = (phase - 1u) >> sh;
                            const uint32_t next_idx = idx + adv;
                            if (next_idx >= in_frames) {
                                const uint32_t rem = in_frames - idx;
                                prev = static_cast<int32_t>(mem_rd<int16_t>(src + (static_cast<uint64_t>(in_frames - 1u) << 1)));
                                in_pos += rem;
                                phase -= (rem << sh);
                                break;
                            }
                            cur = static_cast<int32_t>(mem_rd<int16_t>(src + (static_cast<uint64_t>(next_idx) << 1)));
                            prev = static_cast<int32_t>(mem_rd<int16_t>(src + (static_cast<uint64_t>(next_idx - 1u) << 1)));
                            phase -= (adv << sh);
                            in_pos += adv;
                            idx = next_idx;
                        }
                        if (rem_out == 0u) break;
                        const int32_t diff = cur - prev;
                        const int32_t prod = static_cast<int32_t>(static_cast<uint32_t>(diff) * phase);
                        const int32_t interp = static_cast<int32_t>(static_cast<int16_t>(
                            static_cast<uint32_t>(prev) + static_cast<uint32_t>(prod >> sh)));
                        mem_wr<float>(dst, s16_to_f32_exact(interp));
                        dst += 4ull;
                        ++out_pos;
                        --rem_out;
                        phase += step;
                    }
                }
                mem_wr<float>(prev_ptr, s16_to_f32_exact(prev));
                mem_wr<uint32_t>(st + 28ull, phase);
            } else {
                if (ch > 8u) return false;
                int16_t prev_buf[8]{};
                for (uint32_t c = 0u; c < ch; ++c)
                    prev_buf[c] = f32_to_s16_exact(mem_rd<float>(prev_ptr + (static_cast<uint64_t>(c) << 2)));
                uint32_t idx = 0u;
                uint32_t rem_out = out_frames;
                for (;;) {
                    if (phase > frac_one) {
                        const uint32_t adv = (phase - 1u) >> sh;
                        const uint32_t next_idx = idx + adv;
                        if (next_idx >= in_frames) {
                            const uint32_t rem = in_frames - idx;
                            const uint64_t tail_src = src + (static_cast<uint64_t>((in_frames - 1u) * ch) << 1);
                            for (uint32_t c = 0u; c < ch; ++c)
                                prev_buf[c] = mem_rd<int16_t>(tail_src + (static_cast<uint64_t>(c) << 1));
                            in_pos += rem;
                            phase -= (rem << sh);
                            break;
                        }
                        const uint64_t prev_src = src + (static_cast<uint64_t>((next_idx - 1u) * ch) << 1);
                        for (uint32_t c = 0u; c < ch; ++c)
                            prev_buf[c] = mem_rd<int16_t>(prev_src + (static_cast<uint64_t>(c) << 1));
                        phase -= (adv << sh);
                        in_pos += adv;
                        idx = next_idx;
                    }
                    if (rem_out == 0u) break;
                    if (ch != 0u) {
                        const uint64_t cur_src = src + (static_cast<uint64_t>(idx * ch) << 1);
                        for (uint32_t c = 0u; c < ch; ++c) {
                            const int32_t p = static_cast<int32_t>(prev_buf[c]);
                            const int32_t cv = static_cast<int32_t>(mem_rd<int16_t>(cur_src + (static_cast<uint64_t>(c) << 1)));
                            const int32_t prod = static_cast<int32_t>(static_cast<uint32_t>(cv - p) * phase);
                            const int32_t interp = static_cast<int32_t>(static_cast<int16_t>(
                                static_cast<uint32_t>(p) + static_cast<uint32_t>(prod >> sh)));
                            mem_wr<float>(dst + (static_cast<uint64_t>(c) << 2), s16_to_f32_exact(interp));
                        }
                    }
                    dst += (static_cast<uint64_t>(ch) << 2);
                    ++out_pos;
                    --rem_out;
                    phase += step;
                }
                for (uint32_t c = 0u; c < ch; ++c)
                    mem_wr<float>(prev_ptr + (static_cast<uint64_t>(c) << 2), s16_to_f32_exact(static_cast<int32_t>(prev_buf[c])));
                mem_wr<uint32_t>(st + 28ull, phase);
            }
        }
    } else if (mode == 0u) {
        const uint32_t ratio_q24 = mem_rd<uint32_t>(st + 28ull);
        if (r0 < r1) {
            if (ch == 1u) {
                float cur = mem_rd<float>(prev_ptr);
                uint32_t rem_out = out_frames;
                uint32_t rem_in = in_frames;
                while (rem_out != 0u) {
                    const uint32_t target = static_cast<uint32_t>((static_cast<uint64_t>(ratio_q24) * static_cast<uint64_t>(out_pos)) >> 24);
                    if (!(in_pos > target)) {
                        if (rem_in == 0u) break;
                        const int32_t s = static_cast<int32_t>(mem_rd<int16_t>(src));
                        src += 2ull;
                        ++in_pos;
                        --rem_in;
                        cur = s16_to_f32_exact(s);
                    }
                    mem_wr<float>(dst, cur);
                    dst += 4ull;
                    ++out_pos;
                    --rem_out;
                }
                mem_wr<float>(prev_ptr, cur);
            } else {
                uint32_t rem_out = out_frames;
                uint32_t rem_in = in_frames;
                while (rem_out != 0u) {
                    const uint32_t target = static_cast<uint32_t>((static_cast<uint64_t>(ratio_q24) * static_cast<uint64_t>(out_pos)) >> 24);
                    if (!(in_pos > target)) {
                        if (rem_in == 0u) break;
                        convert_s16_block(prev_ptr, src, ch);
                        src += (static_cast<uint64_t>(ch) << 1);
                        ++in_pos;
                        --rem_in;
                    }
                    if (ch != 0u)
                        std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(dst)),
                                    reinterpret_cast<const void*>(static_cast<uintptr_t>(prev_ptr)),
                                    static_cast<size_t>(ch) << 2);
                    dst += (static_cast<uint64_t>(ch) << 2);
                    ++out_pos;
                    --rem_out;
                }
            }
        } else {
            if (ch == 1u) {
                uint32_t rem_out = out_frames;
                uint32_t rem_in = in_frames;
                while (rem_out != 0u) {
                    const uint32_t target = static_cast<uint32_t>((static_cast<uint64_t>(ratio_q24) * static_cast<uint64_t>(out_pos)) >> 24);
                    const uint32_t delta = target - in_pos;
                    if (rem_in <= delta) {
                        in_pos += rem_in;
                        break;
                    }
                    src += (static_cast<uint64_t>(delta) << 1);
                    rem_in -= delta;
                    in_pos = target;
                    const int32_t s = static_cast<int32_t>(mem_rd<int16_t>(src));
                    mem_wr<float>(dst, s16_to_f32_exact(s));
                    dst += 4ull;
                    ++out_pos;
                    --rem_out;
                }
                mem_wr<float>(prev_ptr, s16_to_f32_exact(static_cast<int32_t>(mem_rd<int16_t>(src))));
            } else {
                uint32_t rem_out = out_frames;
                uint32_t rem_in = in_frames;
                while (rem_out != 0u) {
                    const uint32_t target = static_cast<uint32_t>((static_cast<uint64_t>(ratio_q24) * static_cast<uint64_t>(out_pos)) >> 24);
                    const uint32_t delta = target - in_pos;
                    if (rem_in <= delta) {
                        in_pos += rem_in;
                        break;
                    }
                    if (target != in_pos) src += (static_cast<uint64_t>(delta * ch) << 1);
                    rem_in -= delta;
                    in_pos = target;
                    convert_s16_block(dst, src, ch);
                    dst += (static_cast<uint64_t>(ch) << 2);
                    ++out_pos;
                    --rem_out;
                }
                convert_s16_block(prev_ptr, src, ch);
            }
        }
    }

    if (out_done_ptr != 0ull) mem_wr<uint32_t>(out_done_ptr, out_pos - mem_rd<uint32_t>(st + 24ull));
    if (in_done_ptr != 0ull) mem_wr<uint32_t>(in_done_ptr, in_pos - mem_rd<uint32_t>(st + 20ull));
    mem_wr<uint32_t>(st + 20ull, in_pos);
    mem_wr<uint32_t>(st + 24ull, out_pos);
    return true;
}

#endif

}  // namespace nxrt::games::pkp::audio_dsp_detail
