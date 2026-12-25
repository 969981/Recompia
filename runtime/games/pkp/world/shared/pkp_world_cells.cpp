// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the world's cells (pkp_world_cells.h).
#include "world/shared/pkp_world_cells.h"

#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::cells {
namespace {

thread_local int g_receive_gate_depth = 0;
uint64_t g_receive_gate_dirty_warns = 0;

bool word_addr(uint64_t w, uint32_t word, uint64_t* a) {
    *a = addr(w, static_cast<int>(word & 0xfff), static_cast<int>((word >> 12) & 0xff), static_cast<int>(word >> 20));
    return *a != 0;
}

}  // namespace

// D0 cuts kNetTick, which is otherwise the sole native writer of this byte. Needs kSessionVisitor set and kSessionHost clear.
ReceiveGate::ReceiveGate(uint64_t base) {
    if constexpr (layout::kSendGateFlag == 0) return;
    if (!base) return;
    const uint64_t gm = guest::deref(base + layout::kGameState);
    if (!gm || !guest::ok(gm + layout::kStateSession, 1)) return;
    const uint8_t session = guest::rd<uint8_t>(gm + layout::kStateSession);
    if ((session & layout::kSessionVisitor) == 0 || (session & layout::kSessionHost) != 0) return;
    const uint64_t nm = guest::deref(base + layout::kNetManager);
    if (!nm || !guest::ok(nm + layout::kSendGateFlag, 1)) return;
    addr_ = nm + layout::kSendGateFlag;
    prev_ = guest::rd<uint8_t>(addr_);
    if (g_receive_gate_depth++ == 0 && prev_ != 0) {
        ++g_receive_gate_dirty_warns;
        if (g_receive_gate_dirty_warns <= 5 || g_receive_gate_dirty_warns % 100 == 0) {
            NXLOG_W(proto::kTag, "cells: receive gate byte was already %u on outermost entry (count=%llu)",
                    prev_, static_cast<unsigned long long>(g_receive_gate_dirty_warns));
        }
    }
    guest::wr<uint8_t>(addr_, 1);
}

ReceiveGate::~ReceiveGate() {
    if (!addr_) return;
    guest::wr<uint8_t>(addr_, prev_);
    --g_receive_gate_depth;
}

uint64_t world(uint64_t base) {
    const uint64_t w = base ? guest::deref(base + layout::kWorld) : 0;
    return guest::ok(w, layout::kWorldChunkMap + 8) ? w : 0;
}

uint64_t addr(uint64_t w, int x, int y, int z) {
    if (!w || x < 0 || x > kMaxXZ || z < 0 || z > kMaxXZ || y < 0 || y > kMaxY) return 0;
    const uint64_t map = guest::rd<uint64_t>(w + layout::kWorldChunkMap), cells = guest::rd<uint64_t>(w + layout::kWorldCells);
    if (!guest::ok(map, 0x2000) || !cells) return 0;
    const uint16_t chunk = guest::rd<uint16_t>(map + static_cast<uint64_t>((x >> 5) + (z >> 5) * 64) * 2);
    if (chunk >= layout::kChunkSlots) return 0;
    const uint64_t a = cells + chunk * layout::kChunkBytes + static_cast<uint64_t>((x & 31) | ((z & 31) << 5) | (y << 10)) * 3;
    return guest::ok(a, 3) ? a : 0;
}

int chunk_slot(uint64_t w, int x, int z) {
    if (!w || x < 0 || x > kMaxXZ || z < 0 || z > kMaxXZ) return -1;
    const uint64_t map = guest::rd<uint64_t>(w + layout::kWorldChunkMap);
    if (!guest::ok(map, 0x2000)) return -1;
    const uint16_t chunk = guest::rd<uint16_t>(map + static_cast<uint64_t>((x >> 5) + (z >> 5) * 64) * 2);
    return chunk < layout::kChunkSlots ? chunk : -1;
}

bool read(uint64_t w, int x, int y, int z, uint16_t* cell, uint8_t* b2) {
    const uint64_t a = addr(w, x, y, z);
    if (!a) return false;
    *cell = guest::rd<uint16_t>(a);
    *b2 = guest::rd<uint8_t>(a + 2);
    return true;
}

