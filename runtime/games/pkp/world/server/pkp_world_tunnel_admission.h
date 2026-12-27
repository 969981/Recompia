// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: what a player's request must satisfy before the game's own receiver runs it. Only what honest players need:
// the target is loaded here, nobody changed it since the sender saw it, one swing does not hit a cell twice, and the
// values cannot crash the game or damage the save. Nothing here judges whether a player may do something; the game's receiver decides.
// Game thread only.
#pragma once
#include <cstdint>
#include <optional>
#include <string>

#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_net_codec.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::admission {

// The requests that edit one cell: block change, part add, part remove, part switch.
bool is_terrain(uint32_t type);

// The cell a terrain request names, before and after the receiver. When the request did not do what the sender expects, the sender's copy
// of the cell is corrected from the server's.
struct TerrainTarget {
    proto::CellRow cell;
    uint16_t block = 0, part = 0;
    uint8_t before_flags = 0;
    uint16_t requested_part = 0;
    bool wanted = false;   // a part switch: the state it asks for
    bool lit = false;
    bool loaded = false;
    bool by_water = false;   // water makes this request: counted for the cast's line

    bool observe(uint64_t base, uint32_t word);
    // The move that broke the object here or made another one of it, 0 when the object still stands or no swing did it. After the receiver.
    uint8_t broken_by(uint64_t base, unsigned slot, const proto::NativeTunnel& pkt, uint64_t msg) const;
    void finish(uint64_t base, unsigned slot, const proto::NativeTunnel& pkt, bool dispatched, uint32_t result, const std::string& why) const;
};

void reset_casts(unsigned slot, uint64_t epoch);
// Writes the line of a Water Gun cast that has asked for nothing more for a while.
void flush_water_casts();

// again: the same request, asked again because the game was not ready for it.
bool terrain(uint64_t base, unsigned slot, const proto::NativeTunnel& pkt, uint64_t msg, bool again, TerrainTarget* target,
             std::string* why);
// An admitted block change that water made: the game's own terrain edit does it here, as for a cast of the host, and gives the receiver's
// result. The receiver writes the block alone and leaves the plant above it dry. No value: not water, or
// the game's edit declined before it wrote anything; then the receiver runs.
// The same for an object that water changes in its own cell (dry tall grass hit directly).
std::optional<uint32_t> water(::Ctx* c, uint64_t base, unsigned slot, const proto::NativeTunnel& pkt, uint64_t msg, const TerrainTarget& target);
bool strength(::Ctx* c, uint64_t base, unsigned slot, const proto::NativeTunnel& pkt, const net_codec::StrengthPickup& req);
// bag: the player's bag as the server has it, null when it is not available.
bool item(uint64_t base, unsigned slot, const proto::NativeTunnel& pkt, uint64_t msg, const bag::Contents* bag, std::string* why);

}  // namespace nxrt::games::pkp::world::server::admission
