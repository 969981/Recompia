// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the shared state cut into small groups that the server and a client read the same way from their own running game
// (the report-only state check). server/pkp_world_state_check hashes the groups and sends the hashes,
// client/pkp_world_state_check hashes its own and tells the server which differ. Everything here only reads.
//   positional domain   the group's bytes are compared place by place (stride: one entry)
//   keyed domain        the group is a sorted list of entries of `stride` bytes that start with a u32 key
// Game thread only.
#pragma once
#include <cstdint>
#include <iterator>
#include <string>
#include <vector>

#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::state_units {

enum class Domain : uint8_t {
    Fields = 1,     // key: save root offset, kFieldGroup bytes of one shared region
    Cells,          // key: column | y << 12
    Parts,          // key: column
    Drops,          // key 0; entries keyed by net slot
    Residents,      // key 0; entries keyed by creature number
    Bag,            // key 0; entries keyed by bag slot
    Money,          // key 0
    HostCopy,       // as Fields, for the records a visitor's game reads somewhere else (layout::kHostCopies): the client reads that place
    ResidentIds,    // key 0; as Residents, with the actor number each game gave the creature
    kEnd
};
inline constexpr size_t kDomains = static_cast<size_t>(Domain::kEnd);

struct DomainInfo {
    const char* name;
    uint16_t stride;
    bool keyed;
    const char* not_replicated;   // why nothing sends it to the client, null for a replicated domain
};
const DomainInfo* info(uint8_t domain);   // null for a number this build does not know

// What no group covers, named in the log so that nobody takes it for compared.
struct NotCompared {
    const char* name;
    const char* why;
};
inline constexpr NotCompared kNotCompared[] = {
    {"challenges as a visitor's screens read them", "the game keeps that copy in its challenge manager, whose layout is not mapped"},
    {"quests and requests in memory", "only the saved records are compared, not the running quest and request managers"},
    {"uncovered map", "it is not known where the server keeps what a player uncovers"},
    {"camera and one unmapped counter beside the area levels", "each game keeps its own"},
    {"player name", "each player's own; the bytes after a short name are leftovers of a longer one"},
};

inline constexpr uint32_t kFieldGroup = 1024, kFieldBlock = 64;   // a left-out bit stands for one block of a group
inline constexpr uint32_t cell_key(uint32_t column, uint32_t y) { return column | y << 12; }

// The groups. False when this process cannot read one now (the world is not up, the ground is not loaded, a key of no group).
bool fields(uint64_t base, uint32_t at, uint16_t left_out, std::vector<uint8_t>* out);
bool has_host_copy(uint32_t at);   // a field group that is also compared as HostCopy
bool host_copy(uint64_t base, uint32_t at, uint16_t left_out, std::vector<uint8_t>* out);   // client: the visitor's place
bool cell_layer(uint64_t base, uint32_t key, std::vector<uint8_t>* out);
bool parts(uint64_t base, uint32_t column, std::vector<uint8_t>* out);
bool drops(uint64_t base, std::vector<uint8_t>* out);
bool residents(uint64_t base, bool ids, std::vector<uint8_t>* out);
void bag(const std::vector<proto::BagSlot>& slots, std::vector<uint8_t>* out);
void money(uint32_t amount, std::vector<uint8_t>* out);

uint32_t hash(const std::vector<uint8_t>& bytes);
// The first `limit` entries that differ, with both values, for a log line; *n gets how many differ in all.
std::string describe(uint8_t domain, uint32_t key, const std::vector<uint8_t>& server, const std::vector<uint8_t>& client, size_t limit, size_t* n);

}  // namespace nxrt::games::pkp::world::state_units
