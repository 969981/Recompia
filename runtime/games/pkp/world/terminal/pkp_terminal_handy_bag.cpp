// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: the player's answer to "Always Display Handy Bag" (pkp_terminal_handy_bag.h).
#include "world/terminal/pkp_terminal_handy_bag.h"

#include <optional>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/terminal/pkp_terminal_own_file.h"
#include "world/terminal/pkp_terminal_wall.h"

namespace nxrt::games::pkp::world::terminal::handy_bag {
namespace {

namespace L = layout;
using proto::kTag;

constexpr const char* kKey = "handy_bag";

// Game thread.
uint64_t g_base = 0;
std::optional<bool> g_kept;    // the answer on this PC, none while the player never gave one in co-op
std::optional<bool> g_shown;   // the save's while a world is up

const char* word(bool on) { return on ? "always shown" : "not always shown"; }

}  // namespace

void start(uint64_t base) {
    g_base = L::kHandyBagBit ? base : 0;
    g_shown.reset();
    g_kept.reset();
    if (!g_base) return;
    const std::optional<std::string> line = own_file::get(kKey);
    if (line && (*line == "0" || *line == "1")) g_kept = *line == "1";
}

void stop() { g_base = 0; }

void game_frame(bool stage_up) {
    if (!g_base) return;
    const uint64_t root = stage_up ? guest::deref(g_base + L::kSaveRoot) : 0;
    uint32_t flags = 0;
    if (!root || !guest::read(root + L::kHandyBagWord, flags)) {
        g_shown.reset();
        return;
    }
    const bool on = (flags & L::kHandyBagBit) != 0;
    if (!g_shown) {   // a world came up, with the bit of the server's save
        g_shown = on;
        if (g_kept && *g_kept != on) {
            const uint32_t now = flags ^ L::kHandyBagBit;
            const uint8_t byte = static_cast<uint8_t>(now >> 8);
            if (wall::write_save(root, L::kHandyBagWord + 1, &byte, 1)) g_shown = *g_kept;
        }
        NXLOG_I(kTag, "handy bag: the world came with %s, this player's own choice is %s: now %s", word(on), g_kept ? word(*g_kept) : "not made yet",
                word(*g_shown));
        return;
    }
    if (on == *g_shown) return;
    g_shown = on;
    g_kept = on;
    const bool kept = own_file::set({{kKey, on ? "1" : "0"}});
    NXLOG_I(kTag, "handy bag: the player chose %s, %s on this PC (flags 0x%08x)", word(on), kept ? "kept" : "NOT kept", flags);
}

}  // namespace nxrt::games::pkp::world::terminal::handy_bag
