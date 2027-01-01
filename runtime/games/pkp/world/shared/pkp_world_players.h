// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the game's player manager as server and client use it (modding-docs world-server/gate0 G0.1, G0.2, G0.6). Game
// thread only (guest calls). PM slot = the index of a player in the player manager (0 = this process's own player); member index = the
// "net index" the game keys a player by (actor id 0x1000 | (member + 1)). On the server they are equal; a client's own player sits in
// PM slot 0 with the server's member index of that player.
#pragma once
#include <cstdint>
#include <optional>
#include <vector>

struct Ctx;

namespace nxrt::games::pkp::world::players {

inline constexpr unsigned kSlots = 4;

uint64_t manager(uint64_t base);                       // PM, or 0 before the game made it
uint64_t in_slot(uint64_t base, unsigned pm_slot);     // the player object in that slot, or 0
// Game thread. Require the current PM body and its exact primary skill record.
// A supplied balance goes through the native setter and its component refresh.
std::optional<uint16_t> primary_pp(::Ctx* c, uint64_t base, unsigned slot, uint64_t actor,
                                   std::optional<uint16_t> restore = std::nullopt);
// "A stage is up": PM slot 0 holds a player and the kind-2 table (residents) is not empty, or (an area with no residents) the stage
// loader has finished its entry (trip::loader_state()). Play mode's in_game never comes up with no GPU (G0.2-RUNTIME), so the world
// modules read this from the game instead.
bool world_up(uint64_t base);
bool position(uint64_t player, float out[4]);
unsigned member_index(uint64_t player);
// diagnostics: the hand state (2 = holding), held liquid item and timer byte (2.0.1a, static reading). ok is false on 3.0.0
// or for an unreadable player.
struct Hand {
    bool ok = false;
    uint32_t state = 0;
    uint16_t item = 0;
    uint8_t timer = 0;
};
Hand hand(uint64_t player);

// A player for another process's player in PM slot `pm_slot` (1..3), member index `member`: made (place 0, not local), its init mode
// cleared (else never drawn), its look built (`look`'s bytes, or a random one when it has none), warped to `at`. 0 when the game
// made none (logged).
uint64_t spawn_remote(::Ctx* c, uint64_t base, unsigned pm_slot, unsigned member, const float at[4], const std::vector<uint8_t>& look);
// An actor driven by positions from elsewhere: when its body did not get to `pos` (the game sweeps it there through the world's
// collision, and a jump ends at the first wall), the game's own warp puts it there. True when it warped. Call before writing the position.
bool catch_up(::Ctx* c, uint64_t base, uint64_t actor, const float pos[3]);
// A player with no input (a remote body): position and heading written (kPlayerSetPosition + the vtable's SetHeading) and told to the game's
// own mover for such a player (kToldPlace); it keeps them.
void set_transform(::Ctx* c, uint64_t base, uint64_t player, const float pos[3], float heading);
// Any player, also one with input (its movement controller follows the warp, G0.7): moved to pos at once.
void warp_to(::Ctx* c, uint64_t base, uint64_t player, const float pos[3]);
// The same for a creature. Its walking plan in the save stays.
void warp_creature(::Ctx* c, uint64_t base, uint64_t actor, const float pos[3]);
// The heading only (the vtable's SetHeading).
void set_heading(::Ctx* c, uint64_t player, float heading);
// The body's per-frame step (kSetMovementStep): what the player's animation reads as "moving this much this frame" (P3-NOTES).
void set_step(::Ctx* c, uint64_t base, uint64_t player, const float step[3]);
// In the air (body flags kBodyAirborne). False for a player with no body.
bool airborne(uint64_t player);
// The game's own "standing idle" mark of a player: only the game that plays it works it out, every other game is told (set_standing_idle).
bool standing_idle(uint64_t player);
void set_standing_idle(uint64_t player, bool idle);
// The player's active emote id (0 none): copied to the server body so nearby creatures react and copy it.
uint8_t emote(uint64_t player);
uint8_t emote(::Ctx* c, uint64_t base, uint64_t player);
void set_emote(uint64_t player, uint8_t id);
// Its look: the kLookBytes of the look record its appearance component reads (empty when unreadable), and the same bytes written
// there and loaded and built (kLookLoad(A, 0) + kLookApply). Records index = the component's kLookIndex.
std::vector<uint8_t> look(uint64_t base, uint64_t player);
bool set_look(::Ctx* c, uint64_t base, uint64_t player, const std::vector<uint8_t>& look);
// Whether the bytes are a look at all: with all styles 0 every game that loads them makes a random look of its own.
bool dressed(const std::vector<uint8_t>& look);
// A look that 2.0.1a wrote as this game version holds it, by the steps of the game's own save reader. Empty when the bytes are no such
// look, and on 2.0.1a, where nothing is older.
std::vector<uint8_t> look_from_201(const std::vector<uint8_t>& old);
// Removes the player in PM slot `pm_slot` (1..3).
void remove(::Ctx* c, uint64_t base, unsigned pm_slot);
// This process's own player (PM slot 0) made again with member index `member`, where it stood (G0.6: input, camera and HUD follow it).
// False when there is no own player (logged).
bool remake_own(::Ctx* c, uint64_t base, unsigned member);

}  // namespace nxrt::games::pkp::world::players
