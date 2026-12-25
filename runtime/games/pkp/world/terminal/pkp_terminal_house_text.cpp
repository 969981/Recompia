// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: the text for the players' own house (pkp_terminal_house_text.h).
#include "world/terminal/pkp_terminal_house_text.h"

#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/terminal/pkp_terminal_tunnel_session.h"

namespace nxrt::games::pkp::world::terminal::house_text {
namespace {

namespace L = layout;
using proto::kTag;

void shared(::Ctx* c, uint32_t& times, const char* where) {
    if (!tunnel_session::active()) return;
    if (++times <= 5 || times % 100 == 0)
        NXLOG_I(kTag, "homes: the %s names the players' own house \"Shared house\" (%u times; the game's own answer was %u)", where, times,
                static_cast<uint32_t>(c->x[0] & 1));
    c->x[0] = 1;
}

int on_window(::Ctx* c, uint64_t, void*) {
    static uint32_t times = 0;
    shared(c, times, "window");
    return 0;
}

int on_label(::Ctx* c, uint64_t, void*) {
    static uint32_t times = 0;
    shared(c, times, "label");
    return 0;
}

// The label asks once more before it looks for its host's name.
int on_label_name(::Ctx* c, uint64_t, void*) {
    if (tunnel_session::active()) c->x[0] = 1;
    return 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    if (!base || !L::kHouseWindowShared) return;
    hooks.add_mid(base + L::kHouseWindowShared, &on_window);
    hooks.add_mid(base + L::kHouseLabelShared, &on_label);
    hooks.add_mid(base + L::kHouseLabelName, &on_label_name);
}

}  // namespace nxrt::games::pkp::world::terminal::house_text
