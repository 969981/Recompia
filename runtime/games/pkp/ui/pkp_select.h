// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: direct selection (pkp_select.cpp). A menu's selection is set to a given entry by the game's own functions, in the
// game-frame tick, instead of d-pad presses. The main thread asks (request) and polls; the tick runs the one pending request, checks
// the top screen, the pointers, the index and the screen's state first (any failure refuses with no game call), then reads the
// game's own selection back: Done only when it is the index asked.
#pragma once
#include <cstdint>

#include "ui/pkp_screens.h"

struct Ctx;

namespace nxrt::games::pkp::select {

// Selector: a selector of the top screen (the bag: selector 0, index = the selector's index, 0..39 with the handy bag row at the
// end). HudPouch: the world HUD's handy bag row, index 0..9, screen None. MainMenu: node index of the main menu. Choice: the talk
// window's choice list, index = its selector's index (Yes / No: 0 / 1).
enum class Family { Selector, HudPouch, MainMenu, Choice };
struct Target { Family family; screens::Kind screen; int selector; int index; };
enum class Result { Pending, Done, Refused };

uint32_t request(const Target& t);   // main thread; a ticket (never 0); a new request replaces a pending one (that one polls Refused)
Result poll(uint32_t ticket);        // main thread
void tick(::Ctx* c, uint64_t base);  // game-frame tick only (Feature::game_frame): runs the pending request, logs under "touch"

}  // namespace nxrt::games::pkp::select
