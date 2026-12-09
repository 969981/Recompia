// SPDX-License-Identifier: GPL-3.0-or-later
// World server protocol: the message kinds and the frame header (pkp_world_proto.h).
#include "world/proto/pkp_world_proto.h"

#include <iterator>

namespace nxrt::games::pkp::world::proto {
namespace {

using nxrt::world_link::Channel;

// In id order (checked below). A kind's version moves when its body changes; live turns on in the phase that handles it.
constexpr KindInfo kKinds[] = {
    {Kind::Snapshot, "Snapshot", Channel::Reliable, 1, true},
    {Kind::FieldDelta, "FieldDelta", Channel::Reliable, 2, true},
    {Kind::CellDelta, "CellDelta", Channel::Reliable, 2, true},
    {Kind::EntitySpawn, "EntitySpawn", Channel::Reliable, 1, true},
    {Kind::EntityDespawn, "EntityDespawn", Channel::Reliable, 1, true},
    {Kind::EntityState, "EntityState", Channel::Unreliable, 1, true},
    {Kind::Intent, "Intent", Channel::Reliable, 5, true},
    {Kind::Present, "Present", Channel::Reliable, 1, true},
    {Kind::Answer, "Answer", Channel::Reliable, 1, true},
    {Kind::Digest, "Digest", Channel::Reliable, 1, false},
    {Kind::PlayerRecord, "PlayerRecord", Channel::Reliable, 2, true},
    {Kind::Position, "Position", Channel::Unreliable, 2, true},
    {Kind::WorldTime, "WorldTime", Channel::Reliable, 1, true},
    {Kind::Place, "Place", Channel::Reliable, 1, true},
    {Kind::Refusal, "Refusal", Channel::Reliable, 1, true},
    {Kind::PlayerData, "PlayerData", Channel::Reliable, 1, true},
    {Kind::Travel, "Travel", Channel::Reliable, 2, true},
};
static_assert(std::size(kKinds) == kKindLast - kKindFirst + 1, "one row per kind id");

constexpr bool in_id_order() {
    for (size_t i = 0; i < std::size(kKinds); ++i)
        if (static_cast<size_t>(kKinds[i].kind) != kKindFirst + i) return false;
    return true;
}
static_assert(in_id_order(), "kKinds in id order");

}  // namespace

const KindInfo* kind_info(uint8_t id) {
    if (id < kKindFirst || id > kKindLast) return nullptr;
    return &kKinds[id - kKindFirst];
}

std::vector<uint8_t> frame(Kind k, const uint8_t* body, size_t n) {
    std::vector<uint8_t> m;
    m.reserve(kFrameHead + n);
    m.push_back(static_cast<uint8_t>(k));
    m.push_back(kind_info(static_cast<uint8_t>(k))->version);
    if (n) m.insert(m.end(), body, body + n);
    return m;
}

bool parse(const std::vector<uint8_t>& msg, Channel ch, const KindInfo** kind, const uint8_t** body, size_t* n, std::string* why) {
    if (msg.size() < kFrameHead) {
        *why = "message of " + std::to_string(msg.size()) + " bytes, shorter than its head";
        return false;
    }
    const KindInfo* k = kind_info(msg[0]);
    if (!k) {
        *why = "unknown kind " + std::to_string(msg[0]);
        return false;
    }
    if (msg[1] != k->version) {
        *why = std::string(k->name) + " of schema version " + std::to_string(msg[1]) + " (this build: " + std::to_string(k->version) + ")";
        return false;
    }
    if (k->channel != ch) {
        *why = std::string(k->name) + " on the " + (ch == Channel::Reliable ? "reliable" : "unreliable") + " channel";
        return false;
    }
    *kind = k;
    *body = msg.data() + kFrameHead;
    *n = msg.size() - kFrameHead;
    return true;
}

}  // namespace nxrt::games::pkp::world::proto
