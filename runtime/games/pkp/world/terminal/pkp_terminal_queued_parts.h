// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: objects that Water Gun takes away or turns into another one, mud first of all. The object puts its removal or change into
// the game's own list, and the next step of the objects works that list off through the part writers. By then the action that asked is over.
// This keeps the action's number with the entry and gives it back for that one writer call, so the writer's visitor arm can ask the server.
// Entries that no water of the own player made stay as closed as they were. Game thread.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::terminal::queued_parts {

void install(uint64_t base);

// The object at `object` has just put an entry into the list. cast: the water's number; spray: water of the own body without a cast.
void note(uint64_t object, uint64_t actor, uint32_t cast, bool spray);

// The part remover asks whether the game is online. True: the call is ours, and the answer is yes.
bool online(const ::Ctx* c, uint64_t returns_to);

// The writer's message is ready. False: not a call of ours.
bool send_remove(const ::Ctx* c, uint64_t msg, uint64_t fp);
bool send_replace(const ::Ctx* c, uint64_t msg);

}  // namespace nxrt::games::pkp::world::terminal::queued_parts
