// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: the native audio DSP kernels shared by pkp_audio_dsp*.cpp (3.0.0, AArch64): exact float primitives, the math callbacks
// the kernels take, and the kernels the hooks in pkp_audio_dsp.cpp call. Defined in pkp_audio_dsp_filters.cpp and pkp_audio_dsp_reverb.cpp.
#pragma once
#include "core/pkp_game_version.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace nxrt::games::pkp::audio_dsp_detail {

#if PKP_GAME_BUILD == 300 && defined(__aarch64__)


// ---- Raw unaligned-safe guest memory access ----
template <class T>
[[gnu::always_inline]] inline T mem_rd(uint64_t a) noexcept {
    T v;
    std::memcpy(&v, reinterpret_cast<const void*>(static_cast<uintptr_t>(a)), sizeof(T));
    return v;
}
template <class T>
[[gnu::always_inline]] inline void mem_wr(uint64_t a, T v) noexcept {
    std::memcpy(reinterpret_cast<void*>(static_cast<uintptr_t>(a)), &v, sizeof(T));
}

// ---- Exact IEEE-754 ARMv8-A scalar & NEON FP primitives (no contraction, exact NaN priority) ----

// Exact double-word reciprocal of 32767.0f for int16 -> float32 conversion.
// Exhaustively verified across all 65,536 int16_t inputs (-32768..32767): 0 mismatches vs IEEE-754 (float)x / 32767.0f.
constexpr float kInv32767Hi = std::bit_cast<float>(0x38000100u);  // 3.0518509447574615e-05f
constexpr float kInv32767Lo = std::bit_cast<float>(0x29000100u);  // 2.8422576787918445e-14f

