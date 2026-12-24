// SPDX-License-Identifier: GPL-3.0-or-later
// The one policy table for the game's own online messages, shared by server and client. The message itself (class, size, reader,
// writer, receiver) always comes from the game's registry (pkp_world_net_codec); this table says what co-op admits:
//   direction   who may send it; a message that arrives the other way is refused
//   open kinds  which of its sub-kinds the server runs (a type without sub-kinds has kind 0)
//   sender      where the sending player is written, always from the authenticated connection
//   relay       after the server's receiver accepted it, the other players get it too (in the game each player sends it to all)
//   covered     for a closed host message: the co-op path that carries its result, so not sending it loses nothing
//   why         for a closed type or kind: the reason, given in the log, the ledger and the refusal
// Every type of the game has a row. The server's own switches (server.toml closed_messages, a failed codec check) close rows for a
// test run; the client gets the difference in its Welcome, so the two sides cannot disagree. Threads: any (set before players join).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct Ctx;

namespace nxrt::games::pkp::world::msg_policy {

enum Direction : uint8_t { kNone = 0, kToServer = 1, kToClient = 2, kBoth = 3 };

// How the sending player is written into a message. The game trusts these fields, and its own receive path never fills them in.
enum class Sender : uint8_t { None, Member, Actor };   // Member: u8 seat. Actor: u16 network actor number of that seat.

inline constexpr uint64_t kAllKinds = ~0ull;

struct Row {
    uint32_t type = 0;
    Direction direction = kNone;
    uint64_t kinds = 0;          // open sub-kinds, bit per kind; 0: the type is closed
    Sender sender = Sender::None;
    uint16_t sender_off = 0;
    const char* why = "";
    bool relay = false;
    const char* covered = nullptr;   // a closed host message whose result reaches every player anyway: the path that carries it
};

// A row the server closed further than the shared table does.
struct Closed {
    uint32_t type = 0;
    uint64_t kinds = 0;          // the kinds still open
};

const Row* find(uint32_t type);
bool to_server(uint32_t type);   // open in this direction for at least one kind
bool to_client(uint32_t type);
bool relayed(uint32_t type);
bool open(uint32_t type, uint32_t kind = 0);
// The sub-kind a live message carries, 0 for a type without any.
uint32_t kind_of(uint32_t type, uint64_t msg);
// The co-op path that already gives every player what this closed host message would, null when none is proven to.
const char* covered_by(uint32_t type);
// Why this type or kind is not admitted, for a log line.
std::string why_closed(uint32_t type, uint32_t kind = 0);

// Server: "Name, Name:kind, ..." (the game's message names; kind in hex) closes rows. Resets earlier switches.
void configure(const std::string& closed_messages);
// Server: what differs from the shared table. Client: takes exactly that.
std::vector<Closed> closed_here();
void apply(const std::vector<Closed>& closed);

// Every open type is built, written and read once through the game's registry. A type that fails is closed, and named in the log.
void check(::Ctx* c, uint64_t base, const char* side);
// The table as log lines: open rows with their kinds, then the closed ones with the reason.
void report(const char* side);

// Writes the authenticated seat into a message a player sent. The value the client sent is never used.
void stamp_sender(uint32_t type, uint64_t msg, unsigned slot);

}  // namespace nxrt::games::pkp::world::msg_policy
