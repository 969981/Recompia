// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: the name of the free-build town (pkp_terminal_town_name.h).
#include "world/terminal/pkp_terminal_town_name.h"

#include <algorithm>
#include <array>
#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_language.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/terminal/pkp_terminal_tunnel_session.h"

namespace nxrt::games::pkp::world::terminal::town_name {
namespace {

namespace L = layout;
using proto::kTag;

using Entry = std::array<char, L::kAreaNameLanguage + 4>;   // the name, then its language: the same in the world's data and in the record

uint64_t g_base = 0;
Entry g_copied{};         // the world's entry the record was last filled from
bool g_filled = false;    // in this session

void fill(const Entry& e, const char* from) {
    const uint64_t nm = guest::deref(g_base + L::kNetManager);
    if (!nm || !guest::ok(nm + L::kNetTownName, e.size())) return;
    std::memcpy(reinterpret_cast<void*>(nm + L::kNetTownName), e.data(), e.size());
    uint32_t lang = 0;
    std::memcpy(&lang, e.data() + L::kAreaNameLanguage, sizeof lang);
    NXLOG_I(kTag, "town name: \"%.*s\", language %u, %s%s", static_cast<int>(L::kAreaNameBytes - 1), e.data(), lang, from,
            lang < language::kCount ? "" : ": the game shows no name in such a language");
}

}  // namespace

void start(uint64_t base) {
    g_base = base;
    g_filled = false;
}

void game_frame() {
    if (!g_base || !L::kNetTownName) return;
    if (!tunnel_session::active()) {
        g_filled = false;
        return;
    }
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    Entry now;
    if (!root || !guest::read(root + L::kAreaNames + L::kPaletteTown * L::kAreaNameStride, now) || (g_filled && now == g_copied)) return;
    g_copied = now;
    g_filled = true;
    fill(now, "from the world");
}

void typed(const std::string& name) {
    if (!g_base || !L::kNetTownName || name.empty() || !tunnel_session::active()) return;
    Entry e{};
    std::memcpy(e.data(), name.data(), std::min<size_t>(name.size(), L::kAreaNameBytes - 1));
    const uint32_t lang = language::index(g_base);
    std::memcpy(e.data() + L::kAreaNameLanguage, &lang, sizeof lang);
    fill(e, "typed here");
}

}  // namespace nxrt::games::pkp::world::terminal::town_name
