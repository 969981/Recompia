// SPDX-License-Identifier: GPL-3.0-or-later
// The game's 2D shown or hidden (nxrt/ui_layer.h): the latest request, and a photo being taken.
#include "nxrt/ui_layer.h"

#include <atomic>

#include "nxrt/game.h"
#include "nxrt/game_render.h"

namespace nxrt::ui_layer {

namespace {
constexpr uint8_t kAsked = 1, kShot = 2;
std::atomic<uint8_t> g_hidden{0};   // who hides it: kAsked set_visible, kShot leave_out
void put(uint8_t who, bool on) { on ? g_hidden.fetch_or(who, std::memory_order_relaxed) : g_hidden.fetch_and(static_cast<uint8_t>(~who), std::memory_order_relaxed); }
}  // namespace

bool supported() {
    const game::Render* r = game::info().render;
    return r && r->ui_after_picture;
}

void set_visible(bool v) {
    if (!v && !supported()) return;
    put(kAsked, !v);
}

void leave_out(bool on) {
    if (!on || supported()) put(kShot, on);
}

bool hidden() { return g_hidden.load(std::memory_order_relaxed) != 0; }

}  // namespace nxrt::ui_layer
