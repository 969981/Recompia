// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client native HUD sync: tracks authoritative server Prompt/Cue state
// and applies AbilitySync to the own player's native HUD through the game's own refresh. A Banner is one of the game's own texts on its own notice line.
// ItemGot is the game's own pickup message, for an item the server's story gave,
// Hint and HintEnd the game's own hint window, for the hints of the server's story.
// Zero ImGui overlays.
#pragma once
#include <cstdint>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::terminal::hud {

void clear();
void on_prompt(const proto::Prompt& p);
void on_cue(const proto::Cue& c);
// Game thread (called OUTSIDE OwnerScope): applies AbilitySync via 0x2d7440 (zero R writes).
void game_frame(::Ctx* c, uint64_t base, bool stage_up);
#if NXRT_TESTTOOLS
proto::Prompt current_prompt();
#endif

}  // namespace nxrt::games::pkp::world::terminal::hud
