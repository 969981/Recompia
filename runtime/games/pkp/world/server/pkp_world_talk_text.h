// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the texts of a talk as its player's window shows them. A text holds tags (names, items, quantities) the game resolves from
// its own state when it draws the text. The player's game does not have that state, so the server's game looks the text up and expands it
// inside the talk's scope, where the talking player is the game's own player and the name tags resolve to that player by themselves.
// Game thread only, inside the window hooks.
#pragma once
#include <cstdint>
#include <string>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::talk_text {

// The text of the text ref at `ref` for the talk lane's window. False with *why when the game has no text for it.
bool resolve(::Ctx* c, uint64_t base, uint64_t ref, proto::TextPair* out, std::string* why);
// Tags the expansion left in `text`, for the log.
unsigned tags_left(const std::string& text);

}  // namespace nxrt::games::pkp::world::server::talk_text
