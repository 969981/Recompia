// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: Strength carry grants and their seat fence. The game's own carry-ownership
// map stays authoritative; this module only remembers which visitor seat an authenticated pickup gave native
// ownership to, fences that seat against reuse, and resolves the grant through the game's own member departure.
//
// A grant ends on a native ownership readback that the original loaded part is no longer held by its member,
// or at server stop. After a genuine departure the seat gets kHoldSeconds of monotonic time to resolve; on
// expiry the seat is quarantined for the rest of this server's lifetime (no further polling, no forced
// release). Active play (seated, or only absent without a departure) never times out. A Strength request in
// flight fences its seat too, so a pickup admitted before a departure cannot race the seat's reuse.
//
// Threads: on_seat / on_unseat / begin_request are called with the tunnel's seat lock held, which orders them
// against each other; fenced() from any thread; everything else on the game thread.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::server::strength {

struct GrantRef {
    uint64_t world = 0;
    uint64_t actor = 0;
    uint32_t anchor = 0;
    uint16_t part = 0;
};

// The game's carry-owner query: owner member, 0xff when free (or not evidence, see grant resolution), -1 unavailable.
int carry_owner(::Ctx* c, uint64_t base, uint64_t world, uint32_t anchor, uint16_t part);

// Seat lifecycle, under the tunnel's seat lock. A renewed seat never runs the member departure.
void on_seat(unsigned slot);
void on_unseat(unsigned slot, bool departed);
// A Strength request for a seat that just passed its seat/epoch check (under the same lock); end_request after dispatch.
void begin_request(unsigned slot, uint64_t epoch);
void end_request(unsigned slot);

// Game thread, right after the native receiver ran: fence any ownership the member now has (even if the reply
// was refused or lost), follow the object a move took elsewhere, or end the grant on a verified cancel. Returns the owner read after
// the receiver.
int after_request(::Ctx* c, uint64_t base, unsigned slot, uint8_t mode, uint32_t anchor, uint32_t dest, uint16_t part, bool admitted,
                  bool host_active);
bool grant_of(unsigned slot, GrantRef* out);

// Game thread, before the native receiver: may a move (ops 3..6) from this seat reach the game's own checks and mover?
// Requires this seat's grant in the same world, body, stream epoch and stage load; the source equal to the grant's anchor; the
// granted part at that anchor with the seat as its native owner; and the source chunk passing the receiver's own map and loaded tests
// (else the receiver exits without a reply). The visitor's cell revision is logged, not required: the game checks the destination on the
// server's own world. Refusal sets *why; the refused move still gets the game's failure reply, without a release.
bool move_permitted(::Ctx* c, uint64_t base, unsigned slot, uint64_t epoch, uint32_t source, uint16_t part,
                       uint32_t revision, const char** why);

// Main thread: a seat whose visitor carry ended (a move's failure reply) while its native ownership stayed. The session
// drops it through its existing close-and-hold route, so the departure handling above releases it or quarantines the seat.
// Act only while the seat is connected and still fenced (a fenced seat is never given to another player).
bool take_drop(unsigned* slot, const char** why);

// Game thread, every frame before bodies: resolve retained grants, run the departure once, enforce the deadline.
void game_frame(::Ctx* c, uint64_t base, bool stage_up, bool host_active);

// Any thread: the seat holds a grant, a request in flight, or is quarantined. Its seat and body must not be reused.
bool fenced(unsigned slot);
bool quarantined(unsigned slot);

void stop();

}  // namespace nxrt::games::pkp::world::server::strength
