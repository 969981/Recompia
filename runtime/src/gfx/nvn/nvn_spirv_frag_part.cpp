// SPDX-License-Identifier: GPL-3.0-or-later
// spirv_own_pixel (contract in nvn_spirv_patch.h): screen-size pictures read at the pixel being drawn.
//
// The lighting reads the picture with the local lights, and a decal the depth, at
//     texture(t, vec2((x * 0.5 + 0.5) * s, (y * -0.5 + 0.5) * s))      x, y: the pixel in clip space
// with ONE number s, the scene part's share of the target's height, for both sides. With a part of another shape than the target the light of a
// lamp then shows beside the lamp. Both pictures are as large as the target, so this place is the pixel itself: texelFetch(t, gl_FragCoord).
#include "nvn_spirv_frag_module.h"
#include "nvn_spirv_patch.h"

#include <bit>

namespace nxrt::nvn::be::gpu {
using namespace spv;
using namespace shadow;

bool spirv_own_pixel(const std::vector<uint32_t>& in, std::vector<uint32_t>& out) {
    constexpr uint32_t Half = 0x3f000000u, MinusHalf = 0xbf000000u, Input = 1, BuiltIn = 11, FragCoord = 15, Lod = 2, OpConvertFToS = 110;
    bool half = false, minus = false;   // cheap: every module made comes by here
    for (size_t i = 5; i < in.size();) {
        const uint32_t op = in[i] & 0xffffu, len = in[i] >> 16;
        if (!len || len > in.size() - i) return false;
        if (op == OpConstant && len == 4) half |= in[i + 3] == Half, minus |= in[i + 3] == MinusHalf;
        i += len;
    }
    if (!half || !minus) return false;
    Module m(in);
    if (!m.parse(false) || !m.vec4_type || !m.float_type) return false;

    // The value's own definition, past a local variable stored once.
    const auto value = [&](uint32_t x) {
        for (int n = 0; n < 4 && m.op(x) == OpLoad; ++n) {
            const Local* const l = m.local(m.def(x)[3]);
            if (!l || l->stores.size() != 1) break;
            x = m.words(l->stores[0].inst)[2];
        }
        return x;
    };
    // Which uniform number it is: block and constant indices, the vector's component last (loaded alone or with its vector). Empty: none.
    const auto uniform = [&](uint32_t x) {
        Words at;
        x = value(x);
        uint32_t part = ~0u;
        if (m.op(x) == OpCompositeExtract && m.insts[m.id(x).inst].len == 5) part = m.def(x)[4], x = value(m.def(x)[3]);
        if (m.op(x) != OpLoad || m.op(m.def(x)[3]) != OpAccessChain) return at;
        const uint32_t* const a = m.def(m.def(x)[3]);
        if (!m.is_uniform_block(a[3])) return at;
        at.push_back(a[3]);
        for (uint32_t k = 4; k < m.insts[m.id(m.def(x)[3]).inst].len; ++k) {
            if (!m.is_int(a[k])) return Words{};
            at.push_back(m.def(a[k])[3]);
        }
        if (part != ~0u) at.push_back(part);
        return at;
    };
    // (something * slope + 0.5) * s: s, else empty.
    const auto scale = [&](uint32_t x, uint32_t slope) {
        x = value(x);
        if (m.op(x) != OpFMul) return Words{};
        for (const uint32_t k : {3u, 4u}) {
            const uint32_t f = value(m.def(x)[k]);
            const size_t i = m.id(f).inst;
            if (!m.is_glsl(i, GlslFma, 3) || !m.is_float(m.words(i)[6], slope) || !m.is_float(m.words(i)[7], Half)) continue;
            return uniform(m.def(x)[7 - k]);
        }
        return Words{};
    };

    std::vector<size_t> reads;
    for (const auto& range : m.graph.blocks)
        for (size_t i = range.beg + 1; i < range.end; ++i) {
            const uint32_t op = m.insts[i].op;
            if (op != OpImageSampleImplicitLod && op != OpImageSampleExplicitLod) continue;
            const uint32_t* const w = m.words(i);
            const uint32_t uv = value(w[4]);
            if (m.op(uv) != OpCompositeConstruct || m.insts[m.id(uv).inst].len != 5 || w[1] != m.vec4_type || m.op(w[3]) != OpLoad) continue;
            const Words sx = scale(m.def(uv)[3], Half), sy = scale(m.def(uv)[4], MinusHalf);
            if (sx.empty() || sx != sy) continue;
            reads.push_back(i);
        }
    // Two pictures read so are the half-size copies of the scene and its depth: not the pixel itself.
    if (reads.size() != 1) return false;

    uint32_t frag_coord = 0, int2 = 0;
    for (size_t i = 0; i < m.first_function; ++i) {
        const uint32_t* const w = m.words(i);
        if (m.insts[i].op == OpDecorate && m.insts[i].len == 4 && w[2] == BuiltIn && w[3] == FragCoord && m.pointee(w[1], Input) == m.vec4_type) frag_coord = w[1];
        if (m.insts[i].op == OpTypeVector && m.int_type && w[2] == m.int_type && w[3] == 2) int2 = w[1];
    }
    const uint32_t* const w = m.words(reads[0]);
    const uint32_t* const type = m.def(m.def(w[3])[1]);
    if (!frag_coord || m.op(m.def(w[3])[1]) != OpTypeSampledImage) return false;

    Edit edit(m);
    Code types{edit, {}}, c{edit, {}};
    uint32_t int_type = m.int_type;
    if (!int_type) types.raw(OpTypeInt, {int_type = edit.new_id(), 32, 1});
    if (!int2) types.raw(OpTypeVector, {int2 = edit.new_id(), int_type, 2});
    uint32_t zero = 0;
    if (m.int_type) zero = edit.constant(int_type, 0);
    else types.raw(OpConstant, {int_type, zero = edit.new_id(), 0});
    if (!types.words.empty()) edit.before[m.first_function] = types.words;
    const uint32_t at = c.load(m.vec4_type, frag_coord);
    const auto pixel = [&](uint32_t k) { return c.add(OpConvertFToS, int_type, {c.add(OpCompositeExtract, m.float_type, {at, k})}); };
    const uint32_t x = pixel(0), y = pixel(1);
    const uint32_t place = c.add(OpCompositeConstruct, int2, {x, y}), image = c.add(OpImage, type[2], {w[3]});
    c.raw(OpImageFetch, {m.vec4_type, w[2], image, place, Lod, zero});   // the read's own id: its users stay as they are
    edit.before[reads[0]] = c.words;
    edit.gone[reads[0]] = 1;
    out = edit.finish();
    return true;
}

}  // namespace nxrt::nvn::be::gpu
