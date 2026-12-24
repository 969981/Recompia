// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::trace {
// Negative slot denotes the local client. The server keeps each player's history separate.
constexpr int client = -1;
void begin(int slot, uint32_t session, unsigned player);
void event(int slot, const char* format, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;
// Normal activity log plus the incident history.
void activity(int slot, const char* format, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 2, 3)))
#endif
    ;
void command(int slot, const char* phase, const proto::Intent& in);
void command(int slot, const char* phase, const proto::RawInput& in);
void timeline_target(int slot, uint64_t action, int acting_slot, uint64_t execution);
void report(int slot, const char* reason);
}  // namespace nxrt::games::pkp::world::trace
