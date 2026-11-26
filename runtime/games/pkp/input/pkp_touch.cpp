// SPDX-License-Identifier: GPL-3.0-or-later
// Native touch (pkp_touch.h). Play mode hands over every finger on the picture once a frame (play_game.h GameHost::fingers: those down,
// and once each one lifted since the last call). Each finger is logged under the tag "touch" when it lands ("finger down", with its
// picture point) and when it lifts ("finger up"); a finger that landed and lifted between two frames is logged as both.
// The game's top screen of player 1 (ui/pkp_screens.h) is read in the game-frame tick (the game thread, not the main thread) and
// logged when its line changes ("screens: top ..."; the bag's line carries its cursor, so a cursor move logs again).
#include "input/pkp_touch.h"
#include "core/pkp_settings.h"
#include "ui/pkp_screens.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "nxrt/log.h"

namespace nxrt::games::pkp {
namespace {

constexpr const char* kTag = "touch";
constexpr size_t kMaxFingers = 16;   // play mode keeps at most 16 fingers (play_events.cpp)

struct State {
    play::GameHost* host = nullptr;
    uint64_t base = 0;
    char top[64] = {};   // the last "screens: top" line logged (game thread only)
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

void top_line(char* out, size_t n) {
    const screens::Top t = screens::top(g.base, 0);
    const uint64_t sel = screens::selector(t.screen, 0);
    switch (t.kind) {
        case screens::Kind::None: std::snprintf(out, n, "none"); break;
        case screens::Kind::Bag: std::snprintf(out, n, "bag sel %d count %d", screens::selected(sel), screens::count(sel)); break;
        case screens::Kind::MainMenu: std::snprintf(out, n, "main_menu"); break;
        case screens::Kind::Talk: std::snprintf(out, n, "talk"); break;
        case screens::Kind::Requests: std::snprintf(out, n, "requests"); break;
        case screens::Kind::Dlc: std::snprintf(out, n, "dlc"); break;
        case screens::Kind::Tips: std::snprintf(out, n, "tips"); break;
        case screens::Kind::Other: std::snprintf(out, n, "other cls 0x%x", t.cls); break;
    }
}

void game_frame(::Ctx*) {
    if (!g.enabled) return;
    char line[sizeof g.top];
    top_line(line, sizeof line);
    if (std::strcmp(line, g.top) == 0) return;
    std::memcpy(g.top, line, sizeof line);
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
