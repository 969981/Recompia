// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: seamless co-op's notice posters (co-op robustness plan R12, actor wave 2, RE: modding-docs coop-v2/robustness/RE-Q2-Q4.md
// Q2). Every contents notice goes through one notifier, 0x1353a0(SC, list, p3, p4), called from 39 places: 33 small wrappers (the
// posters) and 6 inline ones. Each writes its payload into the notice block (kind u32 at SC+0x11aae0, its fields beside it), calls the
// notifier with the kind's trigger list, and clears the block. The 39 call sites, by the notifier's return address in the poster, are
// the rows of pkp_coop_posters.inc: nothing else writes the block (RE Q2: a scan of every function that touches SC+0x11a000..).
//
// A row says which posters' notices a member forwards to the authority (pkp_coop_feed.cpp), which not and why, and for the forwarded
// ones what the replay needs: the poster's arguments (read from the block at the notifier's entry, or from the poster's own
// registers at its entry when the poster returns at the visitor test before it writes the block: every co-op member is a visitor),
// the trigger list, and the contents condition leaf that reads the payload (the intents' "a record waits on it" test,
// pkp_coop_intents.cpp). The authority replays a notice by calling the poster, not the notifier: the poster's own clears, bounds and
// counters run (RE Q2: 0x135ed8 gates on a counter, 0x13596c returns a result).
//
// An intent (intents::Kind::Notice) carries the row in a's low byte and up to three arguments of 16 bits: a >> 8 is the third, b the
// first (low half) and the second (high half).
#pragma once
#include <cstddef>
#include <cstdint>

namespace nxrt::games::pkp::coop::posters {

constexpr size_t kMaxArgs = 3;

// Where a member reads one argument of the poster's call.
enum class Src : uint8_t {
    Block,   // the notice block, at the notifier's entry: SC + at, `size` bytes
    Reg,     // the poster's own register x[at] at its entry, cut to `size` bytes
    Actor,   // the poster's register x[at] holds &u16 actor id: the argument is that character's data id (1..0x3ff); the authority
             // passes the address of the actor id of its first live resident of that data id (pkp_coop_feed.cpp)
};

struct Arg {
    Src src;
    uint32_t at;
    uint8_t size;     // bytes read (1, 2 or 4); the value travels in 16 bits
    uint16_t max;     // the poster's own bound: the value is 1..max (0: not bounded here)
};

enum Flag : uint8_t {
    kForward = 1,   // a member's notice of this poster is forwarded to the authority
    kEntry = 2,     // forwarded from the poster's entry (it never reaches the notifier on a member: the visitor skip)
    kLasting = 4,   // a record may arm after the post: an unaccepted post is made again after a quest step or an area entry (the
                    // intents' retire rules 1 and 2); without it the post is made once and the intent retires
    kDedupe = 8,    // the authority drops a member's notice that it posted for the same member with the same arguments this recently
    kLocal = 32,    // per player: a record its notice queues runs on every process, with no claim (pkp_coop_claims.cpp)
};

struct Row {
    const char* name;      // "ended scene"
    uint64_t entry;        // the poster's entry (main offset)
    uint64_t ret;          // the return address of its notifier call
    uint8_t kind;          // the notice kind it writes
    uint8_t list;          // the trigger list's index (SC + kContentsLists + list * kContentsListSize; the notifier's x1)
    uint8_t flags;
    double gap;            // a member forwards at most one notice of the row per this many seconds (0: all)
    uint32_t leaf;         // the contents condition leaf that reads the payload (0: none known: any live record of the list counts)
    int8_t l8, l12, l16;   // the argument the leaf compares at +8, +12 (u16) and +16 (the mode, 1 = any): -1 none
    uint8_t nargs;
    Arg args[kMaxArgs];    // in the poster's call order (x1, x2, x3)
    const char* why;       // a row that is not forwarded: why not
};

size_t count();
const Row& row(size_t i);
// The row of the poster whose notifier call returns at ret (a main offset), or its entry; the row's index, or -1.
int by_ret(uint64_t ret);
int by_entry(uint64_t entry);
uint64_t list_offset(const Row& r);   // SC + this
// A notice kind whose posters are per player (kLocal): its records act on the process's own player (a stage entry's warps).
bool local_kind(uint32_t kind);

// One forwarded notice's arguments in an intent's a and b, and back (false: a row that is not forwarded, or a value past its bound).
void pack(int row, const uint32_t v[kMaxArgs], uint32_t* a, uint32_t* b);
bool unpack(uint32_t a, uint32_t b, int* row, uint32_t v[kMaxArgs]);

// What the authority looks for in the row's list to know a record waits on this notice (pkp_coop_intents.cpp).
struct Leaf {
    uint64_t list = 0;
    uint32_t kind = 0;
    uint32_t arg8 = 0, arg12 = 0, arg16 = 0;
    bool has12 = false, has16 = false;
};
Leaf leaf_of(uint32_t a, uint32_t b);

}  // namespace nxrt::games::pkp::coop::posters
