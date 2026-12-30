// SPDX-License-Identifier: GPL-3.0-or-later
// Vertex shader rewrites for Adreno (declared in nvn_spirv_patch.h): branch diamond fusion (as prep), integer division chain collapse,
// and 8/16-byte uniform reads as whole vec4 loads. Each preserves bit-exact outputs across all inputs; create_module runs
// spirv_vs_gbuf_passes() on Adreno vertex modules and commits only when division collapse or UBO load widening fires.
#include "nvn_spirv_patch.h"
#include "nvn_spirv_graph.h"

#include <algorithm>
#include <bit>
#include <map>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace nxrt::nvn::be::gpu {
namespace {

using namespace spv;
using U = uint32_t;

enum : U {
    OpDecorateId = 332, OpDecorateString = 5632, OpCopyMemorySized = 64, OpSNegate = 126, OpIMul = 132, OpUMulExtended = 151,
    OpINotEqual = 171, OpUGreaterThanEqual = 174, OpSLessThanEqual = 179, OpEmitStreamVertex = 256, OpEndStreamPrimitive = 257,
    DecBlock = 2, DecVolatile = 21, DecCoherent = 22, DecNonUniform = 5300, ModelVertex = 0,
};

template <class... A>
inline void emit(Words& dst, U op, A... a) { dst.insert(dst.end(), {head(op, 1u + U(sizeof...(A))), U(a)...}); }

inline bool is_id_op(U op, U len, U j) {
    if (!is_id(op, len, j)) return false;
    if (op == OpCopyMemorySized && j >= 4u) return false;
    return !((op == OpEmitStreamVertex || op == OpEndStreamPrimitive) && j >= 2u);
}

inline bool is_decor_for_drop(U op) { return op == OpName || op == OpDecorate || op == OpDecorateId || op == OpDecorateString; }

// Parsed vertex module header, types, constants, decorations, and uniform vec4 arrays shared across the passes.
struct VsModule {
    std::vector<Inst> ins;
    U ob = 0, bool_ty = 0, f32_ty = 0;
    size_t first_fn = 0, dec_insert = 0;
    std::vector<uint8_t> i32_ty, is_c, var_vol, nonuni, id_global;
    std::vector<U> ptr_sc, ptr_pt, c_val, val_ty, ubo_vec, ubo_el;
    std::map<U, U> uni_ptr_of;
    std::map<std::pair<U, U>, U> cmap;
    std::map<U, std::vector<size_t>> decor_of;

    bool ok(U x) const { return x > 0 && x < ob; }

    bool split_const(U a, U b, U& var, U& c) const {
        if (is_c[b]) { var = a; c = c_val[b]; return true; }
        if (is_c[a]) { var = b; c = c_val[a]; return true; }
        return false;
    }

    U get_const(U ty, U val, U& bound, Words& new_decls) {
        if (auto it = cmap.find({ty, val}); it != cmap.end()) return it->second;
        const U id = bound++;
        emit(new_decls, OpConstant, ty, id, val);
        return cmap[{ty, val}] = id;
    }

    bool parse(const Words& in) {
        if (in.size() < 5 || in[0] != Magic || !in[3] || in[3] > MaxBound || !decode(in, ins)) return false;
        ob = in[3];
        first_fn = ins.size();
        i32_ty.assign(ob, 0u); is_c.assign(ob, 0u); var_vol.assign(ob, 0u); nonuni.assign(ob, 0u); id_global.assign(ob, 0u);
        ptr_sc.assign(ob, 0u); ptr_pt.assign(ob, 0u); c_val.assign(ob, 0u); val_ty.assign(ob, 0u);
        ubo_vec.assign(ob, 0u); ubo_el.assign(ob, 0u);

        bool is_vs = false;
        std::vector<uint8_t> arr_s16(ob, 0u), st_blk(ob, 0u), st_m0o0(ob, 0u);
        std::vector<U> vec4_el(ob, 0u), arr_el(ob, 0u), st_m0(ob, 0u);
        std::vector<size_t> global_vars;

        for (size_t i = 0; i < ins.size(); ++i) {
            const U* w = &in[ins[i].at];
            const U op = ins[i].op, ln = ins[i].len;
            if (op == OpGroupDecorate) return false;
            if (op == OpEntryPoint && ln >= 4 && w[1] == ModelVertex) is_vs = true;
            else if (op == OpFunction && first_fn == ins.size()) first_fn = i;
            else if (first_fn == ins.size()) {
                if (op == OpTypeBool && ln == 2 && ok(w[1])) bool_ty = w[1];
                else if (op == OpTypeInt && ln == 4 && w[2] == 32u && ok(w[1])) i32_ty[w[1]] = 1;
                else if (op == OpTypeFloat && ln >= 3 && w[2] == 32u && ok(w[1])) f32_ty = w[1];
                else if (op == OpTypeVector && ln == 4 && w[3] == 4u && ok(w[1]) && ok(w[2])) vec4_el[w[1]] = w[2];
                else if (op == OpTypeArray && ln == 4 && ok(w[1]) && ok(w[2])) arr_el[w[1]] = w[2];
                else if (op == OpTypeStruct && ln >= 3 && ok(w[1]) && ok(w[2])) st_m0[w[1]] = w[2];
                else if (op == OpTypePointer && ln == 4 && ok(w[1]) && ok(w[3])) {
                    ptr_sc[w[1]] = w[2]; ptr_pt[w[1]] = w[3];
                    if (w[2] == StorageUniform) uni_ptr_of[w[3]] = w[1];
                } else if (op == OpDecorate || op == OpMemberDecorate || op == OpDecorateId || op == OpDecorateString) {
                    dec_insert = i + 1;
                    if (op == OpDecorate && ln >= 3 && ok(w[1])) {
                        if (w[2] == DecBlock) st_blk[w[1]] = 1;
                        else if (w[2] == DecorationArrayStride && ln >= 4 && w[3] == 16u) arr_s16[w[1]] = 1;
                        else if (w[2] == DecVolatile || w[2] == DecCoherent) var_vol[w[1]] = 1;
                        else if (w[2] == DecNonUniform) nonuni[w[1]] = 1;
                    } else if (op == OpMemberDecorate && ln >= 5 && ok(w[1]) && w[2] == 0u && w[3] == DecorationOffset && w[4] == 0u) {
                        st_m0o0[w[1]] = 1;
                    }
                    if (op != OpMemberDecorate && ln >= 3 && ok(w[1])) decor_of[w[1]].push_back(i);
                } else if (op >= 41u && op <= 52u && ln >= 3 && ok(w[2])) {
                    id_global[w[2]] = 1;
                    if (ok(w[1])) val_ty[w[2]] = w[1];
                    if (op == OpConstant && ln == 4 && ok(w[1]) && i32_ty[w[1]]) {
                        is_c[w[2]] = 1; c_val[w[2]] = w[3]; cmap[{w[1], w[3]}] = w[2];
                    }
                } else if (op == OpVariable && ln >= 4 && ok(w[1]) && ok(w[2])) {
                    id_global[w[2]] = 1; val_ty[w[2]] = w[1]; global_vars.push_back(i);
                }
            } else if (ln >= 3 && ok(w[1]) && ok(w[2]) && has_result(op)) {
                val_ty[w[2]] = w[1];
            }
        }
        if (!is_vs || first_fn == ins.size()) return false;
        if (dec_insert == 0 || dec_insert > first_fn) dec_insert = first_fn;

        // Identify Uniform blocks backed by an ArrayStride-16 array of vec4<f32|i32> at member 0 offset 0.
        for (size_t i : global_vars) {
            const U* w = &in[ins[i].at];
            if (w[3] != StorageUniform || ptr_sc[w[1]] != StorageUniform || nonuni[w[2]]) continue;
            const U st = ptr_pt[w[1]];
            if (!ok(st) || !st_blk[st] || !st_m0o0[st]) continue;
            const U at = st_m0[st];
            if (!ok(at) || !arr_s16[at]) continue;
            const U vt = arr_el[at], el = ok(vt) ? vec4_el[vt] : 0u;
            if (ok(el) && ((f32_ty && el == f32_ty) || i32_ty[el])) { ubo_vec[w[2]] = vt; ubo_el[w[2]] = el; }
        }
        return true;
    }
};

// Per-function CFG/dominators (reusing spv::Graph) plus non-aliased single-block Function variable analysis.
struct VsFunc {
    Graph g;
    std::vector<int> inst_blk, rpo_pos, sb_blk;
    std::vector<size_t> id_def, sb_inst;
    std::vector<uint8_t> fvar;
    std::vector<U> fvar_pt;
    const VsModule* m = nullptr;

    int num_blks() const { return int(g.blocks.size()); }

    bool strictly_dom_inst(size_t a, size_t b) const {
        if (a >= inst_blk.size() || b >= inst_blk.size()) return false;
        const int ba = inst_blk[a], bb = inst_blk[b];
        return ba >= 0 && bb >= 0 && g.reachable[ba] && g.reachable[bb] && (ba == bb ? a < b : g.dominates(ba, bb));
    }

    bool id_strictly_dom(U id, size_t use_i) const {
        return m->ok(id) && (m->id_global[id] || (id_def[id] < inst_blk.size() && strictly_dom_inst(id_def[id], use_i)));
    }

