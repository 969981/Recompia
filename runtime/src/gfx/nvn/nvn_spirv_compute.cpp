// SPDX-License-Identifier: GPL-3.0-or-later
// SPIR-V rewrites of single compute programs, chosen by module hash at pipeline creation ([nvn] cs_vote, [nvn] cs_retile; nvn_pipeline.cpp). Each
// one checks the structure it relies on and returns false (no variant) when the module is not what it expects. The shader cache is
// not touched: the variant exists only as the module of a separate pipeline.
#include "nvn_spirv_patch.h"

#include <map>
#include <cstddef>

namespace nxrt::nvn::be::gpu {
namespace {
enum : uint32_t {
    OpExecutionMode = 16, OpTypeBool = 20, OpTypeInt = 21, OpConstantFalse = 42, OpConstant = 43, OpVariable = 59, OpLoad = 61,
    OpAccessChain = 65, OpInBoundsAccessChain = 66, OpDecorate = 71, OpCopyObject = 83, OpIAdd = 128, OpIMul = 132, OpBitcast = 124,
    OpControlBarrier = 224, OpMemoryBarrier = 225, OpNop = 0, OpGroupNonUniformAll = 334,
    ModeLocalSize = 17, DecBuiltIn = 11, BuiltInWorkgroupId = 26, BuiltInLocalInvocationId = 27, StorageWorkgroup = 4,
};
struct Ins { size_t at; uint32_t op, len; };
bool decode(const std::vector<uint32_t>& w, std::vector<Ins>& out) {
    if (w.size() < 5) return false;
    for (size_t i = 5; i < w.size();) {
        const uint32_t len = w[i] >> 16;
        if (!len || i + len > w.size()) return false;
        out.push_back({i, w[i] & 0xffff, len});
        i += len;
    }
    return true;
}
// Does instruction `op` have a result id at word 2 (type at word 1)? Enough for the instructions these rewrites look at.
bool has_type_and_result(uint32_t op) {
    return op == OpConstant || op == OpLoad || op == OpAccessChain || op == OpInBoundsAccessChain || op == OpBitcast || op == OpIAdd ||
           op == OpIMul || op == OpCopyObject || op == OpVariable || op == OpConstantFalse;
}
}  // namespace

bool spirv_retile(const std::vector<uint32_t>& in, uint32_t tx, uint32_t ty, std::vector<uint32_t>& out, uint32_t* fx, uint32_t* fy) {
    std::vector<Ins> ins;
    if (!tx || !ty || !decode(in, ins)) return false;
    size_t mode_at = 0;
    uint32_t sx = 0, sy = 0, wid = 0, lid = 0;
    std::map<uint32_t, uint32_t> konst;     // OpConstant id -> value (32-bit)
    std::map<uint32_t, size_t> konst_at;    // OpConstant id -> word index
    std::map<uint32_t, uint32_t> konst_type;
    for (const Ins& n : ins) {
        const uint32_t* w = &in[n.at];
        if (n.op == OpExecutionMode && n.len == 6 && w[2] == ModeLocalSize) {
            if (mode_at) return false;
            mode_at = n.at;
            sx = w[3]; sy = w[4];
            if (w[5] != 1) return false;
        } else if (n.op == OpDecorate && n.len == 4 && w[2] == DecBuiltIn) {
            if (w[3] == BuiltInWorkgroupId) wid = w[1];
            else if (w[3] == BuiltInLocalInvocationId) lid = w[1];
            else return false;      // any other built-in (invocation index, group count, subgroup ids) could see the shape
        } else if (n.op == OpVariable && n.len >= 4 && w[3] == StorageWorkgroup) return false;   // shared memory
        else if (n.op == OpControlBarrier || n.op == OpMemoryBarrier || (n.op >= 333 && n.op <= 366)) return false;   // barriers, subgroups
        else if (n.op == OpConstant && n.len == 4) { konst[w[2]] = w[3]; konst_at[w[2]] = n.at; konst_type[w[2]] = w[1]; }
    }
    if (!mode_at || !wid || !lid || sx % tx || sy % ty || (sx == tx && sy == ty)) return false;
    // uses of every id in the function bodies (instruction index). Literal operands can look like ids; such a false use only makes the
    // checks below fail closed (no variant). The built-ins' declarations (entry point, decorations, names) come before the bodies.
    std::map<uint32_t, std::vector<size_t>> users;
    bool body = false;
    for (size_t k = 0; k < ins.size(); ++k) {
        const Ins& n = ins[k];
        body = body || n.op == 54;   // OpFunction
        if (!body) continue;
        const size_t first = has_type_and_result(n.op) ? 3 : 1;
        for (size_t j = first; j < n.len; ++j) {
            // operands that are literals, not ids: OpExtInst's instruction number, extract / shuffle indices, merge masks
            if ((n.op == 12 && j == 4) || (n.op == 81 && j >= 4) || (n.op == 79 && j >= 5) || ((n.op == 246 || n.op == 247) && j >= 2)) continue;
            users[in[n.at + j]].push_back(k);
        }
    }
    auto only_user = [&](uint32_t id) -> const Ins* { const auto it = users.find(id); return it != users.end() && it->second.size() == 1 ? &ins[it->second[0]] : nullptr; };
    // component c of a built-in: access chain -> load -> (bitcast) -> one user
    auto component_value = [&](const Ins& chain, uint32_t* comp, uint32_t* val) {
        const uint32_t* w = &in[chain.at];
        if ((chain.op != OpAccessChain && chain.op != OpInBoundsAccessChain) || chain.len != 5 || !konst.count(w[4])) return false;
        *comp = konst[w[4]];
        const Ins* ld = only_user(w[2]);
        if (!ld || ld->op != OpLoad) return false;
        uint32_t v = in[ld->at + 2];
        const Ins* bc = only_user(v);
        if (bc && bc->op == OpBitcast) v = in[bc->at + 2];
        *val = v;
        return true;
    };
    // every use of the two built-ins is a component access; WorkgroupId.c * size.c + LocalInvocationId.c, nothing else
    std::map<uint32_t, size_t> mul_at;            // component -> word index of the OpIMul
    std::map<uint32_t, uint32_t> mul_result, mul_const, lid_value;
    for (uint32_t var : {wid, lid}) {
        for (size_t k : users[var]) {
            const Ins& n = ins[k];
            uint32_t c = 0, v = 0;
            if (!component_value(n, &c, &v) || c > 1) return false;
            const Ins* u = only_user(v);
            if (!u) return false;
            const uint32_t* uw = &in[u->at];
            if (var == wid) {
                if (u->op != OpIMul || u->len != 5) return false;
                const uint32_t other = uw[3] == v ? uw[4] : uw[3];
                if (!konst.count(other) || konst[other] != (c == 0 ? sx : sy) || mul_at.count(c)) return false;
                mul_at[c] = u->at;
                mul_result[c] = uw[2];
                mul_const[c] = other;
            } else {
                if (u->op != OpIAdd || u->len != 5 || lid_value.count(c)) return false;
                lid_value[c] = v;
                // the add's other operand must be the matching workgroup product
                const uint32_t other = uw[3] == v ? uw[4] : uw[3];
                mul_result[10 + c] = other;
            }
        }
    }
    for (uint32_t c = 0; c < 2; ++c)
        if (!mul_at.count(c) || !lid_value.count(c) || mul_result[c] != mul_result[10 + c] || !only_user(mul_result[c])) return false;
    // the multiplier constants may be used elsewhere (a logical stride): new constants for the new sizes
    out = in;
    uint32_t bound = out[3];
    const uint32_t cx = bound++, cy = bound++;
    out[3] = bound;
    out[mode_at + 3] = tx;
    out[mode_at + 4] = ty;
    out[mul_at[0] + (in[mul_at[0] + 3] == mul_const[0] ? 3 : 4)] = cx;
    out[mul_at[1] + (in[mul_at[1] + 3] == mul_const[1] ? 3 : 4)] = cy;
    const size_t after = konst_at[mul_const[0]] + 4;   // the new constants right after the old one (types and constants section)
    const uint32_t type = konst_type[mul_const[0]];
    out.insert(out.begin() + static_cast<std::ptrdiff_t>(after), {(4u << 16) | OpConstant, type, cx, tx, (4u << 16) | OpConstant, type, cy, ty});
    *fx = sx / tx;
    *fy = sy / ty;
    return true;
}

bool spirv_vote_all_false(const std::vector<uint32_t>& in, std::vector<uint32_t>& out) {
    std::vector<Ins> ins;
    if (!decode(in, ins)) return false;
    size_t vote = 0;
    uint32_t bool_type = 0, false_id = 0;
    for (const Ins& n : ins) {
        const uint32_t* w = &in[n.at];
        if (n.op == OpGroupNonUniformAll && n.len == 5) {
            if (vote) return false;                    // exactly one vote
            vote = n.at;
        } else if (n.op == OpTypeBool && n.len == 2) bool_type = w[1];
        else if (n.op == OpConstantFalse && n.len == 3) false_id = w[2];
    }
    if (!vote || !bool_type || in[vote + 1] != bool_type) return false;
    out = in;
    // OpGroupNonUniformAll %bool %scope %pred (5 words) -> OpCopyObject %bool %false (4 words) + OpNop
    size_t bool_at = 0;
    for (const Ins& n : ins) if (n.op == OpTypeBool && n.len == 2) bool_at = n.at;
    const bool add_false = !false_id;
    if (add_false) false_id = out[3]++;
    out[vote] = (4u << 16) | OpCopyObject;
    out[vote + 3] = false_id;
    out[vote + 4] = (1u << 16) | OpNop;
    if (add_false)   // new: right after the bool type
        out.insert(out.begin() + static_cast<std::ptrdiff_t>(bool_at + 2), {(3u << 16) | OpConstantFalse, bool_type, false_id});
    return true;
}

// Wraps relaxed 32-bit Uniform/StorageBuffer OpAtomicIAdd whose result is unused (or stored only to a write-only Function variable)
// and followed by an OpBranch to a phi-free block in `if (val != 0)`. Bit-exact because adding 0 leaves memory unchanged and
// the return value is never read.
bool spirv_atomic_nonzero_guard(const std::vector<uint32_t>& in, std::vector<uint32_t>& out) {
    std::vector<Ins> ins;
    if (!decode(in, ins) || in[0] != 0x07230203u) return false;
    constexpr uint32_t kOpLine = 8, kOpTypePointer = 32, kOpConstantNull = 46, kOpFunction = 54, kOpFunctionParameter = 55, kOpStore = 62,
                       kOpPtrAccessChain = 67, kOpINotEqual = 171, kOpAtomicIAdd = 234, kOpPhi = 245, kOpSelectionMerge = 247,
                       kOpLabel = 248, kOpBranch = 249, kOpBranchConditional = 250, kOpNoLine = 317;
    constexpr uint32_t kStorageUniform = 2, kStorageFunction = 7, kStorageBuffer = 12;

    uint32_t bool_ty = 0;
    size_t first_fn = ins.size();
    std::map<uint32_t, uint32_t> int_width;     // type_id -> bit width
    std::map<uint32_t, uint32_t> ptr_sc;        // ptr_type_id -> storage class
    std::map<uint32_t, uint32_t> const_val;     // const_id -> 32-bit value
    std::map<uint32_t, uint32_t> zero_of_ty;    // int_type_id -> zero constant id
    std::map<uint32_t, uint32_t> id_type;       // value/ptr id -> result type id
    std::map<uint32_t, bool> fn_var;            // Function-class OpVariable id -> true
    std::map<uint32_t, bool> fn_var_used;       // Function-class OpVariable read or escaped
    std::map<uint32_t, bool> label_has_phi;     // label id -> block begins with OpPhi
    std::map<uint32_t, std::vector<size_t>> id_uses;

    for (size_t k = 0; k < ins.size(); ++k) {
        const Ins& n = ins[k];
        const uint32_t* w = &in[n.at];
        if (n.op == kOpFunction) {
            if (first_fn == ins.size()) first_fn = k;
            continue;
        }
        if (first_fn == ins.size()) {
            if (n.op == OpTypeBool && n.len == 2) bool_ty = w[1];
            else if (n.op == OpTypeInt && n.len == 4) int_width[w[1]] = w[2];
            else if (n.op == kOpTypePointer && n.len == 4) ptr_sc[w[1]] = w[2];
            else if (n.op == OpConstant && n.len == 4) {
                const_val[w[2]] = w[3];
                if (w[3] == 0 && !zero_of_ty.count(w[1])) zero_of_ty[w[1]] = w[2];
            } else if (n.op == kOpConstantNull && n.len == 3) {
                const_val[w[2]] = 0;
                if (!zero_of_ty.count(w[1])) zero_of_ty[w[1]] = w[2];
            } else if (n.op == OpVariable && n.len >= 4) {
                id_type[w[2]] = w[1];
            }
            continue;
        }
        if (n.op == kOpLabel && n.len == 2) {
            const uint32_t lbl = w[1];
            for (size_t m = k + 1; m < ins.size(); ++m) {
                if (ins[m].op == kOpPhi) { label_has_phi[lbl] = true; break; }
                if (ins[m].op != kOpLine && ins[m].op != kOpNoLine) break;
            }
            continue;
        }
        if (n.op == OpVariable && n.len >= 4) {
            id_type[w[2]] = w[1];
            if (w[3] == kStorageFunction) fn_var[w[2]] = true;
            continue;
        }
        if (n.op == kOpFunctionParameter && n.len == 3) {
            id_type[w[2]] = w[1];
            continue;
        }
        if (n.op == OpAccessChain || n.op == OpInBoundsAccessChain || n.op == kOpPtrAccessChain || n.op == OpCopyObject ||
            n.op == OpBitcast || n.op == OpLoad || n.op == kOpPhi || n.op == kOpAtomicIAdd) {
            if (n.len >= 3) id_type[w[2]] = w[1];
        }
        if (n.op == kOpStore && n.len >= 3) {
            id_uses[w[2]].push_back(k);
            // Storing into a Function variable does not mark it as read/escaped; storing to anything else counts as a use of w[1].
            if (!fn_var.count(w[1])) id_uses[w[1]].push_back(k);
            continue;
        }
        const bool typed_res = has_type_and_result(n.op) || n.op == kOpPtrAccessChain || n.op == kOpAtomicIAdd || n.op == kOpPhi;
        const size_t first = typed_res ? 3 : 1;
        for (size_t j = first; j < n.len; ++j) {
            if ((n.op == 12 && j == 4) || (n.op == 81 && j >= 4) || (n.op == 82 && j >= 5) || (n.op == 79 && j >= 5) ||
                ((n.op == 246 || n.op == 247) && j >= 2) || (n.op == OpLoad && j >= 4) || (n.op == 63 && j >= 3))
                continue;
            const uint32_t id = w[j];
            id_uses[id].push_back(k);
            if (fn_var.count(id)) fn_var_used[id] = true;
        }
    }
    if (first_fn == ins.size()) return false;

    struct Site {
        size_t atomic_idx;
        size_t branch_idx;
        uint32_t res_ty;
        uint32_t val_id;
        uint32_t target_lbl;
        bool has_store;
    };
    std::vector<Site> sites;
    for (size_t k = first_fn; k < ins.size(); ++k) {
        const Ins& n = ins[k];
        if (n.op != kOpAtomicIAdd || n.len != 7) continue;
        const uint32_t* w = &in[n.at];
        const uint32_t res_ty = w[1], res_id = w[2], ptr_id = w[3], sem_id = w[5], val_id = w[6];
        auto sem = const_val.find(sem_id);
        if (sem == const_val.end() || (sem->second & 0x1Eu) != 0u) continue;   // relaxed only: do not elide Acquire/Release/AcqRel/SeqCst
        auto wi = int_width.find(res_ty);
        if (wi == int_width.end() || wi->second != 32) continue;
        auto pt = id_type.find(ptr_id);
        if (pt == id_type.end()) continue;
        auto sc = ptr_sc.find(pt->second);
        if (sc == ptr_sc.end() || (sc->second != kStorageUniform && sc->second != kStorageBuffer)) continue;
        if (auto cv = const_val.find(val_id); cv != const_val.end() && cv->second != 0) continue;

        const auto uit = id_uses.find(res_id);
        const size_t nuses = uit == id_uses.end() ? 0 : uit->second.size();
        size_t br_idx = 0;
        bool has_store = false;
        if (nuses == 0) {
            if (k + 1 >= ins.size() || ins[k + 1].op != kOpBranch || ins[k + 1].len != 2) continue;
            br_idx = k + 1;
        } else if (nuses == 1 && uit->second[0] == k + 1 && k + 2 < ins.size() && ins[k + 1].op == kOpStore && ins[k + 1].len >= 3 &&
                   ins[k + 2].op == kOpBranch && ins[k + 2].len == 2) {
            const uint32_t* sw = &in[ins[k + 1].at];
            if (sw[2] != res_id || !fn_var.count(sw[1]) || fn_var_used[sw[1]]) continue;
            br_idx = k + 2;
            has_store = true;
        } else {
            continue;
        }
        const uint32_t target = in[ins[br_idx].at + 1];
        if (label_has_phi[target]) continue;
        sites.push_back({k, br_idx, res_ty, val_id, target, has_store});
    }
    if (sites.empty()) return false;

    uint32_t bound = in[3];
    std::vector<uint32_t> new_decls;
    if (!bool_ty) {
        bool_ty = bound++;
        new_decls.insert(new_decls.end(), {(2u << 16) | OpTypeBool, bool_ty});
    }
    for (const Site& s : sites) {
        if (!zero_of_ty.count(s.res_ty)) {
            const uint32_t zid = bound++;
            zero_of_ty[s.res_ty] = zid;
            new_decls.insert(new_decls.end(), {(4u << 16) | OpConstant, s.res_ty, zid, 0u});
        }
    }

    std::map<size_t, size_t> site_at;
    for (size_t i = 0; i < sites.size(); ++i) site_at[sites[i].atomic_idx] = i;

    out.clear();
    out.reserve(in.size() + new_decls.size() + sites.size() * 24);
    out.insert(out.end(), in.begin(), in.begin() + 5);
    for (size_t k = 0; k < ins.size(); ++k) {
        if (k == first_fn && !new_decls.empty()) out.insert(out.end(), new_decls.begin(), new_decls.end());
        auto sit = site_at.find(k);
        if (sit != site_at.end()) {
            const Site& s = sites[sit->second];
            const uint32_t nz = bound++, atomic_lbl = bound++, merge_lbl = bound++;
            const uint32_t zero_id = zero_of_ty[s.res_ty];
            out.insert(out.end(), {(5u << 16) | kOpINotEqual, bool_ty, nz, s.val_id, zero_id});
            out.insert(out.end(), {(3u << 16) | kOpSelectionMerge, merge_lbl, 0u});
            out.insert(out.end(), {(4u << 16) | kOpBranchConditional, nz, atomic_lbl, merge_lbl});
            out.insert(out.end(), {(2u << 16) | kOpLabel, atomic_lbl});
            const Ins& ai = ins[s.atomic_idx];
            out.insert(out.end(), in.begin() + static_cast<std::ptrdiff_t>(ai.at), in.begin() + static_cast<std::ptrdiff_t>(ai.at + ai.len));
            if (s.has_store) {
                const Ins& si = ins[s.atomic_idx + 1];
                out.insert(out.end(), in.begin() + static_cast<std::ptrdiff_t>(si.at), in.begin() + static_cast<std::ptrdiff_t>(si.at + si.len));
            }
            out.insert(out.end(), {(2u << 16) | kOpBranch, merge_lbl});
            out.insert(out.end(), {(2u << 16) | kOpLabel, merge_lbl});
            out.insert(out.end(), {(2u << 16) | kOpBranch, s.target_lbl});
            k = s.branch_idx;
            continue;
        }
        const Ins& n = ins[k];
        out.insert(out.end(), in.begin() + static_cast<std::ptrdiff_t>(n.at), in.begin() + static_cast<std::ptrdiff_t>(n.at + n.len));
    }
    out[3] = bound;
    return true;
}

}  // namespace nxrt::nvn::be::gpu
