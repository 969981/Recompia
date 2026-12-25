// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the texts of a talk (pkp_world_talk_text.h).
#include "world/server/pkp_world_talk_text.h"

#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "world/shared/pkp_world_text_args.h"

namespace nxrt::games::pkp::world::server::talk_text {
namespace {

namespace L = layout;

// Scratch for one expansion: the argument list, then the text (raw in, expanded out); the callee's stack goes below it.
constexpr uint64_t kArgsAt = 0x10, kOutAt = 0x100, kRoom = kOutAt + L::kTextBuf + 0x100;
constexpr unsigned kLane = 0;   // the server's talks run on the game's first event lane

}  // namespace

bool resolve(::Ctx* c, uint64_t base, uint64_t ref, proto::TextPair* out, std::string* why) {
    if (!guest::ok(ref, proto::kMessageArgs)) {
        *why = "no text ref";
        return false;
    }
    const uint64_t s = guest::scratch(c, kRoom);
    const uint64_t raw = guest::call(c, base + L::kTextLookup, ref, 0, 0, 0, 0, s);
    out->raw = text_args::read_str(raw, proto::kTextMax);
    if (out->raw.empty()) {
        *why = "the game has no text for it";
        return false;
    }
    const unsigned n = text_args::put(base, ref, s + kArgsAt);
    // In place, as the game's own caller does it: with separate buffers the expansion writes nothing.
    // Clear the per-slot cache key so two players getting the same raw text with 0 args do not reuse the first player's expanded name.
    if (guest::ok(base + L::kTextExpandCache + kLane * L::kTextBuf, 1))
        guest::wr<uint8_t>(base + L::kTextExpandCache + kLane * L::kTextBuf, 0);
    std::memcpy(reinterpret_cast<void*>(s + kOutAt), out->raw.c_str(), out->raw.size() + 1);
    guest::call_n<8>(c, base + L::kTextExpand, {0, kLane, s + kOutAt, L::kTextBuf, s + kOutAt, s + kArgsAt, n, 0}, s);
    out->expanded = text_args::read_str(s + kOutAt, proto::kTextMax);
    return true;
}

unsigned tags_left(const std::string& text) { return text_args::count_tags(text); }

}  // namespace nxrt::games::pkp::world::server::talk_text
