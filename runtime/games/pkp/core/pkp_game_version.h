// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: the version of the game's main this library is for, 3.0.0 (main build 24b7f279...), and the wrappers an address in main is
// written with, so a tool finds every one of them when the game changes.
//
//   M(off)        an offset in main (a function, an instruction, a global): base + M(off) is the address
//   A(addr)       an absolute address in main (0x71...; main is mapped at 0x7100000000)
#pragma once
#include <cstddef>
#include <cstdint>

namespace nxrt::games::pkp {

inline constexpr uint64_t kMainBase = 0x7100000000ull;

consteval uint64_t M(uint64_t off) { return off; }
consteval uint64_t A(uint64_t addr) { return addr; }

}  // namespace nxrt::games::pkp
