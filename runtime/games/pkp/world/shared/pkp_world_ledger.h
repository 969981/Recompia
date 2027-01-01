// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the ledger of the game's own online messages, for diagnosis. Every message the
// client's game tries to send and every message the server receives, answers or sends back gets a record with its outcome, on both ends:
//   ledger side=client slot=1 key=12.c2s.34 type=RequestResourceUse/0x........ bytes=984 outcome=answered-ok ms=45.2 re=12.s2c.7 why="..."
// key is <stream epoch>.<direction>.<sequence> and is the same text in the server's and the client's log, so the two join on it. A
// message that never got a sequence has a number of its own end instead (12.c2s.L5). Diagnostics only: nothing here changes what is sent,
// admitted or applied, and nothing here calls the game.
//   lines     every record is a log line. A message, outcome and player that floods is limited; the lines left out are counted.
//   summary   counts by type and outcome, every kSummarySeconds while they change and at the end of a player's session.
//   survival  the last kKeepSeconds are kept in memory and go into the crash report and the freeze dump; tick() flushes the log once a
//             second, so a killed or hung process loses at most that much.
// Threads: any. The lock is a leaf (nothing else is taken under it but the log's own).
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace nxrt::games::pkp::world::ledger {

inline constexpr unsigned kUnseated = 0xff;
inline constexpr double kKeepSeconds = 300.0;
inline constexpr double kSummarySeconds = 60.0;
inline constexpr double kAnswerSeconds = 10.0;   // no answer for this long: the request is recorded as never answered

enum class Side : uint8_t { Client, Server };
enum class Outcome : uint8_t {
    Received,           // arrived (server: before the game thread has it)
    Sent,               // handed to the link; the type has no native reply, or this is a reply or a host message
    Asked,              // handed to the link, a native reply is expected
    Handled,            // the native receiver took it; the type has no native reply
    AnsweredOk,         // the native reply says yes
    AnsweredRefused,    // the native reply or receiver says no
    Answered,           // a native reply came whose result this build does not read
    RefusedByGate,      // our own admission refused it before the native receiver
    UnknownType,        // this end has no way to run the type
    NoAnswer,           // never answered within kAnswerSeconds
    ToldOkDropped,      // the game was told the send worked, or ignores the result, and the message was dropped
    ToldFailed,         // not sent, and the game was told so and handles it
    Lost,               // was accepted for sending or dispatch and then dropped (a queue cleared, the link refused it)
    CoveredElsewhere,   // closed on purpose: another co-op path carries the same result (msg_policy::covered_by names it)
    kCount
};
const char* outcome_name(Outcome o);

struct Event {
    unsigned slot = kUnseated;        // the player (server: the seat; client: its own)
    bool c2s = true;          // direction: client to server
    uint32_t type = 0;        // native type hash; 0 when the message was not read
    uint64_t epoch = 0;
    uint32_t seq = 0;         // the tunnel's sequence, 0: never got one
    uint32_t reply_to = 0;    // the request sequence this one answers
    int bytes = -1;           // payload, -1: not known (never serialized)
    Outcome outcome = Outcome::Sent;
    std::string why;
};

const char* type_name(uint32_t type);     // the game's own name, "unknown"
uint32_t reply_type(uint32_t type);       // the native reply of a request type, 0 for none

void start(Side side);                    // resets the counts and registers the crash and freeze section
void begin(unsigned slot, uint32_t session, const std::string& who);   // a player's session starts
void end(unsigned slot, const char* why);                              // its summary; what still waits is recorded as lost

void record(const Event& e);
// A request that something must still settle: recorded, and timed until close() or answered(); never settled: NoAnswer.
void open(const Event& e);
// Settles an open request with `e.outcome` (found by slot, epoch, direction and seq) and adds the time it took.
void close(const Event& e);
// The reply `reply` (its direction, seq and reply_to) travelled: settles the request with the result when one is still open, and records
// the reply itself. ok: what the reply says, empty when it cannot be read.
void answered(const Event& reply, std::optional<bool> ok);
// Every open request of the player whose epoch is not `keep_epoch` is recorded as lost.
void abandon(unsigned slot, uint64_t keep_epoch, const char* why);

void tick();                              // any one thread, often: answer deadlines, periodic summaries, the log flush
// Server main thread: one dump of the ledger when the game thread's tick count stops moving for kStallSeconds.
inline constexpr double kStallSeconds = 15.0;
void watch(uint64_t game_ticks);
std::vector<std::string> tail(unsigned slot, size_t n);   // the player's newest records, oldest first

}  // namespace nxrt::games::pkp::world::ledger
