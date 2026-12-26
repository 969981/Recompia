// SPDX-License-Identifier: GPL-3.0-or-later
// os_font_dirs.h: the folders the system keeps its fonts in, the system's own first, the player's after it. They may not exist.
#pragma once

#include <cstdlib>
#include <filesystem>
#include <vector>

namespace nxrt::os {

inline std::vector<std::filesystem::path> font_dirs() {
    namespace fs = std::filesystem;
    std::vector<fs::path> dirs;
    [[maybe_unused]] auto below = [&](const char* variable, const char* folder) {
        if (const char* base = std::getenv(variable); base && *base) dirs.push_back(fs::path(base) / folder);
    };
#if defined(_WIN32)
    below("SystemRoot", "Fonts");
    below("LOCALAPPDATA", "Microsoft/Windows/Fonts");
#elif defined(__ANDROID__)
    dirs.emplace_back("/system/fonts");
#elif defined(__APPLE__)
    dirs.emplace_back("/System/Library/Fonts");
    dirs.emplace_back("/Library/Fonts");
    below("HOME", "Library/Fonts");
#else
    dirs.emplace_back("/usr/share/fonts");
    dirs.emplace_back("/usr/local/share/fonts");
    dirs.emplace_back("/run/current-system/sw/share/X11/fonts");   // NixOS
    below("HOME", ".local/share/fonts");
    below("HOME", ".fonts");
#endif
    return dirs;
}

}  // namespace nxrt::os
