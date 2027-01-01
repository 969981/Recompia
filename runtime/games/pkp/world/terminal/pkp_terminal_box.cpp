// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: the storage box open on this player's screen (pkp_terminal_box.h).
#include "world/terminal/pkp_terminal_box.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_items.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "ui/pkp_screens.h"
#include "world/client/pkp_world_shared.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_container.h"
#include "world/terminal/pkp_terminal_tunnel.h"
#include "world/terminal/pkp_terminal_wall.h"

namespace nxrt::games::pkp::world::terminal::box {
namespace {

namespace L = layout;
using proto::kTag;

struct State {
    uint64_t base = 0, root = 0;
    uint64_t opened = 0;            // kind, type and id of the box on the screen; 0 none
    uint32_t live = 0;              // save root + where this game keeps the slots
    uint32_t shared = 0;            // save root + the same slots where the server's changes arrive
    std::string creatures;          // what the kit's screen says of its creatures, for the log
    std::vector<uint8_t> server;    // the server's bytes of them; empty: no box followed
    bool accepted = false;          // the server said yes to its close, its bytes are not back yet
};

State& st() {
    static State s;
    return s;
}

std::atomic<uint64_t> g_open{0};   // from << 32 | to, for the wall

// The shared bytes a slot range stands for. A visitor's game reads some boxes where it keeps its host's copy (layout::kHostCopies).
bool shared_offset(uint32_t live, size_t n, uint32_t* out) {
    for (const L::HostCopy& h : L::kHostCopies)
        if (live >= h.copy && live + n <= h.copy + (h.to - h.from)) return *out = h.from + (live - h.copy), true;
    for (const L::SharedRegion& r : L::kSharedRegions)
        if (live >= r.from && live + n <= r.to) return *out = live, true;
    return false;
}

const uint8_t* live_bytes(const State& s) { return reinterpret_cast<const uint8_t*>(s.root + s.live); }

// Shared bytes the server changed were just written to both places: the followed box's are the server's again there.
void on_server_write(uint32_t at, size_t n) {
    State& s = st();
    if (s.server.empty()) return;
    const uint64_t from = std::max(at, s.shared), to = std::min<uint64_t>(uint64_t{at} + n, uint64_t{s.shared} + s.server.size());
    if (from >= to) return;
    const size_t i = static_cast<size_t>(from - s.shared), bytes = static_cast<size_t>(to - from);
    std::memcpy(s.server.data() + i, live_bytes(s) + i, bytes);
    NXLOG_I(kTag, "box: the server changed %zu bytes of the %s box", bytes, s.opened ? "open" : "closing");
}

uint64_t box_screen(uint64_t base) {
    for (int d = 0; d < 4; ++d) {
        const screens::Top t = screens::top(base, 0, d);
        if (t.kind == screens::Kind::None) return 0;
        if (t.kind == screens::Kind::Bag) return t.screen && guest::ok(t.screen, L::kContainerScreenKind + 1) ? t.screen : 0;
    }
    return 0;
}

constexpr uint32_t kKit = 0xff, kDrop = 0xfe, kFuel = 0xfd, kRotomCd = 0xfc;   // no kinds of the box screen: kit, drop, fuel machine, Rotom's CD menu

void follow(::Ctx* c, uint64_t root, uint32_t kind, uint32_t type, uint32_t id) {
    State& s = st();
    if (s.accepted) restore("its close was accepted");
    s.accepted = false;
    s.server.clear();
    container::Slice slice;
    const bool found = kind == kKit || kind == kDrop || kind == kFuel
                           ? container::world_slice(c, s.base, type, id, true, &slice)
                           : container::slice(c, s.base, kind == kRotomCd ? proto::kStoragePanel : kind, type, id, &slice);
    const uint64_t at = found ? container::first_byte(slice) : 0, off = at - root;
    const size_t n = container::span(slice);
    uint32_t shared = 0;
    if (!found || at < root || off + n > UINT32_MAX || !shared_offset(static_cast<uint32_t>(off), n, &shared)) {
        NXLOG_W(kTag, "box: kind=%u type=%u id=%u opened, but its %u slots are not shared with the server: the wall keeps them", kind, type, id, slice.count);
        return;
    }
    s.root = root;
    s.live = static_cast<uint32_t>(off);
    s.shared = shared;
    s.server.assign(live_bytes(s), live_bytes(s) + n);
    NXLOG_I(kTag, "box: kind=%u type=%u id=%u opened, %u slots%s", kind, type, id, slice.count, shared != s.live ? " (the host's copy)" : "");
}

// The creatures the kit's screen shows and what it knows of each; a line when that changes.
void log_creatures(uint64_t kit) {
    const uint64_t list = guest::ok(kit + L::kKitCreaturesNeeded, 4) ? guest::rd<uint64_t>(kit + L::kKitCreatures) : 0;
    const uint64_t n = list ? guest::rd<uint64_t>(kit + L::kKitCreatures + 8) : 0;
    if (n > 128 || (n && !guest::ok(list, n * L::kKitCreatureSize))) return;
    char t[96];
    std::snprintf(t, sizeof t, "needs %u:", guest::rd<uint32_t>(kit + L::kKitCreaturesNeeded));
    std::string s = t;
    for (uint64_t i = 0; i < n; ++i) {
        const uint64_t e = list + i * L::kKitCreatureSize;
        std::snprintf(t, sizeof t, " %u (0x%x)%s%s%s", guest::rd<uint16_t>(e), guest::rd<uint16_t>(e + L::kKitCreatureId),
                      guest::rd<uint8_t>(e + L::kKitCreatureFollows) ? " follows" : "", guest::rd<uint8_t>(e + L::kKitCreatureNear) ? " can be asked" : "",
                      guest::rd<uint8_t>(e + L::kKitCreatureCalled) ? " counted" : "");
        s += t;
    }
    if (s == st().creatures) return;
    st().creatures = s;
    NXLOG_I(kTag, "box: the kit's screen %s", s.c_str());
}

}  // namespace

void install(uint64_t base) {
    reset();
    st().base = base;
    client::shared::set_write_observer(&on_server_write);
}

void reset() {
    State& s = st();
    g_open.store(0, std::memory_order_release);
    s.root = s.opened = 0;
    s.accepted = false;
    s.server.clear();
}

bool update(::Ctx* c) {
    State& s = st();
    const uint64_t root = s.base ? guest::deref(s.base + L::kSaveRoot) : 0;
    if (!root || (s.root && s.root != root)) {
        reset();
        return false;
    }
    // The story's materials drop stays the box while another screen is over it, and is asked last otherwise.
    const uint64_t panel = tunnel::active() ? screens::drop_panel(s.base) : 0, kept = s.opened >> 24 == kDrop ? panel : 0;
    const uint64_t screen = tunnel::active() && !kept && screens::box_open(s.base) ? box_screen(s.base) : 0;
    const uint64_t kit = tunnel::active() && !kept && !screen ? screens::kit_panel(s.base) : 0;
    const uint64_t fuel = tunnel::active() && !kept && !screen && !kit ? screens::fuel_panel(s.base) : 0;
    const uint64_t rotom = tunnel::active() && !kept && !screen && !kit && !fuel ? screens::rotom_cd_panel(s.base) : 0;
    const uint64_t drop = screen || kit || fuel || rotom ? 0 : panel;
    if (screen || kit || fuel || rotom || drop) {
        const uint32_t kind = kit ? kKit : fuel ? kFuel : rotom ? kRotomCd : drop ? kDrop : guest::rd<uint8_t>(screen + L::kContainerScreenKind);
        const uint32_t type = rotom ? proto::kStorageType
                                    : guest::rd<uint8_t>(kit ? kit + L::kKitPanelType : fuel ? fuel + L::kFuelPanelType : drop ? drop + L::kDropPanelType : screen + L::kContainerScreenType);
        const uint32_t id = guest::rd<uint16_t>(kit ? kit + L::kKitPanelId : fuel ? fuel + L::kFuelPanelId : rotom ? rotom + L::kRotomCdActorId : drop ? drop + L::kDropPanelId : screen + L::kContainerScreenId);
        const uint64_t what = uint64_t{kind} << 24 | uint64_t{type} << 16 | id;
        if (what != s.opened) {
            follow(c, root, kind, type, id);
            s.creatures.clear();
        }
        if (kit) log_creatures(kit);
        s.opened = what;
        g_open.store(s.server.empty() ? 0 : uint64_t{s.live} << 32 | (s.live + s.server.size()), std::memory_order_release);
    } else {
        s.opened = 0;
        g_open.store(0, std::memory_order_release);
    }
    return !s.server.empty() && std::memcmp(live_bytes(s), s.server.data(), s.server.size()) != 0;
}

void restore(const char* why) {
    State& s = st();
    if (s.server.empty() || std::memcmp(live_bytes(s), s.server.data(), s.server.size()) == 0) return;
    const bool written = wall::write_save(s.root, s.live, s.server.data(), s.server.size());
    NXLOG_I(kTag, "box: the server's contents %s (%s)", written ? "put back" : "could not be put back", why ? why : "restore");
}

void accepted() {
    st().accepted = !st().server.empty();
    settled();   // at once, or when its screen is gone
}

void settled() {
    State& s = st();
    if (s.opened) return;
    if (s.accepted) restore("its close was accepted");
    s.accepted = false;
    s.server.clear();
}

bool may_write(uint64_t save_off) {
    const uint64_t r = g_open.load(std::memory_order_acquire);
    if (!r) return false;
    constexpr uint64_t kBag = L::kSaveCommon + L::kBagOnline, kBagEnd = kBag + proto::kBagSlots * items::kSlotSize;
    return (save_off >= (r >> 32) && save_off < (r & 0xffffffffu)) || (save_off >= kBag && save_off < kBagEnd);
}

bool unsent_edit(uint32_t at, size_t n) {
    const State& s = st();
    return !s.server.empty() && at < s.shared + s.server.size() && at + n > s.shared;
}

}  // namespace nxrt::games::pkp::world::terminal::box