    bool build(const Words& in, const VsModule& mod, size_t fi, size_t fe) {
        m = &mod;
        if (!g.build(in, mod.ins, fi, fe, /*loops=*/true) || g.blocks.size() > 4096) return false;
        const size_t n = g.blocks.size();
        inst_blk.assign(mod.ins.size(), -1);
        rpo_pos.assign(n, -1);
        for (size_t idx = 0; idx < g.order.size(); ++idx) rpo_pos[g.order[idx]] = int(idx);
        id_def.assign(mod.ob, mod.ins.size());
        fvar.assign(mod.ob, 0u); fvar_pt.assign(mod.ob, 0u);
        sb_blk.assign(mod.ob, -1); sb_inst.assign(mod.ob, mod.ins.size());
        std::vector<uint8_t> sb_multi(mod.ob, 0u);

        for (size_t b = 0; b < n; ++b) {
            for (size_t i = g.blocks[b].beg; i < g.blocks[b].end; ++i) {
                inst_blk[i] = int(b);
                const U* w = &in[mod.ins[i].at];
                const U op = mod.ins[i].op, ln = mod.ins[i].len;
                if (op == OpVariable && ln == 4 && mod.ok(w[1]) && mod.ok(w[2]) && w[3] == StorageFunction &&
                    mod.ptr_sc[w[1]] == StorageFunction && mod.ok(mod.ptr_pt[w[1]]) && !mod.var_vol[w[2]]) {
                    fvar[w[2]] = 1; fvar_pt[w[2]] = mod.ptr_pt[w[1]];
                } else if (has_result(op) && ln >= 3 && mod.ok(w[2])) {
                    id_def[w[2]] = i;
                }
            }
        }
        for (size_t b = 0; b < n; ++b) {
            for (size_t i = g.blocks[b].beg; i < g.blocks[b].end; ++i) {
                const U* w = &in[mod.ins[i].at];
                const U op = mod.ins[i].op, ln = mod.ins[i].len;
                if (op == OpVariable || op == OpLabel) continue;
                if (op == OpStore && ln == 3 && mod.ok(w[1]) && fvar[w[1]] && mod.ok(w[2])) {
                    const U v = w[1];
                    if ((sb_blk[v] == -1 || sb_blk[v] == int(b)) && !sb_multi[v]) { sb_blk[v] = int(b); sb_inst[v] = i; }
                    else { sb_multi[v] = 1; sb_blk[v] = -1; }
                }
                for (U j = 1; j < ln; ++j) {
                    if (!is_id_op(op, ln, j)) continue;
                    const U id = w[j];
                    if (mod.ok(id) && fvar[id] && !((op == OpLoad && ln == 4 && j == 3u) || (op == OpStore && ln == 3 && j == 1u)))
                        fvar[id] = 0;
                }
            }
        }
        for (U id = 1; id < mod.ob; ++id)
            if (!fvar[id] || sb_multi[id] || sb_blk[id] < 0 || !g.reachable[sb_blk[id]] || g.loop_depth[sb_blk[id]] > 0) sb_blk[id] = -1;
        return true;
    }
};

template <class F>
void for_each_func(const VsModule& m, F&& fn) {
    for (size_t fi = m.first_fn; fi < m.ins.size(); ++fi) {
        if (m.ins[fi].op != OpFunction) continue;
        size_t fe = fi;
        while (fe < m.ins.size() && m.ins[fe].op != OpFunctionEnd) ++fe;
        if (fe >= m.ins.size()) break;
        fn(fi, fe);
        fi = fe;
    }
}

void emit_patched_module(const Words& in, const VsModule& m, U bound, const Words& new_decls,
                         const std::vector<Words>& new_decors, const std::vector<uint8_t>& dropped_id,
                         const std::map<size_t, std::pair<size_t, Words>>& fn_replace, Words& out) {
    out.assign(in.begin(), in.begin() + 5);
    out[3] = bound;
    out.reserve(in.size() + new_decls.size() + 256);
    for (size_t i = 0; i < m.ins.size(); ++i) {
        if (i == m.dec_insert && !new_decors.empty())
            for (const auto& dw : new_decors) out.insert(out.end(), dw.begin(), dw.end());
        if (i == m.first_fn && !new_decls.empty()) out.insert(out.end(), new_decls.begin(), new_decls.end());
        if (auto it = fn_replace.find(i); it != fn_replace.end()) {
            out.insert(out.end(), it->second.second.begin(), it->second.second.end());
            i = it->second.first;
            continue;
        }
        const U* w = &in[m.ins[i].at];
        if (is_decor_for_drop(m.ins[i].op) && m.ins[i].len >= 3u && m.ok(w[1]) && dropped_id[w[1]]) continue;
        out.insert(out.end(), w, w + m.ins[i].len);
    }
}

inline bool is_fuse_mbody_op(U op) {
    return op == OpLoad || op == OpStore || op == OpCompositeConstruct || op == OpCompositeExtract ||
           op == OpCompositeInsert || op == OpCopyObject || op == OpBitcast || op == OpSNegate ||
           op == OpIAdd || op == OpISub || op == OpIMul || op == 156u ||
           (op >= OpLogicalOr && op <= OpSLessThanEqual) || (op >= 180u && op <= 191u) ||
           op == OpShiftRightLogical || (op >= OpShiftLeftLogical && op <= OpBitFieldUExtract);
}

// Pass 1: Fuse consecutive single-arm selection diamonds guarded by the same boolean Function variable (same or opposite
// polarity), including a nested opposite-polarity tail, into one two-arm selection.
bool vs_fuse_diamonds(const Words& in, Words& out) {
    VsModule m;
    if (!m.parse(in) || !m.bool_ty) return false;
    U bound = m.ob;
    std::vector<Words> new_decors;
    std::vector<uint8_t> dropped_id(m.ob, 0u);
    std::map<size_t, std::pair<size_t, Words>> fn_replace;

    for_each_func(m, [&](size_t fi, size_t fe) {
        VsFunc fd;
        if (!fd.build(in, m, fi, fe)) return;
        const int nb = fd.num_blks();
        std::vector<uint8_t> has_phi(nb, 0u), ssa_cross(m.ob, 0u), loop_lbl(m.ob, 0u);
        std::vector<int> merge_ref(m.ob, 0);
        for (int b = 0; b < nb; ++b) {
            for (size_t ii = fd.g.blocks[b].beg; ii < fd.g.blocks[b].end; ++ii) {
                const U* w = &in[m.ins[ii].at];
                const U op = m.ins[ii].op, ln = m.ins[ii].len;
                if (op == OpPhi) has_phi[b] = 1;
                else if (op == OpSelectionMerge && ln >= 3 && m.ok(w[1])) merge_ref[w[1]] += 1;
                else if (op == OpLoopMerge && ln >= 4) {
                    if (m.ok(w[1])) { loop_lbl[w[1]] = 1; merge_ref[w[1]] += 2; }
                    if (m.ok(w[2])) { loop_lbl[w[2]] = 1; merge_ref[w[2]] += 2; }
                }
                if (op == OpLabel || op == OpVariable) continue;
                for (U j = (has_result(op) && ln >= 3) ? 3u : 1u; j < ln; ++j) {
                    if (!is_id_op(op, ln, j)) continue;
                    const U u = w[j];
                    if (m.ok(u) && fd.id_def[u] < m.ins.size() && fd.inst_blk[fd.id_def[u]] >= 0 && fd.inst_blk[fd.id_def[u]] != b)
                        ssa_cross[u] = 1;
                }
            }
        }
        struct PredBind { U pvar = 0; uint8_t pol = 0; };
        struct CondInfo { bool valid = false; U cond = 0, m_lbl = 0; int t_b = -1, m_b = -1, n_binds = 0; PredBind binds[2]; };
        auto trace_cond = [&](int b) -> CondInfo {
            CondInfo ci;
            const auto& blk = fd.g.blocks[b];
            if (blk.end - blk.beg < 3u) return ci;
            const size_t ti = blk.end - 1, mi = blk.end - 2;
            const U *wt = &in[m.ins[ti].at], *wm = &in[m.ins[mi].at];
            if (m.ins[ti].op != OpBranchConditional || m.ins[ti].len != 4u ||
                m.ins[mi].op != OpSelectionMerge || m.ins[mi].len != 3u || wm[2] != 0u) return ci;
            if (!m.ok(wt[2]) || !m.ok(wt[3]) || !m.ok(wm[1])) return ci;
            const int tb = fd.g.block_of[wt[2]], fb = fd.g.block_of[wt[3]], mb = fd.g.block_of[wm[1]];
            if (tb < 0 || fb < 0 || mb < 0 || fb != mb || tb == mb || tb == b || mb == b) return ci;
            std::map<U, size_t> pos_of;
            for (size_t ii = blk.beg; ii < mi; ++ii)
                if (has_result(m.ins[ii].op) && m.ins[ii].len >= 3u && m.ok(in[m.ins[ii].at + 2])) pos_of[in[m.ins[ii].at + 2]] = ii;
            auto not_clobbered = [&](U pv, size_t after_i) {
                for (size_t ii = after_i + 1; ii < mi; ++ii)
                    if (m.ins[ii].op == OpFunctionCall || (m.ins[ii].op == OpStore && m.ins[ii].len == 3u && in[m.ins[ii].at + 1] == pv)) return false;
                return true;
            };
            auto unwind = [&](U start_id, uint8_t start_pol, size_t max_i) -> std::tuple<U, uint8_t, size_t> {
                U c = start_id; uint8_t pol = start_pol;
                for (int hop = 0; hop < 6; ++hop) {
                    auto it = pos_of.find(c);
                    if (it == pos_of.end() || it->second >= max_i) return {0u, 0u, 0u};
                    const size_t ii = it->second;
                    const U* w = &in[m.ins[ii].at];
                    if (m.ins[ii].op == OpLogicalNot && m.ins[ii].len == 4u && m.ok(w[3])) { pol ^= 1u; c = w[3]; continue; }
                    if (m.ins[ii].op == OpCopyObject && m.ins[ii].len == 4u && m.ok(w[3])) { c = w[3]; continue; }
                    if (m.ins[ii].op == OpLoad && m.ins[ii].len == 4u && m.ok(w[3]) && fd.fvar[w[3]] && fd.fvar_pt[w[3]] == m.bool_ty)
                        return {w[3], pol, ii};
                    return {0u, 0u, 0u};
                }
                return {0u, 0u, 0u};
            };
            auto [pv1, pol1, k1] = unwind(wt[1], 1u, mi);
            if (!pv1 || !not_clobbered(pv1, k1)) return ci;
            ci.valid = true; ci.cond = wt[1]; ci.m_lbl = wm[1]; ci.t_b = tb; ci.m_b = mb;
            ci.binds[ci.n_binds++] = {pv1, pol1};
            for (size_t ii = k1; ii-- > blk.beg;) {
                const U* w = &in[m.ins[ii].at];
                if (m.ins[ii].op == OpFunctionCall) break;
                if (m.ins[ii].op == OpStore && m.ins[ii].len == 3u && w[1] == pv1 && m.ok(w[2])) {
                    auto [pv2, pol2, k2] = unwind(w[2], pol1, ii);
                    if (pv2 && pv2 != pv1 && not_clobbered(pv2, k2)) ci.binds[ci.n_binds++] = {pv2, pol2};
                    break;
                }
            }
            return ci;
        };

        std::vector<uint8_t> consumed(nb, 0u);
        auto is_simple_arm = [&](int arm_b, U m_lbl, U pvar) {
            if (arm_b < 0 || consumed[arm_b] || !fd.g.reachable[arm_b] || has_phi[arm_b]) return false;
            const auto& blk = fd.g.blocks[arm_b];
            if (loop_lbl[blk.id] || blk.preds.size() != 1u || blk.end - blk.beg < 2u) return false;
            const size_t end_i = blk.end - 1;
            if (m.ins[end_i].op != OpBranch || m.ins[end_i].len != 2u || in[m.ins[end_i].at + 1] != m_lbl) return false;
            for (size_t ii = blk.beg + 1; ii < end_i; ++ii) {
                const U* w = &in[m.ins[ii].at];
                const U op = m.ins[ii].op, ln = m.ins[ii].len;
                if (op == OpFunctionCall || op == OpPhi || op == OpLoopMerge || op == OpSelectionMerge) return false;
                if (op == OpStore && ln == 3u && w[1] == pvar) return false;
                if (has_result(op) && ln >= 3u && m.ok(w[2]) && ssa_cross[w[2]]) return false;
            }
            return true;
        };
        auto is_clean_mbody = [&](int m_b, U pvar) {
            if (m_b < 0 || consumed[m_b] || !fd.g.reachable[m_b] || has_phi[m_b]) return false;
            const auto& blk = fd.g.blocks[m_b];
            if (loop_lbl[blk.id] || merge_ref[blk.id] != 1 || blk.end - blk.beg < 3u || blk.end - blk.beg > 32u) return false;
            for (size_t ii = blk.beg + 1; ii + 2u < blk.end; ++ii) {
                const U* w = &in[m.ins[ii].at];
                const U op = m.ins[ii].op, ln = m.ins[ii].len;
                if (!is_fuse_mbody_op(op)) return false;
                if (op == OpLoad && (ln != 4u || !m.ok(w[3]) || !fd.fvar[w[3]])) return false;
                if (op == OpStore && (ln != 3u || !m.ok(w[1]) || !fd.fvar[w[1]] || w[1] == pvar)) return false;
                if (has_result(op) && ln >= 3u && m.ok(w[2]) && ssa_cross[w[2]]) return false;
            }
            return true;
        };
        auto emit_range = [&](size_t beg, size_t end, Words& dst) {
            for (size_t ii = beg; ii < end; ++ii) { const U* w = &in[m.ins[ii].at]; dst.insert(dst.end(), w, w + m.ins[ii].len); }
        };
        auto clone_range = [&](size_t beg, size_t end, Words& dst) {
            std::map<U, U> rmap;
            for (size_t ii = beg; ii < end; ++ii) {
                const U* w = &in[m.ins[ii].at];
                const U op = m.ins[ii].op, ln = m.ins[ii].len;
                Words nw(w, w + ln);
                for (U j = (has_result(op) && ln >= 3u) ? 3u : 1u; j < ln; ++j)
                    if (is_id_op(op, ln, j)) if (auto it = rmap.find(nw[j]); it != rmap.end()) nw[j] = it->second;
                if (has_result(op) && ln >= 3u) {
                    const U old_r = nw[2], new_r = bound++;
                    rmap[old_r] = new_r; nw[2] = new_r;
                    if (auto dit = m.decor_of.find(old_r); dit != m.decor_of.end())
                        for (size_t di : dit->second) {
                            Words ndw(&in[m.ins[di].at], &in[m.ins[di].at] + m.ins[di].len);
                            ndw[1] = new_r;
                            new_decors.push_back(std::move(ndw));
                        }
                }
                dst.insert(dst.end(), nw.begin(), nw.end());
            }
        };

        std::map<int, Words> replaced_blk;
        int fn_fused = 0;
        for (int b = 0; b < nb; ++b) {
            if (consumed[b] || !fd.g.reachable[b]) continue;
            const CondInfo ci = trace_cond(b);
            if (!ci.valid || ci.n_binds == 0) continue;
            const int tb = ci.t_b, mb = ci.m_b;
            if (tb <= b || mb <= tb || consumed[tb] || consumed[mb]) continue;
            const U pvar = ci.binds[0].pvar;
            const uint8_t pol = ci.binds[0].pol;
            if (!is_simple_arm(tb, ci.m_lbl, pvar) || !is_clean_mbody(mb, pvar)) continue;
            const auto& mp = fd.g.blocks[mb].preds;
            if (mp.size() != 2u || !((mp[0] == b && mp[1] == tb) || (mp[0] == tb && mp[1] == b))) continue;

            Words then_body, else_body;
            emit_range(fd.g.blocks[tb].beg + 1, fd.g.blocks[tb].end - 1, then_body);
            std::vector<int> absorbed_blks = {tb};
            std::vector<U> absorbed_drop_ids;
            int cur_m = mb, steps = 0;
            U cur_m_lbl = ci.m_lbl, else_target_lbl = 0;
            auto match_pvar = [&](const CondInfo& c2, uint8_t& pol2) {
                for (int k = 0; k < c2.n_binds; ++k) if (c2.binds[k].pvar == pvar) { pol2 = c2.binds[k].pol; return true; }
                return false;
            };
            while (steps < 24 && is_clean_mbody(cur_m, pvar)) {
                const CondInfo ci2 = trace_cond(cur_m);
                uint8_t pol2 = 0;
                if (!ci2.valid || !match_pvar(ci2, pol2)) break;
                const int t2b = ci2.t_b, m2b = ci2.m_b;
                if (t2b <= b || m2b <= t2b || consumed[t2b] || consumed[m2b] || has_phi[m2b] ||
                    loop_lbl[ci2.m_lbl] || merge_ref[ci2.m_lbl] != 1 || !is_simple_arm(t2b, ci2.m_lbl, pvar)) break;
                const auto& m2p = fd.g.blocks[m2b].preds;
                if (m2p.size() != 2u || !((m2p[0] == cur_m && m2p[1] == t2b) || (m2p[0] == t2b && m2p[1] == cur_m))) break;
                const auto &mblk = fd.g.blocks[cur_m], &t2blk = fd.g.blocks[t2b];
                clone_range(mblk.beg + 1, mblk.end - 2, then_body);
                emit_range(mblk.beg + 1, mblk.end - 2, else_body);
                emit_range(t2blk.beg + 1, t2blk.end - 1, pol2 == pol ? then_body : else_body);
                absorbed_drop_ids.push_back(mblk.id); absorbed_drop_ids.push_back(t2blk.id);
                absorbed_blks.push_back(cur_m); absorbed_blks.push_back(t2b);
                cur_m = m2b; cur_m_lbl = ci2.m_lbl; ++steps;
            }
            // Nested opposite-polarity tail: redirect the fused else arm into the multi-block region dominated by cur_m.
            if (is_clean_mbody(cur_m, pvar)) {
                const CondInfo ci2 = trace_cond(cur_m);
                uint8_t pol2 = 0;
                if (ci2.valid && match_pvar(ci2, pol2) && pol2 != pol) {
                    const int t2b = ci2.t_b, m2b = ci2.m_b;
                    bool ok_n = t2b > b && m2b > t2b && !consumed[t2b] && !consumed[m2b] && !has_phi[t2b] && !has_phi[m2b] &&
                                !loop_lbl[fd.g.blocks[t2b].id] && fd.g.blocks[t2b].preds.size() == 1u &&
                                fd.g.blocks[t2b].preds[0] == cur_m && merge_ref[ci2.m_lbl] == 1 && !loop_lbl[ci2.m_lbl] &&
                                fd.g.dominates(cur_m, m2b);
                    for (int p : fd.g.blocks[m2b].preds) if (ok_n && !fd.g.dominates(cur_m, p)) ok_n = false;
                    if (ok_n) {
                        const auto& mblk = fd.g.blocks[cur_m];
                        clone_range(mblk.beg + 1, mblk.end - 2, then_body);
                        emit_range(mblk.beg + 1, mblk.end - 2, else_body);
                        absorbed_drop_ids.push_back(mblk.id); absorbed_blks.push_back(cur_m);
                        else_target_lbl = fd.g.blocks[t2b].id; cur_m_lbl = ci2.m_lbl; ++steps;
                    }
                }
            }
            if (steps == 0) continue;
            fn_fused += steps;
            for (int ab : absorbed_blks) consumed[ab] = 1;
            for (U did : absorbed_drop_ids) if (m.ok(did)) dropped_id[did] = 1;
            Words& out_b = replaced_blk[b];
            emit_range(fd.g.blocks[b].beg, fd.g.blocks[b].end - 2, out_b);
            const U t_lbl = fd.g.blocks[tb].id;
            const bool need_else = !else_body.empty() || else_target_lbl != 0u;
            const U e_lbl = need_else ? bound++ : cur_m_lbl;
            emit(out_b, OpSelectionMerge, cur_m_lbl, 0u);
            emit(out_b, OpBranchConditional, ci.cond, t_lbl, e_lbl);
            emit(out_b, OpLabel, t_lbl);
            out_b.insert(out_b.end(), then_body.begin(), then_body.end());
            emit(out_b, OpBranch, cur_m_lbl);
            if (need_else) {
                emit(out_b, OpLabel, e_lbl);
                out_b.insert(out_b.end(), else_body.begin(), else_body.end());
                emit(out_b, OpBranch, else_target_lbl ? else_target_lbl : cur_m_lbl);
            }
        }
        if (fn_fused > 0) {
            Words body;
            size_t k = fi;
            while (k < fe && m.ins[k].op != OpLabel) { const U* w = &in[m.ins[k].at]; body.insert(body.end(), w, w + m.ins[k].len); ++k; }
            for (int b = 0; b < nb; ++b) {
                if (consumed[b]) continue;
                if (auto it = replaced_blk.find(b); it != replaced_blk.end()) body.insert(body.end(), it->second.begin(), it->second.end());
                else emit_range(fd.g.blocks[b].beg, fd.g.blocks[b].end, body);
            }
            const U* wend = &in[m.ins[fe].at];
            body.insert(body.end(), wend, wend + m.ins[fe].len);
            fn_replace[fi] = {fe, std::move(body)};
        }
    });
    if (fn_replace.empty()) return false;
    emit_patched_module(in, m, bound, {}, new_decors, dropped_id, fn_replace, out);
    return true;
}

// Pass 2: Collapse cascaded unsigned division chains by 2016 -> 504 -> 126 (-> 6) into shifts/masks of the single shared
// quotient Q = x / 126 = t1 >> 6 (2016 = 16*126, 504 = 4*126), plus exact q4 = (r3 & 127) * 10923 >> 16 for r3 in [0, 125]
// and direct comparisons on q3 = Q & 3. Bit-identical across all 2^32 uint32 inputs.
bool vs_div_chain(const Words& in, Words& out) {
    VsModule m;
    if (!m.parse(in)) return false;

    enum class TagKind : uint8_t {
        None, Umul68, Umul286, T68, Div2016, Mod2016, Div504, Mod504, Mod504Sub126, Mod504Sub252, Div126, Mod126, Div6
    };
    struct Tag { TagKind k = TagKind::None; U src = 0, t1 = 0; };
    struct R2Cmp { size_t inst_i; U res_ty, res_id, cmp_op, cmp_k; };
    struct Chain {
        U src = 0, t1 = 0, ity = 0;
        size_t q2_i = 0, r2_i = 0, q3_i = 0, r3_i = 0, q4_i = 0;
        U q2_id = 0, q2_ty = 0, r2_id = 0, r2_ty = 0, q3_id = 0, q3_ty = 0, r3_id = 0, r3_ty = 0, q4_id = 0, q4_ty = 0;
        bool has_q4 = false;
        std::vector<R2Cmp> r2_cmps;
    };
    std::vector<Chain> chains;

    for_each_func(m, [&](size_t fi, size_t fe) {
        VsFunc fd;
        if (!fd.build(in, m, fi, fe)) return;
        std::vector<U> canon(m.ob, 0u), neg_of(m.ob, 0u);
        std::vector<Tag> tag(m.ob);
        std::vector<std::pair<U, U>> umul_st(m.ob, {0u, 0u}), mul_c(m.ob, {0u, 0u}), sub_ab(m.ob, {0u, 0u}), shr1_of(m.ob, {0u, 0u});
        std::map<U, U> fv_cur_c, fv_sb_c;
        std::map<U, Tag> fv_cur_t, fv_sb_t;
        std::map<std::pair<U, U>, size_t> chain_map;
        auto gc = [&](U id) { return (m.ok(id) && canon[id]) ? canon[id] : id; };
        auto gt = [&](U id) -> Tag {
            if (!m.ok(id)) return {};
            if (tag[id].k != TagKind::None) return tag[id];
            const U c = gc(id);
            return m.ok(c) ? tag[c] : Tag{};
        };

        for (int b : fd.g.order) {
            fv_cur_c.clear(); fv_cur_t.clear();
            for (size_t i = fd.g.blocks[b].beg; i < fd.g.blocks[b].end; ++i) {
                const U* w = &in[m.ins[i].at];
                const U op = m.ins[i].op, ln = m.ins[i].len;
                if (op == OpLabel || op == OpVariable) continue;
                if (op == OpFunctionCall) { fv_cur_c.clear(); fv_cur_t.clear(); continue; }
                if (op == OpStore && ln == 3 && m.ok(w[1]) && fd.fvar[w[1]] && m.ok(w[2])) {
                    const U p = w[1], vc = gc(w[2]); const Tag vt = gt(w[2]);
                    fv_cur_c[p] = vc; fv_cur_t[p] = vt;
                    if (fd.sb_blk[p] == b && fd.sb_inst[p] == i) { fv_sb_c[p] = vc; fv_sb_t[p] = vt; }
                } else if (op == OpLoad && ln == 4 && m.ok(w[2]) && m.ok(w[3]) && fd.fvar[w[3]]) {
                    const U r = w[2], p = w[3];
                    if (auto it = fv_cur_c.find(p); it != fv_cur_c.end()) { canon[r] = it->second; tag[r] = fv_cur_t[p]; }
                    else if (fd.sb_blk[p] >= 0 && fd.sb_blk[p] != b && fd.g.dominates(fd.sb_blk[p], b))
                        if (auto it2 = fv_sb_c.find(p); it2 != fv_sb_c.end()) { canon[r] = it2->second; tag[r] = fv_sb_t[p]; }
                } else if ((op == OpBitcast || op == OpCopyObject) && ln == 4 && m.ok(w[1]) && m.ok(w[2]) && m.ok(w[3]) &&
                           m.i32_ty[w[1]] && m.ok(m.val_ty[w[3]]) && m.i32_ty[m.val_ty[w[3]]]) {
                    canon[w[2]] = gc(w[3]); tag[w[2]] = gt(w[3]);
                } else if (op == OpUMulExtended && ln == 5 && m.ok(w[2]) && m.ok(w[3]) && m.ok(w[4])) {
                    U arg = 0, mg = 0;
                    if (m.split_const(w[3], w[4], arg, mg) && (mg == 68174085u || mg == 2863311531u)) umul_st[w[2]] = {gc(arg), mg};
                } else if (op == OpCompositeExtract && ln == 5 && m.ok(w[2]) && m.ok(w[3]) && w[4] == 1u) {
                    auto [arg, mg] = umul_st[w[3]];
                    if (arg && mg == 68174085u) tag[w[2]] = {TagKind::Umul68, arg, 0u};
                    else if (arg && mg == 2863311531u) tag[w[2]] = {TagKind::Umul286, arg, 0u};
                } else if (op == OpSNegate && ln == 4 && m.ok(w[2]) && m.ok(w[3])) neg_of[w[2]] = gc(w[3]);
                else if (op == OpISub && ln == 5 && m.ok(w[2]) && m.ok(w[3]) && m.ok(w[4])) sub_ab[w[2]] = {gc(w[3]), gc(w[4])};
                else if (op == OpIMul && ln == 5 && m.ok(w[2]) && m.ok(w[3]) && m.ok(w[4])) {
                    U arg = 0, c = 0;
                    if (m.split_const(w[3], w[4], arg, c)) mul_c[w[2]] = {gc(arg), c};
                } else if (op == OpShiftRightLogical && ln == 5 && m.ok(w[1]) && m.i32_ty[w[1]] &&
                           m.ok(w[2]) && m.ok(w[3]) && m.ok(w[4]) && m.is_c[w[4]]) {
                    const U r = w[2], x = w[3], sh = m.c_val[w[4]];
                    if (sh == 1u && sub_ab[x].first) { shr1_of[r] = sub_ab[x]; continue; }
                    const Tag xt = gt(x);
                    if (sh == 10u && xt.k == TagKind::T68) tag[r] = {TagKind::Div2016, xt.src, xt.t1};
                    else if (sh == 8u && xt.k == TagKind::T68) {
                        const Tag st = gt(xt.src);
                        if (st.k == TagKind::Mod2016 && fd.id_strictly_dom(st.t1, i) && fd.id_strictly_dom(st.src, i)) {
                            tag[r] = {TagKind::Div504, st.src, st.t1};
                            if (!chain_map.count({st.src, st.t1})) {
                                chain_map[{st.src, st.t1}] = chains.size();
                                chains.push_back({st.src, st.t1, m.val_ty[st.t1], i, 0, 0, 0, 0, r, w[1]});
                            }
                        }
                    } else if (sh == 6u && xt.k == TagKind::T68) {
                        const Tag st = gt(xt.src);
                        if (st.k == TagKind::Mod504) {
                            tag[r] = {TagKind::Div126, st.src, st.t1};
                            if (auto it = chain_map.find({st.src, st.t1}); it != chain_map.end()) {
                                auto& ch = chains[it->second];
                                if (ch.r2_id && !ch.q3_id && fd.strictly_dom_inst(ch.r2_i, i)) { ch.q3_i = i; ch.q3_id = r; ch.q3_ty = w[1]; }
                            }
                        }
                    } else if (sh == 2u && xt.k == TagKind::Umul286) {
                        const Tag st = gt(xt.src);
                        if (st.k == TagKind::Mod126) {
                            tag[r] = {TagKind::Div6, st.src, st.t1};
                            if (auto it = chain_map.find({st.src, st.t1}); it != chain_map.end()) {
                                auto& ch = chains[it->second];
                                if (ch.r3_id && !ch.has_q4 && fd.strictly_dom_inst(ch.r3_i, i)) { ch.q4_i = i; ch.q4_id = r; ch.q4_ty = w[1]; ch.has_q4 = true; }
                            }
                        }
                    }
                } else if (op == OpIAdd && ln == 5 && m.ok(w[1]) && m.i32_ty[w[1]] && m.ok(w[2]) && m.ok(w[3]) && m.ok(w[4])) {
                    const U r = w[2], a = w[3], b_op = w[4];
                    if (neg_of[b_op]) sub_ab[r] = {gc(a), neg_of[b_op]};
                    else if (neg_of[a]) sub_ab[r] = {gc(b_op), neg_of[a]};
                    auto check_t68 = [&](U sh_id, U hi_id) {
                        auto [sa, sb] = shr1_of[sh_id];
                        if (!sa || !sb || sb != gc(hi_id)) return false;
                        const Tag ht = gt(hi_id);
                        if (ht.k == TagKind::Umul68 && ht.src == sa) { tag[r] = {TagKind::T68, sa, r}; return true; }
                        return false;
                    };
                    auto check_mod = [&](U m_id, U par_id) {
                        auto [qc, mc] = mul_c[m_id];
                        if (!qc) return false;
                        const U pc = gc(par_id);
                        const Tag qt = gt(qc);
                        if (mc == U(-2016) && qt.k == TagKind::Div2016 && pc == qt.src) { tag[r] = {TagKind::Mod2016, qt.src, qt.t1}; return true; }
                        if (mc == U(-504) && qt.k == TagKind::Div504) {
                            const Tag pt = gt(pc);
                            if (pt.k == TagKind::Mod2016 && pt.src == qt.src && pt.t1 == qt.t1) {
                                tag[r] = {TagKind::Mod504, qt.src, qt.t1};
                                if (auto it = chain_map.find({qt.src, qt.t1}); it != chain_map.end()) {
                                    auto& ch = chains[it->second];
                                    if (!ch.r2_id && fd.strictly_dom_inst(ch.q2_i, i)) { ch.r2_i = i; ch.r2_id = r; ch.r2_ty = w[1]; }
                                }
                                return true;
                            }
                        }
                        if (mc == U(-126) && qt.k == TagKind::Div126) {
                            const Tag pt = gt(pc);
                            if (pt.k == TagKind::Mod504 && pt.src == qt.src && pt.t1 == qt.t1) {
                                tag[r] = {TagKind::Mod126, qt.src, qt.t1};
                                if (auto it = chain_map.find({qt.src, qt.t1}); it != chain_map.end()) {
                                    auto& ch = chains[it->second];
                                    if (ch.q3_id && !ch.r3_id && fd.strictly_dom_inst(ch.q3_i, i)) { ch.r3_i = i; ch.r3_id = r; ch.r3_ty = w[1]; }
                                }
                                return true;
                            }
                        }
                        return false;
                    };
                    if (!check_t68(a, b_op) && !check_t68(b_op, a) && !check_mod(a, b_op) && !check_mod(b_op, a)) {
                        U base_id = 0, add_c = 0;
                        if (m.split_const(a, b_op, base_id, add_c)) {
                            const Tag bt = gt(base_id);
                            if (bt.k == TagKind::Mod504 && add_c == U(-126)) tag[r] = {TagKind::Mod504Sub126, bt.src, bt.t1};
                            else if (bt.k == TagKind::Mod504 && add_c == U(-252)) tag[r] = {TagKind::Mod504Sub252, bt.src, bt.t1};
                        }
                    }
                } else if ((op == OpUGreaterThanEqual || op == OpULessThan) && ln == 5 &&
                           m.ok(w[1]) && m.ok(w[2]) && m.ok(w[3]) && m.ok(w[4]) && m.is_c[w[4]]) {
                    const Tag lt = gt(w[3]);
                    const U kc = m.c_val[w[4]], eq_op = op == OpULessThan ? U(OpIEqual) : U(OpINotEqual);
                    U new_op = 0, new_k = 0;
                    if (lt.k == TagKind::Mod504 && kc == 126u) { new_op = eq_op; new_k = 0u; }
                    else if (lt.k == TagKind::Mod504 && kc == 252u) { new_op = op; new_k = 2u; }
                    else if (lt.k == TagKind::Mod504Sub126 && kc == 126u) { new_op = eq_op; new_k = 1u; }
                    else if (lt.k == TagKind::Mod504Sub252 && kc == 126u) { new_op = eq_op; new_k = 2u; }
                    if (new_op)
                        if (auto it = chain_map.find({lt.src, lt.t1}); it != chain_map.end()) {
                            auto& ch = chains[it->second];
                            if (ch.r2_id && fd.strictly_dom_inst(ch.r2_i, i)) ch.r2_cmps.push_back({i, w[1], w[2], new_op, new_k});
                        }
                }
            }
        }
    });

    std::vector<Chain> good;
    for (const auto& ch : chains) if (ch.q2_id && ch.r2_id && ch.q3_id && ch.r3_id) good.push_back(ch);
    if (good.empty()) return false;

    U bound = m.ob;
    Words new_decls;
    std::map<size_t, Words> replace_inst;
    for (const auto& ch : good) {
        const U ty = ch.ity;
        const U c1 = m.get_const(ty, 1u, bound, new_decls), c2 = m.get_const(ty, 2u, bound, new_decls);
        const U c3 = m.get_const(ty, 3u, bound, new_decls), c6 = m.get_const(ty, 6u, bound, new_decls);
        const U c7 = m.get_const(ty, 7u, bound, new_decls);
        const U Q = bound++, Q_shr2 = bound++, q3v = bound++, r3v = bound++;
        {
            Words& rw = replace_inst[ch.q2_i];
            emit(rw, OpShiftRightLogical, ty, Q, ch.t1, c6);
            emit(rw, OpShiftRightLogical, ty, Q_shr2, Q, c2);
            const U q2r = ch.q2_ty == ty ? ch.q2_id : bound++;
            emit(rw, OpBitwiseAnd, ty, q2r, Q_shr2, c3);
            if (ch.q2_ty != ty) emit(rw, OpBitcast, ch.q2_ty, ch.q2_id, q2r);
        }
        {
            Words& rw = replace_inst[ch.r2_i];
            U xv = ch.src;
            if (m.val_ty[ch.src] != ty) { xv = bound++; emit(rw, OpBitcast, ty, xv, ch.src); }
            const U Q7 = bound++, Q1 = bound++, Q126 = bound++, q37 = bound++, q31 = bound++, q3126 = bound++;
            emit(rw, OpBitwiseAnd, ty, q3v, Q, c3);
            emit(rw, OpShiftLeftLogical, ty, Q7, Q, c7); emit(rw, OpShiftLeftLogical, ty, Q1, Q, c1);
            emit(rw, OpISub, ty, Q126, Q7, Q1); emit(rw, OpISub, ty, r3v, xv, Q126);
            emit(rw, OpShiftLeftLogical, ty, q37, q3v, c7); emit(rw, OpShiftLeftLogical, ty, q31, q3v, c1);
            emit(rw, OpISub, ty, q3126, q37, q31);
            const U r2r = ch.r2_ty == ty ? ch.r2_id : bound++;
            emit(rw, OpIAdd, ty, r2r, r3v, q3126);
            if (ch.r2_ty != ty) emit(rw, OpBitcast, ch.r2_ty, ch.r2_id, r2r);
        }
        emit(replace_inst[ch.q3_i], ch.q3_ty == ty ? OpCopyObject : OpBitcast, ch.q3_ty, ch.q3_id, q3v);
        emit(replace_inst[ch.r3_i], ch.r3_ty == ty ? OpCopyObject : OpBitcast, ch.r3_ty, ch.r3_id, r3v);
        if (ch.has_q4) {
            const U c127 = m.get_const(ty, 127u, bound, new_decls), c10923 = m.get_const(ty, 10923u, bound, new_decls);
            const U c16 = m.get_const(ty, 16u, bound, new_decls), r3m = bound++, prod = bound++;
            Words& rw = replace_inst[ch.q4_i];
            emit(rw, OpBitwiseAnd, ty, r3m, r3v, c127);
            emit(rw, OpIMul, ty, prod, r3m, c10923);
            const U q4r = ch.q4_ty == ty ? ch.q4_id : bound++;
            emit(rw, OpShiftRightLogical, ty, q4r, prod, c16);
            if (ch.q4_ty != ty) emit(rw, OpBitcast, ch.q4_ty, ch.q4_id, q4r);
        }
        for (const auto& rc : ch.r2_cmps)
            emit(replace_inst[rc.inst_i], rc.cmp_op, rc.res_ty, rc.res_id, q3v, m.get_const(ty, rc.cmp_k, bound, new_decls));
    }

    out.assign(in.begin(), in.begin() + 5);
    out[3] = bound;
    out.reserve(in.size() + new_decls.size() + 128);
    for (size_t i = 0; i < m.ins.size(); ++i) {
        if (i == m.first_fn && !new_decls.empty()) out.insert(out.end(), new_decls.begin(), new_decls.end());
        if (auto it = replace_inst.find(i); it != replace_inst.end()) { out.insert(out.end(), it->second.begin(), it->second.end()); continue; }
        const U* w = &in[m.ins[i].at];
        out.insert(out.end(), w, w + m.ins[i].len);
    }
    return true;
}

// Pass 3: Coalesce dynamic-offset uniform block scalar reads into whole vec4 loads when known-bits prove 16-byte alignment
// (Plan16: 48-byte-stride 3x4 matrices, with dominating-block reuse) or 8-byte alignment (Plan8: one vec4 load + OpSelect on
// bit 3, hoisted to the lowest common dominator when every path from it executes the load without side exits).
bool vs_ubo_align8(const Words& in, Words& out) {
    VsModule m;
    if (!m.parse(in)) return false;

    std::vector<U> ac_blk(m.ob, 0u), ac_el(m.ob, 0u);
    std::vector<size_t> ac_def(m.ob, m.ins.size());
    std::vector<uint8_t> ac_bad(m.ob, 0u);
    std::map<U, std::vector<size_t>> ac_loads;
    for (int pass = 0; pass < 2; ++pass) {
        U cur_blk = 0; bool in_fn = false;
        for (size_t i = m.first_fn; i < m.ins.size(); ++i) {
            const U* w = &in[m.ins[i].at];
            const U op = m.ins[i].op, ln = m.ins[i].len;
            if (op == OpFunction) { in_fn = true; cur_blk = 0; continue; }
            if (op == OpFunctionEnd) { in_fn = false; cur_blk = 0; continue; }
            if (!in_fn || op == OpVariable) continue;
            if (op == OpLabel && ln == 2) { cur_blk = w[1]; continue; }
            if (pass == 0) {
                if ((op == OpAccessChain || op == OpInBoundsAccessChain) && ln == 7 && m.ok(w[2]) && m.ok(w[3]) && m.ubo_vec[w[3]] && cur_blk) {
                    ac_blk[w[2]] = cur_blk; ac_el[w[2]] = m.ubo_el[w[3]]; ac_def[w[2]] = i;
                    if (m.nonuni[w[2]] || m.nonuni[w[3]]) ac_bad[w[2]] = 1;
                }
            } else {
                for (U j = 1; j < ln; ++j) {
                    if (!is_id_op(op, ln, j)) continue;
                    const U id = w[j];
                    if (!m.ok(id) || !ac_blk[id] || (i == ac_def[id] && j == 2u)) continue;
                    if (op == OpLoad && ln == 4 && j == 3u && cur_blk == ac_blk[id] && w[1] == ac_el[id] &&
                        !m.nonuni[id] && m.ok(w[2]) && !m.nonuni[w[2]])
                        ac_loads[id].push_back(i);
                    else ac_bad[id] = 1;
                }
            }
        }
    }

    struct Prov { U base = 0, c = 0; };
    struct Plan16 { size_t ac_i; U ubo, ptr, i0, i2, k, base, c16; bool can_vec; int blk; };
    struct Plan8 { size_t ac_i; U ubo, ptr, i0, base, c8, off4, addr8_exist; int blk; };
    struct FnPlan { VsFunc fd; std::vector<Plan16> p16; std::vector<Plan8> p8; };
    std::vector<FnPlan> plans;
    int total_rw = 0;

    for_each_func(m, [&](size_t fi, size_t fe) {
        FnPlan fp;
        if (!fp.fd.build(in, m, fi, fe)) return;
        const auto& fd = fp.fd;
        std::vector<Known> kb(m.ob);
        for (U id = 1; id < m.ob; ++id) if (m.is_c[id]) kb[id] = {~m.c_val[id], m.c_val[id]};
        std::vector<Prov> p16_bo(m.ob), p16_wi(m.ob), p16_v4(m.ob), p8_bo(m.ob), p8_wi(m.ob), p8_v4(m.ob), p8_lane(m.ob);
        std::map<std::pair<U, U>, U> add_existing;
        struct FvState { Known kb; Prov b16, w16, v16, b8, w8, v8, l8; };
        std::map<U, FvState> cur_fv, sb_fv;

        for (int b : fd.g.order) {
            cur_fv.clear();
            for (size_t i = fd.g.blocks[b].beg; i < fd.g.blocks[b].end; ++i) {
                const U* w = &in[m.ins[i].at];
                const U op = m.ins[i].op, ln = m.ins[i].len;
                if (op == OpLabel || op == OpVariable) continue;
                if (op == OpFunctionCall) { cur_fv.clear(); continue; }
                if (op == OpStore && ln == 3 && m.ok(w[1]) && fd.fvar[w[1]] && m.ok(w[2])) {
                    const U p = w[1], v = w[2];
                    const FvState st{kb[v], p16_bo[v], p16_wi[v], p16_v4[v], p8_bo[v], p8_wi[v], p8_v4[v], p8_lane[v]};
                    cur_fv[p] = st;
                    if (fd.sb_blk[p] == b && fd.sb_inst[p] == i) sb_fv[p] = st;
                } else if (op == OpLoad && ln == 4 && m.ok(w[2]) && m.ok(w[3]) && fd.fvar[w[3]]) {
                    const U r = w[2], p = w[3];
                    const FvState* sp = nullptr;
                    if (auto it = cur_fv.find(p); it != cur_fv.end()) sp = &it->second;
                    else if (fd.sb_blk[p] >= 0 && fd.sb_blk[p] != b && fd.g.dominates(fd.sb_blk[p], b))
                        if (auto it2 = sb_fv.find(p); it2 != sb_fv.end()) sp = &it2->second;
                    if (sp) {
                        kb[r] = sp->kb; p16_bo[r] = sp->b16; p16_wi[r] = sp->w16; p16_v4[r] = sp->v16;
                        p8_bo[r] = sp->b8; p8_wi[r] = sp->w8; p8_v4[r] = sp->v8; p8_lane[r] = sp->l8;
                    }
                } else if ((op == OpBitcast || op == OpCopyObject) && ln == 4 && m.ok(w[1]) && m.i32_ty[w[1]] &&
                           m.ok(w[2]) && m.ok(w[3]) && m.ok(m.val_ty[w[3]]) && m.i32_ty[m.val_ty[w[3]]]) {
                    const U r = w[2], s = w[3];
                    kb[r] = kb[s]; p16_bo[r] = p16_bo[s]; p16_wi[r] = p16_wi[s]; p16_v4[r] = p16_v4[s];
                    p8_bo[r] = p8_bo[s]; p8_wi[r] = p8_wi[s]; p8_v4[r] = p8_v4[s]; p8_lane[r] = p8_lane[s];
                } else if (op == OpShiftLeftLogical && ln == 5 && m.ok(w[1]) && m.i32_ty[w[1]] && m.ok(w[2]) && m.ok(w[3]) && m.ok(w[4])) {
                    if (m.is_c[w[4]] && m.c_val[w[4]] < 32u) {
                        const U r = w[2], x = w[3], k = m.c_val[w[4]];
                        kb[r] = {(kb[x].zero << k) | (k ? ((1u << k) - 1u) : 0u), kb[x].one << k};
                        if ((kb[r].zero & 15u) == 15u) p16_bo[r] = {r, 0u};
                        else if ((kb[r].zero & 7u) == 7u) p8_bo[r] = {r, 0u};
                    }
                } else if (op == OpIMul && ln == 5 && m.ok(w[1]) && m.i32_ty[w[1]] && m.ok(w[2]) && m.ok(w[3]) && m.ok(w[4])) {
                    U src = 0, c = 0;
                    if (m.split_const(w[3], w[4], src, c)) {
                        const U r = w[2];
                        if (c == 0u) kb[r] = {~0u, 0u};
                        else {
                            const U tz = std::min<U>(32u, U(std::countr_zero(c)) + U(std::countr_zero(~kb[src].zero)));
                            kb[r] = {tz >= 32u ? ~0u : ((1u << tz) - 1u), 0u};
                        }
                        if ((kb[r].zero & 15u) == 15u) p16_bo[r] = {r, 0u};
                        else if ((kb[r].zero & 7u) == 7u) p8_bo[r] = {r, 0u};
                    }
                } else if (op == OpShiftRightLogical && ln == 5 && m.ok(w[1]) && m.i32_ty[w[1]] && m.ok(w[2]) && m.ok(w[3]) && m.ok(w[4])) {
                    if (m.is_c[w[4]] && m.c_val[w[4]] < 32u) {
                        const U r = w[2], x = w[3], k = m.c_val[w[4]];
                        kb[r] = {(kb[x].zero >> k) | (k ? (~0u << (32u - k)) : 0u), kb[x].one >> k};
                        if (k == 2u) {
                            if (p16_bo[x].base) p16_wi[r] = p16_bo[x];
                            else if (p16_wi[x].base) p16_v4[r] = {p16_wi[x].base, p16_wi[x].c & ~15u};
                            if (p8_bo[x].base) p8_wi[r] = p8_bo[x];
                            else if (p8_wi[x].base) p8_v4[r] = p8_wi[x];
                        } else if (k == 4u) {
                            if (p16_bo[x].base) p16_v4[r] = {p16_bo[x].base, p16_bo[x].c & ~15u};
                            if (p8_bo[x].base) p8_v4[r] = p8_bo[x];
                        }
                    }
                } else if (op == OpBitwiseAnd && ln == 5 && m.ok(w[1]) && m.i32_ty[w[1]] && m.ok(w[2]) && m.ok(w[3]) && m.ok(w[4])) {
                    const U r = w[2], a = w[3], b_op = w[4];
                    kb[r] = {kb[a].zero | kb[b_op].zero, kb[a].one & kb[b_op].one};
                    U v = 0, c = 0;
                    if (m.split_const(a, b_op, v, c) && c == 3u && p8_wi[v].base) p8_lane[r] = p8_wi[v];
                } else if (op == OpBitwiseOr && ln == 5 && m.ok(w[1]) && m.i32_ty[w[1]] && m.ok(w[2]) && m.ok(w[3]) && m.ok(w[4])) {
                    kb[w[2]] = {kb[w[3]].zero & kb[w[4]].zero, kb[w[3]].one | kb[w[4]].one};
                } else if (op == OpBitwiseXor && ln == 5 && m.ok(w[1]) && m.i32_ty[w[1]] && m.ok(w[2]) && m.ok(w[3]) && m.ok(w[4])) {
                    const U a = w[3], b_op = w[4];
                    kb[w[2]] = {(kb[a].zero & kb[b_op].zero) | (kb[a].one & kb[b_op].one), (kb[a].zero & kb[b_op].one) | (kb[a].one & kb[b_op].zero)};
                } else if (op == OpIAdd && ln == 5 && m.ok(w[1]) && m.i32_ty[w[1]] && m.ok(w[2]) && m.ok(w[3]) && m.ok(w[4])) {
                    U src = 0, c = 0;
                    if (m.split_const(w[3], w[4], src, c)) {
                        const U r = w[2];
                        kb[r] = add_constant(kb[src], c);
                        if ((c & 3u) == 0u) {
                            if (p16_bo[src].base) p16_bo[r] = {p16_bo[src].base, p16_bo[src].c + c};
                            else if ((kb[src].zero & 15u) == 15u && m.ok(m.val_ty[src]) && m.i32_ty[m.val_ty[src]]) p16_bo[r] = {src, c};
                            else if (p8_bo[src].base) {
                                p8_bo[r] = {p8_bo[src].base, p8_bo[src].c + c};
                                if ((p8_bo[r].c & 7u) == 0u && !add_existing.count({p8_bo[r].base, p8_bo[r].c})) add_existing[{p8_bo[r].base, p8_bo[r].c}] = r;
                            } else if ((kb[src].zero & 7u) == 7u && m.ok(m.val_ty[src]) && m.i32_ty[m.val_ty[src]]) {
                                p8_bo[r] = {src, c};
                                if ((c & 7u) == 0u && !add_existing.count({src, c})) add_existing[{src, c}] = r;
                            }
                        }
                    }
                } else if ((op == OpAccessChain || op == OpInBoundsAccessChain) && ln == 7) {
                    const U ty = w[1], res = w[2], ubo = w[3], i0 = w[4], i1 = w[5], i2 = w[6];
                    if (!m.ok(ubo) || !m.ubo_vec[ubo] || m.nonuni[ubo] || !m.ok(ty) ||
                        m.ptr_sc[ty] != StorageUniform || m.ptr_pt[ty] != m.ubo_el[ubo]) continue;
                    if (!m.ok(i0) || !m.is_c[i0] || m.c_val[i0] != 0u || !m.ok(i2) || m.is_c[i2] || !m.ok(m.val_ty[i2]) || !m.i32_ty[m.val_ty[i2]]) continue;
                    if ((kb[i2].zero | kb[i2].one) == ~0u && kb[i2].one <= 3u) {
                        const bool can_v = m.ok(i1) && p16_v4[i1].base && fd.id_strictly_dom(p16_v4[i1].base, i) &&
                                           m.ok(m.val_ty[p16_v4[i1].base]) && m.i32_ty[m.val_ty[p16_v4[i1].base]] && !ac_bad[res] && ac_loads.count(res);
                        fp.p16.push_back({i, ubo, res, i0, i2, kb[i2].one, can_v ? p16_v4[i1].base : 0u, can_v ? p16_v4[i1].c : 0u, can_v, b});
                        ++total_rw;
                    } else if (m.ok(i1) && p8_v4[i1].base && p8_lane[i2].base == p8_v4[i1].base && p8_lane[i2].c == p8_v4[i1].c &&
                               !ac_bad[res] && ac_loads.count(res) && fd.id_strictly_dom(p8_v4[i1].base, i) &&
                               m.ok(m.val_ty[p8_v4[i1].base]) && m.i32_ty[m.val_ty[p8_v4[i1].base]]) {
                        const U base = p8_v4[i1].base, c8 = p8_v4[i1].c & ~7u, off4 = (p8_v4[i1].c & 4u) >> 2;
                        U ex = 0;
                        if (auto it = add_existing.find({base, c8}); it != add_existing.end() && fd.id_strictly_dom(it->second, i)) ex = it->second;
                        fp.p8.push_back({i, ubo, res, i0, base, c8, off4, ex, b});
                        ++total_rw;
                    }
                }
            }
        }
        if (!fp.p16.empty() || !fp.p8.empty()) plans.push_back(std::move(fp));
    });
    if (!total_rw) return false;

    U bound = m.ob;
    Words new_decls;
    auto get_bool = [&]() -> U {
        if (!m.bool_ty) { m.bool_ty = bound++; emit(new_decls, OpTypeBool, m.bool_ty); }
        return m.bool_ty;
    };
    auto get_uni_ptr = [&](U pt) -> U {
        if (auto it = m.uni_ptr_of.find(pt); it != m.uni_ptr_of.end()) return it->second;
        const U id = bound++;
        emit(new_decls, OpTypePointer, id, StorageUniform, pt);
        return m.uni_ptr_of[pt] = id;
    };

    std::vector<uint8_t> drop_inst(m.ins.size(), 0u), drop_id(m.ob, 0u);
    std::map<size_t, U> scalar_k_id;
    std::map<size_t, Words> emit_before, replace_load;

    for (const auto& fp : plans) {
        const auto& fd = fp.fd;
        struct GK16 { int blk; U ubo, base, c16; bool operator<(const GK16& o) const { return std::tie(blk, ubo, base, c16) < std::tie(o.blk, o.ubo, o.base, o.c16); } };
        std::map<GK16, std::vector<Plan16>> g16;
        for (const auto& p : fp.p16) {
            if (p.can_vec) g16[{p.blk, p.ubo, p.base, p.c16}].push_back(p);
            else scalar_k_id[p.ac_i] = m.get_const(m.val_ty[p.i2], p.k, bound, new_decls);
        }
        std::vector<GK16> k16;
        for (const auto& kv : g16) k16.push_back(kv.first);
        std::sort(k16.begin(), k16.end(), [&](const GK16& a, const GK16& b) {
            return fd.rpo_pos[a.blk] != fd.rpo_pos[b.blk] ? fd.rpo_pos[a.blk] < fd.rpo_pos[b.blk] : a < b;
        });
        std::map<std::tuple<U, U, U>, std::vector<std::pair<int, U>>> emitted16;
        for (const auto& gk : k16) {
            const auto& ms = g16[gk];
            size_t total_lds = 0, first_ld = m.ins.size();
            U kmask = 0;
            for (const auto& p : ms) {
                kmask |= (1u << p.k);
                total_lds += ac_loads[p.ptr].size();
                for (size_t li : ac_loads[p.ptr]) first_ld = std::min(first_ld, li);
            }
            U v4val = 0;
            if (auto it = emitted16.find({gk.ubo, gk.base, gk.c16}); it != emitted16.end())
                for (auto [eb, ev] : it->second) if (eb != gk.blk && fd.g.dominates(eb, gk.blk)) { v4val = ev; break; }
            if (!v4val && (ms.size() < 2u || total_lds < 2u || (kmask & (kmask - 1u)) == 0u || first_ld >= m.ins.size())) {
                for (const auto& p : ms) scalar_k_id[p.ac_i] = m.get_const(m.val_ty[p.i2], p.k, bound, new_decls);
                continue;
            }
            if (!v4val) {
                const U bty = m.val_ty[gk.base], vty = m.ubo_vec[gk.ubo], pty = get_uni_ptr(vty), c4 = m.get_const(bty, 4u, bound, new_decls);
                Words& pre = emit_before[first_ld];
                U sh_src = gk.base;
                if (gk.c16 != 0u) { sh_src = bound++; emit(pre, OpIAdd, bty, sh_src, gk.base, m.get_const(bty, gk.c16, bound, new_decls)); }
                const U v4idx = bound++, v4ptr = bound++; v4val = bound++;
                emit(pre, OpShiftRightLogical, bty, v4idx, sh_src, c4);
                emit(pre, OpAccessChain, pty, v4ptr, gk.ubo, ms[0].i0, v4idx);
                emit(pre, OpLoad, vty, v4val, v4ptr);
                emitted16[{gk.ubo, gk.base, gk.c16}].push_back({gk.blk, v4val});
            }
            for (const auto& p : ms) {
                drop_inst[p.ac_i] = 1; drop_id[p.ptr] = 1;
                for (size_t li : ac_loads[p.ptr]) { const U* lw = &in[m.ins[li].at]; emit(replace_load[li], OpCompositeExtract, lw[1], lw[2], v4val, p.k); }
            }
        }

        std::map<std::tuple<U, U, U>, std::map<int, std::vector<Plan8>>> by_key8;
        for (const auto& p : fp.p8) by_key8[{p.ubo, p.base, p.c8}][p.blk].push_back(p);
        auto emit_vec4_sel = [&](size_t insert_pt, U ubo, U base, U c8, U i0_ty, U ex_addr, U need_mask, U out_sc[2]) {
            const U bty = m.val_ty[base], vty = m.ubo_vec[ubo], ety = m.ubo_el[ubo], pty = get_uni_ptr(vty), b_ty = get_bool();
            const U c0_b = m.get_const(bty, 0u, bound, new_decls), c4 = m.get_const(bty, 4u, bound, new_decls);
            const U c8_k = m.get_const(bty, 8u, bound, new_decls), c0_i0 = m.get_const(i0_ty, 0u, bound, new_decls);
            Words& pre = emit_before[insert_pt];
            U addr8 = base;
            if (c8 != 0u) {
                if (ex_addr && m.val_ty[ex_addr] == bty && fd.id_strictly_dom(ex_addr, insert_pt)) addr8 = ex_addr;
                else { addr8 = bound++; emit(pre, OpIAdd, bty, addr8, base, m.get_const(bty, c8, bound, new_decls)); }
            }
            const U v4idx = bound++, v4ptr = bound++, v4val = bound++, bit3 = bound++, is_hi = bound++;
            emit(pre, OpShiftRightLogical, bty, v4idx, addr8, c4);
            emit(pre, OpAccessChain, pty, v4ptr, ubo, c0_i0, v4idx);
            emit(pre, OpLoad, vty, v4val, v4ptr);
            emit(pre, OpBitwiseAnd, bty, bit3, addr8, c8_k);
            emit(pre, OpINotEqual, b_ty, is_hi, bit3, c0_b);
            for (U off4 = 0; off4 < 2u; ++off4) {
                if (!(need_mask & (1u << off4))) continue;
                const U lo = bound++, hi = bound++, sel = bound++;
                emit(pre, OpCompositeExtract, ety, lo, v4val, off4);
                emit(pre, OpCompositeExtract, ety, hi, v4val, off4 + 2u);
                emit(pre, OpSelect, ety, sel, is_hi, hi, lo);
                out_sc[off4] = sel;
            }
        };
        auto is_side_exit = [](U op) { return op == OpFunctionCall || op == OpKill || op == OpTerminateInvocation || op == OpDemoteToHelperInvocation; };
        auto rewrite_p8_loads = [&](const std::vector<Plan8>& ms, const U sc[2]) {
            for (const auto& p : ms) {
                drop_inst[p.ac_i] = 1; drop_id[p.ptr] = 1;
                for (size_t li : ac_loads[p.ptr]) { const U* lw = &in[m.ins[li].at]; emit(replace_load[li], OpCopyObject, lw[1], lw[2], sc[p.off4]); }
            }
        };
        for (const auto& [k8, blk_map] : by_key8) {
            const auto [ubo, base, c8] = k8;
            bool hoisted = false;
            if (blk_map.size() >= 2u) {
                std::vector<int> bs;
                for (const auto& [b, _] : blk_map) bs.push_back(b);
                const int H = fd.g.common_dominator(bs);
                if (H >= 0 && !blk_map.count(H) && fd.g.reachable[H] && fd.g.loop_depth[H] == 0) {
                    const int nb = fd.num_blks();
                    std::vector<uint8_t> gen(nb, 0u), side_exit(nb, 0u), bad(nb, 0u);
                    for (const auto& [b, ms] : blk_map) {
                        size_t fl = m.ins.size();
                        for (const auto& p : ms) for (size_t li : ac_loads[p.ptr]) fl = std::min(fl, li);
                        if (fl < m.ins.size()) {
                            bool se = false;
                            for (size_t ii = fd.g.blocks[b].beg; ii < fl; ++ii) if (is_side_exit(m.ins[ii].op)) { se = true; break; }
                            (se ? side_exit[b] : gen[b]) = 1;
                        }
                    }
                    for (int b = 0; b < nb; ++b)
                        if (fd.g.reachable[b] && !gen[b])
                            for (size_t ii = fd.g.blocks[b].beg; ii < fd.g.blocks[b].end; ++ii)
                                if (is_side_exit(m.ins[ii].op)) { side_exit[b] = 1; break; }
                    std::vector<int> wq;
                    for (int b = 0; b < nb; ++b)
                        if (fd.g.reachable[b] && !gen[b] && (fd.g.blocks[b].succs.empty() || fd.g.loop_depth[b] > 0 || side_exit[b])) {
                            bad[b] = 1; wq.push_back(b);
                        }
                    for (size_t qi = 0; qi < wq.size(); ++qi)
                        for (int p : fd.g.blocks[wq[qi]].preds)
                            if (fd.g.reachable[p] && !gen[p] && !bad[p]) { bad[p] = 1; wq.push_back(p); }
                    if (!bad[H] && !side_exit[H]) {
                        const auto& hblk = fd.g.blocks[H];
                        size_t insert_pt = hblk.end - 1;
                        if (hblk.end - hblk.beg >= 2u && (m.ins[hblk.end - 2].op == OpLoopMerge || m.ins[hblk.end - 2].op == OpSelectionMerge))
                            insert_pt = hblk.end - 2;
                        if (fd.id_strictly_dom(base, insert_pt)) {
                            U need_mask = 0, i0_ty = 0, ex_addr = 0, sc[2] = {0u, 0u};
                            for (const auto& [b, ms] : blk_map)
                                for (const auto& p : ms) {
                                    need_mask |= (1u << p.off4);
                                    if (!i0_ty) i0_ty = m.val_ty[p.i0];
                                    if (!ex_addr && p.addr8_exist && fd.id_strictly_dom(p.addr8_exist, insert_pt)) ex_addr = p.addr8_exist;
                                }
                            emit_vec4_sel(insert_pt, ubo, base, c8, i0_ty, ex_addr, need_mask, sc);
                            for (const auto& [b, ms] : blk_map) rewrite_p8_loads(ms, sc);
                            hoisted = true;
                        }
                    }
                }
            }
            if (!hoisted) {
                for (const auto& [b, ms] : blk_map) {
                    size_t first_ld = m.ins.size();
                    U need_mask = 0, ex_addr = 0, sc[2] = {0u, 0u};
                    for (const auto& p : ms) { need_mask |= (1u << p.off4); for (size_t li : ac_loads[p.ptr]) first_ld = std::min(first_ld, li); }
                    if (first_ld >= m.ins.size()) continue;
                    for (const auto& p : ms) if (p.addr8_exist && fd.id_strictly_dom(p.addr8_exist, first_ld)) { ex_addr = p.addr8_exist; break; }
                    emit_vec4_sel(first_ld, ubo, base, c8, m.val_ty[ms[0].i0], ex_addr, need_mask, sc);
                    rewrite_p8_loads(ms, sc);
                }
            }
        }
    }

    out.assign(in.begin(), in.begin() + 5);
    out[3] = bound;
    out.reserve(in.size() + new_decls.size() + 128);
    for (size_t i = 0; i < m.ins.size(); ++i) {
        if (i == m.first_fn && !new_decls.empty()) out.insert(out.end(), new_decls.begin(), new_decls.end());
        if (drop_inst[i]) continue;
        const U* w = &in[m.ins[i].at];
        if (is_decor_for_drop(m.ins[i].op) && m.ins[i].len >= 3 && m.ok(w[1]) && drop_id[w[1]]) continue;
        if (auto it = emit_before.find(i); it != emit_before.end()) out.insert(out.end(), it->second.begin(), it->second.end());
        if (auto it = replace_load.find(i); it != replace_load.end()) { out.insert(out.end(), it->second.begin(), it->second.end()); continue; }
        if (auto it = scalar_k_id.find(i); it != scalar_k_id.end()) { out.insert(out.end(), w, w + 6); out.push_back(it->second); continue; }
        out.insert(out.end(), w, w + m.ins[i].len);
    }
    return true;
}

}  // namespace

