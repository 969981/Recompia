// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: the notice posters' table and the packing of a forwarded notice (pkp_coop_posters.h). The rows are pkp_coop_posters.inc.
#include "core/pkp_coop_posters.h"

#include "core/pkp_layout.h"

namespace nxrt::games::pkp::coop::posters {

namespace {

constexpr Arg B(uint32_t at, uint8_t size, uint16_t max) { return Arg{Src::Block, at, size, max}; }
constexpr Arg R(uint32_t reg, uint8_t size, uint16_t max) { return Arg{Src::Reg, reg, size, max}; }
constexpr Arg A(uint32_t reg) { return Arg{Src::Actor, reg, 2, 0x3ff}; }

#define NO(name, entry, ret, kind, why) {name, entry, ret, kind, 0, 0, 0.0, 0, -1, -1, -1, 0, {}, why},
#define LOCAL(name, entry, ret, kind, why) {name, entry, ret, kind, 0, kLocal, 0.0, 0, -1, -1, -1, 0, {}, why},

const Row kRows[] = {
#include "core/pkp_coop_posters.inc"
};
#undef LOCAL
#undef NO

constexpr size_t kRowCount = sizeof kRows / sizeof kRows[0];
static_assert(kRowCount == 39, "the notifier 0x1353a0 has 39 call sites (RE-Q2-Q4.md Q2)");
static_assert(kRowCount < 256, "a row is one byte of an intent's a");

// The lists the forwarded rows name, by the offsets the RE read from the posters (SC +).
constexpr uint64_t list_at(uint8_t i) { return layout::kContentsLists + i * layout::kContentsListSize; }
static_assert(list_at(5) == 0x8d0e0 && list_at(7) == 0x954f0 && list_at(9) == 0x9d900 && list_at(14) == 0xb2328 &&
              list_at(15) == 0xb6530 && list_at(16) == 0xba738 && list_at(19) == 0xc6d50 && list_at(20) == 0xcaf58 &&
              list_at(26) == 0xe3b88 && list_at(27) == 0xe7d90 && list_at(30) == 0xf43a8 && list_at(31) == 0xf85b0,
              "the posters' trigger lists");

}  // namespace

size_t count() { return kRowCount; }

const Row& row(size_t i) { return kRows[i]; }

int by_ret(uint64_t ret) {
    for (size_t i = 0; i < kRowCount; ++i)
        if (kRows[i].ret == ret) return static_cast<int>(i);
    return -1;
}

int by_entry(uint64_t entry) {
    for (size_t i = 0; i < kRowCount; ++i)
        if (kRows[i].entry == entry) return static_cast<int>(i);
    return -1;
}

uint64_t list_offset(const Row& r) { return list_at(r.list); }

bool local_kind(uint32_t kind) {
    for (const Row& r : kRows)
        if (r.kind == kind && (r.flags & kLocal)) return true;
    return false;
}

void pack(int row, const uint32_t v[kMaxArgs], uint32_t* a, uint32_t* b) {
    *a = static_cast<uint32_t>(row) | (v[2] & 0xffffu) << 8;
    *b = (v[0] & 0xffffu) | (v[1] & 0xffffu) << 16;
}

bool unpack(uint32_t a, uint32_t b, int* row, uint32_t v[kMaxArgs]) {
    const uint32_t i = a & 0xff;
    if (i >= kRowCount || (a >> 24) || !(kRows[i].flags & kForward)) return false;
    v[0] = b & 0xffffu;
    v[1] = b >> 16;
    v[2] = a >> 8 & 0xffffu;
    const Row& r = kRows[i];
    for (size_t k = 0; k < kMaxArgs; ++k) {
        if (k >= r.nargs) {
            if (v[k]) return false;
            continue;
        }
        if (r.args[k].max && v[k] - 1 >= r.args[k].max) return false;   // 1..max
    }
    *row = static_cast<int>(i);
    return true;
}

Leaf leaf_of(uint32_t a, uint32_t b) {
    Leaf l;
    int i = -1;
    uint32_t v[kMaxArgs] = {};
    if (!unpack(a, b, &i, v)) return l;
    const Row& r = kRows[i];
    l.list = list_offset(r);
    l.kind = r.leaf;
    if (r.l8 >= 0) l.arg8 = v[r.l8];
    if (r.l12 >= 0) {
        l.arg12 = v[r.l12];
        l.has12 = true;
    }
    if (r.l16 >= 0) {
        l.arg16 = v[r.l16];
        l.has16 = true;
    }
    return l;
}

}  // namespace nxrt::games::pkp::coop::posters
