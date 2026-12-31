// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: which of the game's screens is open, read from the game's own open-screen stack (pkp_screens.cpp), and the list / grid
// cursors (selectors) of a screen or widget. Reads only: every pointer is checked with guest::ok, so a call from any thread returns
// None / 0 / -1 instead of faulting. A screen can still close between two reads; callers that act on the answer (game calls on the
// screen) read it in the game-frame tick (Feature::game_frame), the game thread those calls need anyway.
#pragma once
#include <cstdint>

namespace nxrt::games::pkp::screens {

enum class Kind { None, Bag, MainMenu, Talk, Requests, Dlc, Tips, Title, Dex, PcTop, Photo, Settings, Challenges, Shop, PcItems, Other };

// The top of the player's stack: screen 0, class 0, None when no screen is open (the world HUD is not a screen of the stack).
struct Top { uint64_t screen; uint32_t cls; Kind kind; };
const char* kind_name(Kind k);   // "none", "bag", "main_menu", "talk", "requests", "dlc", "tips", "title", "dex", "pc_top", "photo", "settings", "challenges", "shop", "pc_items", "other" (the logs)
Top top(uint64_t base, int player, int depth = 0);   // depth 1: the screen under the top one (None when there is none)

uint64_t selector(uint64_t widget, int n);   // selector n of a screen or widget, 0 if it has none
int selected(uint64_t sel);                  // the selected index (row * columns + column), -1 if unreadable
int count(uint64_t sel);                     // its entry count, -1 if unreadable
int columns(uint64_t sel);                   // its columns, -1 if unreadable
bool input_off(uint64_t sel);                // its no-input flag is set (the screen opens or closes, or a page of it is open over it)

bool menu_up(uint64_t base);                 // player 1's top screen is anything but the world HUD
bool plain_bag_open(uint64_t base);          // player 1 has a plain Bag (no container panel) at top or under a confirm dialog, or trades at a stand
                                             // (its screen moves the payment and the ware in the bag, also while no Bag is over it)
bool trade_open(uint64_t base);              // player 1 trades at a creature's stand, also while the Bag or a dialog is over it
uint64_t drop_screen(uint64_t base);         // the screen of the story's materials drop, open or not, else 0
uint64_t drop_panel(uint64_t base);          // the same while it is open
bool box_panel_open(uint64_t base);          // any screen that moves items between the bag and a box, a kit, the drop or a fuel machine
uint64_t kit_panel(uint64_t base);           // a building kit's screen while the player chooses in it or it waits for the host, else 0
uint64_t fuel_panel(uint64_t base);          // a generator / fuel machine's child widget (class 0x37) while screen 0x4c is open, else 0
uint64_t rotom_cd_panel(uint64_t base);      // Rotom's CD menu (class 0x138) while it is on the stack (also under the Bag sub-screen), else 0
bool box_open(uint64_t base);                // the same with a box beside it (chest, PC box, kit): the Bag screen's container panel is up

}  // namespace nxrt::games::pkp::screens
