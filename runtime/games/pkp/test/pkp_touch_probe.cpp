// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer, test tool (pkp_touch_probe.h). Commands, one per "x" line:
//   press <act>   one pulse of a play-mode action (play_types.h parse_act names: btn_x opens the bag, btn_plus the main menu)
//   select <family> <selector> <index>   a direct select (ui/pkp_select.h), run by the next game-frame tick, which logs the result:
//                 bag (Selector on the bag), menu (MainMenu), hud (HudPouch, no screen open), choice (Choice on the talk window)
// The handler runs on the thread that polls the scripted fingers (play mode's frame update, the main thread), where GameHost may be
// called. Each command logs what it did under the tag "probe".
#include "test/pkp_touch_probe.h"
#include "ui/pkp_select.h"

#include <cstdio>
#include <cstring>

#include "nxrt/log.h"
#include "nxrt/tt.h"
#include "play_types.h"

namespace nxrt::games::pkp {
namespace {

constexpr const char* kTag = "probe";

// The probe's family names -> the family and the screen it expects on top.
bool parse_family(const char* name, select::Target* t) {
    static const struct { const char* name; select::Family family; screens::Kind screen; } kFamilies[] = {
        {"bag", select::Family::Selector, screens::Kind::Bag},
        {"menu", select::Family::MainMenu, screens::Kind::MainMenu},
        {"hud", select::Family::HudPouch, screens::Kind::None},
        {"choice", select::Family::Choice, screens::Kind::Talk},
    };
    for (const auto& f : kFamilies) {
        if (std::strcmp(name, f.name) != 0) continue;
        t->family = f.family;
        t->screen = f.screen;
        return true;
    }
    return false;
}

void on_line(const char* line, void* user) {
    auto* host = static_cast<play::GameHost*>(user);
    char name[32] = "";
    play::Act a = play::Act::None;
    select::Target t{};
    if (std::sscanf(line, "press %31s", name) == 1 && play::parse_act(name, &a) && a != play::Act::None) {
        host->pulse(a);
        NXLOG_I(kTag, "press %s", name);
    } else if (std::sscanf(line, "select %31s %d %d", name, &t.selector, &t.index) == 3 && parse_family(name, &t)) {
        NXLOG_I(kTag, "select %s %d %d: ticket %u", name, t.selector, t.index, select::request(t));
    } else {
        NXLOG_W(kTag, "unknown command '%s'", line);
    }
}

void install(const FeatureInstall& in) { tt::set_line_handler(&on_line, in.host); }

void remove() { tt::set_line_handler(nullptr, nullptr); }

}  // namespace

const Feature kTouchProbeFeature = {.name = "touch_probe", .install = &install, .remove = &remove};

}  // namespace nxrt::games::pkp
