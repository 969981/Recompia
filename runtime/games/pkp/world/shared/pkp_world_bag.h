// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the one bag and the money as the game keeps them for this process's own player (save root + kSaveCommon +
// kBagOffline, layout::kBagWholeSlots slots of items::kSlotSize; money save root + kSaveMoney). The server swaps a player's own bag in
// around that player's intent (the game's bag code, item bar and pickups all work on this one bag: offline, the selectors take it); a
// client writes the server's record of its bag here. Only the payload (item word bits 0..30, count) is read and written; every slot
// keeps its vtable (pkp_items.h). Game thread only.
#pragma once
#include <cstdint>
#include <vector>

#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::bag {

struct Contents {
    uint32_t money = 0;
    std::vector<proto::BagSlot> slots;   // proto::kBagSlots
};

bool read(uint64_t base, Contents* out);           // false before the save root is up
bool write(uint64_t base, const Contents& in);     // false before the save root is up or for a bag of another size
// Visitor online working bag (R + kSaveCommon + kBagOnline, 130 slots; in memory only, zero client disk save).
bool read_online(uint64_t base, std::vector<proto::BagSlot>* out);
bool write_online(uint64_t base, const std::vector<proto::BagSlot>& slots);
// Host per-visitor bag mirror (R + kBagMirror + member * kBagMirrorStride, valid byte R + kBagMirrorValid + member).
bool read_mirror(uint64_t base, unsigned member, std::vector<proto::BagSlot>* out);
bool write_mirror(uint64_t base, unsigned member, const std::vector<proto::BagSlot>& slots);
void invalidate_mirror(uint64_t base, unsigned member);
int used(const std::vector<proto::BagSlot>& s);   // slots holding an item
// The first slot holding `item` (word bits 0..30 equal) with a count; -1 if none.
int find(const std::vector<proto::BagSlot>& s, uint32_t item);

inline constexpr uint8_t kDefaultMaxStack = 99;
struct NormalizeStats {
    size_t split = 0;       // stacks that exceeded max_stack
    size_t spilled = 0;     // items moved into matching or empty unlocked slots
    size_t still_over = 0;  // stacks left above max_stack because no unlocked room remained
    size_t kept_over = 0;   // items kept above max_stack (never destroyed)
};
// Splits stacks above max_stack into matching stacks with room or empty slots within [0, usable). Items with no room stay in place.
NormalizeStats normalize_stacks(std::vector<proto::BagSlot>* slots, uint8_t max_stack, size_t usable);

}  // namespace nxrt::games::pkp::world::bag
