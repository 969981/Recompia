// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: past the title with no press (pkp_world_title.h). The title object is found as the getter finds it: the UI list of
// *(main + kUiOwner), entry kTitleClass, two pointers in. It waits for a press while its input is on, its state is 1 and its result is
// still -1; there the hook writes 1 (continue), as a press of A and the title's own animation would, and the getter, which runs on,
// returns it.
#include "world/shared/pkp_world_title.h"

#include <atomic>

#include "core/pkp_guest.h"
#include "core/pkp_hook_set.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::title {
namespace {

using proto::kTag;
namespace L = layout;
constexpr uint32_t kWaiting = 1, kNoResult = 0xffffffffu, kContinue = 1;

uint64_t g_base = 0;
const char* g_who = "";
std::atomic<bool> g_cleared{false}, g_passed{false}, g_name_logged{false}, g_held{false};

uint64_t title_object() {
    const uint64_t owner = guest::rd<uint64_t>(g_base + L::kUiOwner);
    if (!guest::ok(owner, L::kUiCount + 8)) return 0;
    const uint64_t list = guest::rd<uint64_t>(owner + L::kUiList);
    const uint64_t count = guest::rd<uint64_t>(owner + L::kUiCount);
    const uint64_t index = count > L::kTitleClass ? L::kTitleClass : 0;
    if (!guest::ok(list + index * 8, 8)) return 0;
    const uint64_t entry = guest::rd<uint64_t>(list + index * 8);
    if (!guest::ok(entry, 8)) return 0;
    const uint64_t holder = guest::rd<uint64_t>(entry);
    if (!guest::ok(holder, 16) || !guest::rd<uint64_t>(holder + 8)) return 0;
    const uint64_t inner = guest::rd<uint64_t>(holder);
    if (!guest::ok(inner, 8)) return 0;
    const uint64_t obj = guest::rd<uint64_t>(inner);
    return guest::ok(obj, L::kTitleInput + 1) ? obj : 0;
}

void clear_unclean_exit() {
    const uint64_t save = guest::rd<uint64_t>(g_base + L::kSaveRoot);
    if (!guest::ok(save, L::kSaveFlags + 1)) return;
    const uint8_t flags = guest::rd<uint8_t>(save + L::kSaveFlags);
    if (!(flags & L::kSaveUncleanExit)) return;
    guest::wr<uint8_t>(save + L::kSaveFlags, flags & ~L::kSaveUncleanExit);
    if (!g_cleared.exchange(true)) NXLOG_I(kTag, "%s: the world save's \"did not disconnect correctly\" mark cleared in memory", g_who);
}

// Entry of the title's result getter, game thread.
int on_title_result(::Ctx* c, uint64_t, void*) {
    if (g_held.load(std::memory_order_relaxed) || !g_base) return 0;
    clear_unclean_exit();
    const uint64_t obj = title_object();
    if (!obj || !guest::rd<uint8_t>(obj + L::kTitleInput) || guest::rd<uint32_t>(obj + L::kTitleState) != kWaiting ||
        guest::rd<uint32_t>(obj + L::kTitleResult) != kNoResult)
        return 0;
    if (guest::call(c, g_base + L::kTitleNameMissing, 0) & 1) {
        if (!g_name_logged.exchange(true))
            NXLOG_W(kTag, "%s: the world save's player has no name yet: the title waits for a press (the name entry comes first)", g_who);
        return 0;
    }
    guest::wr<uint32_t>(obj + L::kTitleResult, kContinue);
    if (!g_passed.exchange(true)) NXLOG_I(kTag, "%s: past the title with no press (the world save continues)", g_who);
    return 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base, const char* who) {
    g_base = base;
    g_who = who;
    hooks.add_entry(base + L::kTitleResultGetter, &on_title_result);
}

void hold() {
    if (!g_held.exchange(true)) NXLOG_I(kTag, "%s: the title waits for the player's own press from now on", g_who);
}

void reset() {
    g_base = 0;
    g_cleared = g_passed = g_name_logged = g_held = false;
}

}  // namespace nxrt::games::pkp::world::title
