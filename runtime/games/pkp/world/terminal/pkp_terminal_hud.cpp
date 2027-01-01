// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client native HUD sync (pkp_terminal_hud.h).
#include "world/terminal/pkp_terminal_hud.h"

#include <deque>
#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_trace.h"
#include "world/shared/pkp_world_players.h"
#include "world/terminal/pkp_terminal_input.h"
#include "world/terminal/pkp_terminal_notice.h"
#include "world/terminal/pkp_terminal_pc.h"

namespace nxrt::games::pkp::world::terminal::hud {
namespace {

namespace L = layout;
using proto::kTag;

struct State {
    std::mutex mu;
    proto::Prompt prompt;
    bool have_ability = false;
    proto::Cue pending_ability;
    std::deque<proto::Cue> shows;   // for the game's own displays, in order
};
constexpr size_t kMostShows = 32;

State& st() {
    static State s;
    return s;
}

void show(::Ctx* c, uint64_t base, const proto::Cue& cue) {
    if (cue.kind == proto::CueKind::StoryPush) {
        if (!L::kStoryPush) return;
        const uint64_t action = guest::scratch(c) + 0x10;   // as it stands in the story's record
        guest::wr<uint32_t>(action, L::kActPush);
        guest::wr<uint32_t>(action + 4, cue.id);
        guest::call(c, base + L::kStoryPush, action, 0, 0, 0, 0, action - 0x10);
        NXLOG_I(kTag, "story: this player is pushed back (mode %u)", unsigned(cue.id));
        return;
    }
    if (cue.kind == proto::CueKind::PcLesson) return pc::lesson(static_cast<uint8_t>(cue.id));
    if (cue.kind == proto::CueKind::Hint || cue.kind == proto::CueKind::HintEnd) {
        const bool on = cue.kind == proto::CueKind::Hint;
        // The last 0: not recorded here, the server keeps which hints were shown.
        if (on) guest::call(c, base + L::kTipPopupOpenB, 0, cue.id, cue.actor_id, 0);
        else if (L::kTipPopupCloseB) guest::call(c, base + L::kTipPopupCloseB, 0, cue.id);
        NXLOG_I(kTag, "story: hint %u %s", unsigned(cue.id), on ? (cue.actor_id ? "shown for a while" : "shown until it is taken away") : "taken away");
        return;
    }
    // The ordinary find's item-get event normally gives the reward and asks for the toast in its end callback.
    // The server already gave it. Keep the event's presentation and the one confirmed toast below.
    if (L::kFindPresent && cue.kind == proto::CueKind::ItemGot && cue.at[1] >= 1 && cue.at[1] <= L::kFindRows) {
        const auto row = static_cast<unsigned>(cue.at[1]) - 1;
        const uint64_t sp = guest::scratch(c), detail = sp + 0x10;
        guest::wr<uint32_t>(detail, 1);
        guest::wr<uint32_t>(detail + 4, row);
        guest::wr<uint16_t>(detail + 8, 0);
        guest::call_n<8>(c, base + L::kFindPresent, {0, cue.id, cue.actor_id, L::kFindNoCallback, detail, L::kFindPresentSource, 0, 0xff}, sp);
        NXLOG_I(kTag, "daily finds: offered item-get event for find %u (item %u x%u), no grant callback", row, unsigned(cue.id), unsigned(cue.actor_id));
    }
    guest::call(c, base + L::kPickupToast, 0, cue.id, cue.actor_id, cue.at[0] != 0 ? 1 : 0);
    NXLOG_I(kTag, "story: got item %u x%u%s, the game's pickup message is asked for", unsigned(cue.id), unsigned(cue.actor_id), cue.at[0] != 0 ? " (new)" : "");
}

}  // namespace

void clear() {
    std::lock_guard<std::mutex> lk(st().mu);
    st().prompt = {};
    st().have_ability = false;
    st().pending_ability = {};
    st().shows.clear();
}

void on_prompt(const proto::Prompt& p) {
    std::lock_guard<std::mutex> lk(st().mu);
    st().prompt = p;
}

void on_cue(const proto::Cue& c) {
    std::lock_guard<std::mutex> lk(st().mu);
    if (c.kind == proto::CueKind::AbilitySync) {
        st().pending_ability = c;
        st().have_ability = true;
    }
    if (c.kind == proto::CueKind::Banner && c.id) notice::line(c.id, c.text.c_str());
    const bool ours = c.kind == proto::CueKind::ItemGot || c.kind == proto::CueKind::Hint || c.kind == proto::CueKind::HintEnd ||
                      c.kind == proto::CueKind::PcLesson || c.kind == proto::CueKind::StoryPush;
    if (ours && st().shows.size() < kMostShows) st().shows.push_back(c);
    if (!c.text.empty()) NXLOG_I(kTag, "terminal cue: %s", c.text.c_str());
}

void game_frame(::Ctx* c, uint64_t base, bool stage_up) {
    if (!c || !base || !stage_up) return;
    bool apply_ab = false;
    proto::Cue sync;
    std::deque<proto::Cue> shows;
    {
        State& s = st();
        std::lock_guard<std::mutex> lk(s.mu);
        if (s.have_ability) {
            apply_ab = true;
            sync = s.pending_ability;
            s.have_ability = false;
        }
        shows.swap(s.shows);
    }
    for (const proto::Cue& cue : shows) show(c, base, cue);

    // Apply authoritative server ability to off-R actor field and refresh native HUD/SFX via 0x2d7440 (zero R writes).
    if (apply_ab) {
        const uint64_t own = players::in_slot(base, 0);
        if (own && guest::ok(own + L::kPlayerAbility, 1) && input::confirm_ability(own, sync)) {
            const auto ab = static_cast<uint8_t>(sync.id);
            trace::event(trace::client, "ability apply begin id=%u", ab);
            guest::wr<uint8_t>(own + L::kPlayerAbility, ab);
            guest::call(c, base + L::kAbilityPresent, own);
            trace::event(trace::client, "ability apply end id=%u", ab);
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

}  // namespace nxrt::games::pkp::world::terminal::hud
