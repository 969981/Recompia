// SPDX-License-Identifier: GPL-3.0-or-later
// The game's own way of saying no. A player's request that has a native reply never ends in silence: whoever stops it (the policy, a co-op
// check, a full queue, a deadline, a receiver that did not answer) builds the reply the game's receiver would have sent for a refusal, and
// the asking game unlocks through its own code. Both ends use it: the server for what it refuses, the client for what it never sent or
// what was never answered. The refused reply's fields are pkp_layout.h kNetRefusals. Game thread only.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct Ctx;

namespace nxrt::games::pkp::world::msg_refusal {

struct Reply {
    uint32_t type = 0;
    std::vector<uint8_t> payload;
};

enum class Result : uint8_t {
    Built,
    NotWaited,   // the type has no reply, or this request says nobody waits for one
    Failed,      // *why
};

// msg: the request as a live message of the game.
Result build(::Ctx* c, uint64_t base, uint32_t type, uint64_t msg, Reply* out, std::string* why);
// The same from a request's bytes.
Result build(::Ctx* c, uint64_t base, uint32_t type, const std::vector<uint8_t>& payload, Reply* out, std::string* why);

// Builds every refusal once from an empty request and reads it back with the game's reader; failures are logged by name.
void check(::Ctx* c, uint64_t base, const char* side);

}  // namespace nxrt::games::pkp::world::msg_refusal
