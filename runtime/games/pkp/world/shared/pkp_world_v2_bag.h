// SPDX-License-Identifier: GPL-3.0-or-later
// The bag of a player of the first online co-op (v2, up to Recompia 0.24). It was not the bag in that player's normal save: a file per
// player beside the save, bags/<member id>.bin, was the truth, for the host too, and the save's own bag could be far older. Look, name,
// coins and ability points were in the normal save (CMNDAT).
// The file: "CBAG", u8 format 1, u64 sequence, then 130 slots of 16 bytes as the game has them (the first 8 of each 0, then the item word
// and the count). Game 3.0.0 has the same slots, item numbers and item words as 2.0.1a, so nothing is converted.
#pragma once
#include <filesystem>
#include <string>
#include <vector>

#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::v2_bag {

// Where the launcher puts the owner's file in a world made from a v2 save (launcher world_server.rs V2_BAG), in <world>/world-server.
inline constexpr const char* kOwnerFile = "v2-bag.bin";

// Only reads the file. False with *why, and *out as it was, for a file that is missing or is not such a bag.
bool read(const std::filesystem::path& file, std::vector<proto::BagSlot>* out, std::string* why);

}  // namespace nxrt::games::pkp::world::v2_bag
