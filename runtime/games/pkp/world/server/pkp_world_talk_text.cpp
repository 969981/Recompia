// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the texts of a talk (pkp_world_talk_text.h).
#include "world/server/pkp_world_talk_text.h"

#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"

namespace nxrt::games::pkp::world::server::talk_text {
namespace {

namespace L = layout;

// Scratch for one expansion: the argument list, then the text (raw in, expanded out); the callee's stack goes below it.
constexpr uint64_t kArgsAt = 0x10, kOutAt = 0x100, kRoom = kOutAt + L::kTextBuf + 0x100;
constexpr unsigned kLane = 0;   // the server's talks run on the game's first event lane

std::string read_str(uint64_t p, size_t max) {
    std::string s;
    for (size_t i = 0; i < max && guest::ok(p + i, 1); ++i) {
        const char ch = guest::rd<char>(p + i);
        if (!ch) break;
        s.push_back(ch);
    }
    return s;
}

// The text ref's arguments as the game's expansion takes them (the conversion its own caller makes).
unsigned put_args(uint64_t base, uint64_t ref, uint64_t out) {
    const uint64_t a = guest::rd<uint64_t>(ref + proto::kMessageArgsPtr);
    uint64_t n = guest::rd<uint64_t>(ref + L::kTextRefArgsCount);
    if (!a || !n) return 0;
    if (n > proto::kMessageArgCount) n = proto::kMessageArgCount;
    unsigned k = 0;
    for (uint64_t i = 0; i < n && guest::ok(a + i * proto::kMessageArgSize, proto::kMessageArgSize); ++i) {
        const uint64_t e = a + i * proto::kMessageArgSize, d = out + k * L::kTextArgSize;
        const uint32_t t = guest::rd<uint32_t>(e);
        if (t == 0xffffffffu) continue;
        uint32_t type = 1;
        uint64_t v = 0;
        if (t == L::kTextArgTypePtr) type = 5, v = guest::rd<uint64_t>(e + L::kTextArgPtrOff);
        else if (t == 7) type = 5, v = e + 8;
        else if (t == 0) v = guest::rd<uint32_t>(e + 8);
        else if (t <= 4) v = guest::rd<uint16_t>(e + 8);
        guest::wr<uint64_t>(d, base + L::kTextArgVtable);
        guest::wr<uint64_t>(d + 8, type);
        guest::wr<uint64_t>(d + 16, v);
        ++k;
    }
    return k;
}

}  // namespace

bool resolve(::Ctx* c, uint64_t base, uint64_t ref, proto::TextPair* out, std::string* why) {
    if (!guest::ok(ref, proto::kMessageArgs)) {
        *why = "no text ref";
        return false;
    }
    const uint64_t s = guest::scratch(c, kRoom);
    const uint64_t raw = guest::call(c, base + L::kTextLookup, ref, 0, 0, 0, 0, s);
    out->raw = read_str(raw, proto::kTextMax);
    if (out->raw.empty()) {
        *why = "the game has no text for it";
        return false;
    }
    const unsigned n = put_args(base, ref, s + kArgsAt);
    // In place, as the game's own caller does it: with separate buffers the expansion writes nothing.
    // Clear the per-slot cache key so two players getting the same raw text with 0 args do not reuse the first player's expanded name.
    if (guest::ok(base + L::kTextExpandCache + kLane * L::kTextBuf, 1))
        guest::wr<uint8_t>(base + L::kTextExpandCache + kLane * L::kTextBuf, 0);
    std::memcpy(reinterpret_cast<void*>(s + kOutAt), out->raw.c_str(), out->raw.size() + 1);
    guest::call_n<8>(c, base + L::kTextExpand, {0, kLane, s + kOutAt, L::kTextBuf, s + kOutAt, s + kArgsAt, n, 0}, s);
    out->expanded = read_str(s + kOutAt, proto::kTextMax);
    return true;
}

unsigned tags_left(const std::string& text) {
    unsigned n = 0;
    for (size_t at = text.find('<'); at != std::string::npos; at = text.find('<', at + 1)) n += text.find('>', at) != std::string::npos;
    return n;
}

}  // namespace nxrt::games::pkp::world::server::talk_text
