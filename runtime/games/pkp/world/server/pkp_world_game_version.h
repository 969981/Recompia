// SPDX-License-Identifier: GPL-3.0-or-later
// World server: whether this game version may open the world. A newer game takes over an older world and saves it in a form the older game
// cannot read, so that only happens to a copy that says it is meant for the newer game (`game_version` in its server.toml).
#pragma once
#include <filesystem>
#include <string>

namespace nxrt::games::pkp::world::server::game_version {

// `saves`: the folder with CMNDAT.BIN and the STGDAT files. `marked`: server.toml's game_version, empty when it has none. On false,
// *error says what to do.
bool may_open(const std::filesystem::path& saves, const std::string& marked, std::string* error);

}  // namespace nxrt::games::pkp::world::server::game_version
