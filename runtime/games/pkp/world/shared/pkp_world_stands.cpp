// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: what a creature offers at its stand (pkp_world_stands.h).
#include "world/shared/pkp_world_stands.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"

namespace nxrt::games::pkp::world::stands {
namespace {

namespace L = layout;

uint64_t trades(uint64_t base, uint64_t part) {
    const uint64_t root = guest::deref(base + L::kSaveRoot);
    const uint32_t chara = guest::rd<uint32_t>(part + L::kStandChara);
    return root && chara < L::kCharaCount ? root + L::kTrades + chara * L::kTradeSize : 0;
}

// The stand at the cell, 0 when something else or nothing is there.
uint64_t stand_at(::Ctx* c, uint64_t base, const Record& r) {
    const uint64_t objects = guest::deref(base + L::kPlacedObjects);
    const auto arg = [](int16_t v) { return static_cast<uint64_t>(static_cast<uint32_t>(int32_t{v})); };
    const uint64_t o = objects ? guest::call(c, base + L::kPlacedObjectAt, objects, arg(r.x), arg(r.y), arg(r.z)) : 0;
    return o && guest::ok(o, L::kStandCount + 1) && guest::rd<uint64_t>(o) == base + L::kStandClass ? o : 0;
}

void feed(::Ctx* c, uint64_t base, uint64_t reader, uint64_t part, uint8_t change, const uint8_t* data, size_t n) {
    const uint64_t sp = guest::scratch(c, 0x200);
    const uint64_t stream = sp + 0x20, pair = sp + 0x60, changes = sp + 0x70, buf = sp + 0x80;
    std::memset(reinterpret_cast<void*>(stream), 0, buf - stream);
    std::memcpy(reinterpret_cast<void*>(buf), data, n);
    guest::call(c, base + L::kStreamInit, stream, 0, 0, 0, 0, sp);
    guest::call(c, base + L::kStreamSet, stream, buf, 0, n, 0, sp);
    guest::wr<uint64_t>(pair, stream);
    guest::wr<uint8_t>(changes + change / 8, static_cast<uint8_t>(1u << (change % 8)));
    guest::call(c, base + reader, part, pair, changes, 0, 0, sp);
    guest::call(c, base + L::kStreamEnd, stream, 0, 0, 0, 0, sp);
    guest::call(c, base + L::kStreamFree, stream, 0, 0, 0, 0, sp);
}

}  // namespace

std::vector<uint8_t> bytes(const Record& r) {
    const uint32_t cell = (uint32_t(r.x) & 0xfff) | (uint32_t(r.y) & 0xff) << 12 | (uint32_t(r.z) & 0xfff) << 20;
    std::vector<uint8_t> b(kMarkBytes, uint8_t(r.mark));
    b.insert(b.end(), {uint8_t(r.open), uint8_t(cell), uint8_t(cell >> 8), uint8_t(cell >> 16), uint8_t(cell >> 24),
                       uint8_t(r.wares.size() / kWareBytes)});
    b.insert(b.end(), r.wares.begin(), r.wares.end());
    return b;
}

bool parse(const std::vector<uint8_t>& b, Record* r) {
    if (b.size() < kHead || b[0] > 1) return false;
    const uint8_t* const h = b.data() + kMarkBytes;
    if (h[0] > 1 || h[5] > kMaxWares || b.size() != kHead + h[5] * kWareBytes) return false;
    const uint32_t cell = h[1] | h[2] << 8 | h[3] << 16 | uint32_t{h[4]} << 24;
    r->mark = kMarkBytes && b[0];
    r->open = h[0] != 0;
    r->x = static_cast<int16_t>(cell & 0xfff);
    r->y = static_cast<int16_t>(cell >> 12 & 0xff);
    r->z = static_cast<int16_t>(cell >> 20);
    r->wares.assign(b.begin() + kHead, b.end());
    return true;
}

std::string text(const Record& r) {
    char t[64];
    std::snprintf(t, sizeof t, "%s %d,%d,%d%s:", r.open ? "stand" : "no stand, last", r.x, r.y, r.z, r.mark ? " (marked)" : "");
    std::string s = t;
    for (size_t i = 0; i + kWareBytes <= r.wares.size(); i += kWareBytes) {
        std::snprintf(t, sizeof t, " %x/%u", unsigned(r.wares[i] | r.wares[i + 1] << 8), unsigned(r.wares[i + 2]));
        s += t;
        if constexpr (kWareBytes > 3) {   // how the ware looks
            std::snprintf(t, sizeof t, "/%u", unsigned(r.wares[i + 3]));
            s += t;
        }
    }
    return s;
}

bool only_sold(const Record& was, const Record& now) {
    if (!was.same_stand(now) || was.mark != now.mark || was.wares.size() != now.wares.size()) return false;
    for (size_t i = 0; i + kWareBytes <= now.wares.size(); i += kWareBytes) {
        const bool sold = !now.wares[i] && !now.wares[i + 1];
        if (!sold && !std::equal(now.wares.begin() + i, now.wares.begin() + i + kWareBytes, was.wares.begin() + i)) return false;
    }
    return true;
}

Record read(uint64_t base, uint64_t actor) {
    Record r;
    const uint64_t part = actor + L::kStandPart;
    if (!actor || !guest::ok(part, L::kStandTell + 1)) return r;
    r.open = guest::rd<uint8_t>(part + L::kStandOpen) != 0;
    r.x = guest::rd<int16_t>(part + L::kStandCell);
    r.y = guest::rd<int16_t>(part + L::kStandCell + 2);
    r.z = guest::rd<int16_t>(part + L::kStandCell + 4);
    const uint64_t t = trades(base, part);
    if (!t || !guest::ok(t, L::kTradeSize)) return r;
    r.mark = kMarkBytes && (guest::rd<uint8_t>(t + L::kTradeMark) & 1);
    const int n = std::clamp<int>(guest::rd<int8_t>(t + L::kTradeCount), 0, int(kMaxWares));
    for (int i = 0; i < n; ++i) {
        const uint64_t w = t + L::kTradeWares + i * L::kTradeWareSize;
        for (size_t k = 0; k < kWareBytes; ++k) r.wares.push_back(guest::rd<uint8_t>(w + k));   // sent as it lies there
    }
    return r;
}

int laid_out(::Ctx* c, uint64_t base, const Record& r, uint16_t* owner) {
    const uint64_t o = stand_at(c, base, r);
    if (!o) return -1;
    *owner = guest::rd<uint16_t>(o + L::kStandOwner);
    int n = 0;
    for (int i = 0, rows = std::clamp<int>(guest::rd<int8_t>(o + L::kStandCount), 0, int(kMaxWares)); i < rows; ++i)
        n += guest::rd<int16_t>(o + L::kStandGoods + i * L::kStandGoodSize) >= 0;
    return n;
}

void apply(::Ctx* c, uint64_t base, uint64_t actor, const Record& r) {
    const std::vector<uint8_t> b = bytes(r);
    feed(c, base, L::kStandRead, actor + L::kStandPart, L::kStandChange, b.data(), b.size());
}

void apply_wares(::Ctx* c, uint64_t base, uint64_t actor, const Record& r) {
    const std::vector<uint8_t> b = bytes(r);
    feed(c, base, L::kWaresRead, actor + L::kStandPart, L::kWaresChange, b.data() + kHead - 1, b.size() - (kHead - 1));
}

void tell(::Ctx* c, uint64_t base, uint64_t actor) {
    const uint64_t part = actor + L::kStandPart;
    guest::wr<uint8_t>(part + L::kStandTell, 1);
    guest::call_nf<1, 1>(c, base + L::kStandStep, {part}, {0.f});
}

void leave(::Ctx* c, uint64_t base, uint16_t id, const Record& r) {
    const uint64_t o = stand_at(c, base, r);
    if (!o || guest::rd<uint16_t>(o + L::kStandOwner) != id) return;
    const uint64_t sp = guest::scratch(c), at = sp + 0x10;
    guest::wr<uint16_t>(at, id);
    guest::call(c, guest::rd<uint64_t>(guest::rd<uint64_t>(o) + L::kStandLeaveSlot), o, at, 0, 0, 0, sp);
}

}  // namespace nxrt::games::pkp::world::stands
