// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: who has the item (pkp_terminal_item_search.h).
#include "world/terminal/pkp_terminal_item_search.h"

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/terminal/pkp_terminal_tunnel_session.h"

namespace nxrt::games::pkp::world::terminal::item_search {
namespace {

using proto::kTag;
namespace L = layout;

// The answer (x19) has come; w0: on a cloud island? Yes keeps the name of a player who is away; the game tests the result itself after it.
int on_reply(::Ctx* c, uint64_t, void*) {
    if (!tunnel_session::active()) return 0;
    const uint64_t msg = c->x[19];
    if (guest::ok(msg, L::kSearchReplyLang + 4)) {
        char name[L::kMemberNameBytes] = {};
        for (size_t i = 0; i + 1 < sizeof name; ++i) name[i] = static_cast<char>(guest::rd<uint8_t>(msg + L::kSearchReplyName + i));
        NXLOG_I(kTag, "item search: the server's answer for item 0x%x: result %d, number %u, name '%s'", unsigned(guest::rd<uint16_t>(msg + L::kSearchReplyItem)),
                int(static_cast<int8_t>(guest::rd<uint8_t>(msg + L::kSearchReplyFound))), unsigned(guest::rd<uint16_t>(msg + L::kSearchReplyIndex)), name);
    }
    c->x[0] = 1;
    return 0;
}

// The text names a player who is away; w0: on a cloud island? Only the search's own window reaches this question.
int on_name(::Ctx* c, uint64_t, void*) {
    if (!tunnel_session::active()) return 0;
    c->x[0] = 1;
    return 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    if (!L::kSearchReplyCloud) return;   // only 3.0.0 can search
    hooks.add_mid(base + L::kSearchReplyCloud, &on_reply);
    hooks.add_mid(base + L::kSearchNameCloud, &on_name);
}

}  // namespace nxrt::games::pkp::world::terminal::item_search
