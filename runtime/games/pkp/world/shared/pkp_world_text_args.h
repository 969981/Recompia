// SPDX-License-Identifier: GPL-3.0-or-later
// Shared text-ref helpers used by both server (pkp_world_talk_text.cpp) and client (pkp_terminal_talk.cpp).
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::text_args {

// Reads a NUL-terminated guest string up to `max` bytes.
inline std::string read_str(uint64_t p, size_t max) {
    std::string s;
    for (size_t i = 0; i < max && guest::ok(p + i, 1); ++i) {
        const char ch = guest::rd<char>(p + i);
        if (!ch) break;
        s.push_back(ch);
    }
    return s;
}

// Converts a text ref's arguments into the 0x18-byte array kTextExpand expects (the conversion the game's own caller makes).
inline unsigned put(uint64_t base, uint64_t ref, uint64_t out) {
    namespace L = layout;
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

// The game keeps the last text it expanded per window slot (kTextExpandCache) and hands its result out again for the same words. This makes
// it work the next one out anew. The key becomes words no text has: with an empty key the next empty label showed the last text (#1639).
inline void forget_last(uint64_t base, unsigned slot) {
    const uint64_t key = base + layout::kTextExpandCache + slot * layout::kTextBuf;
    if (guest::ok(key, 2)) guest::wr<uint16_t>(key, 1);
}

// The tags that stand for a word ("<pname;0>"). One without ";" ("<oneline>", "<br>") is layout and stays in a finished text, and each
// language has its own of those.
inline unsigned count_tags(const std::string& text, std::string* first = nullptr) {
    unsigned n = 0;
    for (size_t at = text.find('<'); at != std::string::npos; at = text.find('<', at + 1)) {
        const size_t end = text.find('>', at);
        if (end == std::string::npos) break;
        if (text.find(';', at) > end) continue;
        if (n == 0 && first) *first = text.substr(at, std::min<size_t>(end - at + 1, 64));
        ++n;
    }
    return n;
}

}  // namespace nxrt::games::pkp::world::text_args
