// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: D0 native-visitor tunnel.
// Places the client in native Link Play visitor mode (GM+0x90 = 0x5, v2 member mask, seat 1..3) once placed,
// captures allowlisted outgoing WithResend messages at 0x53f300 into Kind::NativeTunnel, dispatches host
// responses back into native visitor receivers, and enforces invariant-7 deadlines on the request queue.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"
#include "world/terminal/pkp_terminal_outbound.h"

struct Ctx;

namespace nxrt::games::pkp::world::terminal::tunnel {

void install(HookSet& hooks, uint64_t base);
void stop();

// Session stream lifecycle (main thread, mirrors input::bind_abilities / on_ability_stream / travel).
void bind(uint32_t session, uint32_t snapshot_id);
void on_stream(const proto::AbilityStream& stream);
void pause();
void resume(uint32_t snapshot_id);
void close();
void leave_stream();

// Main thread wire queues. Optional monotonic wire_seq preserves wire FIFO order against apply::step_one.
void on_incoming(proto::NativeTunnel msg, uint64_t wire_seq = 0);
std::vector<proto::NativeTunnel> take_outgoing();
// Main thread: the message ledger's record of one taken message: handed to the link, or refused by it.
void note_link(const proto::NativeTunnel& msg, bool sent);

// Game thread (called OUTSIDE wall::OwnerScope):
// 1. sync_state activates/deactivates native visitor mode as stage/stream/placement changes.
// 2. peek_wire_seq + step_one merge inbound native responses in exact wire FIFO order with apply::step_one,
//    dispatching inside narrow wall::TunnelResponseScope (only client-owned online bag + hotbar cursor open).
// 3. check_deadline, every frame whatever the stage: the deadlines of the item request queue, of the requests that wait for a reply and
//    of a Strength request (whose lock outlives the stage).
void sync_state(::Ctx* c, bool stage_up, int member);
uint64_t peek_wire_seq();
bool step_one(::Ctx* c);
void check_deadline(::Ctx* c);

// Any thread: once, the reason a queued Strength pickup or placement got no reply within its deadline. The game's
// input lock it entered has no other exit, so the session ends (TerminalClient::frame) and the server's departure handling
// releases any ownership. A refused, lost or mismatched reply all end here.
bool take_session_end(std::string* why);

// True while this client is running in native-visitor tunnel mode.
bool active();
// Game thread. Whether a message of the game would be queued now, and the last one that was: the game's own senders do not say.
struct Sent {
    uint64_t total = 0;   // counts every queued message, never starts again
    uint64_t epoch = 0;
    uint32_t seq = 0;
};
bool can_send();
Sent last_sent();
// True on the game thread only while dispatching an inbound server response.
bool dispatching();

}  // namespace nxrt::games::pkp::world::terminal::tunnel