[[gnu::always_inline]] inline float f_add(float a, float b) noexcept {
    float r;
    __asm__("fadd %s0, %s1, %s2" : "=w"(r) : "w"(a), "w"(b));
    return r;
}
[[gnu::always_inline]] inline float f_sub(float a, float b) noexcept {
    float r;
    __asm__("fsub %s0, %s1, %s2" : "=w"(r) : "w"(a), "w"(b));
    return r;
}
[[gnu::always_inline]] inline float f_mul(float a, float b) noexcept {
    float r;
    __asm__("fmul %s0, %s1, %s2" : "=w"(r) : "w"(a), "w"(b));
    return r;
}
[[gnu::always_inline]] inline float f_div(float a, float b) noexcept {
    float r;
    __asm__("fdiv %s0, %s1, %s2" : "=w"(r) : "w"(a), "w"(b));
    return r;
}
[[gnu::always_inline]] inline float f_fma(float a, float b, float acc) noexcept {
    float r;
    __asm__("fmadd %s0, %s1, %s2, %s3" : "=w"(r) : "w"(a), "w"(b), "w"(acc));
    return r;
}
[[gnu::always_inline]] inline float f_sqrt(float a) noexcept {
    float r;
    __asm__("fsqrt %s0, %s1" : "=w"(r) : "w"(a));
    return r;
}
[[gnu::always_inline]] inline float f_maxnm(float a, float b) noexcept {
    float r;
    __asm__("fmaxnm %s0, %s1, %s2" : "=w"(r) : "w"(a), "w"(b));
    return r;
}
[[gnu::always_inline]] inline float f_minnm(float a, float b) noexcept {
    float r;
    __asm__("fminnm %s0, %s1, %s2" : "=w"(r) : "w"(a), "w"(b));
    return r;
}
using F32x2 = float32x2_t;
using F32x4 = float32x4_t;
[[gnu::always_inline]] inline F32x2 v2_make(float a, float b) noexcept { return F32x2{a, b}; }
[[gnu::always_inline]] inline F32x4 v4_make(float a, float b, float c, float d) noexcept { return F32x4{a, b, c, d}; }
[[gnu::always_inline]] inline float v2_lane0(F32x2 v) noexcept { return vget_lane_f32(v, 0); }
[[gnu::always_inline]] inline float v2_lane1(F32x2 v) noexcept { return vget_lane_f32(v, 1); }
[[gnu::always_inline]] inline void v4_extract(F32x4 v, float out[4]) noexcept { vst1q_f32(out, v); }
[[gnu::always_inline]] inline F32x2 v2_ld(uint64_t a) noexcept {
    return vreinterpret_f32_u8(vld1_u8(reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(a))));
}
[[gnu::always_inline]] inline void v2_st(uint64_t a, F32x2 v) noexcept {
    vst1_u8(reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(a)), vreinterpret_u8_f32(v));
}
[[gnu::always_inline]] inline F32x4 v4_ld(uint64_t a) noexcept {
    return vreinterpretq_f32_u8(vld1q_u8(reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(a))));
}
[[gnu::always_inline]] inline void v4_st(uint64_t a, F32x4 v) noexcept {
    vst1q_u8(reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(a)), vreinterpretq_u8_f32(v));
}
[[gnu::always_inline]] inline F32x2 v2_mul_s(F32x2 a, float b) noexcept {
    F32x2 r;
    __asm__("fmul %0.2s, %1.2s, %2.s[0]" : "=w"(r) : "w"(a), "w"(b));
    return r;
}
[[gnu::always_inline]] inline F32x2 v2_mul_lhs(F32x2 a, F32x2 b) noexcept {
    F32x2 r;
    __asm__("fmul %0.2s, %1.2s, %2.2s" : "=w"(r) : "w"(a), "w"(b));
    return r;
}
[[gnu::always_inline]] inline F32x2 v2_dup(float a) noexcept { return vdup_n_f32(a); }
[[gnu::always_inline]] inline F32x4 v4_dup(float a) noexcept { return vdupq_n_f32(a); }
[[gnu::always_inline]] inline F32x2 v2_fma_s(F32x2 acc, F32x2 a, float b) noexcept {
    __asm__("fmla %0.2s, %1.2s, %2.s[0]" : "+w"(acc) : "w"(a), "w"(b));
    return acc;
}
[[gnu::always_inline]] inline F32x2 v2_sub(F32x2 a, F32x2 b) noexcept {
    F32x2 r;
    __asm__("fsub %0.2s, %1.2s, %2.2s" : "=w"(r) : "w"(a), "w"(b));
    return r;
}
[[gnu::always_inline]] inline F32x4 v4_mul_s(F32x4 a, float b) noexcept {
    F32x4 r;
    __asm__("fmul %0.4s, %1.4s, %2.s[0]" : "=w"(r) : "w"(a), "w"(b));
    return r;
}
[[gnu::always_inline]] inline F32x4 v4_mul_lhs(F32x4 a, F32x4 b) noexcept {
    F32x4 r;
    __asm__("fmul %0.4s, %1.4s, %2.4s" : "=w"(r) : "w"(a), "w"(b));
    return r;
}
[[gnu::always_inline]] inline F32x4 v4_fma_s(F32x4 acc, F32x4 a, float b) noexcept {
    __asm__("fmla %0.4s, %1.4s, %2.s[0]" : "+w"(acc) : "w"(a), "w"(b));
    return acc;
}
[[gnu::always_inline]] inline F32x4 v4_fma_v(F32x4 acc, F32x4 a, F32x4 b) noexcept {
    __asm__("fmla %0.4s, %1.4s, %2.4s" : "+w"(acc) : "w"(a), "w"(b));
    return acc;
}
[[gnu::always_inline]] inline F32x4 v4_add(F32x4 a, F32x4 b) noexcept {
    F32x4 r;
    __asm__("fadd %0.4s, %1.4s, %2.4s" : "=w"(r) : "w"(a), "w"(b));
    return r;
}
[[gnu::always_inline]] inline F32x4 v4_sub(F32x4 a, F32x4 b) noexcept {
    F32x4 r;
    __asm__("fsub %0.4s, %1.4s, %2.4s" : "=w"(r) : "w"(a), "w"(b));
    return r;
}
[[gnu::always_inline]] inline F32x4 v4_neg(F32x4 a) noexcept { return vnegq_f32(a); }
[[gnu::always_inline]] inline F32x4 v4_sqrt(F32x4 a) noexcept { return vsqrtq_f32(a); }
[[gnu::always_inline]] inline F32x4 v4_neg_if_lt0(F32x4 val, F32x4 cond) noexcept {
    return vbslq_f32(vcltzq_f32(cond), vnegq_f32(val), val);
}
[[gnu::always_inline]] inline F32x2 v2_abs(F32x2 a) noexcept { return vabs_f32(a); }
[[gnu::always_inline]] inline F32x4 v4_abs(F32x4 a) noexcept { return vabsq_f32(a); }
[[gnu::always_inline]] inline F32x2 v2_ge_sel(F32x2 a, F32x2 b) noexcept { return vbsl_f32(vcge_f32(a, b), a, b); }
[[gnu::always_inline]] inline F32x4 v4_ge_sel(F32x4 a, F32x4 b) noexcept { return vbslq_f32(vcgeq_f32(a, b), a, b); }
[[gnu::always_inline]] inline bool v4_any_nan(F32x4 a) noexcept { return vminvq_u32(vceqq_f32(a, a)) == 0u; }
[[gnu::always_inline]] inline bool v4_any_nan2(F32x4 a, F32x4 b) noexcept {
    return vminvq_u32(vandq_u32(vceqq_f32(a, a), vceqq_f32(b, b))) == 0u;
}
[[gnu::always_inline]] inline F32x4 v4_max(F32x4 a, F32x4 b) noexcept { return vmaxq_f32(a, b); }
[[gnu::always_inline]] inline float v4_hmax(F32x4 a) noexcept { return vmaxvq_f32(a); }
[[gnu::always_inline]] inline F32x2 v2_ld_ptr(const float* p) noexcept { return vld1_f32(p); }
[[gnu::always_inline]] inline void v2_st_ptr(float* p, F32x2 v) noexcept { vst1_f32(p, v); }
[[gnu::always_inline]] inline F32x4 v4_ld_ptr(const float* p) noexcept { return vld1q_f32(p); }
[[gnu::always_inline]] inline void v4_st_ptr(float* p, F32x4 v) noexcept { vst1q_f32(p, v); }
[[gnu::always_inline]] inline F32x4 v4_s16_to_f32_exact(uint64_t a) noexcept {
    int16x4_t s16 = vreinterpret_s16_u8(vld1_u8(reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(a))));
    F32x4 xf = vcvtq_f32_s32(vmovl_s16(s16));
    return v4_fma_s(v4_mul_s(xf, kInv32767Lo), xf, kInv32767Hi);
}
[[gnu::always_inline]] inline void v2x4_ld_stereo(uint64_t a, F32x4& ch0, F32x4& ch1) noexcept {
    float32x4x2_t p = vld2q_f32(reinterpret_cast<const float*>(static_cast<uintptr_t>(a)));
    ch0 = p.val[0];
    ch1 = p.val[1];
}
[[gnu::always_inline]] inline void v2x4_st_stereo(uint64_t a, F32x4 ch0, F32x4 ch1) noexcept {
    float32x4x2_t p{{ch0, ch1}};
    vst2q_f32(reinterpret_cast<float*>(static_cast<uintptr_t>(a)), p);
}
[[gnu::always_inline]] inline void v4x4_ld_ptr(const float* p, F32x4& c0, F32x4& c1, F32x4& c2, F32x4& c3) noexcept {
    float32x4x4_t q = vld4q_f32(p);
    c0 = q.val[0];
    c1 = q.val[1];
    c2 = q.val[2];
    c3 = q.val[3];
}
[[gnu::always_inline]] inline void v4_st_4lanes_ptrs(F32x4 v, float* p0, float* p1, float* p2, float* p3) noexcept {
    vst1q_lane_f32(p0, v, 0);
    vst1q_lane_f32(p1, v, 1);
    vst1q_lane_f32(p2, v, 2);
    vst1q_lane_f32(p3, v, 3);
}

