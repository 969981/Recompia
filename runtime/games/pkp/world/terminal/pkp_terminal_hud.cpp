// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client HUD overlay (pkp_terminal_hud.h).
#include "world/terminal/pkp_terminal_hud.h"

#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>

namespace nxrt::games::pkp::world::terminal::hud {
namespace {

constexpr double kCueSeconds = 2.5;

double now_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct State {
    std::mutex mu;
    proto::Prompt prompt;
    std::string cue_text;
    double cue_until_s = 0;
};

State& st() {
    static State s;
    return s;
}

}  // namespace

void clear() {
    std::lock_guard<std::mutex> lk(st().mu);
    st().prompt = {};
    st().cue_text.clear();
    st().cue_until_s = 0;
}

void on_prompt(const proto::Prompt& p) {
    std::lock_guard<std::mutex> lk(st().mu);
    st().prompt = p;
}

void on_cue(const proto::Cue& c) {
    std::lock_guard<std::mutex> lk(st().mu);
    if (!c.text.empty()) {
        st().cue_text = c.text;
        st().cue_until_s = now_s() + kCueSeconds;
    }
}

#if NXRT_TESTTOOLS
proto::Prompt current_prompt() {
    std::lock_guard<std::mutex> lk(st().mu);
    return st().prompt;
}
#endif

bool active() {
    const double t = now_s();
    std::lock_guard<std::mutex> lk(st().mu);
    return (st().prompt.target != proto::PromptTarget::None && !st().prompt.label.empty()) ||
           (!st().cue_text.empty() && t < st().cue_until_s);
}

void draw(nxrt::gfx::OverlayCanvas& c) {
    proto::Prompt pr;
    std::string cue;
    const double t = now_s();
    {
        std::lock_guard<std::mutex> lk(st().mu);
        pr = st().prompt;
        if (!st().cue_text.empty() && t < st().cue_until_s) cue = st().cue_text;
    }
    const float w = c.width(), h = c.height(), lh = c.line_height();
    const float pad = lh * 0.5f;

    // Authoritative Prompt pill (bottom center)
    if (pr.target != proto::PromptTarget::None && !pr.label.empty()) {
        const float tw = c.text_width(pr.label.c_str());
        const float bx0 = (w - tw) * 0.5f - pad * 1.5f;
        const float bx1 = (w + tw) * 0.5f + pad * 1.5f;
        const float by1 = h - lh * 2.2f;
        const float by0 = by1 - lh - pad * 1.4f;
        c.fill(bx0, by0, bx1, by1, 0x101824d8u, lh * 0.4f);
        c.rect(bx0, by0, bx1, by1, 0x7cc8ffffu, 1.5f, lh * 0.4f);
        c.text((w - tw) * 0.5f, by0 + pad * 0.7f, 0xffffffffu, pr.label.c_str());
    }

    // Ephemeral Cue banner (top center)
    if (!cue.empty()) {
        const float tw = c.text_width(cue.c_str());
        const float bx0 = (w - tw) * 0.5f - pad * 1.5f;
        const float bx1 = (w + tw) * 0.5f + pad * 1.5f;
        const float by0 = lh * 1.5f;
        const float by1 = by0 + lh + pad * 1.2f;
        c.fill(bx0, by0, bx1, by1, 0x1a2634d0u, lh * 0.35f);
        c.rect(bx0, by0, bx1, by1, 0xffe070ffu, 1.2f, lh * 0.35f);
        c.text((w - tw) * 0.5f, by0 + pad * 0.6f, 0xfff8d0ffu, cue.c_str());
    }
}

}  // namespace nxrt::games::pkp::world::terminal::hud
