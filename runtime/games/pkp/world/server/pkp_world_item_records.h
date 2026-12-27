// SPDX-License-Identifier: GPL-3.0-or-later
// World server: what the world remembers about items a player got through the tunnel. The game's host answers a visitor's item request
// and fills the visitor's bag, but leaves the rest to the visitor's own game: the item history, recipes an item teaches, "collect"
// goals, and for the workbench how much was made. In the game's own online play that game keeps those in its own save. Here the world
// has one save and all progress is shared, so the server runs the game's own functions for it, as the player who got the item.
#pragma once
#include <cstdint>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::item_records {

// A memory piece never enters a bag. The host's receiver only says who gets it and leaves it lying: here it is taken off the ground too,
// as every other item is, and remembered for the player's Batch.
void install(HookSet& hooks, uint64_t base);

// Before the host answers a request to pick an item up from the ground: the request says when a player had the item before. A client's copy
// of the item does not know, the server's own does. `body` is the request's body.
void mark_dropped(uint64_t base, uint32_t kind, uint64_t body);
// After the host answered: whether the request got the player something new (picked up, harvested, made), which counts for "collect" goals,
// or something a player had before. The visitor's receivers settle it per kind of request; this asks the same marks.
bool newly_got(::Ctx* c, uint64_t base, uint32_t kind, uint64_t body);

// One frame's requests. Game thread only.
class Batch {
public:
    // The player's bag around one request. `counts`: newly_got.
    void gained(unsigned slot, const std::vector<proto::BagSlot>& before, const std::vector<proto::BagSlot>& after, bool counts);
    // The memory pieces the request just answered gave the player.
    void collected(unsigned slot);
    // An accepted request to open an item ball: what it held that no bag takes. `body` is the request's body.
    void opened(::Ctx* c, uint64_t base, unsigned slot, uint64_t body);
    // An accepted workbench order.
    void crafted(unsigned slot, uint16_t recipe, uint16_t count);
    // An accepted cooking request. `doubled`: the request's bonus.
    void cooked(unsigned slot, uint8_t recipe, uint16_t times, bool doubled);
    // An accepted trade at a creature's stand.
    void traded(unsigned slot, uint16_t creature);
    // Runs the game's bookkeeping in each player's scope. Call it after the frame's bags are committed.
    void settle(::Ctx* c, uint64_t base);

private:
    void settle_crafts(::Ctx* c, uint64_t base);
    void settle_cooks(::Ctx* c, uint64_t base);
    void settle_trades(::Ctx* c, uint64_t base);
    void settle_pieces(::Ctx* c, uint64_t base);
    void settle_lessons(::Ctx* c, uint64_t base);

    struct Gain {
        unsigned slot;
        uint32_t item, count;
        bool counts;
    };
    struct Craft {
        unsigned slot;
        uint16_t recipe, count;
    };
    struct Cook {
        unsigned slot;
        uint8_t recipe;
        uint32_t times;
    };
    struct Trade {
        unsigned slot;
        uint16_t creature;
    };
    struct Piece {
        unsigned slot;
        uint16_t item;
    };
    struct Lesson {   // a recipe, a set of recipes or a habitat hint
        unsigned slot;
        uint16_t item;
        uint8_t category;
    };
    std::vector<Gain> gains_;
    std::vector<Craft> crafts_;
    std::vector<Cook> cooks_;
    std::vector<Trade> trades_;
    std::vector<Piece> pieces_;
    std::vector<Lesson> lessons_;
};

}  // namespace nxrt::games::pkp::world::server::item_records
