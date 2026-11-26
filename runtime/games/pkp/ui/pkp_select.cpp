// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: direct selection (pkp_select.h). The recipes, per family:
// - Selector (the bag): what the selector's own input step (main+0xe98da8) does after a d-pad move, with the index given: kSelSet,
//   then, if the index changed, the changed callback (it redraws cursor, highlight and bubble; the index write alone moves nothing on
//   screen), then the move sound when the callback returns true. Bag states allowed: 1 browsing, 3 an item carried, 5 the page slide
//   (all three run in the proving run); 6 (a dialog), every other state and an open storage box are refused. Only selector 0 (the
//   cursor) was run.
// - Choice: the same recipe on selector 0 of the talk window's choice widget (kTalkChoices), while the widget is shown (1 or 2).
// - MainMenu: its selector is not what it draws; the selection is the screen's node pair. Write it as the d-pad handlers
//   (main+0xfc8350 ..) do, then kMenuMoved(screen, 0); only while it takes input (kMenuInput == 1), which the handlers check too.
// - HudPouch: no screen open (the world HUD is not on the stack): kSetSlot(player, 0x78 + n), then kItemBarRefresh(0, 1, 1) (the
//   setter alone does not move the HUD cursor). Read back from the selected slot in the save data.
// Player 1 only (stack 0, sound and HUD refresh for player index 0); the second player was never run.
#include "ui/pkp_select.h"
#include "core/pkp_guest.h"
#include "core/pkp_layout.h"

#include <mutex>

#include "nxrt/log.h"

