// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client HUD overlay (Phase F5, Allowlist A1 & A5): renders authoritative server Prompt pills
// and ephemeral Cue banners on OverlayCanvas. Zero client-side logic or game-state reads.
#pragma once
#include "nxrt/overlay_canvas.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::terminal::hud {

void clear();
void on_prompt(const proto::Prompt& p);
void on_cue(const proto::Cue& c);
#if NXRT_TESTTOOLS
proto::Prompt current_prompt();
#endif

bool active();
void draw(nxrt::gfx::OverlayCanvas& c);

}  // namespace nxrt::games::pkp::world::terminal::hud
