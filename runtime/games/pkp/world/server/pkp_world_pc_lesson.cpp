// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the story's lessons at the computer (pkp_world_pc_lesson.h).
#include "world/server/pkp_world_pc_lesson.h"

#include <array>
#include <atomic>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_executor.h"
#include "world/server/pkp_world_story_players.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::pc_lesson {
namespace {

using proto::kTag;
namespace L = layout;

constexpr uint64_t kLookNs = 250'000'000;

uint64_t g_base = 0;
uint64_t g_next_ns = 0;
uint8_t g_lesson = 0;                               // the entries the story waits for, a bit each
std::array<uint8_t, players::kSlots> g_shown{};     // what each seat's menu has
std::array<std::atomic<bool>, players::kSlots> g_menu{};
std::array<bool, players::kSlots> g_told{};          // the quests know that this seat opened the menu
int g_in_menu = -1;                                 // who had the menu open when the story asked last

const char* name(uint8_t lesson) {
    return !lesson ? "none, the computer is free" : lesson == proto::kLessonChallenges ? "the challenges" : lesson == proto::kLessonShop ? "the shop" : "both";
}

// The story has a record that would run if a player opened this page now.
bool waits_for(::Ctx* c, uint64_t scheduler, uint8_t page) {
    const uint64_t list = scheduler + L::kContentsPcPageList, kind_at = scheduler + L::kContentsNoticeKind, page_at = scheduler + L::kPcPageNoticePage;
    const uint32_t n = guest::rd<uint32_t>(list + L::kContentsListCount);
    if (!n || n > L::kContentsPoolMax) return false;
    const uint32_t kind = guest::rd<uint32_t>(kind_at);
    const uint8_t was = guest::rd<uint8_t>(page_at);
    guest::wr<uint32_t>(kind_at, static_cast<uint32_t>(proto::StoryNoticeKind::PcPage));
    guest::wr<uint8_t>(page_at, page);
    const uint64_t out = guest::scratch(c, 0x200) + 0x100;
    bool waits = false;
    uint64_t node = guest::rd<uint64_t>(list + L::kContentsListFirst);
    for (uint32_t i = 0; i < n && !waits && node != list && guest::ok(node, L::kContentsNodeNext + 8); ++i, node = guest::rd<uint64_t>(node + L::kContentsNodeNext)) {
        const uint64_t rec = guest::rd<uint64_t>(node);
        if (!guest::ok(rec, L::kContentsRecProgress + 8)) break;
        const uint32_t entry = guest::rd<uint32_t>(rec + L::kContentsRecEntry);
        if (entry >= L::kContentsEntryCount || (guest::rd<uint8_t>(rec + L::kContentsRecOff) & 3) || guest::rd<uint16_t>(rec + L::kContentsRecState)) continue;
        if (guest::rd<uint32_t>(scheduler + L::kContentsEntries + entry * L::kContentsEntrySize + L::kContentsEntryStatus) >= L::kContentsEntryAlive) continue;
        if (const uint64_t p = guest::rd<uint64_t>(rec + L::kContentsRecProgress); guest::ok(p + L::kContentsProgState, 1) &&
            guest::rd<uint8_t>(p + L::kContentsProgState)) continue;   // it runs, or it has run
        guest::wr<uint32_t>(out, 0);
        guest::wr<uint64_t>(out + 8, 0);
        guest::call_n<6>(c, g_base + L::kContentsConditionTrue, {0, entry, guest::rd<uint64_t>(rec + L::kContentsRecCond), out, out + 8, 0}, out - 0x100);
        waits = guest::rd<uint32_t>(out) != 0;
    }
    guest::wr<uint8_t>(page_at, was);
    guest::wr<uint32_t>(kind_at, kind);
    return waits;
}

uint8_t lesson(::Ctx* c) {
    const uint64_t gm = guest::deref(g_base + L::kGameState), scheduler = gm ? guest::deref(gm + L::kContentsScheduler) : 0;
    if (!scheduler || !guest::ok(scheduler + L::kContentsPcPageList, L::kContentsListSize) || !guest::ok(scheduler + L::kContentsNoticeKind, 4) ||
        !(guest::rd<uint8_t>(gm + L::kStateStoryOn) & 1))
        return g_lesson;   // the story does not run now, what it waits for stays
    return static_cast<uint8_t>((waits_for(c, scheduler, 0) ? proto::kLessonChallenges : 0) | (waits_for(c, scheduler, 1) ? proto::kLessonShop : 0));
}

void open_own_menu(::Ctx* c) {
    const uint64_t menu = guest::deref(g_base + L::kUiOwner);
    if (!menu || !guest::ok(menu + L::kPcLocks, 1)) return;
    for (const uint32_t bit : {L::kPcLockChallenges, L::kPcLockShop})
        if (guest::rd<uint8_t>(menu + L::kPcLocks) >> bit & 1) guest::call(c, g_base + L::kPcLockClear, menu, bit);
}

// The game tells its quests that the computer was used at the press, which runs in the player's game. The quests are here.
void tell_quests(::Ctx* c) {
    for (unsigned i = 0; i < players::kSlots; ++i) {
        const bool open = g_menu[i].load(std::memory_order_relaxed);
        if (!open || g_told[i]) {
            g_told[i] = open;
            continue;
        }
        const uint64_t quests = guest::deref(guest::deref(g_base + L::kQuestEventGot));
        if (!quests) continue;   // told with a later frame
        g_told[i] = true;
        const bool taken = guest::call(c, g_base + L::kPcUsedQuest, quests) & 1;
        NXLOG_I(kTag, "story: %s used the computer, the quests are told: %s", actions::who_in(i).c_str(), taken ? "one waited for it" : "none waits for it");
    }
}

int on_in_menu(::Ctx* c, uint64_t, void*) {
    if (!g_base || (c->x[0] & 1)) return 0;
    int who = -1;
    for (unsigned i = 0; i < players::kSlots && who < 0; ++i)
        if (g_menu[i].load(std::memory_order_relaxed) && story_players::here(i)) who = static_cast<int>(i);
    if (who >= 0) {
        c->x[0] = 1;
        story_players::involved(static_cast<unsigned>(who), "has the computer's menu open");
    }
    if (std::exchange(g_in_menu, who) != who)
        NXLOG_I(kTag, "story: it asks for a player with the computer's menu open: %s", who < 0 ? "nobody" : actions::who_in(static_cast<unsigned>(who)).c_str());
    return 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    stop();
    if (!L::kPcPageNotice) return;
    g_base = base;
    hooks.add_mid(base + L::kStoryInPcMenu, &on_in_menu);
}

void stop() {
    g_base = 0;
    g_next_ns = 0;
    g_lesson = 0;
    g_shown.fill(0);
    for (auto& m : g_menu) m = false;
    g_told.fill(false);
    g_in_menu = -1;
}

void seat(unsigned slot, bool menu) {
    if (slot < players::kSlots) g_menu[slot] = menu;
}

bool in_menu(unsigned slot) {
    return slot < players::kSlots && g_menu[slot].load(std::memory_order_relaxed);
}

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base || !stage_up) return;
    open_own_menu(c);
    tell_quests(c);
    if (const uint64_t now = qpc::now_ns(); now >= g_next_ns) {
        g_next_ns = now + kLookNs;
        const uint8_t next = lesson(c);
        if (next != g_lesson) NXLOG_I(kTag, "story: lesson at the computer: %s (before: %s)", name(next), name(g_lesson));
        g_lesson = next;
    }
    for (unsigned i = 0; i < players::kSlots; ++i) {
        if (!story_players::here(i)) {
            g_shown[i] = 0;   // it gets the lesson again when it is back
            continue;
        }
        if (g_shown[i] == g_lesson) continue;
        g_shown[i] = g_lesson;
        proto::Cue cue;
        cue.kind = proto::CueKind::PcLesson;
        cue.id = g_lesson;
        executor::cue(static_cast<int>(i), std::move(cue));
        NXLOG_I(kTag, "story: %s has the lesson at the computer now: %s", actions::who_in(i).c_str(), name(g_lesson));
    }
}

}  // namespace nxrt::games::pkp::world::server::pc_lesson
