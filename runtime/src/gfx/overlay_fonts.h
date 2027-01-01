// SPDX-License-Identifier: GPL-3.0-or-later
// Dear ImGui overlay: Korean, Japanese and Chinese letters, which its built-in font does not have (#1565).
#pragma once
#include <string>

struct ImFont;

namespace nxrt::gfx {

// Takes the missing letters from the fonts the system has: whoever types one of these languages has a font for it. A font is about 15 MB,
// so none is read before a text needs it, and each language is looked for once.
class SystemFonts {
public:
    // Adds what `text` needs to the overlay's font. The overlay's ImGui context is current and no ImGui frame is open.
    void cover(const std::u32string& text);

private:
    static constexpr int kLanguages = 3;
    bool tried_[kLanguages] = {};
};

}  // namespace nxrt::gfx
