// SPDX-License-Identifier: GPL-3.0-or-later
// Presentation state the game's own UI code stores straight into the save root (2.0.1a): the PC's Challenges and Shop screens set a
// tip-flag bit in their open state machines, and the PC top menu remembers its cursor per local slot. Those stores are inline in large
// UI functions (no function of their own to cut), so the client lift transform (recomp/games/pkp/client_pc_ui_stores_201.py) replaces
// each store statement with a call to pkp_terminal_ui_store, which writes nothing and logs it. The save root is a read-only
// render buffer on the client; the native screens still open, draw and close. Networking/ownership only.
#pragma once
#include <cstdint>

namespace nxrt::games::pkp::world::terminal::ui_stores {

// Records the main module base (the logged offsets are relative to the save root and to main).
void install(uint64_t base);
// Personal presentation belongs to this connection only.
void clear_tutorial_history();
// The game's unlock of tip `id`, called on this client (layout::kTipUnlockCall and its arguments), from whatever screen. Tips are one
// record for the world: the server is asked to unlock it. True: the call is over, the server's copy brings the tip. False: it may run,
// on popup A's private rows or because the tip is unlocked already.
bool tip_unlock(uint64_t rows_root, uint32_t id, bool unlock);
bool tip_seen(uint32_t id);   // popup A showed it to this player in this session

}  // namespace nxrt::games::pkp::world::terminal::ui_stores

// Called by the transformed lift in place of the store: fn = the lifted function's guest address, addr = the store's target address,
// value = the value the native code was storing. A mark (layout::kListMarks) is made here and by the server; nothing else is written.
extern "C" void pkp_terminal_ui_store(uint64_t fn, uint64_t addr, uint64_t value);

// Called by the transformed lift just before a building's part makes the game let go of the room at its place. The building's saved record
// stays, because the server owns it. inside_kept 1: a finished building takes the site's place, and what the server's rows put inside stays;
// the room is made again after the part. 0: the building or its site is taken away, and the game empties the inside.
extern "C" void pkp_terminal_room_released(uint64_t room, uint32_t inside_kept);