bool serialize(::Ctx* c, uint64_t base, uint32_t word, uint8_t flags, std::vector<uint8_t>* out) {
    const uint64_t w = world(base);
    uint64_t a;
    if (!word_addr(w, word, &a)) return false;
    const uint64_t sp = guest::scratch(c, 0x400);
    const uint64_t stream = sp + 0x10, holder = sp + 0x80, wordp = sp + 0x90, flagsp = sp + 0x94, buf = sp + 0x100;
    std::memset(reinterpret_cast<void*>(stream), 0, layout::kWriterBytes);
    std::memset(reinterpret_cast<void*>(buf), 0, kMaxBytes);
    guest::call(c, base + layout::kWriterInit, stream, 0, 0, 0, 0, sp);
    guest::call(c, base + layout::kWriterSet, stream, buf, 0, kMaxBytes, 0, sp);
    guest::wr<uint64_t>(holder, 0);
    guest::wr<uint64_t>(holder + 8, stream);
    guest::wr<uint32_t>(wordp, word);
    guest::wr<uint8_t>(flagsp, flags);
    guest::call(c, base + layout::kCellSerialize, w, holder, wordp, flagsp, 0, sp);
    const uint64_t n = guest::call(c, base + layout::kWriterUsed, stream, 0, 0, 0, 0, sp);
    if (n > kMaxBytes) return false;
    out->assign(reinterpret_cast<const uint8_t*>(buf), reinterpret_cast<const uint8_t*>(buf) + n);
    return true;
}

bool apply(::Ctx* c, uint64_t base, uint32_t word, uint8_t flags, const std::vector<uint8_t>& bytes, uint16_t* after,
           uint8_t* deferred) {
    if (deferred) *deferred = 0;
    const uint64_t w = world(base);
    uint64_t a;
    if (!word_addr(w, word, &a) || bytes.size() > kMaxBytes) return false;
    const uint64_t sp = guest::scratch(c, 0x400);
    const uint64_t stream = sp + 0x10, holder = sp + 0x80, cellp = sp + 0x90, flagsp = sp + 0x94, out = sp + 0x98, rec = sp + 0xa0;
    std::memset(reinterpret_cast<void*>(stream), 0, 0x200);
    if (!bytes.empty()) std::memcpy(reinterpret_cast<void*>(rec), bytes.data(), bytes.size());
    guest::wr<uint32_t>(cellp, word);
    guest::wr<uint8_t>(flagsp, flags);
    guest::wr<uint8_t>(out, 0);
    guest::call(c, base + layout::kStreamInit, stream, 0, 0, 0, 0, sp);
    guest::call(c, base + layout::kStreamSet, stream, rec, 0, bytes.size(), 0, sp);
    guest::wr<uint64_t>(holder, stream);
    guest::wr<uint64_t>(holder + 8, 0);
    {
        const ReceiveGate receive_gate(base);
        guest::call(c, base + layout::kCellApply, w, holder, cellp, flagsp, out, sp);
    }
    guest::call(c, base + layout::kStreamEnd, stream, 0, 0, 0, 0, sp);
    guest::call(c, base + layout::kStreamFree, stream, 0, 0, 0, 0, sp);
    if (deferred) *deferred = guest::rd<uint8_t>(out);
    *after = guest::rd<uint16_t>(a);
    return true;
}

namespace {

constexpr size_t kMaxObject = 0xff;   // one row's object state on the wire, with its type
constexpr uint8_t kObjectFlags = (1u << layout::kCellMarkOwner) | (1u << layout::kCellMarkObject) | (1u << layout::kCellMarkObjectExtra);

uint64_t object_at(::Ctx* c, uint64_t base, uint32_t word, uint64_t sp, uint16_t* type) {
    if (!layout::kObjectAt) return 0;
    const uint64_t cell = sp + 0x20;
    guest::wr<uint16_t>(cell, static_cast<uint16_t>(word & 0xfff));
    guest::wr<uint16_t>(cell + 2, static_cast<uint16_t>((word >> 12) & 0xff));
    guest::wr<uint16_t>(cell + 4, static_cast<uint16_t>(word >> 20));
    const uint64_t obj = guest::call(c, base + layout::kObjectAt, cell, 0, 0, 0, 0, sp);
    if (!guest::ok(obj, 8)) return 0;
    const uint64_t vt = guest::rd<uint64_t>(obj);
    if (!guest::ok(vt, layout::kObjectVtRead2 + 8)) return 0;
    *type = static_cast<uint16_t>(guest::call(c, guest::rd<uint64_t>(vt + layout::kObjectVtType), obj, 0, 0, 0, 0, sp));
    return obj;
}

}  // namespace