[[gnu::always_inline]] inline float f_abs(float a) noexcept {
    return std::bit_cast<float>(std::bit_cast<uint32_t>(a) & 0x7fffffffu);
}
[[gnu::always_inline]] inline float f_neg(float a) noexcept {
    return std::bit_cast<float>(std::bit_cast<uint32_t>(a) ^ 0x80000000u);
}
[[gnu::always_inline]] inline float s16_to_f32_exact(int32_t s) noexcept {
    const float xf = static_cast<float>(s);
    return f_fma(xf, kInv32767Hi, f_mul(xf, kInv32767Lo));
}
[[gnu::always_inline]] inline int16_t f32_to_s16_exact(float v) noexcept {
    if (v >= 1.0f) return static_cast<int16_t>(0x7fff);
    if (v >= 0.0f) {
        const float t = f_fma(v, 32767.0f, 0.5f);
        return static_cast<int16_t>(static_cast<int32_t>(std::trunc(static_cast<double>(t))));
    }
    if (!(v > -1.0f)) return static_cast<int16_t>(static_cast<uint16_t>(0x8000u));
    const float t = f_fma(v, 32768.0f, -0.5f);
    return static_cast<int16_t>(static_cast<int32_t>(std::trunc(static_cast<double>(t))));
}
[[gnu::always_inline]] inline uint32_t f_to_u32_trunc(float a) noexcept {
    if (std::isnan(a) || a <= 0.0f) return 0u;
    if (a >= 4294967296.0f) return 0xffffffffu;
    return static_cast<uint32_t>(a);
}
[[gnu::always_inline]] inline bool ranges_disjoint(uint64_t a, uint64_t an, uint64_t b, uint64_t bn) noexcept {
    return (a + an <= b) || (b + bn <= a);
}

struct LimiterMathFns {
    float (*log10f_fn)(float, void* user);
    float (*expf_fn)(float, void* user);
    void* user;
};

struct ReverbMathFns {
    float (*sqrtf_fn)(float, void*) noexcept;
    void* user;
};

// Kernels (bit-identical to the guest functions they replace; the bool ones return false for a case they do not take).
void biquad_mono_native(uint64_t self, uint64_t buf, uint32_t nsamples) noexcept;
void biquad_multi_native(uint64_t self, uint32_t num_ch, uint64_t buf, uint32_t nsamples) noexcept;
bool resampler_native(uint64_t st, uint64_t dst, uint32_t dst_frames, uint64_t out_dst_ptr,
                      uint64_t src, uint32_t src_frames, uint64_t out_src_ptr) noexcept;
void limiter_native(uint32_t nsamples, uint32_t sample_rate, uint64_t sc_in, uint32_t sc_ch, uint64_t audio_inout, uint32_t audio_ch,
                    uint64_t params, uint64_t state, uint64_t out_peaks_ptr, const LimiterMathFns& mf) noexcept;
bool resampler_s16_native(uint64_t st, uint64_t dst, uint32_t out_frames, uint64_t out_done_ptr,
                          uint64_t src, uint32_t in_frames, uint64_t in_done_ptr) noexcept;
void reverb_main_native(uint64_t base, uint32_t nch, uint32_t nsamples, uint64_t audio_buf, uint64_t params, uint64_t state,
                        const ReverbMathFns& mf) noexcept;

#endif

}  // namespace nxrt::games::pkp::audio_dsp_detail
