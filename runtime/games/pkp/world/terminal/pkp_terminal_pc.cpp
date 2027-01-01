// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: the PC (pkp_terminal_pc.h).
#include "world/terminal/pkp_terminal_pc.h"

#include <atomic>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"
#include "world/terminal/pkp_terminal_story_notices.h"
#include "world/terminal/pkp_terminal_talk.h"

namespace nxrt::games::pkp::world::terminal::pc {
namespace {

namespace L = layout;
using proto::kTag;

constexpr double kLockSeconds = 10.0;   // the message after a lesson's page must have come by then

uint64_t g_base = 0;
uint64_t g_pc = 0;         // the PC whose press is followed. 0: none
uint64_t g_since_ns = 0;   // its press
uint64_t g_open = 0;       // the PC whose menu that press opened, while it is open
bool g_seen = false;       // the press was logged
bool g_long_said = false;
std::atomic<bool> g_menu{false};
bool g_link_play_logged = false;
uint8_t g_lesson = 0;     // what the server says
uint64_t g_locked_ns = 0;  // since when the buttons are locked without a talk

double waited() { return static_cast<double>(qpc::now_ns() - g_since_ns) / 1e9; }

bool is_pc(uint64_t obj) {
    return obj && guest::ok(obj, L::kPcMenuOpen + 1) && guest::rd<uint64_t>(obj) == g_base + L::kPcClass;
}

// Before the game tells the object that it was pressed.
int on_press(::Ctx* c, uint64_t, void*) {
    const uint64_t obj = c->x[0];
    if (!is_pc(obj) || obj == g_pc) return 0;
    g_pc = obj;
    g_since_ns = qpc::now_ns();
    g_seen = g_long_said = false;
    story_notices::computer_pressed(g_base);   // the menu opens all the same, and closes when a scene begins (make_way)
    return 0;
}

// Everything the PC's opening looks at, on one line. The level is asked of the game's own reader; the two places it can come from stand next to it.
void say(::Ctx* c, const char* what) {
    const uint64_t gm = guest::deref(g_base + L::kGameState);
    uint8_t stage = 0, session = 0, own = 0, copy = 0, comfort = 0;
    if (gm) {
        guest::read(gm + L::kStateStage, stage);
        guest::read(gm + L::kStateSession, session);
    }
    const uint32_t level = gm ? static_cast<uint32_t>(guest::call(c, g_base + L::kLevelOf, stage) & 0xffu) : 0;
    if (const uint64_t root = guest::deref(g_base + L::kSaveRoot); root && stage < L::kAreaStages) {
        guest::read(root + (stage == L::kCloudStage ? L::kSaveCloudLevel : L::kSaveAreaLevel + stage), own);
        guest::read(root + L::kSaveAreaLevelMirror + stage, copy);
    }
    if (const uint64_t cm = guest::deref(guest::deref(g_base + L::kCharaManagerRoot)))
        guest::read(cm + L::kCharaManagerOffset + L::kComfortPassBusy, comfort);
    NXLOG_I(kTag, "pc: %s after %.2f s: area %u, level the game reads %u (the world's %u, the visitor copy %u, visitor %d), start delay left %.1f, "
                  "comfort pass %u, waiting %u, menu %u",
            what, waited(), stage, level, own, copy, int((session & L::kSessionVisitor) != 0), guest::rd<float>(g_pc + L::kPcTimer), comfort,
            guest::rd<uint8_t>(g_pc + L::kPcPending), guest::rd<uint8_t>(g_pc + L::kPcMenuOpen));
}

// The PC a scene opens.
uint64_t scene_pc() {
    if (!g_base) return 0;
    const uint64_t objects = guest::deref(g_base + L::kPlacedObjects);
    if (!objects || !guest::ok(objects + L::kScenePcs, L::kScenePcCount - L::kScenePcs + 8) || !guest::rd<uint64_t>(objects + L::kScenePcCount)) return 0;
    const uint64_t first = guest::rd<uint64_t>(objects + L::kScenePcs) + L::kScenePcObject;
    const uint64_t obj = guest::ok(first, 8) ? guest::rd<uint64_t>(first) : 0;
    return is_pc(obj) ? obj : 0;
}

void look_at_menu() {
    const uint64_t modes = guest::deref(g_base + L::kLocalPlayerStates);
    uint32_t mode = L::kNoMode;
    if (modes) guest::read(modes + L::kLocalPlayerState, mode);
    const bool open = mode == L::kModePcMenu;
    if (g_menu.exchange(open) != open) NXLOG_I(kTag, "pc: the menu is %s (mode %d)", open ? "open" : "not open", static_cast<int32_t>(mode));
}

// The page of a lesson locks the buttons of all screens for the message of the story that follows, and that message unlocks them. The story
// may have nothing for this player: somebody else opened the page first, or it still waits for another talk.
void end_lock(::Ctx* c) {
    const uint64_t ui = guest::deref(g_base + L::kUiOwner);
    const bool locked = ui && guest::ok(ui + L::kUiInputOff, 1) && (guest::rd<uint8_t>(ui + L::kUiInputOff) & 1);
    if (!locked || talk::talking()) {
        g_locked_ns = 0;
        return;
    }
    const uint64_t now = qpc::now_ns();
    if (!g_locked_ns) g_locked_ns = now;
    const double s = static_cast<double>(now - g_locked_ns) / 1e9;
    if (s < kLockSeconds) return;
    guest::call(c, g_base + L::kUiInputFree, 0);
    NXLOG_W(kTag, "pc: the buttons of all screens were locked for %.1f s without a talk (lesson 0x%x): no message of the story came, unlocked", s, g_lesson);
    g_locked_ns = 0;
}

// The game's lock on the menu follows the server.
void keep_lesson(::Ctx* c) {
    const uint64_t menu = guest::deref(g_base + L::kUiOwner);
    if (!menu || !guest::ok(menu + L::kPcLocks, 1)) return;
    for (const auto& [bit, entry] : {std::pair{L::kPcLockChallenges, proto::kLessonChallenges}, std::pair{L::kPcLockShop, proto::kLessonShop}}) {
        const bool on = guest::rd<uint8_t>(menu + L::kPcLocks) >> bit & 1, want = g_lesson & entry;
        if (on == want) continue;
        guest::call(c, g_base + (want ? L::kPcLockSet : L::kPcLockClear), menu, bit);
        NXLOG_I(kTag, "pc: the menu %s", want ? entry == proto::kLessonShop ? "has only the shop left" : "has only the challenges left" : "has all its entries again");
    }
}

// The PC menu holds its opening popups (including the daily stamp rally) while an event runs on the local runner,
// except when command 0x57 sets bit 1 of kPcLocks for the opening notice. In co-op the server runs the event, so the
// local runner is idle; hold them while a server talk runs (and never open the stamp rally during a talk even if bit 1
// is still set), so the talk's messages play first and the stamp page opens right after the talk ends.
int on_popups(::Ctx* c, uint64_t, void*) {
    if (!talk::talking()) return 0;
    const uint64_t ui = guest::deref(g_base + L::kUiOwner);
    const bool allow_notice = ui && guest::ok(ui + L::kPcLocks, 1) && (guest::rd<uint8_t>(ui + L::kPcLocks) & 2);
    if (allow_notice) {
        const uint64_t menu = c->x[0];
        const uint64_t count = guest::ok(menu + L::kPcPopupCount, 8) ? guest::rd<uint64_t>(menu + L::kPcPopupCount) : 0;
        const uint64_t data = count && guest::ok(menu + L::kPcPopupData, 8) ? guest::rd<uint64_t>(menu + L::kPcPopupData) : 0;
        const uint32_t kind = data && guest::ok(data, 4) ? guest::rd<uint32_t>(data) : 0;
        if (kind != L::kPcPopupStampA && kind != L::kPcPopupStampB) return 0;
    }
    c->x[0] = 0;
    return 1;
}

// Link Play is not available inside a dedicated-server co-op session: the entry is grey and a press gets the game's own refusal popup.
int on_entry_enabled(::Ctx* c, uint64_t, void*) {
    if (static_cast<uint32_t>(c->x[1]) != L::kPcEntryLinkPlay) return 0;
    if (!g_link_play_logged) {
        g_link_play_logged = true;
        NXLOG_I(kTag, "pc: Link Play entry disabled in co-op");
    }
    c->x[0] = 0;
    return 1;
}

bool ui_input_locked() {
    const uint64_t ui = guest::deref(g_base + L::kUiOwner);
    return ui && guest::ok(ui + L::kUiInputOff, 1) && (guest::rd<uint8_t>(ui + L::kUiInputOff) & 1) != 0;
}

void forget() {
    g_pc = 0;
    g_seen = g_long_said = false;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    forget();
    hooks.add_mid(base + L::kObjectPressCall, &on_press);
    hooks.add_entry(base + L::kPcPopups, &on_popups);
    if (L::kPcEntryEnabled) hooks.add_entry(base + L::kPcEntryEnabled, &on_entry_enabled);
}

void game_frame(::Ctx* c, bool stage_up) {
    look_at_menu();
    if (stage_up) keep_lesson(c), end_lock(c);
    else g_locked_ns = 0;
    if (g_open && (!stage_up || !is_pc(g_open) || !guest::rd<uint8_t>(g_open + L::kPcMenuOpen))) g_open = 0;
    if (!g_pc) return;
    if (!stage_up || !is_pc(g_pc)) {
        NXLOG_I(kTag, "pc: the area or the PC went %.2f s after a press, before its menu opened", waited());
        forget();
        return;
    }
    if (guest::rd<uint8_t>(g_pc + L::kPcPending)) {
        if (!g_seen) {
            g_seen = true;
            say(c, "pressed, opening");
        } else if (!g_long_said && waited() >= kLongWaitSeconds) {
            g_long_said = true;
            say(c, "STILL WAITING with the controls taken");
        } else if (waited() >= kOpenDeadlineSeconds) {
            say(c, "never opened, closed so that the player has the controls again,");
            guest::call(c, g_base + L::kPcObjCloseR, g_pc, 0);   // not the cancel, which leaves the press waiting
            NXLOG_W(kTag, "pc: the wait for the menu ended at its deadline (%.0f s): waiting %u", kOpenDeadlineSeconds,
                    guest::rd<uint8_t>(g_pc + L::kPcPending));
            forget();
        }
        return;
    }
    if (guest::rd<uint8_t>(g_pc + L::kPcMenuOpen)) g_open = g_pc;
    say(c, g_open ? "menu open" : "ended without a menu");
    forget();
}

void let_go(::Ctx* c) {
    const uint64_t obj = scene_pc();
    if (!obj) {
        NXLOG_W(kTag, "pc: a scene used the PC and is over: there is no PC here");
        return;
    }
    const uint8_t waiting = guest::rd<uint8_t>(obj + L::kPcPending), open = guest::rd<uint8_t>(obj + L::kPcMenuOpen);
    const uint8_t held = guest::rd<uint8_t>(obj + L::kPcHeld);
    if (held && (waiting || open)) guest::call(c, g_base + L::kPcSceneOpen, obj, 0);   // on a closed PC the same call would open it
    NXLOG_I(kTag, "pc: a scene used the PC and is over: waiting %u -> %u, menu %u -> %u, held %u -> %u",
            waiting, guest::rd<uint8_t>(obj + L::kPcPending), open, guest::rd<uint8_t>(obj + L::kPcMenuOpen),
            held, guest::rd<uint8_t>(obj + L::kPcHeld));
}

void make_way(::Ctx* c) {
    const bool from_press = g_pc || g_open;
    const uint64_t obj = g_pc ? g_pc : g_open ? g_open : scene_pc();
    if (!is_pc(obj)) return;
    const uint8_t waiting = guest::rd<uint8_t>(obj + L::kPcPending), open = guest::rd<uint8_t>(obj + L::kPcMenuOpen);
    const uint8_t held = guest::rd<uint8_t>(obj + L::kPcHeld);
    if (!waiting && !open) return;
    if (g_lesson || ui_input_locked()) {
        NXLOG_I(kTag, "pc: kept open for a lesson scene (lesson 0x%x, input_off %d): waiting %u, menu %u, held %u",
                g_lesson, int(ui_input_locked()), waiting, open, held);
        return;
    }
    // The PC's cancel closes the menu, but leaves one that is still to open waiting; its close ends the wait. Both give the controls back.
    if (open) guest::call(c, g_base + L::kPcCancel, obj);
    else guest::call(c, g_base + L::kPcObjCloseR, obj, 0);
    NXLOG_I(kTag, "pc: closed for a scene (%s): waiting %u -> %u, menu %u -> %u, held %u -> %u",
            from_press ? "opened by player" : "opened by scene", waiting, guest::rd<uint8_t>(obj + L::kPcPending),
            open, guest::rd<uint8_t>(obj + L::kPcMenuOpen), held, guest::rd<uint8_t>(obj + L::kPcHeld));
    forget();
    g_open = 0;
}

State state() {
    const uint64_t obj = scene_pc();
    if (!obj) return {};
    return {true, guest::rd<uint8_t>(obj + L::kPcPending), guest::rd<uint8_t>(obj + L::kPcMenuOpen), guest::rd<uint8_t>(obj + L::kPcHeld)};
}

void log_command(uint32_t talk, uint32_t command, uint32_t seq, uint8_t seat, uint32_t open_arg, uint32_t held_arg, State before) {
    const State after = state();
    if (!before.found && !after.found) {
        NXLOG_I(kTag, "pc: talk %u command 0x%x (%u) for seat %u (%s, held_arg %u): no PC here",
                talk, command, seq, unsigned(seat), open_arg ? "open" : "close", held_arg);
        return;
    }
    NXLOG_I(kTag, "pc: talk %u command 0x%x (%u) for seat %u (%s, held_arg %u): waiting %u -> %u, menu %u -> %u, held %u -> %u",
            talk, command, seq, unsigned(seat), open_arg ? "open" : "close", held_arg,
            before.waiting, after.waiting, before.menu, after.menu, before.held, after.held);
}

bool in_menu() { return g_menu; }

void lesson(uint8_t entries) { g_lesson = entries; }

void stop() {
    forget();
    g_menu = false;
    g_link_play_logged = false;
    g_lesson = 0;
    g_open = 0;
    g_locked_ns = 0;
    g_base = 0;
}

}  // namespace nxrt::games::pkp::world::terminal::pc
