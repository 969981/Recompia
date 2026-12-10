// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client HUD overlay (pkp_terminal_hud.h).
#include "world/terminal/pkp_terminal_hud.h"

#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::terminal::hud {
namespace {

namespace L = layout;
using proto::kTag;

constexpr double kCueSeconds = 2.5;
constexpr uint32_t kOutlineBlockKind = 1;
constexpr uint32_t kOutlinePartKind = 1159;
constexpr uint32_t kOutlineFaceMask = 0xff;

double now_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct State {
    std::mutex mu;
    proto::Prompt prompt;
    std::string cue_text;
    double cue_until_s = 0;
    bool have_ability = false;
    uint8_t pending_ability = 0;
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
    st().have_ability = false;
    st().pending_ability = 0;
}

void on_prompt(const proto::Prompt& p) {
    std::lock_guard<std::mutex> lk(st().mu);
    st().prompt = p;
}

void on_cue(const proto::Cue& c) {
    std::lock_guard<std::mutex> lk(st().mu);
    if (c.kind == proto::CueKind::AbilitySync) {
        st().pending_ability = static_cast<uint8_t>(c.id);
        st().have_ability = true;
    }
    if (!c.text.empty()) {
        st().cue_text = c.text;
        st().cue_until_s = now_s() + kCueSeconds;
    }
}

void game_frame(::Ctx* c, uint64_t base, bool stage_up) {
    if (!c || !base || !stage_up) return;
    proto::Prompt pr;
    bool apply_ab = false;
    uint8_t ab = 0;
    {
        State& s = st();
        std::lock_guard<std::mutex> lk(s.mu);
        pr = s.prompt;
        if (s.have_ability) {
            apply_ab = true;
            ab = s.pending_ability;
            s.have_ability = false;
        }
    }

    // 1. Drive Pokopia's native block/part outline renderer (0x9328e0 + 0x932460, zero R writes) from server Prompt.
    const uint64_t field_mgr = guest::deref(base + L::kFieldMgr);
    if (field_mgr) {
        const uint64_t outline_mgr = field_mgr + L::kOutlineMgrOff;
        guest::call(c, base + L::kOutlineClear, outline_mgr, 0);
        if (pr.target == proto::PromptTarget::Block || pr.target == proto::PromptTarget::Part ||
            pr.target == proto::PromptTarget::Container) {
            const uint32_t kind = pr.target == proto::PromptTarget::Part ? kOutlinePartKind : kOutlineBlockKind;
            guest::call_n<8>(c, base + L::kOutlineAdd,
                             {outline_mgr, 0,
                              static_cast<uint64_t>(static_cast<uint32_t>(pr.cell[0])),
                              static_cast<uint64_t>(static_cast<uint32_t>(pr.cell[1])),
                              static_cast<uint64_t>(static_cast<uint32_t>(pr.cell[2])),
                              kind, 0, kOutlineFaceMask});
        }
    }

    // 2. Apply authoritative server ability to off-R actor field and refresh HUD/SFX via 0x2d7440 (zero R writes).
    if (apply_ab) {
        const uint64_t own = players::in_slot(base, 0);
        if (own && guest::ok(own + L::kPlayerAbility, 1)) {
            guest::wr<uint8_t>(own + L::kPlayerAbility, ab);
            guest::call(c, base + L::kAbilityPresent, own);
            NXLOG_I(kTag, "terminal hud: applied server ability %u via 0x2d7440", ab);
        }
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
