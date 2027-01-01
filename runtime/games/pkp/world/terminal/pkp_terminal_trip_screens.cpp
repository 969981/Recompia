// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: screens with a figure at a trip (pkp_terminal_trip_screens.h).
#include "world/terminal/pkp_terminal_trip_screens.h"

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/terminal/pkp_terminal_character.h"

namespace nxrt::games::pkp::world::terminal::trip_screens {
namespace {

namespace L = layout;
using proto::kTag;
constexpr double kCloseSeconds = 3.0;   // the game needs a few frames; past this the trip goes on
constexpr double kAgainSeconds = 10.0;  // still there this long after: asked once more, also for a later trip

// game thread
double g_since = 0;
bool g_gave_up = false;

bool figure_up(uint64_t base) {
    const uint64_t pm = guest::deref(base + L::kPlayerManager);
    for (unsigned i = 0; pm && i < L::kManagerKind3Count; ++i)
        if (guest::rd<uint64_t>(pm + L::kManagerKind3 + uint64_t{i} * 8)) return true;
    return false;
}

}  // namespace

bool closing(::Ctx* c, uint64_t base, double now_s) {
    if constexpr (L::kLookEditorCancel == 0 || L::kLookEditorIdle == 0) return false;
    const bool editor = !(guest::call(c, base + L::kLookEditorIdle, 0) & 1);
    const bool figure = figure_up(base);
    if (!editor && !figure) {
        if (g_since) NXLOG_I(kTag, "client trip: the screen is closed, the figure is gone (%.2f s)", now_s - g_since);
        g_since = 0;
        g_gave_up = false;
        return false;
    }
    if (!g_since || now_s - g_since >= kAgainSeconds) {   // not every frame: a second cancel starts the editor's closing again
        g_since = now_s;
        g_gave_up = false;
        if (editor) {
            NXLOG_I(kTag, "client trip: the look editor is open: cancelled, as when its mirror goes away");
            guest::call(c, base + L::kLookEditorCancel, 0);
            character::interrupted();
        } else {
            NXLOG_I(kTag, "client trip: a screen still shows a figure: its card closes and the figure is asked to go");
            guest::call(c, base + L::kInfoCardClose, 0);
            if (const uint64_t shown = guest::deref(base + L::kPreviewModelMgr)) guest::call(c, base + L::kPreviewModelUnload, shown);
        }
    }
    if (now_s - g_since < kCloseSeconds) return true;
    if (!g_gave_up) NXLOG_W(kTag, "client trip: after %.0f s the look editor is %s and a figure is %s: the trip goes on", kCloseSeconds,
                            editor ? "still open" : "closed", figure ? "still here" : "gone");
    g_gave_up = true;
    return false;
}

}  // namespace nxrt::games::pkp::world::terminal::trip_screens
