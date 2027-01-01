// SPDX-License-Identifier: GPL-3.0-or-later
#include "overlay_fonts.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <system_error>
#include <vector>

#include <imgui.h>

#include "../os/os_font_dirs.h"
#include "nxrt/log.h"

namespace nxrt::gfx {
namespace {

namespace fs = std::filesystem;

enum Language { kKorean, kJapanese, kChinese };

// A font file by its lower case name, and the font in it (a .ttc holds several).
struct Candidate {
    const char* file;
    int index;
};

// Best first: the fonts Windows, macOS, Android and the Linux distributions come with.
const std::vector<Candidate>& candidates(Language language) {
    static const std::vector<Candidate> korean = {
        {"malgun.ttf", 0}, {"applesdgothicneo.ttc", 0}, {"notosanscjk-regular.ttc", 1}, {"notosanscjkkr-regular.otf", 0},
        {"notosanskr-regular.otf", 0}, {"notosanskr-regular.ttf", 0}, {"nanumgothic.ttf", 0}, {"nanumbarungothic.ttf", 0},
        {"sourcehansanskr-regular.otf", 0}, {"undotum.ttf", 0}, {"notosanskr[wght].ttf", 0}, {"droidsansfallbackfull.ttf", 0},
        {"arial unicode.ttf", 0}};
    static const std::vector<Candidate> japanese = {
        {"yugothm.ttc", 0}, {"meiryo.ttc", 0}, {"msgothic.ttc", 0}, {"notosanscjk-regular.ttc", 0}, {"notosanscjkjp-regular.otf", 0},
        {"notosansjp-regular.otf", 0}, {"notosansjp-regular.ttf", 0}, {"sourcehansansjp-regular.otf", 0}, {"ipagp.ttf", 0}, {"ipag.ttf", 0},
        {"takaogothic.ttf", 0}, {"vl-gothic-regular.ttf", 0}, {"notosansjp[wght].ttf", 0}, {"droidsansfallbackfull.ttf", 0},
        {"arial unicode.ttf", 0}};
    static const std::vector<Candidate> chinese = {
        {"msyh.ttc", 0}, {"msjh.ttc", 0}, {"simsun.ttc", 0}, {"notosanscjk-regular.ttc", 2}, {"notosanscjksc-regular.otf", 0},
        {"notosanssc-regular.otf", 0}, {"notosanssc-regular.ttf", 0}, {"notosanstc-regular.otf", 0}, {"notosanstc-regular.ttf", 0},
        {"sourcehansanscn-regular.otf", 0}, {"wqy-microhei.ttc", 0}, {"wqy-zenhei.ttc", 0}, {"notosanssc[wght].ttf", 0},
        {"droidsansfallbackfull.ttf", 0}, {"arial unicode.ttf", 0}};
    return language == kKorean ? korean : language == kJapanese ? japanese : chinese;
}

const char* name_of(Language language) { return language == kKorean ? "Korean" : language == kJapanese ? "Japanese" : "Chinese"; }

std::string utf8(const fs::path& p) {
    const std::u8string s = p.u8string();
    return {s.begin(), s.end()};
}

// Every font file of the system, by its lower case name. Read once, when the first font is needed.
const std::map<std::string, std::string>& installed() {
    static const std::map<std::string, std::string> files = [] {
        std::map<std::string, std::string> found;
        for (const fs::path& dir : os::font_dirs()) {
            std::error_code ec;
            fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied | fs::directory_options::follow_directory_symlink, ec);
            for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                std::string name = utf8(it->path().filename());
                std::transform(name.begin(), name.end(), name.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
                found.emplace(std::move(name), utf8(it->path()));
            }
        }
        return found;
    }();
    return files;
}

bool is_hangul(char32_t c) { return (c >= 0x1100 && c <= 0x11FF) || (c >= 0x3130 && c <= 0x318F) || (c >= 0xAC00 && c <= 0xD7A3); }
bool is_kana(char32_t c) { return (c >= 0x3041 && c <= 0x30FF) || (c >= 0xFF66 && c <= 0xFF9F); }
bool is_east_asian(char32_t c) {
    return is_hangul(c) || (c >= 0x2E80 && c <= 0x9FFF) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFF00 && c <= 0xFFEF);
}

bool lacks(ImFont* font, const std::u32string& text) {
    return std::any_of(text.begin(), text.end(), [&](char32_t c) { return is_east_asian(c) && !font->IsGlyphInFont(static_cast<ImWchar>(c)); });
}

bool add_font(ImFont* font, Language language) {
    const auto& files = installed();
    for (const Candidate& c : candidates(language)) {
        const auto file = files.find(c.file);
        if (file == files.end()) continue;
        ImFontConfig config;
        config.MergeMode = true;
        config.DstFont = font;
        config.FontNo = static_cast<ImU32>(c.index);
        config.Flags |= ImFontFlags_NoLoadError;
        if (ImGui::GetIO().Fonts->AddFontFromFileTTF(file->second.c_str(), 0.f, &config)) {
            NXLOG_I("overlay", "%s letters from %s", name_of(language), file->second.c_str());
            return true;
        }
        NXLOG_W("overlay", "%s could not be read as a font", file->second.c_str());
    }
    NXLOG_W("overlay", "no %s font on this system: its letters show as '?'", name_of(language));
    return false;
}

}  // namespace

void SystemFonts::cover(const std::u32string& text) {
    ImFont* font = ImGui::GetIO().Fonts->Fonts[0];
    if (!lacks(font, text)) return;
    // Chinese characters alone do not tell the language, Hangul and kana do. The first font added draws what several of them have.
    const bool hangul = std::any_of(text.begin(), text.end(), is_hangul), kana = std::any_of(text.begin(), text.end(), is_kana);
    std::vector<Language> order;
    if (hangul) order.push_back(kKorean);
    if (kana) order.push_back(kJapanese);
    for (const Language l : {kChinese, kJapanese, kKorean})
        if (std::find(order.begin(), order.end(), l) == order.end()) order.push_back(l);
    for (const Language l : order) {
        if (tried_[l]) continue;
        tried_[l] = true;
        if (add_font(font, l) && !lacks(font, text)) return;
    }
}

}  // namespace nxrt::gfx
