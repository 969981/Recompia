// SPDX-License-Identifier: GPL-3.0-or-later
// World server: "where is this item?" (game 3.0.0) looks into every player's bag. The game's own host search does that already: the
// bags of the players who are here, by the host's copies, and those of visitors who left, by the table in which the game's host keeps
// them. Here the server keeps the bags of players who are away itself (pkp_world_shared_bags.h) and refreshes a copy only when that
// player's own requests arrive. So for the length of one question the copies are brought up to date and the table holds the players who
// are away; then everything is put back, and nothing of it gets into the save. The search and its order stay the game's.
// Of its two answers for a player who is away, the host's and the visitor's, every player gets the host's, with the name in it.
#pragma once
#include <array>
#include <cstdint>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::item_search {

void install(HookSet& hooks, uint64_t base);
void stop();

// Game thread, around the game's receiver for one question `msg`. `current`: slots whose copy the requests of this frame are changing
// right now, those are newer than what the server keeps.
class Question {
public:
    Question(::Ctx* c, uint64_t msg, unsigned slot, const std::array<bool, players::kSlots>& current);
    ~Question();
    Question(const Question&) = delete;
    Question& operator=(const Question&) = delete;

private:
    uint64_t table_ = 0;             // 0: nothing to put back
    std::vector<uint8_t> kept_;      // the table as it was
    bool own_ = false, own_online_ = false;
    bag::Contents own_bag_;
    std::vector<proto::BagSlot> own_online_bag_;
};

}  // namespace nxrt::games::pkp::world::server::item_search
