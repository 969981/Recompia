// SPDX-License-Identifier: GPL-3.0-or-later
// The bag file of the first online co-op (pkp_world_v2_bag.h).
#include "world/shared/pkp_world_v2_bag.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <fstream>

#include "core/pkp_items.h"

namespace nxrt::games::pkp::world::v2_bag {
namespace {

constexpr char kMagic[4] = {'C', 'B', 'A', 'G'};
constexpr uint8_t kFormat = 1;
constexpr size_t kHead = sizeof kMagic + 1 + 8;   // the sequence is of no use here: there is one copy
constexpr size_t kBytes = kHead + proto::kBagSlots * items::kSlotSize;

}  // namespace

bool read(const std::filesystem::path& file, std::vector<proto::BagSlot>* out, std::string* why) {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
        *why = "there is no such file, or it cannot be opened";
        return false;
    }
    std::array<char, kBytes + 1> b{};   // one more than it may have: a longer file is no bag either
    in.read(b.data(), static_cast<std::streamsize>(b.size()));
    const auto got = static_cast<size_t>(in.gcount());
    if (got != kBytes) {
        *why = got > kBytes ? "it is too long" : "it is cut off after " + std::to_string(got) + " of " + std::to_string(kBytes) + " bytes";
        return false;
    }
    if (std::memcmp(b.data(), kMagic, sizeof kMagic) != 0 || static_cast<uint8_t>(b[sizeof kMagic]) != kFormat) {
        *why = "it is not a bag file";
        return false;
    }
    out->assign(proto::kBagSlots, proto::BagSlot{});
    for (size_t i = 0; i < proto::kBagSlots; ++i) {
        uint64_t payload = 0;
        std::memcpy(&payload, b.data() + kHead + i * items::kSlotSize + items::kSlotPayload, sizeof payload);
        payload = items::moved_of(payload);
        if (!items::id_of(payload) || !items::count_of(payload)) continue;
        (*out)[i].item = static_cast<uint32_t>(payload);
        (*out)[i].count = static_cast<uint8_t>(items::count_of(payload));
    }
    return true;
}

}  // namespace nxrt::games::pkp::world::v2_bag