bool spirv_vs_gbuf_passes(const std::vector<uint32_t>& in, std::vector<uint32_t>& out) {
    if (in.size() < 5 || in[0] != Magic) return false;
    bool is_vs = false;
    for (size_t i = 5; i < in.size();) {
        const U len = in[i] >> 16, op = in[i] & 0xffffu;
        if (!len || len > in.size() - i) return false;
        if (op == OpEntryPoint && len >= 4 && in[i + 1] == ModelVertex) { is_vs = true; break; }
        if (op == OpFunction) break;
        i += len;
    }
    if (!is_vs) return false;

    Words buf[2];
    const Words* cur = &in;
    int slot = 0;
    auto run = [&](bool (*pass)(const Words&, Words&)) -> bool {
        if (!pass(*cur, buf[slot])) return false;
        cur = &buf[slot];
        slot ^= 1;
        return true;
    };
    // Fuse diamonds only as prep: commit the rewritten module only when division collapse or aligned UBO widening fires.
    run(vs_fuse_diamonds);
    const bool did_div = run(vs_div_chain);
    const bool did_ubo = run(vs_ubo_align8);
    if (!did_div && !did_ubo) return false;
    out = std::move(buf[slot ^ 1]);
    return true;
}

}  // namespace nxrt::nvn::be::gpu
