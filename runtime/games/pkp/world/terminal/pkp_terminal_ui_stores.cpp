// SPDX-License-Identifier: GPL-3.0-or-later
// The UI save-store cut (pkp_terminal_ui_stores.h).
#include "world/terminal/pkp_terminal_ui_stores.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_items.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "ui/pkp_screens.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_habitats.h"
#include "world/shared/pkp_world_trace.h"
#include "world/terminal/pkp_terminal_box.h"
#include "world/terminal/pkp_terminal_habitats.h"
#include "world/terminal/pkp_terminal_input.h"
#include "world/terminal/pkp_terminal_marks.h"
#include "world/terminal/pkp_terminal_tunnel.h"
#include "world/terminal/pkp_terminal_wall.h"

namespace nxrt::games::pkp::world::terminal::ui_stores {
namespace {
uint64_t g_base = 0;
std::atomic<uint32_t> g_cuts{0};

// Native popup A edits a private copy of these rows, including the game's linked entries.
// No guest callback runs under this lock. A late return cannot populate a different session. The rows count for the whole session, also
// while the tunnel is closed (a player being placed again): else a popup already seen opens again and again and keeps the input.
constexpr uint64_t kHistory = layout::kTipSeenBase - 1;
std::array<uint8_t, 1024> g_history{};
std::mutex g_history_mu;
uint64_t g_generation = 1;
// When this client last asked for a tip. A screen may unlock its tip every frame until the server's copy has it.
constexpr uint64_t kAskAgainNs = 5'000'000'000ull;
std::array<uint64_t, layout::kTipMax + 1> g_asked{};
}  // namespace

void clear_tutorial_history() {
    std::lock_guard lock(g_history_mu);
    g_history.fill(0);
    g_asked.fill(0);
    ++g_generation;
}

extern "C" uint64_t pkp_tip_begin(uint64_t root, uint8_t* rows, uint32_t id) {
    if (!root || !id || id > layout::kTipMax) return 0;
    std::lock_guard lock(g_history_mu);
    if (root != guest::deref(g_base + layout::kSaveRoot) ||
        !guest::read(root + kHistory, rows, g_history.size())) return 0;
    for (size_t i = 0; i < g_history.size(); ++i) rows[i] |= g_history[i];
    return g_generation;
}

extern "C" void pkp_tip_end(uint64_t generation, const uint8_t* rows, uint32_t id) {
    {
        std::lock_guard lock(g_history_mu);
        if (generation != g_generation) return;
        std::copy_n(rows, g_history.size(), g_history.begin());
    }
    trace::activity(trace::client, "tutorial id=%u personal presentation history=%u", id, unsigned(rows[id * 2 + 1]));
}

extern "C" uint8_t pkp_tip_read(uint64_t addr, uint8_t authoritative) {
    std::lock_guard lock(g_history_mu);
    const uint64_t root = guest::deref(g_base + layout::kSaveRoot);
    const uint64_t index = addr - root - kHistory;
    return root && index < g_history.size() ? uint8_t(authoritative | g_history[index]) : authoritative;
}

bool tip_unlock(uint64_t rows_root, uint32_t id, bool unlock) {
    namespace L = layout;
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    const bool shared = !root || rows_root == root + L::kTipUnlockRoot;
    const uint64_t at = L::kTipSeenBase + id * 2ull;
    uint8_t row = 0;
    if (!root || !id || id > L::kTipMax || !guest::read(root + at, &row, sizeof row)) return shared;
    if (unlock && (row & 1)) return false;
    {
        std::lock_guard lock(g_history_mu);
        const uint64_t now = qpc::now_ns();
        if (g_asked[id] && now - g_asked[id] < kAskAgainNs) return shared;
        g_asked[id] = now;
    }
    if (!unlock || !tunnel::active()) {   // the game never takes a tip back; a tip of one player is not taken from the others
        NXLOG_W(proto::kTag, "tips: tip %u stays as it is in the world: %s", id, unlock ? "the session is not up" : "a screen takes it back");
        return shared;
    }
    proto::Intent in;
    in.type = proto::IntentType::Mark;
    in.menu[0] = static_cast<uint32_t>(at);
    in.menu[1] = in.menu[2] = 1;
    const uint32_t seq = input::queue_intent(in);
    NXLOG_I(proto::kTag, "tips: tip %u is unlocked here, from %s: the server is asked for it (intent %u)", id, shared ? "a screen" : "a popup", seq);
    return shared;
}

bool tip_seen(uint32_t id) {
    std::lock_guard lock(g_history_mu);
    return id && id <= layout::kTipMax && (g_history[id * 2 + 1] & 4) != 0;
}

void install(uint64_t base) {
    clear_tutorial_history();
    g_base = base;
    g_cuts.store(0, std::memory_order_relaxed);
}

}  // namespace nxrt::games::pkp::world::terminal::ui_stores

