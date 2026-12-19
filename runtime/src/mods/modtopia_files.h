// SPDX-License-Identifier: GPL-3.0-or-later
// The files around the Modtopia core that need no running game: the embedded mappings and the record of the hook points built into the game
// library. Shared by the mods host (modtopia_host.cpp) and the Android app's plan tool (game-build/src/mod_plan_android.cpp).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace nxrt::mods::detail {

// The embedded mappings (third_party/modtopia/mappings) into dir, each file written when it is missing or its bytes differ (the launcher
// writes the same files from its own copy). When `.managed` names a Modtopia version at least as new as the built-in core, newer
// downloaded mappings are preserved and only missing files are filled in from the embedded fallback. Returns what could not be written.
std::vector<std::string> write_mappings(const std::string& dir);

// One point of game::ModHost::hooks_built: the plan's line ("modtopia hooks 1") and the lifter site that serves it.
struct BuiltPoint {
    std::string module, site;
    uint64_t offset = 0;
    int kind = 0;   // MT_HOOK_*
};
// The record's points; none when there is no such file. hash: its `# hash` (the plan it was built from). refused: lines that do not parse.
std::vector<BuiltPoint> read_built_points(const std::string& path, std::string* hash, std::vector<std::string>* refused);

}  // namespace nxrt::mods::detail