std::vector<uint8_t> object_state(::Ctx* c, uint64_t base, uint32_t word) {
    const uint64_t sp = guest::scratch(c, 0x800);
    if (!guest::ok(sp, 0x800)) return {};
    uint16_t type = 0;
    const uint64_t obj = object_at(c, base, word, sp, &type);
    if (!obj) return {};
    const uint64_t stream = sp + 0x40, pair = sp + 0x90, flags = sp + 0xa0, buf = sp + 0x100;
    constexpr size_t kRoom = 0x442;   // what the game itself allows one message
    std::memset(reinterpret_cast<void*>(stream), 0, layout::kWriterBytes);
    guest::call(c, base + layout::kWriterInit, stream, 0, 0, 0, 0, sp);
    guest::call(c, base + layout::kWriterSet, stream, buf, 0, kRoom, 0, sp);
    guest::wr<uint64_t>(pair, 0);
    guest::wr<uint64_t>(pair + 8, stream);
    guest::wr<uint8_t>(flags, kObjectFlags);
    const uint64_t vt = guest::rd<uint64_t>(obj);
    for (uint64_t fn : {layout::kObjectVtWrite, layout::kObjectVtWrite2})
        guest::call(c, guest::rd<uint64_t>(vt + fn), obj, pair, flags, 0, 0, sp);
    const uint64_t n = guest::call(c, base + layout::kWriterUsed, stream, 0, 0, 0, 0, sp);
    std::vector<uint8_t> out;
    if (n && n + 2 <= kMaxObject) {
        out.push_back(static_cast<uint8_t>(type));
        out.push_back(static_cast<uint8_t>(type >> 8));
        out.insert(out.end(), reinterpret_cast<const uint8_t*>(buf), reinterpret_cast<const uint8_t*>(buf) + n);
    } else if (n) {
        NXLOG_W(proto::kTag, "cells: the state of object type 0x%x takes %llu bytes, more than a row holds: not sent", type, static_cast<unsigned long long>(n));
    }
    guest::call(c, base + layout::kWriterEnd, stream, 0, 0, 0, 0, sp);
    guest::call(c, base + layout::kWriterFree, stream, 0, 0, 0, 0, sp);
    return out;
}

bool apply_object(::Ctx* c, uint64_t base, uint32_t word, const std::vector<uint8_t>& state) {
    const uint64_t sp = guest::scratch(c, 0x800);
    if (state.size() < 3 || state.size() > kMaxObject || !guest::ok(sp, 0x800)) return false;
    uint16_t type = 0;
    const uint64_t obj = object_at(c, base, word, sp, &type);
    if (!obj || type != (state[0] | (state[1] << 8))) return false;
    const uint64_t stream = sp + 0x40, pair = sp + 0x90, flags = sp + 0xa0, buf = sp + 0x100;
    std::memcpy(reinterpret_cast<void*>(buf), state.data() + 2, state.size() - 2);
    std::memset(reinterpret_cast<void*>(stream), 0, layout::kWriterBytes);
    guest::call(c, base + layout::kStreamInit, stream, 0, 0, 0, 0, sp);
    guest::call(c, base + layout::kStreamSet, stream, buf, 0, state.size() - 2, 0, sp);
    guest::wr<uint64_t>(pair, stream);
    guest::wr<uint64_t>(pair + 8, 0);
    guest::wr<uint8_t>(flags, kObjectFlags);
    {
        const ReceiveGate receive_gate(base);
        const uint64_t vt = guest::rd<uint64_t>(obj);
        for (uint64_t fn : {layout::kObjectVtRead, layout::kObjectVtRead2})
            guest::call(c, guest::rd<uint64_t>(vt + fn), obj, pair, flags, 0, 0, sp);
    }
    guest::call(c, base + layout::kStreamEnd, stream, 0, 0, 0, 0, sp);
    guest::call(c, base + layout::kStreamFree, stream, 0, 0, 0, 0, sp);
    return true;
}

void loaded_columns(uint64_t w, std::vector<uint16_t>* out) {
    out->clear();
    const uint64_t map = w ? guest::rd<uint64_t>(w + layout::kWorldChunkMap) : 0;
    const uint64_t cells_base = w ? guest::rd<uint64_t>(w + layout::kWorldCells) : 0;
    if (!guest::ok(map, 0x2000) || !cells_base) return;
    for (uint16_t i = 0; i < layout::kChunkColumns; ++i) {
        const uint16_t ch = guest::rd<uint16_t>(map + i * 2ull);
        if (ch < layout::kChunkSlots && guest::ok(cells_base + uint64_t{ch} * layout::kChunkBytes, layout::kChunkBytes)) out->push_back(i);
    }
}

}  // namespace nxrt::games::pkp::world::cells
