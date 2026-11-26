// SPDX-License-Identifier: GPL-3.0-or-later
// Native touch (pkp_touch.h). Play mode hands over every finger on the picture once a frame (play_game.h GameHost::fingers: those down,
// and once each one lifted since the last call). Each finger is logged under the tag "touch" when it lands ("finger down", with its
// picture point) and when it lifts ("finger up"); a finger that landed and lifted between two frames is logged as both.
#include "input/pkp_touch.h"
#include "core/pkp_settings.h"

#include <algorithm>

#include "nxrt/log.h"

namespace nxrt::games::pkp {
namespace {

constexpr const char* kTag = "touch";
constexpr size_t kMaxFingers = 16;   // play mode keeps at most 16 fingers (play_events.cpp)

struct State {
    play::GameHost* host = nullptr;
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

void install(const FeatureInstall& in) {
    g.host = in.host;
    g.enabled = settings::get_bool(settings::Key::NativeTouch);
    NXLOG_I(kTag, "native touch: %s", g.enabled ? "on" : "off");
}

void remove() { g = {}; }

}  // namespace

const Feature kTouchFeature = {.name = "touch", .install = &install, .remove = &remove, .frame = &frame};

}  // namespace nxrt::games::pkp
