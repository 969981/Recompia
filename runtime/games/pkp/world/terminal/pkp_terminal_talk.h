// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client talk presentation (Phase F7, Allowlist A5): renders server Present messages
// (Start, Queued, Message, Choices, Close, End) on OverlayCanvas using the server's expanded texts and sends only
// Answer (Advance / Choice). Never runs remote runner images or emits UiDone.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "nxrt/overlay_canvas.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::terminal::talk {

#if NXRT_TESTTOOLS
struct Snapshot {
    bool open = false;
    bool watcher = false;
    bool is_choices = false;
    uint32_t talk_id = 0;
    uint16_t chara = 0;
    std::string message;
    std::vector<std::string> choices;
    int cursor = 0;
};
#endif

void clear();
bool open();
#if NXRT_TESTTOOLS
Snapshot snapshot();
#endif

// Main thread: server Present message.
void on_present(const proto::Present& p);

// Game thread: rising pad button bitmask when talk is open.
void on_pad_edges(uint16_t rising);

// Main thread: drains queued Answer messages to send reliably to recompia-server.
std::vector<proto::Answer> take_answers();

// Overlay presenting thread.
bool active();
void draw(nxrt::gfx::OverlayCanvas& c);

}  // namespace nxrt::games::pkp::world::terminal::talk
