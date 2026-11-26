// SPDX-License-Identifier: GPL-3.0-or-later
// Native touch (pkp_touch.h). Play mode hands over every finger on the picture once a frame (play_game.h GameHost::fingers: those down,
// and once each one lifted since the last call). Each finger is logged under the tag "touch" when it lands ("finger down", with its
// picture point) and when it lifts ("finger up"); a finger that landed and lifted between two frames is logged as both.
// The game's top screen of player 1 (ui/pkp_screens.h) is read in the game-frame tick (the game thread, not the main thread) and
// logged when the screen, its kind or its entry count changes ("screens: top ..."; the bag's line shows the cursor it opened with,
// a cursor move logs nothing; the count catches a bag still being built, which first reads -1). The same tick runs the pending
// direct select (ui/pkp_select.h).
#include "input/pkp_touch.h"
#include "core/pkp_settings.h"
#include "ui/pkp_screens.h"
#include "ui/pkp_select.h"

#include <algorithm>
#include <cstdio>

#include "nxrt/log.h"

namespace nxrt::games::pkp {
namespace {

constexpr const char* kTag = "touch";
constexpr size_t kMaxFingers = 16;   // play mode keeps at most 16 fingers (play_events.cpp)

struct State {
    play::GameHost* host = nullptr;
    uint64_t base = 0;
    screens::Top top{};   // the top screen last logged, and its entry count (game thread only)
    int top_count = -2;   // -2: nothing logged yet (a count reads -1 when unknown)
    bool enabled = false;
    uint64_t down[kMaxFingers] = {};   // ids of the fingers logged as down and not lifted yet
    size_t count = 0;
};
State g;

void frame(bool, double, play::GameFrame*) {
    if (!g.enabled || !g.host) return;
    play::Finger f[kMaxFingers];
    const size_t n = g.host->fingers(f, kMaxFingers);
    for (size_t i = 0; i < n; ++i) {
        const auto id = static_cast<unsigned long long>(f[i].id);
        uint64_t* const end = g.down + g.count;
        uint64_t* at = std::find(g.down, end, f[i].id);
        if (at == end) {
            NXLOG_I(kTag, "finger down id=%llu u=%.3f v=%.3f", id, f[i].u, f[i].v);
            if (f[i].down && g.count < kMaxFingers) g.down[g.count++] = f[i].id;
        } else if (!f[i].down) {
            *at = g.down[--g.count];
        }
        if (!f[i].down) NXLOG_I(kTag, "finger up id=%llu", id);
    }
}

void top_line(const screens::Top& t, int n, char* out, size_t size) {
    switch (t.kind) {
        case screens::Kind::None: std::snprintf(out, size, "none"); break;
        case screens::Kind::Bag:
            std::snprintf(out, size, "bag sel %d count %d", screens::selected(screens::selector(t.screen, 0)), n);
            break;
        case screens::Kind::MainMenu: std::snprintf(out, size, "main_menu"); break;
        case screens::Kind::Talk: std::snprintf(out, size, "talk"); break;
        case screens::Kind::Requests: std::snprintf(out, size, "requests"); break;
        case screens::Kind::Dlc: std::snprintf(out, size, "dlc"); break;
        case screens::Kind::Tips: std::snprintf(out, size, "tips"); break;
        case screens::Kind::Other: std::snprintf(out, size, "other cls 0x%x", t.cls); break;
    }
}

void game_frame(::Ctx* c) {
    if (!g.enabled) return;
    select::tick(c, g.base);
    const screens::Top t = screens::top(g.base, 0);
    const int n = t.kind == screens::Kind::Bag ? screens::count(screens::selector(t.screen, 0)) : -1;
    if (t.screen == g.top.screen && t.kind == g.top.kind && n == g.top_count) return;
    g.top = t;
    g.top_count = n;
    char line[64];
    top_line(t, n, line, sizeof line);
    NXLOG_I(kTag, "screens: top %s", line);
}

void install(const FeatureInstall& in) {
    g.host = in.host;
    g.base = in.base;
    g.enabled = settings::get_bool(settings::Key::NativeTouch);
    NXLOG_I(kTag, "native touch: %s", g.enabled ? "on" : "off");
}

void remove() { g = {}; }

}  // namespace

const Feature kTouchFeature = {.name = "touch", .install = &install, .remove = &remove, .frame = &frame, .game_frame = &game_frame};

}  // namespace nxrt::games::pkp