extern "C" void pkp_terminal_ui_store(uint64_t fn, uint64_t addr, uint64_t value) {
    using namespace nxrt::games::pkp;
    namespace ui = world::terminal::ui_stores;
    namespace L = layout;
    const uint64_t base = ui::g_base;
    const uint64_t fn_rel = (base && fn >= base) ? (fn - base) : fn;
    const uint64_t root = base ? guest::deref(base + L::kSaveRoot) : 0;
    const uint64_t r_off = (root && addr >= root) ? (addr - root) : 0;

    // Under the native-visitor tunnel, bag slot removal (kBagRemoveMainFn / kBagRemoveHandyFn) updates the
    // client-owned working bag (kBagOnline, 130 slots) ONLY while dispatching a server ResponseResourceUse or
    // during a plain Bag 0x8d direct drop, or while the game's box screen, or the screen of the story's
    // materials drop, moves a stack into the open box.
    // Commit ONLY those exact two payload offsets inside kBagOnline via write_save; kBagOffline, all other callers, and all calls outside those narrow scopes remain cut.
    const bool allow_online_bag = world::terminal::tunnel::active() &&
                                  (world::terminal::tunnel::dispatching() || screens::plain_bag_open(base) || screens::box_open(base) || screens::drop_panel(base));
    if (allow_online_bag && root && addr >= root &&
        ((L::kBagRemoveMainFn && fn_rel == L::kBagRemoveMainFn) ||
         (L::kBagRemoveHandyFn && fn_rel == L::kBagRemoveHandyFn))) {
        constexpr uint64_t kOnlineBagStart = L::kSaveCommon + L::kBagOnline;
        constexpr uint64_t kOnlineBagEnd = kOnlineBagStart + world::proto::kBagSlots * items::kSlotSize;
        if (r_off >= kOnlineBagStart && r_off < kOnlineBagEnd) {
            const uint64_t slot_off = (r_off - kOnlineBagStart) % items::kSlotSize;
            if (slot_off == items::kSlotPayload) {
                const uint32_t v = static_cast<uint32_t>(value);
                world::terminal::wall::write_save(root, static_cast<uint32_t>(r_off), &v, sizeof v);
                return;
            }
            if (slot_off == items::kSlotPayload + 4) {
                const uint8_t v = static_cast<uint8_t>(value);
                world::terminal::wall::write_save(root, static_cast<uint32_t>(r_off), &v, sizeof v);
                return;
            }
        }
    }

    if (r_off && world::terminal::marks::store(root, r_off, static_cast<uint32_t>(value))) return;
    // Taking items out of box slots: the box on the player's screen is this game's to edit until it closes (pkp_terminal_box.h). Any other
    // box, such as one a workbench takes materials from, is the server's.
    if (L::kContainerRemoveFn && fn_rel == L::kContainerRemoveFn && r_off && world::terminal::box::may_write(r_off)) {
        const uint32_t v = static_cast<uint32_t>(value);
        const bool count = addr & 4;   // slots start on 8 bytes: the item word is at + 8, its count byte at + 12
        world::terminal::wall::write_save(root, static_cast<uint32_t>(r_off), &v, count ? 1 : 4);
        return;
    }

    const uint32_t n = ui::g_cuts.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n > 32 && n % 100 != 0) return;
    world::trace::activity(world::trace::client, "ui store: cut save write outside owner scope fn=+%llx r_off=0x%llx value=0x%llx cuts=%u",
                           static_cast<unsigned long long>(fn_rel), static_cast<unsigned long long>(r_off),
                           static_cast<unsigned long long>(value), n);
}

extern "C" void pkp_terminal_room_released(uint64_t room, uint32_t inside_kept) {
    using namespace nxrt::games::pkp;
    namespace L = layout;
    const uint64_t base = world::terminal::ui_stores::g_base;
    const uint64_t root = base ? guest::deref(base + L::kSaveRoot) : 0;
    uint8_t id = 0, state = 0;
    int16_t cell[3] = {};
    if (!root || !guest::read(room + L::kRoomBuilding, &id, sizeof id)) return;
    const uint64_t record = root + L::kBuildingSave + (id < L::kBuildingSaveCount ? id : 0) * L::kBuildingSaveSize;
    guest::read(record + L::kBuildingSaveCell, cell, sizeof cell);
    guest::read(record + L::kBuildingSaveState, &state, sizeof state);
    const int room_before = world::habitats::has_room(base, id);
    if (inside_kept)
        NXLOG_I(world::proto::kTag, "build: building %u's site made way for the finished building; its record stays (cell %d,%d,%d, state %u), room before %d, "
                "the inside is kept", unsigned(id), int(cell[0]), int(cell[1]), int(cell[2]), unsigned(state), room_before);
    else
        NXLOG_I(world::proto::kTag, "build: building %u is taken away: its room goes and the inside is emptied (cell %d,%d,%d, state %u), room before %d",
                unsigned(id), int(cell[0]), int(cell[1]), int(cell[2]), unsigned(state), room_before);
    if (inside_kept && id < L::kBuildingSaveCount) world::terminal::habitats::room_released(id);
}
