// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: the open-screen stack and selectors (pkp_screens.h). The stack is the one the bag's own frame (main+0xfeee78) compares
// its id with to know it is on top; the bag and the main menu are its only entry while open, a choice box or a sub-screen over the
// main menu makes two, and it is empty in the world. Kinds are told apart by the screen's UI class, not by its vtable.
#include "ui/pkp_screens.h"
#include "core/pkp_guest.h"
#include "core/pkp_layout.h"

namespace nxrt::games::pkp::screens {
namespace {

using guest::ok;
using guest::rd;

constexpr uint64_t kMaxScreens = 64;   // a count above this is a stack being torn down or not a stack

Kind kind_of(uint32_t cls) {
    switch (cls) {
        case layout::kClassBag: return Kind::Bag;
        case layout::kClassMainMenu: return Kind::MainMenu;
        case layout::kClassTalk: return Kind::Talk;
        case layout::kClassRequests: return Kind::Requests;
        case layout::kClassDlc: return Kind::Dlc;
        case layout::kClassTips: return Kind::Tips;
        case layout::kClassTitle: return Kind::Title;
        case layout::kClassDex: return Kind::Dex;
        case layout::kClassPcTop: return Kind::PcTop;
        case layout::kClassPhoto: return Kind::Photo;
        case layout::kClassSettings: return Kind::Settings;
        case layout::kClassChallenges: return Kind::Challenges;
        case layout::kClassShop: return Kind::Shop;
        case layout::kClassPcItems: return Kind::PcItems;
        default: return Kind::Other;
    }
}

}  // namespace

const char* kind_name(Kind k) {
    switch (k) {
        case Kind::None: return "none";
        case Kind::Bag: return "bag";
        case Kind::MainMenu: return "main_menu";
        case Kind::Talk: return "talk";
        case Kind::Requests: return "requests";
        case Kind::Dlc: return "dlc";
        case Kind::Tips: return "tips";
        case Kind::Title: return "title";
        case Kind::Dex: return "dex";
        case Kind::PcTop: return "pc_top";
        case Kind::Photo: return "photo";
        case Kind::Settings: return "settings";
        case Kind::Challenges: return "challenges";
        case Kind::Shop: return "shop";
        case Kind::PcItems: return "pc_items";
        case Kind::Other: return "other";
    }
    return "?";
}

Top top(uint64_t base, int player, int depth) {
    if (player < 0 || depth < 0) return {0, 0, Kind::None};
    const uint64_t owner = guest::deref(base + layout::kUiOwner);
    const uint64_t stack = owner ? guest::deref(owner + layout::kUiStacks + 8 * static_cast<uint64_t>(player)) : 0;
    if (!ok(stack, 16)) return {0, 0, Kind::None};
    const uint64_t data = rd<uint64_t>(stack), n = rd<uint64_t>(stack + 8);
    if (n <= static_cast<uint64_t>(depth) || n > kMaxScreens || !ok(data, 8 * n)) return {0, 0, Kind::None};
    const uint64_t screen = rd<uint64_t>(data + 8 * (n - 1 - static_cast<uint64_t>(depth)));
    if (!ok(screen, layout::kUiSelectors + 8)) return {0, 0, Kind::None};
    const uint64_t id = rd<uint64_t>(screen + layout::kUiId);
    // A screen still being built has no id record yet: Other with class 0 until it has one.
    const uint32_t cls = ok(id, 2) ? rd<uint16_t>(id) : 0;
    return {screen, cls, kind_of(cls)};
}

uint64_t selector(uint64_t widget, int n) {
    if (n < 0 || !ok(widget, layout::kUiSelectors + 8)) return 0;
    const uint64_t list = rd<uint64_t>(widget + layout::kUiSelectors);
    if (!ok(list, layout::kSelListCount + 8)) return 0;
    const uint64_t data = rd<uint64_t>(list + layout::kSelList), size = rd<uint64_t>(list + layout::kSelListCount);
    const uint64_t at = data + 8 * static_cast<uint64_t>(n);
    if (static_cast<uint64_t>(n) >= size || !ok(at, 8)) return 0;
    const uint64_t sel = rd<uint64_t>(at);
    return ok(sel, layout::kSelIndex + 4) ? sel : 0;
}

int selected(uint64_t sel) { return ok(sel, layout::kSelIndex + 4) ? rd<int32_t>(sel + layout::kSelIndex) : -1; }

int count(uint64_t sel) {
    const uint64_t model = ok(sel, layout::kSelModel + 8) ? rd<uint64_t>(sel + layout::kSelModel) : 0;
    return ok(model, layout::kSelModelCount + 4) ? rd<int32_t>(model + layout::kSelModelCount) : -1;
}

int columns(uint64_t sel) { return ok(sel, layout::kSelColumns + 4) ? rd<int32_t>(sel + layout::kSelColumns) : -1; }

bool input_off(uint64_t sel) { return ok(sel, layout::kSelNoInput + 1) && rd<uint8_t>(sel + layout::kSelNoInput) != 0; }

bool menu_up(uint64_t base) { return top(base, 0).kind != Kind::None; }

namespace {

// The container panel beside the bag at the top or under a confirm dialog: 0 none, -1 no bag open.
int bag_panel(uint64_t base) {
    if (!base) return -1;
    for (int d = 0; d < 4; ++d) {
        const Top t = top(base, 0, d);
        if (t.kind == Kind::None) return -1;
        if (t.kind == Kind::Bag && t.screen)
            return ok(t.screen + layout::kBagContainer, 1) ? rd<uint8_t>(t.screen + layout::kBagContainer) : -1;
    }
    return -1;
}

}  // namespace

bool trade_open(uint64_t base) {
    for (int d = 0; base && d < 4; ++d) {
        const Top t = top(base, 0, d);
        if (t.kind == Kind::None) return false;
        if (t.cls == layout::kClassStandTrade) return true;
    }
    return false;
}

bool plain_bag_open(uint64_t base) {
    const int panel = bag_panel(base);
    return panel == 0 || (panel < 0 && trade_open(base));
}

uint64_t kit_panel(uint64_t base) {
    const uint64_t ui = base && layout::kKitPanel ? guest::deref(base + layout::kUiOwner) : 0;
    const uint64_t panel = ui ? guest::deref(ui + layout::kKitPanel) : 0;
    if (!ok(panel, layout::kKitPanelId + 4)) return 0;
    const uint32_t state = rd<uint32_t>(panel);
    return state && state < layout::kKitPanelDone ? panel : 0;
}

uint64_t drop_screen(uint64_t base) {
    const uint64_t ui = base && layout::kDropPanel ? guest::deref(base + layout::kUiOwner) : 0;
    const uint64_t panel = ui ? guest::deref(ui + layout::kDropPanel) : 0;
    return ok(panel, layout::kDropPanelConfirmed + 1) ? panel : 0;
}

uint64_t drop_panel(uint64_t base) {
    const uint64_t panel = drop_screen(base);
    const uint32_t state = panel ? rd<uint32_t>(panel + layout::kDropPanelState) : 0;
    return state && state != layout::kDropPanelDone ? panel : 0;
}

uint64_t fuel_panel(uint64_t base) {
    if (!base || !layout::kClassFuel || !layout::kFuelPanelClass) return 0;
    bool up = false;
    for (int d = 0; d < 4; ++d) {
        const Top t = top(base, 0, d);
        if (t.kind == Kind::None) break;
        if (t.cls == layout::kClassFuel) { up = true; break; }
    }
    if (!up) return 0;
    const uint64_t owner = guest::deref(base + layout::kUiOwner);
    if (!ok(owner, layout::kUiCount + 8)) return 0;
    const uint64_t list = rd<uint64_t>(owner + layout::kUiList), n = rd<uint64_t>(owner + layout::kUiCount);
    if (layout::kFuelPanelClass >= n || !ok(list + 8 * uint64_t{layout::kFuelPanelClass}, 8)) return 0;
    const uint64_t entry = rd<uint64_t>(list + 8 * uint64_t{layout::kFuelPanelClass});
    const uint64_t holder = ok(entry, 16) && rd<uint64_t>(entry + 8) ? rd<uint64_t>(entry) : 0;
    const uint64_t widget = ok(holder, 8) ? rd<uint64_t>(holder) : 0;
    return ok(widget, layout::kFuelPanelId + 2) ? widget : 0;
}

uint64_t rotom_cd_panel(uint64_t base) {
    if (!base || !layout::kClassRotomCd) return 0;
    for (int d = 0; d < 4; ++d) {
        const Top t = top(base, 0, d);
        if (t.kind == Kind::None) return 0;
        if (t.cls == layout::kClassRotomCd && ok(t.screen, layout::kRotomCdActorId + 2)) return t.screen;
    }
    return 0;
}

bool box_open(uint64_t base) { return bag_panel(base) > 0; }
bool box_panel_open(uint64_t base) { return box_open(base) || kit_panel(base) || drop_panel(base) || fuel_panel(base) || rotom_cd_panel(base); }

}  // namespace nxrt::games::pkp::screens
