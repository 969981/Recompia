// SPDX-License-Identifier: GPL-3.0-or-later
// World server: what every player carries, taken together (a request or quest that looks into the bag looks into
// every player's bag, also those of players who are away). The game's own request and quest checks ask one count function; right after
// each of those calls the answer becomes the count over all bags. Nothing else about the checks changes.
// At the hand-in the game takes everything from the talker's bag and does nothing when it holds too few. So just before that, what is
// missing moves into the talker's bag: first from the other players who are here, then from those who are away. The game's own hand-in
// then removes the items, adds the progress and plays its scene. All or nothing: with too few items, or no room, no bag changes.
// The seated players' bags are pkp_world_actions'. This module owns the bags of the players who are not here, on the game thread, so a
// check never waits for the main thread: they come from the records at start, from a leaving player, and go back when the player returns.
#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/shared/pkp_world_bag.h"

namespace nxrt::games::pkp::world::server::shared_bags {

void install(HookSet& hooks, uint64_t base);
void stop();
// Any thread: the bag of a player who is not seated (the records at start, an import). Taken over at the game thread's next look; a
// bag the game thread already keeps for this player is replaced.
void offline(const std::string& uuid, const bag::Contents& b);
// Game thread: a seat was left, its bag stays here / a player is seated: its bag leaves this module (empty when it never had one here).
void park(const std::string& uuid, const bag::Contents& b);
std::optional<bag::Contents> claim(const std::string& uuid);
// Game thread, in a player's scope: would all of `in` go into the bag the game works on, by the game's own store? True: *with is that bag
// with them. The bag itself stays as it is.
bool store_all(::Ctx* c, const std::vector<proto::BagSlot>& in, std::vector<proto::BagSlot>* with);
// Game thread: how many of `item` (the item id) all players hold together, the acting player's bag as it is right now.
uint32_t count(uint32_t item);
// Game thread: the bags of the players who are away, by uuid.
const std::map<std::string, bag::Contents>& away();
// Game thread, outside every scope: `fn` gives something while no player can take it in a scope. It runs with the bag of a player who is
// here, else of the one who left last, as the game's own. False: this world has no player's bag, and `fn` did not run.
bool give_into(const std::function<void()>& fn, std::string* whose);

}  // namespace nxrt::games::pkp::world::server::shared_bags
