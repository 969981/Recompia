// SPDX-License-Identifier: GPL-3.0-or-later
#include "world/terminal/pkp_terminal_leave.h"

#include <atomic>

#include "core/pkp_guest.h"
#include "core/pkp_hook_set.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/terminal/pkp_terminal_album.h"

namespace nxrt::games::pkp::world::terminal::leave {
namespace {

namespace L = layout;
constexpr const char* kTag = "world";
std::atomic<bool> g_leave{false};
bool g_leaving = false;   // game thread: from the confirmed choice until the game is closed

// The state is stored already; skipping the entry leaves the menu as it looks. The menu keeps stepping until the game closes, and its next
// state would be the failed save's message, so every later entry is skipped too.
int on_pause_entry(::Ctx* c, uint64_t, void*) {
    if (g_leaving) return 1;
    const uint64_t menu = c->x[0];
    const uint32_t state = guest::rd<uint32_t>(menu + L::kPauseMenuState);
    const uint8_t member = guest::rd<uint8_t>(menu + L::kPauseMenuMember);
    if (state != L::kPauseSaveQuit && state != L::kPauseHostQuit && state != L::kPauseGoHome) return 0;
    if (state == L::kPauseGoHome && member != 0xff) return 0;   // sending another player home: not this player's way out
    NXLOG_I(kTag, "leave: the player confirmed %s in the pause menu: the connection ends and the server saves",
            state == L::kPauseGoHome ? "Go Back Home" : "Save & Quit");
    g_leaving = true;
    g_leave.store(true, std::memory_order_release);
    return 1;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_leave.store(false, std::memory_order_release);
    g_leaving = false;
    hooks.add_entry(base + L::kPauseMenuEntry, &on_pause_entry);
}

bool take() {
    if (!g_leave.load(std::memory_order_acquire) || !album::may_leave()) return false;   // the photos first
    g_leave.store(false, std::memory_order_release);
    return true;
}

}  // namespace nxrt::games::pkp::world::terminal::leave
