// SPDX-License-Identifier: GPL-3.0-or-later
// The mods' shapes (nxrt/mod_draw.h).
#include "nxrt/mod_draw.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace nxrt::mod_draw {
namespace {

using Clock = std::chrono::steady_clock;

struct Shape {
    enum Kind : uint8_t { kLine, kRect, kText } kind;
    uint32_t rgba;
    float a, b, c, d, w;   // line: x0 y0 x1 y1 width; rect: x y w h; text: x y, w = its size
    std::string text;
};

// A game that stopped making frames (a loading screen, a pause in the debugger) must not leave a mod's shapes on the screen.
constexpr auto kStale = std::chrono::milliseconds(500);

// Two locks, never held together, so that a mod adding a shape does not wait for the presenting thread.
std::mutex g_next_mu;
std::vector<Shape> g_next;             // being collected
std::mutex g_shown_mu;
std::vector<Shape> g_shown;            // on the picture
Clock::time_point g_shown_at;
std::vector<Shape> g_passing;          // next_frame() only: from one list to the other, keeps its room
std::atomic<bool> g_any{false};        // g_shown is not empty: active() without the lock

std::atomic<bool (*)()> g_game_active{nullptr};
std::atomic<void (*)(gfx::OverlayCanvas&)> g_game_draw{nullptr};

void add(Shape s) {
    std::lock_guard lk(g_next_mu);
    g_next.push_back(std::move(s));
}

bool game_active() {
    bool (*active)() = g_game_active.load(std::memory_order_acquire);
    return active && g_game_draw.load(std::memory_order_acquire) && active();
}

bool active() { return g_any.load(std::memory_order_relaxed) || game_active(); }

void draw_shapes(gfx::OverlayCanvas& c) {
    const float kx = c.width() / 1920.f, ky = c.height() / 1080.f;
    const float k = std::min(kx, ky);   // sizes: a picture that is not 16:9 must not push text out of its box
    std::lock_guard lk(g_shown_mu);
    if (Clock::now() - g_shown_at >= kStale) return;
    for (const Shape& s : g_shown) {
        switch (s.kind) {
            case Shape::kLine: c.line_px(s.a * kx, s.b * ky, s.c * kx, s.d * ky, s.rgba, s.w * k); break;
            case Shape::kRect: c.fill(s.a * kx, s.b * ky, (s.a + s.c) * kx, (s.b + s.d) * ky, s.rgba); break;
            case Shape::kText: c.text_sized(s.a * kx, s.b * ky, s.w * k, s.rgba, s.text.c_str()); break;
        }
    }
}

void draw(gfx::OverlayCanvas& c) {
    if (g_any.load(std::memory_order_relaxed)) draw_shapes(c);
    if (game_active()) g_game_draw.load(std::memory_order_acquire)(c);
}

}  // namespace

void line(float x0, float y0, float x1, float y1, float width, uint32_t rgba) { add({Shape::kLine, rgba, x0, y0, x1, y1, width, {}}); }
void rect(float x, float y, float w, float h, uint32_t rgba) { add({Shape::kRect, rgba, x, y, w, h, 0.f, {}}); }
void text(float x, float y, float size, uint32_t rgba, const char* s) { add({Shape::kText, rgba, x, y, 0.f, 0.f, size, s}); }

void next_frame() {
    g_passing.clear();
    {
        std::lock_guard lk(g_next_mu);
        g_passing.swap(g_next);
    }
    std::lock_guard lk(g_shown_mu);
    g_shown.swap(g_passing);
    g_shown_at = Clock::now();
    g_any.store(!g_shown.empty(), std::memory_order_relaxed);
}

gfx::GameLayer layer(const gfx::GameLayer& game) {
    g_game_active.store(game.active, std::memory_order_release);
    g_game_draw.store(game.draw, std::memory_order_release);
    return {&active, &draw};
}

}  // namespace nxrt::mod_draw
