// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: the native host session the game's online code sees while the tunnel is up. It sets the online and host bits
// and the full permission mask, answers the game's session, member and connection queries from our seats, and keeps the game's member
// table. It sends and receives nothing (pkp_world_tunnel does). install() and the calls taking a Ctx: game thread; the rest: any.
#pragma once
#include <cstdint>
#include <string>

#include "core/pkp_hook_set.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::tunnel_session {

void install(HookSet& hooks, uint64_t base);
bool active();
bool activate(::Ctx* c);                                   // false while the game's globals are not there yet
bool deactivate(::Ctx* c, bool stage_up, const char* why);  // true when it was active

void set_seated(unsigned slot, bool seated);               // visitor slots 1..3
void clear_seated();
// The game's member entry of a seat: its user id and the world's ability flags.
void sync_member(unsigned slot, const std::string& uuid);
bool abilities_changed();                                  // since the last call

// The 16 bytes by which the game knows a player. False when `hex` is no uuid.
bool parse_uuid_bytes(const std::string& hex, uint8_t out[16]);

}  // namespace nxrt::games::pkp::world::server::tunnel_session
