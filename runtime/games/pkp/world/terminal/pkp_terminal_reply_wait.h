// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: requests of the game that wait for a native reply. The game locks the player's input until the host
// answers, and its own online play relies on the session dropping when the host is gone. Here every such request ends in an answer:
//   sent          the server's reply, or after kReplyDeadlineNs the game's own refusal. A reply after that is dropped and logged.
//   never sent    (closed by the policy, queue full, not bound) the game's own refusal on the next frame.
// The refusal is built from the request at the moment it is sent (pkp_world_msg_refusal). Item requests have the game's own request queue
// with its own deadline (pkp_terminal_item_requests), and a Strength request in flight has its session deadline (pkp_terminal_tunnel);
// neither is tracked here. Game thread only, except the stream calls, which only mark.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct Ctx;

namespace nxrt::games::pkp::world::terminal::reply_wait {

// Gives one reply to the game's receiver, for request `seq` of stream `epoch` (0: it never went out). Set once by the tunnel.
using Deliver = std::function<bool(::Ctx* c, uint32_t type, const std::vector<uint8_t>& payload, uint64_t epoch, uint32_t seq, std::string* why)>;
void install(uint64_t base, Deliver deliver);

// The request is not going out: its refusal is given to the game next frame. False when the game waits for no reply to it.
bool refuse(::Ctx* c, uint32_t type, uint64_t msg, const std::string& why);
// The request went out as `seq` of stream `epoch`.
void sent(::Ctx* c, uint32_t type, uint64_t msg, uint64_t epoch, uint32_t seq);
// A reply of `type` to request `seq` arrived. False: that request already got its forced refusal, so the game must not see this one.
bool arrived(uint32_t type, uint64_t epoch, uint32_t seq);

// Once per frame: refusals that are due. `epoch`: the live stream; requests of another one can no longer be answered.
void frame(::Ctx* c, uint64_t epoch);
// The visitor session is ending. With the stage up the game still gets every answer it waits for.
void finish(::Ctx* c, bool stage_up, const char* why);

}  // namespace nxrt::games::pkp::world::terminal::reply_wait
