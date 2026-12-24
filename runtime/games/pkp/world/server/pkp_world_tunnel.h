// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: D0 native-visitor tunnel host.
// Places the dedicated server in native Link Play host mode (GM+0x90 = 0x3, full host mask, slot 0 reserved),
// validates and dispatches allowlisted visitor WithResend messages into native host receivers under TunnelScope
// (no PM[0] swap), syncs per-visitor bag mirrors and ability flags, and captures host responses back to the
// target visitor over Kind::NativeTunnel.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_actions.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::tunnel {

struct Outgoing {
    uint8_t target_slot = 0xff;  // 1..3 for targeted reply, 0xff for broadcast
    uint64_t epoch = 0;          // 0 = any current epoch (broadcast), nonzero = scoped reply epoch
    uint32_t type_hash = 0;
    uint8_t mode = 0;
    uint8_t target = 0xff;
    std::vector<uint8_t> payload;
    // Message ledger only: the request this was sent for (0: none), its player, and what the reply says (-1: not a reply, or not read).
    uint32_t reply_to = 0;
    uint8_t reply_slot = 0xff;
    int8_t accepted = -1;
};

void install(HookSet& hooks, uint64_t base);
void stop();

// Main thread seat/travel lifecycle.
// put_down: the player stands somewhere new, so what it used is free again. Not so for one who was only silent for a while.
void seat(unsigned slot, uint64_t epoch, const std::string& uuid, bool put_down);
void unseat(unsigned slot, bool departed);
void set_travel(bool travelling);

// Main thread wire queues.
bool push_incoming(unsigned slot, proto::NativeTunnel msg, std::string* why = nullptr);
// Queues a request refused before the game thread had it, so the game thread answers it with the game's own refusal (a type nobody
// waits for ends here).
void push_refused(unsigned slot, proto::NativeTunnel msg, const std::string& why);
std::vector<Outgoing> take_outgoing();
// Atomically drains actions::take and tunnel::take_outgoing from the same commit point so
// ResponseResourceUse always precedes PlayerRecord/EntityDespawn on the wire.
void drain_with_actions(actions::Out* actions_out, bool* has_actions, std::vector<Outgoing>* tunnel_out);

// Game thread: maintains native host session state, syncs seated visitor tables/mirrors, and dispatches inbound packets.
void game_frame(::Ctx* c, bool stage_up);

// True while the server is running in native host mode.
bool active();

}  // namespace nxrt::games::pkp::world::server::tunnel
