// SPDX-License-Identifier: GPL-3.0-or-later
// World client: a server talk's texts as the server resolved them for its causer (modding-docs world-server/P5-NOTES.md P5b 2). A
// talk's text carries tags (a player's name, a partner's name, numbers, items) the game resolves when it draws the text, through the
// tag expansion layout::kTextExpand, from this PC's own state: what the server's script meant (its causer, its numbers) is not here,
// so a name came out empty (P5a). The server sends each Message / Choices entry as raw (the bank text with its tags) and expanded (in
// the causer's scope on the server). An entry hook on kTextExpand runs the game's expansion as it is, then, when the text it expanded
// is one of the running talk's raw texts, puts the server's expansion in its output instead (bounded by the caller's size). Kept per
// talk: set() adds, clear() at the talk's end. Game thread only.
#pragma once
#include <cstdint>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::client::talk_text {

void install(HookSet& hooks, uint64_t base);
void remove();
void set(uint32_t talk, const std::vector<proto::TextPair>& texts);
void clear(const char* why);

}  // namespace nxrt::games::pkp::world::client::talk_text
