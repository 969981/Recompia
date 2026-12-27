// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: small states of the world that the game's host tells its visitors by an event of their own: which events of the calendar run,
// the day's offering, the party, the honey, brightness and humidity, the players' home and its comfort, and polished objects. The host's writer makes the bytes, the visitor's
// reader puts them where a visitor's game looks for them. That is not where the host has them, so the shared save bytes do not reach it.
// Game thread only.
#pragma once
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "core/pkp_layout.h"

struct Ctx;

namespace nxrt::games::pkp::world::state_events {

inline constexpr uint32_t kSingles = 8;
inline constexpr uint32_t kRows = kSingles * layout::kStateRows + layout::kPolishedRows;   // of all kinds together

uint32_t rows(uint8_t event);       // 0: not one of these
const char* name(uint8_t event);
std::pair<uint8_t, uint16_t> at(uint32_t i);      // i < kRows -> event and row
uint32_t index(uint8_t event, uint32_t row);      // and back
bool write_event(::Ctx* c, uint64_t base, uint8_t event, uint16_t row, std::vector<uint8_t>* out);
bool read_event(::Ctx* c, uint64_t base, uint8_t event, uint16_t row, const std::vector<uint8_t>& bytes);
std::string text(uint8_t event, const std::vector<uint8_t>& bytes);   // for the log, without what names a player

}  // namespace nxrt::games::pkp::world::state_events
