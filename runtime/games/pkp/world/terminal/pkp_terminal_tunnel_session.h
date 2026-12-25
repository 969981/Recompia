// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: the native visitor session the game's online code sees while the tunnel is up. It sets the online and visitor
// bits and the visitor permission mask, and answers the game's session, member and connection queries. It sends and receives nothing
// (pkp_terminal_tunnel does). install(), activate() and deactivate(): game thread; the rest: any.
#pragma once
#include <cstdint>

#include "core/pkp_hook_set.h"

struct Ctx;

namespace nxrt::games::pkp::world::terminal::tunnel_session {

void install(HookSet& hooks, uint64_t base);
bool activate(::Ctx* c, uint8_t member);   // false while the game's globals are not there yet
// The game's own numbers of asked and answered bag requests start again, as the server's do with every new stream.
void reset_requests(::Ctx* c);
void deactivate(::Ctx* c, bool stage_up);
// While one lives, this thread's game code is told that a session of the console's network service runs. Only around native code that asks
// for no more than that and then walks the members (pkp_terminal_roster answers the walk): there is no session object to read.
struct MemberLookup {
    MemberLookup();
    ~MemberLookup();
    MemberLookup(const MemberLookup&) = delete;
    MemberLookup& operator=(const MemberLookup&) = delete;
};
bool active();
uint8_t member();                          // this player's seat, 0xff while not active

}  // namespace nxrt::games::pkp::world::terminal::tunnel_session
