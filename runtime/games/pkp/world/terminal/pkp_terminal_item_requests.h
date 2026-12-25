// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: the visitor's item requests (the game's RequestResourceUse and its reply) around the tunnel. The game keeps
// one request queue and an input lock for them, and an online bag it edits itself. This keeps that queue in step with the replies, ends a
// wait nothing answers, and puts the server's bag back when a bag change did not go through. Game thread only, except edits_bag().
#pragma once
#include <cstdint>
#include <optional>
#include <string>

#include "core/pkp_hook_set.h"
#include "world/shared/pkp_world_net_codec.h"

struct Ctx;

namespace nxrt::games::pkp::world::terminal::item_requests {

void install(HookSet& hooks, uint64_t base);
void reset();                                  // the visitor mode ended

void on_queued(uint32_t type, uint64_t msg, uint32_t kind, uint64_t epoch, uint32_t seq);   // the request is on its way, as `seq` of stream `epoch`
void on_not_sent(::Ctx* c, uint32_t type, uint64_t msg, uint32_t kind, const char* why);
std::string last_not_sent();                   // the last such request and how long ago, for the log. Game thread

struct Reply {
    uint16_t q0_before = 0, q1_before = 0, q4_before = 0xffffu, seq = 0;
    uint16_t kind = 0xffffu, error = 0;
    uint8_t ok = 0;
    uint16_t q0_after = 0, q1_after = 0;
    net_codec::ObjectRef box;    // the object whose reservation the request ends, cell 0 for any other kind
    bool late = false;           // it answers a request that already ran into its deadline
    bool has_again = false;      // and the host has given the player that object again since
};
// Before the game's receiver: reads the reply and lines the queue up with it. False: a late or stale reply the game must not see.
// epoch, reply_to: which request it answers.
bool prepare(uint32_t type, uint64_t msg, uint64_t epoch, uint32_t reply_to, Reply* reply, std::string* why);
// After it: the bag the server will send, or the one to put back.
void after(::Ctx* c, Reply* reply, bool dispatched);

void free_here(::Ctx* c, const net_codec::ObjectRef& object);   // this player gave the object back: its own game records that too
void note_granted(const net_codec::ObjectRef& object);   // the host reserved an object (a box, a chair) for this player
void note_bag_edit();
void note_box_edit();                          // items moved between the bag and an open box; the game tells the host when the box closes
void drop_box_edit(::Ctx* c);                  // the open or closed box's edit went another way, or nowhere: the server's bag and contents again
void give_up_box(::Ctx* c);                    // the same for the last object the host reserved, whose close cannot be sent: given back too
void check_bag_close(::Ctx* c);
void check_deadline(::Ctx* c);
// The write wall, any thread: the build state (or site-check mark) in the record of the kit this player has or had open. The game sets it in
// its own copy while the screen is open or closing; the server's answer to the closing request and shared regions carry the truth for everyone.
bool edits_building(uint64_t root, uint64_t save_off, uint64_t guest_fn_rel);
bool edits_bag();                              // the write wall, any thread: a bag or trade screen or an event, whose game code edits the online bag

}  // namespace nxrt::games::pkp::world::terminal::item_requests