namespace nxrt::games::pkp::select {
namespace {

using guest::ok;
using guest::rd;
using guest::wr;
using screens::Kind;

constexpr const char* kTag = "touch";
constexpr int kHandySlots = 10;
constexpr uint16_t kMaxSound = 0x1c15;   // sound ids are 1..0x1c15 (the bound the proving probe used); 0 / 0xffff: none

// The hand-over between the main thread and the tick. The tick holds the lock while it runs a request (a few guest calls), so a
// poll never sees a taken request as neither pending nor finished.
struct Hand {
    std::mutex m;
    uint32_t issued = 0;    // the last ticket handed out
    uint32_t pending = 0;   // the ticket waiting for the tick, 0 none
    Target target{};
    uint32_t finished = 0;  // the last ticket the tick ran, and how it ended
    Result result = Result::Pending;
};
Hand h;
uint64_t g_ticks = 0;   // game-frame ticks seen (tick only)

const char* family_name(Family f) {
    switch (f) {
        case Family::Selector: return "selector";
        case Family::HudPouch: return "hud_pouch";
        case Family::MainMenu: return "main_menu";
        case Family::Choice: return "choice";
    }
    return "?";
}

// Checks shared by the selector families, then the generic recipe. nullptr: the index reads back as asked.
const char* set_selector(::Ctx* c, uint64_t base, uint64_t sel, int index) {
    if (!sel || !ok(sel, layout::kSelNoInput + 1)) return "widget";
    if (index < 0 || index >= screens::count(sel)) return "index";
    if (rd<uint8_t>(sel + layout::kSelNoInput)) return "state";
    const int before = screens::selected(sel);
    if (before != index) {
        const uint64_t sp = guest::scratch(c);
        guest::call(c, base + layout::kSelSet, sel, static_cast<uint64_t>(index), 0, 0, 0, sp);
        const uint64_t cb = rd<uint64_t>(sel + layout::kSelCallback);
        if (screens::selected(sel) != before && cb) {
            const uint64_t r = guest::call(c, cb, rd<uint64_t>(sel + layout::kSelOwner), rd<uint64_t>(sel + layout::kSelArg), 0, 0, 0, sp);
            const uint16_t sound = rd<uint16_t>(sel + layout::kSelSound);
            if ((r & 1) && sound >= 1 && sound <= kMaxSound) guest::call(c, base + layout::kPlaySound, 0, sound, 0, 0, 0, sp);
        }
    }
    return screens::selected(sel) == index ? nullptr : "readback";
}

const char* run_bag(::Ctx* c, uint64_t base, const screens::Top& top, const Target& t) {
    if (t.screen != Kind::Bag) return "state";   // the generic recipe's state checks are known for the bag only
    if (t.selector != 0) return "selector";
    if (!ok(top.screen, layout::kBagContainer + 1)) return "widget";
    const int32_t s = rd<int32_t>(top.screen + layout::kBagState);
    if (s != 1 && s != 3 && s != 5) return "state";
    if (rd<uint8_t>(top.screen + layout::kBagContainer)) return "state";   // a storage box: never run (PROOF 4)
    return set_selector(c, base, screens::selector(top.screen, 0), t.index);
}

const char* run_choice(::Ctx* c, uint64_t base, const screens::Top& top, const Target& t) {
    if (t.selector != 0) return "selector";
    const uint64_t w = guest::call(c, base + layout::kTalkChoices, top.screen, 0, 0, 0, 0, guest::scratch(c));
    if (!ok(w, layout::kWidgetShown + 4)) return "widget";
    const int32_t shown = rd<int32_t>(w + layout::kWidgetShown);
    if (shown != 1 && shown != 2) return "state";
    return set_selector(c, base, screens::selector(w, 0), t.index);
}

const char* run_menu(::Ctx* c, uint64_t base, const screens::Top& top, const Target& t) {
    const uint64_t s = top.screen;
    if (!ok(s, layout::kMenuPrevious + 8)) return "widget";
    if (t.index < 0 || static_cast<uint64_t>(t.index) >= rd<uint64_t>(s + layout::kMenuNodeCount)) return "index";
    if (rd<int32_t>(s + layout::kMenuInput) != 1) return "state";
    const uint64_t node = rd<uint64_t>(s + layout::kMenuNodes) + layout::kMenuNodeSize * static_cast<uint64_t>(t.index);
    if (!ok(node, layout::kMenuNodeSize)) return "widget";
    const uint64_t cur = rd<uint64_t>(s + layout::kMenuCurrent);
    if (node != cur) {
        wr<uint64_t>(s + layout::kMenuPrevious, cur);
        wr<uint64_t>(s + layout::kMenuCurrent, node);
        guest::call(c, base + layout::kMenuMoved, s, 0, 0, 0, 0, guest::scratch(c));
    }
    return rd<uint64_t>(s + layout::kMenuCurrent) == node ? nullptr : "readback";
}

const char* run_pouch(::Ctx* c, uint64_t base, const Target& t) {
    if (t.index < 0 || t.index >= kHandySlots) return "index";
    const uint64_t mgr = guest::deref(base + layout::kPlayerManager);
    const uint64_t player = mgr ? guest::deref(mgr + layout::kManagerPlayer) : 0;
    const uint64_t save = guest::deref(base + layout::kSaveRoot);
    const uint64_t at = save + layout::kSelectedSlot;
    if (!player || !save || !ok(at, 2)) return "widget";
    const uint32_t slot = layout::kHandySlot0 + static_cast<uint32_t>(t.index);
    const uint64_t sp = guest::scratch(c);
    guest::call(c, base + layout::kSetSlot, player, slot, 0, 0, 0, sp);
    guest::call(c, base + layout::kItemBarRefresh, 0, 1, 1, 0, 0, sp);
    return rd<uint16_t>(at) == slot ? nullptr : "readback";
}

const char* run(::Ctx* c, uint64_t base, const Target& t) {
    const screens::Top top = screens::top(base, 0);
    if (top.kind != t.screen) return "screen";
    switch (t.family) {
        case Family::Selector: return run_bag(c, base, top, t);
        case Family::Choice: return t.screen == Kind::Talk ? run_choice(c, base, top, t) : "screen";
        case Family::MainMenu: return t.screen == Kind::MainMenu ? run_menu(c, base, top, t) : "screen";
        case Family::HudPouch: return t.screen == Kind::None ? run_pouch(c, base, t) : "screen";
    }
    return "family";
}

}  // namespace

uint32_t request(const Target& t) {
    std::lock_guard<std::mutex> lock(h.m);
    if (++h.issued == 0) ++h.issued;
    h.pending = h.issued;
    h.target = t;
    return h.issued;
}

Result poll(uint32_t ticket) {
    std::lock_guard<std::mutex> lock(h.m);
    if (ticket && ticket == h.pending) return Result::Pending;
    if (ticket == h.finished) return h.result;
    return Result::Refused;   // replaced before the tick took it, or older than the last one run
}

void tick(::Ctx* c, uint64_t base) {
    const uint64_t asked = ++g_ticks;
    std::lock_guard<std::mutex> lock(h.m);
    if (!h.pending) return;
    const uint32_t ticket = h.pending;
    const Target t = h.target;
    h.pending = 0;
    const char* why = run(c, base, t);
    h.finished = ticket;
    h.result = why ? Result::Refused : Result::Done;
    const auto ticks = static_cast<unsigned long long>(asked);
    if (why) NXLOG_I(kTag, "select: ticket %u refused (%s)", ticket, why);
    else NXLOG_I(kTag, "select: ticket %u family %s index %d asked %llu done %llu", ticket, family_name(t.family), t.index, ticks, ticks);
}

}  // namespace nxrt::games::pkp::select
