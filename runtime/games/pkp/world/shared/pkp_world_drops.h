// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the ground items of the game's drop manager (modding-docs coop/PICKUPS-RE.md, coop-v2/GROUND-ITEMS-RE.md;
// P4-NOTES.md). The server reads its lists to replicate them; a client spawns and removes the server's items through the game's own
// spawn and removal. A ground item is named by its net slot (important list index, or kDropImportantCount + normal list index), the
// same scheme Link Play uses. Game thread only.
#pragma once
#include <cstdint>
#include <vector>

struct Ctx;

namespace nxrt::games::pkp::world::drops {

struct Ground {
    uint16_t net = 0;
    uint64_t entry = 0;     // the runtime entry
    uint32_t item = 0;      // item word
    uint8_t count = 0;
    uint32_t serial = 0;    // entry + kDropEntrySerial (checked by native RequestResourceUse drop pickup)
    float pos[3] = {};
    float fling[3] = {};
};

uint64_t manager(uint64_t base);                  // 0 before the game made it
std::vector<Ground> list(uint64_t base);          // every live ground item (an entry with a save element holding an item)
uint64_t entry_of(uint64_t base, uint16_t net);   // the runtime entry in that net slot, 0 for none
bool read(uint64_t base, uint16_t net, Ground* g);   // the live item in that net slot; false for none
// net slot of a runtime entry of this manager; -1 if it is not one.
int net_of(uint64_t base, uint64_t entry);
// A ground item made through the game's spawn (no owner, not a player drop); the runtime entry, 0 when the game made none.
uint64_t spawn(::Ctx* c, uint64_t base, uint32_t item, uint8_t count, const float pos[3], const float motion[3]);
// Inserts a ground item at the exact net slot (0..0x7f important, 0x80..0x27f normal) via native DropMgr::insert_at_slot
// with matching serial so visitor RequestResourceUse drop pickup matches the host 1:1.
uint64_t spawn_at(::Ctx* c, uint64_t base, uint16_t net, uint32_t item, uint8_t count, const float pos[3], const float motion[3], uint32_t serial);
// The item put somewhere else through the game's own writer of its position; its body goes on from there.
void move(::Ctx* c, uint64_t base, uint64_t entry, const float pos[3]);
// The item removed through the game's removal (quiet: no Link Play event).
void remove(::Ctx* c, uint64_t base, uint64_t entry);
// An item at rest further than this from the server's place is put there (a block is 100). A smaller move is not told: some items never
// lie quite still.
inline constexpr float kRestUnits = 50.0f;
inline constexpr uint8_t kNobody = 0xff;
// The member the item that lay in this net slot flew to, kNobody when it went another way. Valid until the slot is used again.
uint8_t taker(uint64_t base, uint16_t net);
// A visitor's client: a player, this one or another, took this item. The game's own event reader flies it to that player and removes it.
// False when nothing was read (the item still lies there).
bool taken(::Ctx* c, uint64_t base, uint16_t net, uint8_t member);
// How many items the game has sent flying so far (logs: it changes when taken() started a flight).
uint32_t flights(uint64_t base);

}  // namespace nxrt::games::pkp::world::drops
