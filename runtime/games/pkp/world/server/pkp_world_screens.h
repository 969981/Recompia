// SPDX-License-Identifier: GPL-3.0-or-later
// Server-authoritative terminal_ui screen manager (window_id + rev optimistic concurrency, live multi-player refresh).
// Covers Bag, Container/Storage, Shop, Challenges, Craft, StampRally, Appraisal, and TextEntry inside ActingScope.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::screens {

struct Outgoing {
    int slot = -1;
    proto::Kind kind = proto::Kind::ScreenOpen;
    proto::ScreenState state;
    proto::ScreenClose close;
};

void start(uint64_t base);
void stop();
void on_leave(int slot);

// Queue open / action requests (main thread or game thread).
void open(int slot, proto::ScreenKind kind, uint32_t arg0 = 0, uint32_t arg1 = 0, uint32_t arg2 = 0);
void on_action(int slot, proto::ScreenAction action);

// Game thread (30 Hz): processes pending opens and ScreenActions inside ActingScope.
void game_frame(::Ctx* c, bool stage_up);

// Main thread: drains outgoing ScreenOpen / ScreenUpdate / ScreenClose messages.
std::vector<Outgoing> take_outgoing();

}  // namespace nxrt::games::pkp::world::server::screens
