// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer for recompia-world: clean-room terminal client. Registers only port features (display, input, upscalers, audio) and
// kTerminalClientFeature — zero solo gameplay mods, zero legacy world/client/ hacks, zero world/server/ code.
#include "core/pkp_game.h"
#include "core/pkp_feature.h"
#include "core/pkp_job_spin.h"
#include "core/pkp_layout.h"
#include "core/pkp_save_uuid.h"
#include "input/pkp_kbm.h"
#include "input/pkp_play.h"
#include "render/pkp_loading_backdrop.h"
#include "render/pkp_quality.h"
#include "render/pkp_shoulder_camera.h"
#include "render/pkp_taa.h"
#include "world/terminal/pkp_terminal_feature.h"

#include <algorithm>
#include <array>
#include <cstring>

#include "play_game.h"
#include "play_types.h"

namespace nxrt::games::pkp {
namespace {

constexpr std::array<const Feature*, 9> kFeatures = {
    &kSaveUuidFeature,
    &kPlayFeature,
    &kKbmFeature,
    &kLoadingBackdropFeature,
    &kQualityFeature,
    &kJobSpinFeature,
    &kTaaFeature,
    &kShoulderCameraFeature,
    &kTerminalClientFeature,
};

struct Registry {
    HookSet sets[kFeatures.size()];
    HookSet tick;
    bool render_installed = false;
    bool installed = false;
};

Registry& reg() {
    static Registry r;
    return r;
}

int hook_game_frame(::Ctx* c, uint64_t, void*) {
    for (const Feature* f : kFeatures)
        if (f->game_frame) f->game_frame(c);
    return 0;
}

void install_render_all(uint64_t base, const play::DisplaySettings& d, int window_w, int window_h) {
    Registry& r = reg();
    if (r.render_installed) return;
    for (size_t i = 0; i < kFeatures.size(); ++i)
        if (kFeatures[i]->install_render) kFeatures[i]->install_render(base, d, window_w, window_h, r.sets[i]);
    r.render_installed = true;
}

void install_all(uint64_t base, play::GameHost* host, const play::Settings& s) {
    Registry& r = reg();
    if (r.installed) return;
    r.tick.add_mid(base + layout::kFrameStep, &hook_game_frame);
    for (size_t i = 0; i < kFeatures.size(); ++i)
        if (kFeatures[i]->install) kFeatures[i]->install(FeatureInstall{base, host, s, r.sets[i]});
    r.installed = true;
}

void frame_all(bool in_game, double step_seconds, play::GameFrame* out) {
    for (const Feature* f : kFeatures)
        if (f->frame) f->frame(in_game, step_seconds, out);
}

void settings_changed_all(const play::Settings& s) {
    for (const Feature* f : kFeatures)
        if (f->settings_changed) f->settings_changed(s);
}

void remove_all() {
    Registry& r = reg();
    r.tick.clear();
    for (size_t i = kFeatures.size(); i-- > 0;) {
        r.sets[i].clear();
        if (kFeatures[i]->remove) kFeatures[i]->remove();
    }
    r.installed = r.render_installed = false;
}

bool layer_on(const Feature* f) { return f->overlay_active && f->overlay_draw && f->overlay_active(); }
bool overlay_active_all() { return std::any_of(kFeatures.begin(), kFeatures.end(), layer_on); }
void overlay_draw_all(gfx::OverlayCanvas& c) {
    for (const Feature* f : kFeatures)
        if (layer_on(f)) f->overlay_draw(c);
}

void status_all(char* buf, size_t n) {
    if (!n) return;
    buf[0] = 0;
    for (const Feature* f : kFeatures) {
        if (!f->status_text) continue;
        const size_t k = std::strlen(buf);
        if (k + 1 < n) f->status_text(buf + k, n - k);
    }
}

const play::GamePlay& game_play() {
    static const play::GamePlay t = [] {
        play::GamePlay p;
        p.frame_update = layout::kFrameUpdate;
        p.display_options = play::kDisplayOptQuality;
        p.quality_preset = &quality_preset;
        p.install_render = &install_render_all;
        p.install = &install_all;
        p.remove = &remove_all;
        p.frame = &frame_all;
        p.settings_changed = &settings_changed_all;
        p.display_live = &play_display_live;
        p.display_hook_calls = &play_display_calls;
        p.status_text = &status_all;
        p.overlay_layer = {&overlay_active_all, &overlay_draw_all};
        return p;
    }();
    return t;
}

}  // namespace

const game::Info& full_info() {
    static const game::Info info = [] {
        game::Info g = core_info();
        g.play = &game_play();
        g.render = &render_info();
        return g;
    }();
    return info;
}

}  // namespace nxrt::games::pkp

void nxrt_register_game_pkp() { nxrt::game::set_current(&nxrt::games::pkp::full_info()); }
