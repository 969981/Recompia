// SPDX-License-Identifier: GPL-3.0-or-later
// Log only: what the game's own cell writers would do for this visitor, and whether our forced role answers differ from the game's own.
// Reads the session and the edit, changes nothing. Game thread.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::terminal::writer_log {

void install(uint64_t base);

// Entry of the block writer, after our own decision (admitted: a swing or edit scope let it in). Not while the server's world is applied.
void block(const ::Ctx* c, bool admitted);

// Entry of the part writer for an add that no scope let in.
void part_add(const ::Ctx* c);

// We are about to answer a role question ourselves. native: what the game would have answered.
enum class Forced : uint8_t { BlockOnline, BlockVisitor, PartRemove, Activation };
void forced(Forced where, bool native);

// Whether the game, asked now, would send a cell edit to its host.
bool asks_host();

}  // namespace nxrt::games::pkp::world::terminal::writer_log
