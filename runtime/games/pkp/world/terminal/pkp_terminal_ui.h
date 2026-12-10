// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal_ui screen engine (Phase F6, Allowlist A5): thin OverlayCanvas renderer driven strictly by
// server ScreenOpen / ScreenUpdate / ScreenClose messages (window_id + rev). Sends only ScreenAction back to the server.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "nxrt/overlay_canvas.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::terminal::ui {

#if NXRT_TESTTOOLS
struct Snapshot {
    bool open = false;
    uint32_t window_id = 0;
    uint32_t rev = 0;
    uint8_t kind = 0;
    std::string title;
};
#endif

void clear();
bool open();
#if NXRT_TESTTOOLS
Snapshot snapshot();
#endif

// Main thread: server screen lifecycle messages.
void on_open(const proto::ScreenState& s);
void on_update(const proto::ScreenState& s);
void on_close(const proto::ScreenClose& c);

// Game thread: rising pad button bitmask (same 16-bit layout as pkp_terminal_input).
void on_pad_edges(uint16_t rising);

// Main thread: drains queued ScreenAction messages to send reliably to recompia-server.
std::vector<proto::ScreenAction> take_actions();

// Overlay presenting thread: draws the active screen over the game picture.
bool active();
void draw(nxrt::gfx::OverlayCanvas& c);

}  // namespace nxrt::games::pkp::world::terminal::ui
