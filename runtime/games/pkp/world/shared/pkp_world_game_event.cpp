// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the game's own host events as bytes (pkp_world_game_event.h).
#include "world/shared/pkp_world_game_event.h"

#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::game_event {
namespace {

namespace L = layout;

static_assert(kMaxBytes <= proto::kMaxGameEventBytes);
constexpr uint64_t kStreamAt = 0x20, kPairAt = 0x60, kPartsAt = 0x78, kBytesAt = 0x80, kStack = kBytesAt + kMaxBytes;

bool usable(std::initializer_list<Call> calls) {
    for (const Call& k : calls)
        if (!k.fn || !k.list) return false;
    return calls.size() != 0;
}

void run(::Ctx* c, uint64_t base, const Call& k, uint16_t row, uint64_t pair, uint64_t parts, uint64_t sp) {
    if (k.takes_row) guest::call(c, base + k.fn, k.list, row, pair, parts, 0, sp);
    else guest::call(c, base + k.fn, k.list, pair, parts, 0, 0, sp);
}

}  // namespace

bool write(::Ctx* c, uint64_t base, std::initializer_list<Call> writers, uint16_t row, uint8_t parts, std::vector<uint8_t>* out) {
    const uint64_t sp = guest::scratch(c, kStack);
    const uint64_t stream = sp + kStreamAt, pair = sp + kPairAt, partsp = sp + kPartsAt, buf = sp + kBytesAt;
    if (!usable(writers) || !guest::ok(sp, kStack)) return false;
    std::memset(reinterpret_cast<void*>(stream), 0, L::kWriterBytes);
    guest::call(c, base + L::kWriterInit, stream, 0, 0, 0, 0, sp);
    guest::call(c, base + L::kWriterSet, stream, buf, 0, kMaxBytes, 0, sp);
    guest::wr<uint64_t>(pair, 0);
    guest::wr<uint64_t>(pair + 8, stream);
    guest::wr<uint8_t>(partsp, parts);
    for (const Call& k : writers) run(c, base, k, row, pair, partsp, sp);
    const uint64_t n = guest::call(c, base + L::kWriterUsed, stream, 0, 0, 0, 0, sp);
    guest::call(c, base + L::kWriterEnd, stream, 0, 0, 0, 0, sp);
    guest::call(c, base + L::kWriterFree, stream, 0, 0, 0, 0, sp);
    if (!n || n > kMaxBytes) return false;
    out->assign(reinterpret_cast<const uint8_t*>(buf), reinterpret_cast<const uint8_t*>(buf) + n);
    return true;
}

bool read(::Ctx* c, uint64_t base, std::initializer_list<Call> readers, uint16_t row, uint8_t parts, const std::vector<uint8_t>& bytes) {
    const uint64_t sp = guest::scratch(c, kStack);
    const uint64_t stream = sp + kStreamAt, pair = sp + kPairAt, partsp = sp + kPartsAt, buf = sp + kBytesAt;
    if (!usable(readers) || bytes.empty() || bytes.size() > kMaxBytes || !guest::ok(sp, kStack)) return false;
    std::memcpy(reinterpret_cast<void*>(buf), bytes.data(), bytes.size());
    std::memset(reinterpret_cast<void*>(stream), 0, L::kWriterBytes);
    guest::call(c, base + L::kStreamInit, stream, 0, 0, 0, 0, sp);
    guest::call(c, base + L::kStreamSet, stream, buf, 0, bytes.size(), 0, sp);
    guest::wr<uint64_t>(pair, stream);
    guest::wr<uint64_t>(pair + 8, 0);
    guest::wr<uint8_t>(partsp, parts);
    for (const Call& k : readers) run(c, base, k, row, pair, partsp, sp);
    guest::call(c, base + L::kStreamEnd, stream, 0, 0, 0, 0, sp);
    guest::call(c, base + L::kStreamFree, stream, 0, 0, 0, 0, sp);
    return true;
}

}  // namespace nxrt::games::pkp::world::game_event
