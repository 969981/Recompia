// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: the story's materials drop (pkp_terminal_story_drop.h).
#include "world/terminal/pkp_terminal_story_drop.h"

#include <cstdio>
#include <cstring>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "ui/pkp_screens.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_container.h"
#include "world/terminal/pkp_terminal_item_requests.h"
#include "world/terminal/pkp_terminal_tunnel.h"
#include "world/terminal/pkp_terminal_tunnel_session.h"

namespace nxrt::games::pkp::world::terminal::story_drop {
namespace {

namespace L = layout;
using proto::kTag;

constexpr uint64_t kOpenDeadlineNs = 3000000000ull;    // from the host's yes to the screen; the game opens it half a second after the use
constexpr uint64_t kCloseDeadlineNs = 4000000000ull;   // from the close to the request; shorter than the box's own (pkp_terminal_item_requests.cpp)

struct State {
    uint64_t base = 0;
    uint32_t cell = 0;         // the drop this player has, 0 none
    uint64_t granted_ns = 0;
    bool opened = false;
    bool closing = false;      // closed here, its request not sent yet
    bool confirmed = false;    // the player handed the materials in
    uint64_t closed_ns = 0;
    bool left = false;         // the player went elsewhere with it
};

State& st() {
    static State s;
    return s;
}

uint32_t cell_of(uint64_t key) {
    return (guest::rd<uint16_t>(key) & 0xfffu) | (guest::rd<uint16_t>(key + 2) & 0xffu) << 12 | uint32_t{guest::rd<uint16_t>(key + 4)} << 20;
}

// The drop at the cell, 0 while its area is not here.
uint64_t object_at(::Ctx* c, uint32_t cell) {
    const uint64_t objects = guest::deref(st().base + L::kPlacedObjects);
    const uint64_t g = objects ? guest::call(c, st().base + L::kPlacedObjectAt, objects, cell & 0xfffu, (cell >> 12) & 0xffu, cell >> 20, 0,
                                             guest::scratch(c, 0x200)) : 0;
    return guest::ok(g, L::kDropTimer + 4) && guest::rd<uint64_t>(g) == st().base + L::kDropClass ? g : 0;
}

// What stood in the way of the screen, for the log.
std::string why_not(::Ctx* c, uint64_t g) {
    char t[160];
    if (g) {
        std::snprintf(t, sizeof t, "it is here, held by %u (own seat %u), open timer %.2f, step %u", unsigned(guest::rd<uint8_t>(g + L::kGimmickHolder)),
                      unsigned(tunnel_session::member()), static_cast<double>(guest::rd<float>(g + L::kDropTimer)), unsigned(guest::rd<uint8_t>(g + L::kDropStage)));
        return t;
    }
    const uint32_t cell = st().cell;
    const uint64_t objects = guest::deref(st().base + L::kPlacedObjects);
    if (!objects) return "this game has no placed objects now";
    const uint64_t other = guest::call(c, st().base + L::kPlacedObjectAt, objects, cell & 0xfffu, (cell >> 12) & 0xffu, cell >> 20, 0, guest::scratch(c, 0x200));
    if (!guest::ok(other, 8)) return "nothing stands at that place in this game";
    std::snprintf(t, sizeof t, "something else stands there, class +0x%llx", static_cast<unsigned long long>(guest::rd<uint64_t>(other) - st().base));
    return t;
}

void forget() {
    const uint64_t base = st().base;
    st() = State{};
    st().base = base;
}

// The object keeps the step it had when its area came up; the world's step is in the shared record.
void take_step(uint64_t g) {
    const uint64_t root = guest::deref(st().base + L::kSaveRoot), record = root + L::kSaveDrop;
    if (!root) return;
    const uint32_t rec_cell = cell_of(record), obj_cell = cell_of(g + L::kGimmickKey);
    const uint8_t step = static_cast<uint8_t>(guest::rd<uint16_t>(record + L::kDropRecordStage)), had = guest::rd<uint8_t>(g + L::kDropStage);
    if (rec_cell != obj_cell) {
        NXLOG_W(kTag, "story drop: save record cell %08x != object cell %08x (object step %u, save step %u)", rec_cell, obj_cell,
                unsigned(had), unsigned(step));
        return;
    }
    if (!step || step == had) return;
    guest::wr<uint8_t>(g + L::kDropStage, step);
    NXLOG_I(kTag, "story drop: the object here stood at step %u, the world is at step %u", unsigned(had), unsigned(step));
}

std::string materials(::Ctx* c, uint64_t g) {
    const uint64_t sp = guest::scratch(c, 0x400), id = sp + 0x200;
    guest::wr<uint16_t>(id, 0);
    guest::call_n<6>(c, st().base + L::kContainerIdAt,
                     {L::kDropType, guest::rd<uint16_t>(g + L::kGimmickKey), guest::rd<uint16_t>(g + L::kGimmickKey + 2),
                      guest::rd<uint16_t>(g + L::kGimmickKey + 4), id + 8, id}, sp);
    container::Slice slice;
    if (!container::world_slice(c, st().base, L::kDropType, guest::rd<uint16_t>(id), true, &slice)) return " unknown";
    std::string s;
    for (const proto::BagSlot& b : container::read(slice))
        if (b.count) s += " " + std::to_string(b.item & 0x1fff) + " x" + std::to_string(b.count);
    return s.empty() ? " none" : s;
}

// The close of this class: the game's own as far as the question whether the player confirmed. That is answered here with no, so the step,
// the scenes and the emptied places stay the server's, and with the request it leads to (send).
int on_close(::Ctx* c, uint64_t, void*) {
    State& s = st();
    const uint64_t g = c->x[0];
    if (!tunnel::active() || !s.cell || !guest::ok(g, L::kDropTimer + 4) || cell_of(g + L::kGimmickKey) != s.cell || s.closing) return 0;
    const uint64_t panel = screens::drop_screen(s.base);
    s.closing = true;
    s.confirmed = s.opened && panel && guest::rd<uint8_t>(panel + L::kDropPanelConfirmed) != 0;
    s.closed_ns = qpc::now_ns();
    NXLOG_I(kTag, "story drop: the screen at %08x is closed, %s (step %u)", s.cell, s.confirmed ? "the materials are handed in" : "not confirmed",
            unsigned(guest::rd<uint8_t>(g + L::kDropStage)));
    return 0;
}

int on_confirmed(::Ctx* c, uint64_t, void*) {
    if (tunnel::active()) c->x[0] = 0;
    return 0;
}

// The request a closing box sends, as the game's other boxes fill it in; the sender adds the bag and the places. False while another
// request is on its way.
bool send(::Ctx* c) {
    const State& s = st();
    const uint64_t world = guest::deref(s.base + L::kWorld);
    if (!world) return false;
    const uint64_t body = guest::scratch(c, 0x400);
    std::memset(reinterpret_cast<void*>(body), 0, 0x3c0);
    guest::wr<uint32_t>(body + L::kResUseCellBodyOff, s.cell);
    guest::wr<uint32_t>(body + L::kResUseBoxNoneBodyOff, ~0u);
    guest::wr<uint16_t>(body + L::kResUseObjectTypeBodyOff, L::kDropKind);
    guest::wr<uint8_t>(body + L::kResUseBoxNoPlayerBodyOff, 0xff);
    guest::wr<uint16_t>(body + L::kResUseBoxNoCreatureBodyOff, 0xff);
    guest::wr<uint8_t>(body + L::kResUseBoxStateBodyOff, s.confirmed ? 1 : 0);
    guest::wr<uint32_t>(body + L::kResUseKindBodyOff, L::kResUseBox);
    guest::wr<uint16_t>(body + L::kResUseErrCodeBodyOff, L::kResUseErrNone);
    return guest::call(c, s.base + L::kResUseSend, world + L::kWorldRequests, body, 0, 0, 0, body) & 1;
}

void open(::Ctx* c, uint64_t now) {
    State& s = st();
    const uint64_t g = object_at(c, s.cell);
    if (g && guest::rd<uint8_t>(g + L::kDropScreen)) {
        s.opened = true;
        const uint64_t root = guest::deref(s.base + L::kSaveRoot);
        const unsigned save_step = root ? unsigned(guest::rd<uint16_t>(root + L::kSaveDrop + L::kDropRecordStage)) : 0u;
        NXLOG_I(kTag, "story drop: the screen at %08x is open (step %u, save step %u, materials%s)", s.cell,
                unsigned(guest::rd<uint8_t>(g + L::kDropStage)), save_step, materials(c, g).c_str());
        return;
    }
    if (now - s.granted_ns < kOpenDeadlineNs) {
        // The use asks for the object while nobody has it, and runs once this player has it. The timer is running after a use that took.
        if (!g || guest::rd<float>(g + L::kDropTimer) > 0 || guest::rd<uint8_t>(g + L::kGimmickHolder) != tunnel_session::member()) return;
        take_step(g);
        guest::call(c, s.base + L::kDropUse, g, 0, 0, 0, 0, guest::scratch(c, 0x200));
        return;
    }
    NXLOG_W(kTag, "story drop: the screen at %08x did not open within %.1f s of the host's yes (%s): giving it back", s.cell,
            static_cast<double>(now - s.granted_ns) / 1e9, why_not(c, g).c_str());
    if (g) {
        guest::wr<float>(g + L::kDropTimer, 0);   // it must not open any more
        guest::call(c, s.base + L::kDropClose, g, 0, 0, 0, 0, guest::scratch(c, 0x200));   // on_close
    }
    if (!s.closing) {
        item_requests::give_up_box(c);
        forget();
    }
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    st() = State{};
    st().base = base;
    if (!L::kDropClose) return;
    hooks.add_entry(base + L::kDropClose, &on_close);
    hooks.add_mid(base + L::kDropConfirmed, &on_confirmed);
}

void stop() { st() = State{}; }

void granted(const net_codec::ObjectRef& object) {
    if (!L::kDropClose || object.type != L::kDropKind || !st().base) return;
    forget();
    st().cell = object.cell;
    st().granted_ns = qpc::now_ns();
}

void game_frame(::Ctx* c, bool up) {
    State& s = st();
    if (!s.base || !s.cell) return;
    if (!up || !tunnel::active()) {   // the server gives back what a player had who went elsewhere
        if (!s.left)
            NXLOG_I(kTag, "story drop: the player left the object at %08x behind (screen %s)", s.cell, s.closing ? "closing" : s.opened ? "open" : "not open");
        s.left = true;
        if (!tunnel::active()) forget();
        return;
    }
    if (s.left) {   // nothing will send what was picked: the server's bag and materials again
        item_requests::drop_box_edit(c);
        forget();
        return;
    }
    const uint64_t now = qpc::now_ns();
    if (!s.opened && !s.closing) open(c, now);
    if (!s.closing) return;
    if (send(c)) {
        NXLOG_I(kTag, "story drop: the close of %08x is sent after %.2f s", s.cell, static_cast<double>(now - s.closed_ns) / 1e9);
        forget();
    } else if (now - s.closed_ns >= kCloseDeadlineNs) {
        NXLOG_W(kTag, "story drop: the close of %08x could not be sent within %.1f s: the server's bag and materials again, the object is given back",
                s.cell, static_cast<double>(now - s.closed_ns) / 1e9);
        item_requests::give_up_box(c);
        forget();
    }
}

}  // namespace nxrt::games::pkp::world::terminal::story_drop
