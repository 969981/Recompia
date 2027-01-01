// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer, button prompts (pkp_kbm.cpp): the game's inline button glyphs (the text tag ^30~<action>~) show the key bound to that
// button while a keyboard style shows, or the pad's own button icon (from the prompt icon pack) while an xbox/playstation style shows.
// A feature of the registry (pkp_game.cpp): its game-frame callback looks the glyph sprites up once the sprite sheets are loaded.
#pragma once

#include <cstdint>

#include "core/pkp_feature.h"

namespace nxrt::games::pkp {

extern const Feature kKbmFeature;

// Headset, the row "(Hold) Focus": where the button to hold is not the one the atlas has for ZL (a tap of another one), its picture pane is turned to a
// picture of our own in a free part of the atlas. Any thread. False: the pane shows ZL and there is no such picture, so what it shows is wrong.
bool focus_picture(uint64_t pane);

}  // namespace nxrt::games::pkp
