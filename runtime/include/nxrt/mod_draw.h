// SPDX-License-Identifier: GPL-3.0-or-later
// What mods draw over the game's picture (Modtopia API 0.10: draw_line, draw_rect, draw_text). The mods host adds shapes on the game's
// threads; next_frame() hands a frame's shapes over, and the overlay's presenting thread draws them with every picture until the next
// frame's are there. Places and sizes are in the game's 2D space of 1920 by 1080, y down, colours 0xRRGGBBAA.
#pragma once
#include <cstdint>

#include "nxrt/overlay_canvas.h"

namespace nxrt::mod_draw {

void line(float x0, float y0, float x1, float y1, float width, uint32_t rgba);
void rect(float x, float y, float w, float h, uint32_t rgba);                    // filled
void text(float x, float y, float size, uint32_t rgba, const char* s);          // x, y = the top left; copied

// Once a game frame, before the mods' FrameStart: what was added is shown from now on, and collecting starts again.
void next_frame();

// The overlay's layer: the mods' shapes, then `game`, the game's own layer (either function may be null), on top of them.
gfx::GameLayer layer(const gfx::GameLayer& game);

}  // namespace nxrt::mod_draw
