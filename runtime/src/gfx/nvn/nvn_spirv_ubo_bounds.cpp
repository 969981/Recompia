// SPDX-License-Identifier: GPL-3.0-or-later
// spirv_ubo_bounds: in a vertex shader, a uniform block read at a computed row past the end of the block's array gives 0.
//
// The translator declares every constant bank as `vec4 data[4096]` (64 KiB) and the game's skinning shaders index it with bone numbers.
// Some of those rows are past the array. With robustBufferAccess off (vk_device.cpp) Metal does not check them: the read returns whatever
// memory holds, and the whole mesh can be gone for that frame, or its shadow (#1370: Tinkaton's hammer).
//
// Each scalar load `block.data[row][component]` with a row that is not a constant becomes `row < length ? load : 0`, and the row used for
// the load itself is held inside the array, so no address outside it is formed either.
#include "nvn_spirv_patch.h"

#include <cstdint>
#include <initializer_list>
#include <unordered_map>
#include <vector>

namespace nxrt::nvn::be::gpu {

bool spirv_ubo_bounds(const std::vector<uint32_t>& in, std::vector<uint32_t>& out, int* reads) {
    enum : uint32_t { OpEntryPoint = 15, OpTypeBool = 20, OpTypeInt = 21, OpTypeFloat = 22, OpTypeArray = 28, OpTypeStruct = 30, OpTypePointer = 32,
                      OpConstant = 43, OpFunction = 54, OpVariable = 59, OpLoad = 61, OpAccessChain = 65, OpInBoundsAccessChain = 66,
                      OpBitcast = 124, OpSelect = 169, OpULessThan = 176, StorageUniform = 2, ModelVertex = 0 };
    if (reads) *reads = 0;
    if (in.size() < 5) return false;
    struct Array { uint32_t elem, len_id; };
    std::unordered_map<uint32_t, Array> arrays;                 // array type -> element, length constant
    std::unordered_map<uint32_t, std::vector<uint32_t>> structs;
    std::unordered_map<uint32_t, uint32_t> pointee, var_type, konst, type_of;    // uniform pointer -> type; uniform variable -> type; constants
    uint32_t t_bool = 0, t_uint = 0, t_float = 0;
    size_t first_fn = 0;
    for (size_t i = 5; i < in.size();) {
        const uint32_t op = in[i] & 0xffff, len = in[i] >> 16;
        if (!len || i + len > in.size()) return false;
        const uint32_t* w = &in[i];
        if (op == OpEntryPoint && w[1] != ModelVertex) return false;
        if (op == OpFunction && !first_fn) first_fn = i;
        if (op == OpTypeBool) t_bool = w[1];
        else if (op == OpTypeInt && w[2] == 32 && w[3] == 0) t_uint = w[1];
        else if (op == OpTypeFloat && w[2] == 32) t_float = w[1];
        else if (op == OpTypeArray) arrays[w[1]] = {w[2], w[3]};
        else if (op == OpTypeStruct) structs[w[1]].assign(w + 2, w + len);
        else if (op == OpTypePointer && w[2] == StorageUniform) pointee[w[1]] = w[3];
        else if (op == OpConstant && len == 4) konst[w[2]] = w[3], type_of[w[2]] = w[1];
        else if (op == OpVariable && w[3] == StorageUniform && pointee.count(w[1])) var_type[w[2]] = pointee[w[1]];
        i += len;
    }
    if (!first_fn || !t_float) return false;

    // the chains to guard: variable, constant member, computed row, component; only read through plain float loads
    struct Chain { uint32_t row, len; };
    std::unordered_map<uint32_t, Chain> chains;
    for (size_t i = first_fn; i < in.size(); i += in[i] >> 16) {
        const uint32_t* w = &in[i];
        const uint32_t op = w[0] & 0xffff, len = w[0] >> 16;
        if (!len || i + len > in.size()) return false;
        if ((op != OpAccessChain && op != OpInBoundsAccessChain) || len != 7) continue;
        const auto v = var_type.find(w[3]);
        if (v == var_type.end() || !konst.count(w[4]) || konst.count(w[5])) continue;
        const auto s = structs.find(v->second);
        if (s == structs.end() || konst[w[4]] >= s->second.size()) continue;
        const auto a = arrays.find(s->second[konst[w[4]]]);
        if (a == arrays.end() || !konst.count(a->second.len_id) || !konst[a->second.len_id]) continue;
        if (!pointee.count(w[1]) || pointee[w[1]] != t_float) continue;
        chains[w[2]] = {w[5], konst[a->second.len_id]};
    }
    if (chains.empty()) return false;

    uint32_t bound = in[3];
    std::vector<uint32_t> decls;
    auto emit = [](std::vector<uint32_t>& to, uint32_t op, std::initializer_list<uint32_t> ops) {
        to.push_back((static_cast<uint32_t>(ops.size() + 1) << 16) | op);
        to.insert(to.end(), ops);
    };
    if (!t_bool) emit(decls, OpTypeBool, {t_bool = bound++});
    if (!t_uint) emit(decls, OpTypeInt, {t_uint = bound++, 32, 0});
    std::unordered_map<uint32_t, uint32_t> uints;
    auto uint_const = [&](uint32_t v) {
        uint32_t& id = uints[v];
        if (!id) emit(decls, OpConstant, {t_uint, id = bound++, v});
        return id;
    };
    const uint32_t f0 = bound++;
    emit(decls, OpConstant, {t_float, f0, 0});
    for (const auto& [id, c] : chains) uint_const(c.len);
    uint_const(0);

    std::vector<uint32_t> body;
    body.reserve(in.size() + chains.size() * 24);
    std::unordered_map<uint32_t, uint32_t> inside;              // chain -> its "row < length"
    int n = 0;
    for (size_t i = first_fn; i < in.size(); i += in[i] >> 16) {
        const uint32_t* w = &in[i];
        const uint32_t op = w[0] & 0xffff, len = w[0] >> 16;
        if ((op == OpAccessChain || op == OpInBoundsAccessChain) && len == 7 && chains.count(w[2])) {
            const Chain& c = chains[w[2]];
            const uint32_t row = bound++, ok = bound++, held = bound++;
            emit(body, OpBitcast, {t_uint, row, c.row});
            emit(body, OpULessThan, {t_bool, ok, row, uint_const(c.len)});
            emit(body, OpSelect, {t_uint, held, ok, row, uint_const(0)});
            emit(body, op, {w[1], w[2], w[3], w[4], held, w[6]});
            inside[w[2]] = ok;
            continue;
        }
        if (op == OpLoad && len >= 4 && inside.count(w[3]) && w[1] == t_float) {
            const uint32_t raw = bound++;
            const size_t at = body.size();
            body.insert(body.end(), w, w + len);
            body[at + 2] = raw;
            emit(body, OpSelect, {t_float, w[2], inside[w[3]], raw, f0});
            ++n;
            continue;
        }
        body.insert(body.end(), w, w + len);
    }
    if (!n) return false;
    out.assign(in.begin(), in.begin() + static_cast<std::ptrdiff_t>(first_fn));
    out[3] = bound;
    out.insert(out.end(), decls.begin(), decls.end());
    out.insert(out.end(), body.begin(), body.end());
    if (reads) *reads = n;
    return true;
}

}  // namespace nxrt::nvn::be::gpu
