// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: the player's own small file on this PC (world_identity.ini): who the player is and how they like their screen. Lines of
// `key=value`. Nothing of the world is in it. Any thread.
#pragma once
#include <initializer_list>
#include <optional>
#include <string>
#include <utility>

namespace nxrt::games::pkp::world::terminal::own_file {

inline constexpr const char* kName = "world_identity.ini";

std::optional<std::string> get(const std::string& key);
// Sets these lines and keeps every other one. False when the file could not be written (logged).
bool set(std::initializer_list<std::pair<std::string, std::string>> lines);

}  // namespace nxrt::games::pkp::world::terminal::own_file
