// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer for recompia-server: headless dedicated world server. Registers only save_uuid, job_spin, and kServerFeature.
#include "core/pkp_game.h"
#include "core/pkp_feature.h"
#include "core/pkp_job_spin.h"
#include "core/pkp_layout.h"
#include "core/pkp_save_uuid.h"
#include "world/server/program/pkp_server_feature.h"

#include <array>
#include <cstring>

#include "play_game.h"
#include "play_types.h"

namespace nxrt::games::pkp {
namespace {

constexpr std::array<const Feature*, 3> kFeatures = {
    &kSaveUuidFeature,
    &kJobSpinFeature,
    &kServerFeature,
};

struct Registry {
    HookSet sets[kFeatures.size()];
    HookSet tick;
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

void remove_all() {
    Registry& r = reg();
    r.tick.clear();
    for (size_t i = kFeatures.size(); i-- > 0;) {
        r.sets[i].clear();
        if (kFeatures[i]->remove) kFeatures[i]->remove();
    }
    r.installed = false;
}

const play::GamePlay& game_play() {
    static const play::GamePlay t = [] {
        play::GamePlay p;
        p.frame_update = layout::kFrameUpdate;
        p.install = &install_all;
        p.remove = &remove_all;
        p.frame = &frame_all;
        return p;
    }();
    return t;
}

}  // namespace

const game::Info& full_info() {
    static const game::Info info = [] {
        game::Info g = core_info();
        g.play = &game_play();
        return g;
    }();
    return info;
}

}  // namespace nxrt::games::pkp

void nxrt_register_game_pkp() { nxrt::game::set_current(&nxrt::games::pkp::full_info()); }
