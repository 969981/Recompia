// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client write wall (pkp_terminal_wall.h).
#include "world/terminal/pkp_terminal_wall.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_items.h"
#include "core/pkp_layout.h"
#include "core/pkp_site_check.h"
#include "nxrt/dispatch.h"
#include "nxrt/kernel.h"
#include "nxrt/log.h"
#include "world/terminal/pkp_terminal_activity.h"
#include "world/terminal/pkp_terminal_album.h"
#include "world/terminal/pkp_terminal_box.h"
#include "world/terminal/pkp_terminal_cell_log.h"
#include "world/terminal/pkp_terminal_challenge_flags.h"
#include "world/terminal/pkp_terminal_character.h"
#include "world/terminal/pkp_terminal_daily_finds.h"
#include "world/terminal/pkp_terminal_day.h"
#include "world/terminal/pkp_terminal_ui_stores.h"
#include "world/shared/pkp_world_trace.h"
#include "nxrt/memory.h"
#include "nxrt/write_watch.h"
#include "ui/pkp_screens.h"
#include "world/client/pkp_world_apply.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_anim.h"
#include "world/shared/pkp_world_placing.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_residents.h"
#include "world/terminal/pkp_terminal_input.h"
#include "world/terminal/pkp_terminal_item_requests.h"
#include "world/terminal/pkp_terminal_liquid.h"
#include "world/terminal/pkp_terminal_mode.h"
#include "world/terminal/pkp_terminal_moves.h"
#include "world/terminal/pkp_terminal_pp.h"
#include "world/terminal/pkp_terminal_puppets.h"
#include "world/terminal/pkp_terminal_queued_parts.h"
#include "world/terminal/pkp_terminal_story_notices.h"
#include "world/terminal/pkp_terminal_talk.h"
#include "world/terminal/pkp_terminal_tunnel.h"
#include "world/terminal/pkp_terminal_writer_log.h"

namespace nxrt::games::pkp::world::terminal::wall {
namespace {

namespace L = layout;
namespace ww = nxrt::mem::ww;
using proto::kTag;

constexpr uint64_t kPage = 0x1000;
constexpr uint64_t kAllocGran = 0x10000;

thread_local int g_owner_depth = 0;
thread_local int g_tunnel_response_depth = 0;
thread_local bool g_in_bag_edit = false;

struct State {
    bool break_pending = false, break_roles = false;
    uint64_t base = 0;
    Mode mode = Mode::Census;
    uint64_t root = 0;
    ww::Region* region = nullptr;
    uint64_t first_page = 0;      // interior pages [first_page, first_page + armed_pages) avoiding unaligned heap boundary pages
    uint64_t armed_pages = 0;
    void* alias_view = nullptr;   // dual-mapped RW private view when heap_has_section()
    uint64_t alias_base_off = 0;  // heap offset of alias_view[0]
    uint64_t alias_size = 0;
    bool is_armed = false;
    std::atomic<uint64_t> violations{0};
    std::atomic<uint64_t> logic_violations{0};
    std::atomic<uint64_t> habitat_tick_skips{0};
    bool center_server = false, center_sent = false;   // game thread: the Pokemon Center machine's bit as the server last gave it; told of since
    std::atomic_flag building_role_logged{};
    std::mutex log_mu;
    std::unordered_map<uint64_t, uint64_t> seen;  // key = (page << 24) ^ (guest_fn & 0xffffff) -> hit count
#if NXRT_TESTTOOLS
    std::vector<ViolationEntry> entries;
#endif
    std::vector<uint64_t> written_scratch;
    uint64_t cached_own_actor = 0;
    uint16_t cached_own_mov_idx = 0xffffu;
};

State& st() {
    static State s;
    return s;
}

const char* mode_name(Mode m) {
    switch (m) {
        case Mode::Census: return "census (log-only + re-arm)";
        case Mode::HardFail: return "hard-fail (abort)";
        case Mode::DetectLog: return "detect-and-log";
    }
    return "?";
}

const char* domain_of(uint32_t off) {
    for (const L::WorldDomain& d : L::kWorldDomains)
        if (off >= d.from && off < d.to) return d.name;
    if (off >= L::kSaveSystemPart && off < L::kSaveCommon) return "m_systemSave";
    return "unmapped";
}

ww::FaultAction on_write_fault(uint64_t addr, uint64_t host_rip, void*) {
    if (g_owner_depth > 0) return ww::FaultAction::Release;
    State& s = st();
    if (s.root && addr >= s.root) {
        const uint64_t r_off = addr - s.root;
        // Client-owned own player's skill record (slot 0: PP and food-buff fields).
        // Other players' skill records (slots 1..3) and all server-owned domains remain guarded.
        constexpr uint64_t kOwnSkillStart = L::kSaveSkills;
        constexpr uint64_t kOwnSkillEnd = L::kSaveSkills + L::kSkillSize;
        if (r_off >= kOwnSkillStart && r_off < kOwnSkillEnd) {
            return ww::FaultAction::Release;
        }
        if (L::touches_client_own(r_off, 1)) return ww::FaultAction::Release;   // the player's own bytes, never the world's
        // The player answers "Always Display Handy Bag": the game writes back the whole word, but only this function changes nothing else in it.
        if (L::kHandyBagSet && r_off == L::kHandyBagWord && nxrt::guest_function_of(host_rip) == s.base + L::kHandyBagSet)
            return ww::FaultAction::Release;
        // The player's camera goes into the strafe style or out of it: the same word, and this function too changes one bit of it only.
        if (L::kStrafeSet && r_off == L::kStrafeWord && nxrt::guest_function_of(host_rip) == s.base + L::kStrafeSet) return ww::FaultAction::Release;
        // This player's game notes that its special area music is over. The note belongs to this game; the story flags in the word stay as they are.
        if (L::kMusicStep && r_off == L::kMusicOverWord && nxrt::guest_function_of(host_rip) == s.base + L::kMusicStep) return ww::FaultAction::Release;
        // Resting at the Pokemon Center machine sets a bit of the stage flags word; tell_center_machine() sees it.
        if (L::kCenterMachineCmd && r_off == L::kCenterMachineWord && nxrt::guest_function_of(host_rip) == s.base + L::kCenterMachineCmd)
            return ww::FaultAction::Release;
        // Inspecting a creature trace sets its hint bit in m_habitatHistory[hab]+4 inline; release it (forwarded in habitats::on_hint_told).
        if (L::kTraceInvestigate && r_off >= L::kHabitatHistory + L::kHabitatHistorySize + 4 &&
            r_off < L::kHabitatHistory + (L::kHabitatMax + 1) * L::kHabitatHistorySize &&
            (r_off - L::kHabitatHistory) % L::kHabitatHistorySize == 4 &&
            nxrt::guest_function_of(host_rip) == s.base + L::kTraceInvestigate) {
            return ww::FaultAction::Release;
        }
        if (box::may_write(r_off)) return ww::FaultAction::Release;   // the game's box screen moving items (pkp_terminal_box.h)
        if (mode::may_write(r_off)) return ww::FaultAction::Release;   // a creature sits down or gets up (pkp_terminal_mode.h)
        if (character::may_write(r_off)) return ww::FaultAction::Release;   // the look the player chose (pkp_terminal_character.h)
        if (daily_finds::may_write(r_off)) return ww::FaultAction::Release;   // a find that is over (pkp_terminal_daily_finds.h)
        const uint64_t guest_fn = nxrt::guest_function_of(host_rip);
        const uint64_t fn_rel = (guest_fn && s.base && guest_fn >= s.base) ? (guest_fn - s.base) : 0;
        if (item_requests::edits_building(s.root, r_off, fn_rel)) return ww::FaultAction::Release;   // a kit this player opens or closes
        if (r_off >= L::kHouseInside && r_off < L::kHouseInside + 4) return ww::FaultAction::Release;   // which house its player is in
        if (r_off >= L::kMapData && r_off < L::kMapDataEnd) return ww::FaultAction::Release;   // the map's picture, drawn from the blocks here
        if (r_off >= L::kPhotoAlbum && r_off < L::kSaveRootSize) return ww::FaultAction::Release;   // the player's own photo album
        // The player's own options and button assignments, saved in a file of this PC only. The name and user id before them stay guarded.
        if (r_off >= L::kSystemOptions && r_off < L::kSaveCommon) return ww::FaultAction::Release;
        if (album::may_write(r_off)) return ww::FaultAction::Release;   // what the game's packing renews while it writes that album
        // The photo screen marks what was photographed for the first time; the server is told (pkp_terminal_photo_count.h).
        if (r_off > L::kPhotoHistory && r_off <= L::kPhotoHistory + L::kPhotoSubjectMax) return ww::FaultAction::Release;
        // Ground items: every game moves its own copy, as in the game's own online play; the server sends where an item came to rest.
        constexpr uint64_t kDropSaveEnd = L::kDropSave + uint64_t{L::kDropImportantCount + L::kDropNormalCount} * L::kDropElemSize;
        if (L::kDropSave && r_off >= L::kDropSave && r_off < kDropSaveEnd) return ww::FaultAction::Release;
        constexpr uint64_t kOnlineBagStart = L::kSaveCommon + L::kBagOnline;
        constexpr uint64_t kOnlineBagEnd = kOnlineBagStart + proto::kBagSlots * items::kSlotSize;
        // The game's own screens change the bag themselves before they ask the host: the bag screen moves a stack between the bag and the
        // pocket row and sends the whole bag when it closes, the trade screen puts the ware, or a payment given back, into it,
        // an event the item it gives.
        if (r_off >= kOnlineBagStart && r_off < kOnlineBagEnd && item_requests::edits_bag()) return ww::FaultAction::Release;
        if (g_tunnel_response_depth > 0) {
            constexpr uint64_t kSelSlotStart = L::kSelectedSlot;
            constexpr uint64_t kSelSlotEnd = kSelSlotStart + 4;
            if ((r_off >= kOnlineBagStart && r_off < kOnlineBagEnd) ||
                (r_off >= kSelSlotStart && r_off < kSelSlotEnd)) {
                return ww::FaultAction::Release;
            }
        }
    }
    const uint64_t count = s.violations.fetch_add(1, std::memory_order_relaxed) + 1;
    const uint64_t guest_fn = nxrt::guest_function_of(host_rip);
    const uint64_t fn_rel = (guest_fn && s.base && guest_fn >= s.base) ? (guest_fn - s.base) : guest_fn;
    const uint32_t r_off = (s.root && addr >= s.root) ? static_cast<uint32_t>(addr - s.root) : 0;
    const char* dom = domain_of(r_off);

    bool should_log = true;
    uint64_t hits = 1;
    {
        std::lock_guard<std::mutex> lk(s.log_mu);
        const uint64_t key = ((addr >> 12) << 24) ^ (fn_rel & 0xffffffull);
        hits = ++s.seen[key];
#if NXRT_TESTTOOLS
        if (s.entries.size() < 64 && hits == 1)
            s.entries.push_back({false, r_off, fn_rel, hits, dom, ""});
        else {
            for (auto& e : s.entries)
                if (!e.is_logic && (e.r_off >> 12) == (r_off >> 12) && e.fn_rel == fn_rel) { e.hits = hits; break; }
        }
#endif
        if (s.mode == Mode::DetectLog) should_log = (hits == 1);
        else if (s.mode == Mode::Census) should_log = (hits <= 5 || hits % 100 == 0);
    }

    if (should_log) {
        NXLOG_E(kTag, "write-wall VIOLATION #%llu [%s]: write to R+0x%x (%s, addr 0x%llx) from main+0x%llx (host RIP 0x%llx, hit #%llu)",
                static_cast<unsigned long long>(count), mode_name(s.mode), r_off, dom,
                static_cast<unsigned long long>(addr), static_cast<unsigned long long>(fn_rel),
                static_cast<unsigned long long>(host_rip), static_cast<unsigned long long>(hits));
        if (count == 1 && s.mode == Mode::DetectLog) trace::report(trace::client, "write-wall-detected");
        if (s.mode == Mode::HardFail) {
            // The lift synchronizes registers at call boundaries. Record the last snapshot
            // without walking guest memory or taking memory-map locks inside the fault handler.
            if (const auto* ctx = kernel::current_ctx()) {
                NXLOG_E(kTag, "write-wall last guest call lr=%llx fp=%llx x19=%llx x20=%llx x21=%llx x22=%llx",
                        static_cast<unsigned long long>(ctx->x[30]), static_cast<unsigned long long>(ctx->x[29]),
                        static_cast<unsigned long long>(ctx->x[19]), static_cast<unsigned long long>(ctx->x[20]),
                        static_cast<unsigned long long>(ctx->x[21]), static_cast<unsigned long long>(ctx->x[22]));
            }
            trace::report(trace::client, "write-wall-abort");
            nxrt::log_flush();
            std::abort();
        }
    }

    return s.mode == Mode::HardFail ? ww::FaultAction::Abort : ww::FaultAction::Release;
}

// Non-A1 dig-spot/drop/sound trigger inside SetBlock (0x137e20): never run on terminal client.
// Replicated server cell applies run inside OwnerScope (g_owner_depth > 0); only count unauthorized calls outside OwnerScope.
int on_dig_spot_reward(::Ctx*, uint64_t, void*) {
    if (g_owner_depth == 0) record_logic_violation("dig_spot_reward invoked on client", L::kDigSpotReward);
    return 1;
}

// Only the server advances construction. Keep the native visitor update for presentation.
int building_visitor(::Ctx* c, uint64_t, void*) {
    if (!st().building_role_logged.test_and_set(std::memory_order_relaxed))
        NXLOG_I(kTag, "write-wall: building update uses native visitor path (previous role bit %u)", unsigned(c->x[0] & 1));
    c->x[0] = 1;
    return 0;
}

// Popup A keeps native tutorial eligibility and UI, and writes to private rows. Only the server records unlocks and seen flags.
int present_tip(::Ctx* c, uint64_t, void*) {
    if ((c->x[0] & 0xff) == 0) {
        const uint32_t tip = static_cast<uint32_t>(c->x[1]);
        const bool seen = ui_stores::tip_seen(tip);
        if (c->x[3] & 1) {
            trace::activity(trace::client, "tutorial id=%u persistent history protected (a=%u seen=%u caller=+%llx)",
                            tip, unsigned(c->x[2] & 0xff), unsigned(seen),
                            static_cast<unsigned long long>(c->x[30] - st().base));
            c->x[3] &= ~uint64_t{1};
        } else {
            trace::activity(trace::client, "tutorial id=%u open (a=%u b=0 seen=%u caller=+%llx)",
                            tip, unsigned(c->x[2] & 0xff), unsigned(seen),
                            static_cast<unsigned long long>(c->x[30] - st().base));
        }
    }
    return 0;
}

// Inside OwnerScope too: a pickup's answer unlocks a tip there. The server's own unlocks come as bytes, not through this call.
int on_tip_unlock(::Ctx* c, uint64_t, void*) {
    return ui_stores::tip_unlock(c->x[0], static_cast<uint32_t>(c->x[1]) & 0xffff, c->x[2] & 1) ? 1 : 0;
}

int cut_server_writer(::Ctx*, uint64_t, void*) { return 1; }

int cut_outside_owner(::Ctx*, uint64_t, void*) { return g_owner_depth == 0 ? 1 : 0; }

int on_scene_queued(::Ctx* c, uint64_t, void*) {
    if (g_owner_depth > 0) {
        story_notices::in_grant("scene", static_cast<uint32_t>(c->x[1]) & 0xffff);
        return 0;
    }
    story_notices::scene(c, st().base);
    return 1;
}

// Worker-thread habitat/weather countdown tick: server-owned write to R+0xa447e8..0xa447f8 / R+0xa447c8.
// Cut outside OwnerScope on the client; rate-limit the skip log (1st hit, then every 1000th) so logs prove it ran and was cut.
int on_habitat_countdown_tick(::Ctx*, uint64_t, void*) {
    if (g_owner_depth > 0) return 0;
    const uint64_t n = st().habitat_tick_skips.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n == 1 || n % 1000 == 0) {
        NXLOG_I(kTag, "write-wall: skipped server-owned habitat countdown tick outside OwnerScope (hit #%llu)",
                static_cast<unsigned long long>(n));
    }
    return 1;
}

// The contents notifier owns every notice post and its matcher 0x133020 stores a record's queued bit in the save (the starter wagon
// abort wrote through its notice path). The client schedules no contents: the server's own run posts every notice that counts and the
// result reaches this client through apply. Outside OwnerScope answer as the game's own closed story gate does, 0 with nothing queued.
// What only this game knows of is sent to the server first (pkp_terminal_story_notices.h), also a use that runs within the server's answer.
// One line per notice kind, then every 100th, names the poster so the next log shows which native path reached it.
int on_contents_notice(::Ctx* c, uint64_t, void*) {
    if (g_owner_depth > 0) {
        story_notices::in_grant(c, st().base);
        return 0;
    }
    story_notices::forward(c, st().base);
    static std::atomic<uint32_t> seen[64];
    uint32_t kind = 0;
    const bool known = guest::read(c->x[0] + L::kContentsNoticeKind, kind) && kind < 63;
    const uint32_t n = seen[known ? kind : 63].fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 3 || n % 100 == 0)
        trace::activity(trace::client, "contents notice kind=%d cut outside owner scope caller=+%llx count=%u",
                        known ? int(kind) : -1, static_cast<unsigned long long>(c->x[30] - st().base), n);
    c->x[0] = 0;
    return 1;
}

int on_cell_hit(::Ctx* c, uint64_t, void*) {
    story_notices::cell_hit(c);
    cell_log::hit(c);
    return 0;
}

// "Object placed" has a cut of its own, before the notifier.
int on_placed_notice(::Ctx* c, uint64_t, void*) {
    if (g_owner_depth > 0) {
        story_notices::in_grant("placed object", static_cast<uint16_t>(c->x[1]));
        return 0;
    }
    story_notices::placed(c);
    return 1;
}

// Observe before the existing cuts. Returning zero lets the original hook chain make every decision.
int observe_drop(::Ctx* c, uint64_t addr, void*) {
    const auto base = st().base;
    const auto fn = addr - base;
    const auto caller = static_cast<unsigned long long>(c->x[30] - base);
    const bool owner = g_owner_depth > 0;
    if (fn == L::kDropInit) {
        // The initializer writes the save element it is given, so a fresh entry is still empty here and an unowned call faults
        // on its first store. Log every init outside OwnerScope (with the element's offset from R) even while the element is empty.
        static std::atomic<uint32_t> unowned{0};
        const auto element = guest::deref(c->x[0]);
        const bool readable = element && guest::ok(element, L::kDropElemCount + 1);
        const auto item = readable ? guest::rd<uint32_t>(element + L::kDropElemItem) : 0u;
        const auto count = readable ? guest::rd<uint8_t>(element + L::kDropElemCount) : uint8_t{0};
        if (count && (item & items::kIdMask))
            trace::activity(trace::client, "native drop init owner_scope=%u item=%x count=%u caller=+%llx", owner, item, count, caller);
        else if (!owner) {
            const auto n = unowned.fetch_add(1, std::memory_order_relaxed) + 1;
            const auto root = guest::deref(base + L::kSaveRoot);
            if (n <= 20 || n % 50 == 0)
                trace::activity(trace::client, "native drop init owner_scope=0 empty entry=%llx element=%llx r_off=0x%llx readable=%u caller=+%llx count=%u",
                                static_cast<unsigned long long>(c->x[0]), static_cast<unsigned long long>(element),
                                static_cast<unsigned long long>(root && element >= root ? element - root : 0), readable, caller, n);
        }
    } else if (fn == L::kBagDrop) {
        trace::activity(trace::client, "native bag drop leaf count=%u caller=+%llx blocked=1", unsigned(c->x[1]), caller);
    } else {
        const auto slot = c->x[1];
        const auto pos = c->x[2];
        if (guest::ok(slot, items::kSlotPayload + 5) && guest::ok(pos, 12)) {
            trace::activity(trace::client, "native %s owner_scope=%u item=%x count=%u pos=(%.1f,%.1f,%.1f) caller=+%llx",
                            fn == L::kBreakDrop ? "swing drop attempt" : "spawn attempt", owner,
                            guest::rd<uint32_t>(slot + items::kSlotPayload), guest::rd<uint8_t>(slot + items::kSlotPayload + 4),
                            guest::rd<float>(pos), guest::rd<float>(pos + 4), guest::rd<float>(pos + 8), caller);
        }
    }
    return 0;
}

// Before the visitor session activates (e.g. during area load), IsVisitor is 0 so load-time drop
// callers (such as creatures dropping carried items) would spawn local ground items that the server
// does not have. Suppress local spawns outside OwnerScope until the visitor tunnel is active.
int on_drop_spawn(::Ctx* c, uint64_t addr, void* ud) {
    observe_drop(c, addr, ud);
    if (g_owner_depth > 0 || tunnel::active()) return 0;
    const auto caller = static_cast<unsigned long long>(c->x[30] - st().base);
    const auto slot = c->x[1];
    const uint32_t item = guest::ok(slot, items::kSlotPayload + 5) ? guest::rd<uint32_t>(slot + items::kSlotPayload) : 0u;
    const uint8_t count = guest::ok(slot, items::kSlotPayload + 5) ? guest::rd<uint8_t>(slot + items::kSlotPayload + 4) : 0u;
    NXLOG_I(kTag, "write-wall: suppressed local drop spawn before visitor session (item 0x%x x%u, caller=+0x%llx)",
            item, static_cast<unsigned>(count), caller);
    c->x[0] = 0;
    return 1;
}

uint16_t resolve_own_mov_idx(::Ctx* c, State& s) {
    const uint64_t own = players::in_slot(s.base, 0);
    if (!own) {
        s.cached_own_actor = 0;
        s.cached_own_mov_idx = 0xffffu;
        return 0xffffu;
    }
    if (own != s.cached_own_actor || s.cached_own_mov_idx >= L::kMovementCount) {
        s.cached_own_actor = own;
        s.cached_own_mov_idx = anim::movement_index(c, s.base, own);
    }
    return s.cached_own_mov_idx;
}

// The camera has a separate movement index. Ask the game for it each time because
// leaving photo mode frees the body and its index can be reused by a puppet.
bool native_movement(::Ctx* c, State& s, uint16_t index, bool graph) {
    const uint16_t own = resolve_own_mov_idx(c, s);
    if (own >= L::kMovementCount || index == own) return true;
    if (index >= L::kMovementCount) return false;
    const auto drone = puppets::local_drone(guest::deref(s.base + L::kPlayerManager));
    if (!drone || anim::movement_index(c, s.base, drone) != index) return false;
    static std::atomic<unsigned> logged{0};
    const unsigned bit = graph ? 2u : 1u;
    if (!(logged.fetch_or(bit, std::memory_order_relaxed) & bit))
        NXLOG_I(kTag, "photo drone: movement %u reached the game's %s", index, graph ? "motion graph" : "local control query");
    return true;
}

// Motion-graph local-control query (0x6e25c0(u16 mov_idx)): return 0 for all puppets (non-own mov_idx)
// so 0x6d1540 / 0x6d0f88 skip local zero-velocity transitions and keep server-streamed motions playing.
int on_move_is_local_controlled(::Ctx* c, uint64_t, void*) {
    State& s = st();
    if (!s.base) return 0;
    const uint16_t mov_idx = static_cast<uint16_t>(c->x[0] & 0xffffu);
    if (native_movement(c, s, mov_idx, false)) return 0;
    c->x[0] = 0;
    return 1;
}

// Per-frame motion-graph transition evaluator (0x6d17b8(motion_ctrl)): in offline mode it checks
// IsOnline (0x257e44) first and bypasses 0x6e25c0, transitioning puppet walk motions back to idle on
// the very next frame. Skip it for all non-own mov_idx to match native Link Play (L_71006d1814).
int on_move_graph_eval(::Ctx* c, uint64_t, void*) {
    State& s = st();
    if (!s.base) return 0;
    const uint64_t motion_ctrl = c->x[0];
    if (!motion_ctrl || !guest::ok(motion_ctrl + 0x08, 8)) return 0;
    const uint64_t hdr = guest::rd<uint64_t>(motion_ctrl + 0x08);
    if (!hdr || !guest::ok(hdr + 0x1c, 4)) return 0;
    const uint16_t mov_idx = static_cast<uint16_t>(guest::rd<uint32_t>(hdr + 0x1c) & 0xffffu);
    if (native_movement(c, s, mov_idx, true)) return 0;
    return 1;
}

// Resident reactions belong to the host. Block local AI mutation until the native request is routed. The story hears of the hit.
int guard_resident_hit(::Ctx* c, uint64_t, void*) {
    if (g_owner_depth > 0) return 0;
    State& s = st();
    if (!s.base || !s.is_armed) return 0;
    const uint64_t target = c->x[2];
    const uint32_t chara = residents::chara_of(s.base, target);
    if (chara >= L::kCharaCount) return 0;
    story_notices::hit(c, s.base, chara);
    return 1;
}

// Backstop for disabled legacy actions. Never acknowledge a local commit.
int refuse_legacy_action(::Ctx* c, uint64_t, void*) {
    c->x[0] = 0;
    return 1;
}

// The press starts a talk here (context, lane, &creature's number). The server's game runs the talk, so the press goes there and nothing
// starts in this game.
int on_talk_start(::Ctx* c, uint64_t, void*) {
    if (guest::ok(c->x[2], 2)) talk::ask(st().base, guest::rd<uint16_t>(c->x[2]));
    c->x[0] = 0;
    return 1;
}

// The press at the stand of a creature that swaps items queues an event here, which would count, take and give in this game. A
// visitor's game does not count the items handed over, only a host's does. So the server's game runs it as a talk.
int on_swap_start(::Ctx* c, uint64_t, void*) {
    const auto word = [c](unsigned i) { return static_cast<uint32_t>(c->x[i]); };
    const uint32_t items[4] = {word(3) & 0xffff, word(4), word(5) & 0xffff, word(6)};
    if (guest::ok(c->x[1], 2) && (word(2) & 0xff)) talk::ask_swap(st().base, guest::rd<uint16_t>(c->x[1]), static_cast<uint8_t>(word(2)), items);
    return 1;
}

// Inspect on a Drifloon doll (trip to Dream Island) queues event 0xf78 here. On a visitor that would run locally: it makes a Drifloon only
// this game has, asks for creature ownership (which the tunnel refuses) and leaves the call reserved on the server. So the press goes to the
// server, which runs the same event as a talk, whether Drifloon is here already or comes with it.
int on_craft_inspect_start(::Ctx* c, uint64_t, void*) {
    const uint16_t param = static_cast<uint16_t>(c->x[1] & 0xffffu);
    const uint16_t actor = guest::ok(c->x[2], 2) ? guest::rd<uint16_t>(c->x[2]) : 0x0800u;
    talk::ask_craft_inspect(st().base, actor, param);
    return 1;
}

// Keep the native pickup and workbench routes intact for replication and the
// visitor tunnel. Outside those contexts, refuse without a second target search.
int guard_native_request(::Ctx* c, uint64_t, void*) {
    if (g_owner_depth > 0 || tunnel::active()) return 0;
    c->x[0] = 0;
    return 1;
}

// The client lift brackets one synchronous impact, including the independent drop gate.
// Its writer query is the only exception to the normal entry cut.
struct BreakImpact {
    ::Ctx* ctx;
    uint64_t record, actor;
    uint32_t cast;
    uint64_t writer_fp = 0, writer_lr = 0, descriptor = 0;
    bool leaf = false, scratch = false, online = false, visitor = false, part = false, sent = false, shown = false, under_water = false;
    uint16_t desired = 0;   // the block that takes the broken one's place
    uint8_t move = 0;
    const char* stop = nullptr;
    unsigned line = 0;
};
thread_local BreakImpact impact{};

// A timeline callback can resolve multiple cells. Each writer must prove
// its own native frame within the same synchronous, confirmed execution.
struct MaterialEdit {
    const ::Ctx* ctx;
    uint64_t actor;
    uint32_t cast;
    unsigned writers = 0, captures = 0;
    uint64_t writer_fp = 0, writer_lr = 0, descriptor = 0;
    uint16_t desired = 0;
    bool online = false, visitor = false, till = false;
    bool spray = false;   // opened by the water step itself (pkp_begin_spray)
    bool relic = false;          // the request at hand breaks a loosened relic
    unsigned relic_sent = 0, relic_refused = 0;   // the counts below when it began
    uint32_t asked = 0, sent = 0, refused = 0;   // the edits the game asked for here, for the line a Water Gun cast ends with
    const char* why = nullptr;                   // the last refusal
};
thread_local MaterialEdit edit{};

}  // namespace

// Direct calls from the statically linked terminal lift. Only replicated apply owns writes.
extern "C" bool pkp_terminal_applying() { return g_owner_depth > 0; }

extern "C" void pkp_visitor_fruit_note(const char* outcome, uint32_t row, uint32_t detail) {
    static std::atomic<unsigned> count{0};
    const auto n = count.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n <= 32 || n % 128 == 0)
        trace::activity(trace::client, "visitor fruit tree %s row=%u kind_or_spot=%u event=%u", outcome, row, detail, n);
}

// Only these two UI cursors are client-owned. An unexpected address still
// goes through the game's normal store and the full write wall.
extern "C" bool pkp_client_cursor_store(uint64_t address, uint16_t value) {
    const auto root = st().root;
    if (!root || (address != root + L::kSelectedSlot && address != root + L::kSelectedSlot + 2)) return false;
    if (!write_save(root, static_cast<uint32_t>(address - root), &value, sizeof value)) return false;
    return true;
}

extern "C" void pkp_client_selected(uint64_t address, uint8_t ability) {
    if (g_owner_depth || !st().base || !ability) return;
    const auto own = players::in_slot(st().base, 0);
    if (own && address == own + L::kPlayerAbility) input::notify_ability(ability);
}

// Around the game's own step that shows or takes away a building for this player only (client_building_preview_300.py). Its writes run as
// they are and stay in this game; the server's next word about one of the cells still wins.
extern "C" bool pkp_client_building_preview(const ::Ctx* c, bool begin) {
    if (!begin) {
        --g_owner_depth;
        return false;
    }
    if (!st().base || !tunnel::active()) return false;
    const uint64_t cell = c->x[0];
    if (guest::ok(cell, 6))
        NXLOG_I(kTag, "building preview: kind %u at (%d,%d,%d) %s in this player's own world", unsigned(c->x[2] & 0xffff), guest::rd<int16_t>(cell),
                guest::rd<int16_t>(cell + 2), guest::rd<int16_t>(cell + 4), c->x[3] & 1 ? "taken away" : "shown");
    ++g_owner_depth;
    return true;
}

// The step of a meal that teaches a move (client_move_learn_300.py). This player's own takes the host's arm, any other body's stays a visitor's.
// The game takes the step inside the server's answer to the eating, so an answer being applied says nothing about whose meal it is.
extern "C" bool pkp_client_own_meal(uint64_t player) {
    if (!player || !st().base || !tunnel::active()) return false;
    const auto own = players::in_slot(st().base, 0);
    NXLOG_I(kTag, "meal: this game takes the step for player 0x%llx, %s", static_cast<unsigned long long>(player), own == player ? "its own" : "another body");
    return own == player;
}

// The host's arm would write the world's learned moves here. True: the server is asked to learn the move instead.
extern "C" bool pkp_client_move_learned(uint64_t player, uint32_t move) {
    if (!pkp_client_own_meal(player)) return false;
    story_notices::learned(move);
    return true;
}

// Scope one Leafage command: its first cell and, for a charged stronger Leafage, the four around it. The game picks the cells and builds the
// part record and visitor message of each. A cell whose message went out counts as planted, as after the game's own send, and the first one
// decides about the ability's use. The helper's change of the ground around a planted cell is left out.
struct LeafProbe {
    const ::Ctx* ctx = nullptr;
    uint64_t actor = 0, helper_fp = 0;
    uint32_t cast = 0;
    bool blocked = false;     // the cell at hand holds something
    unsigned cells = 0;       // cells tried so far
};
thread_local LeafProbe leaf{};

extern "C" int pkp_leaf_begin(const ::Ctx* c) {
    const auto actor = guest::deref(c->x[1] + L::kActionOwner);
    const auto cast = input::leaf_cast(actor);
    if (g_owner_depth || !cast || leaf.ctx || edit.ctx || impact.ctx) {
        trace::activity(trace::client, "Leafage refused command cast=%u", cast);
        return -1;
    }
    leaf = {c, actor, c->x[31] - 208 - 96, cast};
    trace::activity(trace::client, "Leafage command cast=%u", cast);
    return 1;
}

// The game turns to the next cell of the command. One that already holds something says nothing about the next.
extern "C" void pkp_leaf_cell(const ::Ctx* c) {
    if (leaf.ctx != c) return;
    leaf.blocked = false;
    if (++leaf.cells > 1) trace::activity(trace::client, "Leafage cast=%u cell %u around the first", leaf.cast, leaf.cells - 1);
}

extern "C" bool pkp_leaf_active(const ::Ctx* c) { return leaf.ctx == c; }
extern "C" void pkp_leaf_end() { leaf = {}; }
extern "C" bool pkp_leaf_refuse_break(const ::Ctx* c, const char* reason, uint32_t material) {
    if (leaf.ctx != c) return false;
    leaf.blocked = true;
    trace::activity(trace::client, "Leafage refused pre-add break cast=%u reason=%s material=%u", leaf.cast, reason, material);
    return true;
}
extern "C" bool pkp_leaf_blocked(const ::Ctx* c) { return leaf.ctx == c && leaf.blocked; }

extern "C" bool pkp_leaf_writer(const ::Ctx* c) {
    if (leaf.ctx != c || leaf.blocked || g_owner_depth || c->x[30] != st().base + L::kPartWrapperReturn) return false;
    const auto fp = leaf.helper_fp;
    const auto wrapper = fp - 528 - 16;
    const bool valid = c->x[29] == wrapper && c->x[31] == wrapper - 16 &&
        guest::deref(wrapper) == fp && guest::deref(wrapper + 8) == st().base + L::kLeafPartReturn &&
        c->x[1] == fp - 44 && c->x[2] == wrapper - 1 && c->x[3] == fp - 128 &&
        !c->x[4] && !c->x[5] && !c->x[6] && !c->x[7] && input::leaf_cast(leaf.actor) == leaf.cast;
    trace::activity(trace::client, "Leafage writer cast=%u valid=%d", leaf.cast, int(valid));
    return valid;
}

// Whether the cell's request is on its way to the server. Without a message there is nothing to send: the game refused the cell itself.
extern "C" bool pkp_leaf_result(const ::Ctx* c, uint64_t msg, const char* result) {
    if (leaf.ctx != c) return false;
    trace::activity(trace::client, "Leafage cast=%u %s", leaf.cast, result);
    if (leaf.blocked || g_owner_depth || !msg || msg != leaf.helper_fp - 528 - 32 - L::kPartWriterFrame - L::kAddPartsMessage ||
        !guest::ok(msg, L::kAddPartsDescriptor + L::kAddPartsDescriptorBytes) ||
        input::leaf_cast(leaf.actor) != leaf.cast) return false;
    const auto rec = msg + L::kAddPartsRecord, desc = msg + L::kAddPartsDescriptor;
    trace::activity(trace::client, "Leafage AddParts cast=%u part=%u cell=(%d,%d,%d) flags=%x local=%x",
        leaf.cast, unsigned(guest::rd<uint16_t>(rec)), guest::rd<int16_t>(rec + 2), guest::rd<int16_t>(rec + 4),
        guest::rd<int16_t>(rec + 6), unsigned(guest::rd<uint16_t>(desc + L::kPartDescFlags)),
        unsigned(guest::rd<uint16_t>(desc + L::kPartDescLocal)));
    const bool sent = input::route_terrain(c, msg, leaf.cast, L::kLeafageAbility);
    if (leaf.cells <= 1)
        NXLOG_I(kTag, "leafage: cast %u, first cell %s", leaf.cast, sent ? "sent, the use counts" : "NOT sent, no use is counted");
    return sent;
}

extern "C" bool pkp_begin_water(const ::Ctx* c) {
    const char* why = g_owner_depth ? "the server's state is being applied" : edit.ctx || impact.ctx ? "another edit runs" : nullptr;
    const auto actor = why ? 0 : guest::deref(c->x[1] + L::kActionOwner);
    const auto cast = why ? 0 : input::water_cast(actor);
    if (!why && !cast) why = "no confirmed Water Gun cast";
    if (why) {
        NXLOG_I(kTag, "water gun: a cast's world step is skipped here: %s", why);
        return false;
    }
    edit = {c, actor, cast};
    return true;
}

// The water step runs without the Water Gun's action around it. Only water that carries the own player's number is asked of the server; the
// game's creatures, objects and tools give none.
extern "C" bool pkp_begin_spray(const ::Ctx* c) {
    if (g_owner_depth || edit.ctx || impact.ctx || !st().base) return false;
    const uint64_t own = players::in_slot(st().base, 0);
    const uint16_t thrower = uint16_t(c->x[4]);
    if (!thrower || !own || !guest::ok(own + L::kPlayerActorId, 2) || guest::rd<uint16_t>(own + L::kPlayerActorId) != thrower) return false;
    const uint32_t cast = input::begin_spray(own);
    if (!cast) return false;
    edit = {c, own, cast};
    edit.spray = true;
    return true;
}

extern "C" bool pkp_begin_till(const ::Ctx* c, uint64_t actor, uint32_t cast) {
    if (g_owner_depth || edit.ctx || impact.ctx || c->x[30] != st().base + L::kPendingEditReturn ||
        c->x[19] != actor || !guest::ok(c->x[1], 1) || guest::rd<uint8_t>(c->x[1]) != 3 || c->x[3] ||
        !cast || input::rototiller_cast(actor) != cast) {
        trace::activity(trace::client, "Rototiller edit refused cast=%u", cast);
        return false;
    }
    edit = {c, actor, cast};
    edit.till = true;
    return true;
}

extern "C" bool pkp_in_till(const ::Ctx* c) { return edit.ctx == c && edit.till; }
extern "C" bool pkp_in_water(const ::Ctx* c) { return edit.ctx == c && !edit.till; }

static bool edit_current() {
    return (edit.till ? input::rototiller_cast(edit.actor) : input::water_cast(edit.actor)) == edit.cast;
}

static const char* edit_name() { return edit.till ? "Rototiller" : "Water Gun"; }

static void edit_refused(const char* why) {
    static thread_local unsigned total = 0;
    if (const auto n = ++total; n <= 3 || !(n & (n - 1)))
        NXLOG_W(kTag, "story edit drop %s cast=%u reason=%s count=%u", edit_name(), edit.cast, why, n);
    ++edit.refused;
    edit.why = why;
}

static void edit_routed(bool sent) {
    if (sent) ++edit.sent;
    else edit_refused("no route (tunnel or cast)");
}

// The water met a relic that a first hit has loosened, and the game goes on to break its block.
extern "C" void pkp_water_relic(const ::Ctx* c) {
    if (!pkp_in_water(c)) return;
    edit.relic = true;
    edit.relic_sent = edit.sent;
    edit.relic_refused = edit.refused;
}

// Whether that break went to the server. If not, nothing will break, so the player gets no sign of one either.
extern "C" bool pkp_water_broke(const ::Ctx* c) {
    if (!pkp_in_water(c)) return false;
    const bool sent = edit.relic && edit.sent > edit.relic_sent;
    NXLOG_I(kTag, "water gun: cast %u met a loosened relic: %s%s", edit.cast, sent ? "its break is asked for" : "its break was NOT asked for: ",
            sent ? "" : edit.refused > edit.relic_refused ? edit.why : "the game's break did not reach the cell writer");
    edit.relic = false;
    return sent;
}

extern "C" bool pkp_probe_water(const ::Ctx* c) {
    // Stay inside the visitor path even if the cast ends during the callback.
    return pkp_in_water(c);
}

extern "C" void pkp_capture_activation(const ::Ctx* c, uint64_t msg) {
    if (!pkp_probe_water(c)) return;
    ++edit.asked;
    if (!guest::ok(msg, L::kActivateSize)) {
        edit_refused("message unreadable");
        return;
    }
    if (input::water_cast(edit.actor) != edit.cast) {
        edit_refused("cast no longer current");
        return;
    }
    const auto fp = c->x[29];
    if (msg != c->x[0] || msg != c->x[31] || fp != msg + L::kActivateSize || !guest::ok(fp + 24, 6)) {
        trace::activity(trace::client, "Water Gun activation frame mismatch cast=%u", edit.cast);
        edit_refused("activation frame");
        return;
    }
    writer_log::forced(writer_log::Forced::Activation, writer_log::asks_host());
    const proto::CellRow cell{guest::rd<uint32_t>(msg + L::kActivateCell), 0, {}};
    const auto x = guest::rd<uint16_t>(fp + 24), y = guest::rd<uint16_t>(fp + 26), z = guest::rd<uint16_t>(fp + 28);
    const auto record = placing::part_at(st().base, x, y, z, true);
    const auto part = placing::part_id(record);
    const auto requested = guest::rd<uint16_t>(msg + L::kActivatePart);
    const auto desired = guest::rd<uint8_t>(msg + L::kActivateDesired);
    const bool active = (guest::rd<uint32_t>(record + L::kPartActivationWord) >> 31) != 0;
    const bool matches = cell.x() == x && cell.y() == y && cell.z() == z && part && part == requested &&
                         desired <= 1 && (desired != 0) != active;
    trace::activity(trace::client, "Water Gun SyncPartsActivate cast=%u cell=%08x part=%u desired=%u "
                    "anchor=(%u,%u,%u) current=%u matches=%d", edit.cast, cell.word, unsigned(requested),
                    unsigned(desired), unsigned(x), unsigned(y), unsigned(z), unsigned(part), matches);
    if (matches) edit_routed(input::route_terrain(c, msg, edit.cast, L::kWaterGunAbility, true));
    else edit_refused("activation does not match the object");
}

extern "C" void pkp_end_edit(const ::Ctx* c) {
    if (edit.ctx != c) return;
    trace::activity(trace::client, "%s cast=%u writers=%u captures=%u online=%d visitor=%d",
                    edit_name(), edit.cast, edit.writers, edit.captures, edit.online, edit.visitor);
    if (!edit.till)
        NXLOG_I(kTag, "water gun: cast %u ended: %u edits, %u sent, %u refused here (last: %s), %u the game did not send", edit.cast, edit.asked,
                edit.sent, edit.refused, edit.why ? edit.why : "none",
                edit.asked > edit.sent + edit.refused ? edit.asked - edit.sent - edit.refused : 0u);
    if (edit.spray) input::end_spray();
    edit = {};
}

extern "C" bool pkp_begin_impact(::Ctx* c) {
    // Every refusal is named (rate limited in input), so a hold whose later impacts never begin can be told from one that never reached one.
    if (const char* why = !st().break_roles                ? "roles not verified"
                          : g_owner_depth                 ? "apply in progress"
                          : impact.ctx || edit.ctx       ? "nested impact"
                          : !guest::ok(c->x[1], 24)       ? "impact record unreadable"
                                                          : nullptr) {
        input::note_impact_refused(why);
        return false;
    }
    const auto cast = input::begin_break_impact(c->x[1]);
    if (!cast) return false;
    impact = {c, c->x[1], players::in_slot(st().base, 0), cast};
    const bool cut = moves::cuts(guest::rd<uint8_t>(impact.record + 0x28));
    impact.move = cut ? L::kCutAbility : L::kBrickBreakAbility;
    return true;
}

// The game's break has looked at the cell and goes the way of objects. Until then, and for every other hit, it is a block. A Cut that goes
// the way of blocks has no request there (current_impact).
extern "C" void pkp_part_hit(const ::Ctx* c) {
    if (impact.ctx == c) impact.part = true;
}

extern "C" void pkp_break_stop(const ::Ctx* c, const char* reason, unsigned line) {
    if (impact.ctx != c || impact.stop) return;
    impact.stop = reason;
    impact.line = line;
}

static bool refuse_break(const ::Ctx* c, const char* reason) {
    pkp_break_stop(c, reason, 0);
    return false;
}

extern "C" void pkp_end_impact(::Ctx* c) {
    if (impact.ctx != c) return;
    const char* stop = impact.stop;
    if (!stop) {
        if (!impact.writer_fp) stop = "no-writer";
        else if (!impact.online) stop = "before-online";
        else if (!impact.visitor) stop = "before-visitor";
        else stop = "none";
    }
    trace::activity(trace::client, "%s impact cast=%u leaf=%d scratch=%d writer=%d online=%d visitor=%d sent=%d effect=%d under_water=%d becomes=%u stop=%s line=%u",
                    impact.part ? "RemoveParts" : "ChangeBlock", impact.cast, impact.leaf, impact.scratch, impact.writer_fp != 0, impact.online, impact.visitor,
                    impact.sent, impact.shown, impact.under_water, unsigned(impact.desired), stop, impact.line);
    impact = {};
}

static bool current_impact(const ::Ctx* c);

// The player sees the break they caused at once, and the game's own effect message shows it to the others. An impact whose request never
// left shows nothing, because nothing will break.
extern "C" bool pkp_break_shown(const ::Ctx* c) { return impact.shown = impact.ctx == c && impact.sent; }

extern "C" bool pkp_break_leaf(const ::Ctx* c) {
    if (impact.ctx != c) return false;
    if (!current_impact(c)) return refuse_break(c, "leaf-stale-cast");
    impact.leaf = true;
    return true;
}

// Suppress local writers throughout the admitted scope, even if the
// selection expires during a call. Recheck freshness separately at each gate.
extern "C" bool pkp_part_contact(const ::Ctx* c) { return impact.ctx == c && impact.part; }

static bool current_part(const ::Ctx* c) {
    if (!pkp_part_contact(c) || g_owner_depth || impact.actor != players::in_slot(st().base, 0)) return false;
    const uint16_t owner = guest::rd<uint16_t>(impact.record);
    return (impact.move == L::kCutAbility ? input::registered_cut(owner) : input::registered_break(owner)) == impact.cast;
}

// The game's removal runs here only when its own break calls it (visitor_break_201.py), so who called the break is not asked again.
static bool part_removal(const ::Ctx* c) { return impact.scratch && current_part(c); }

// An object the water met has put its own removal or change into the game's list.
extern "C" void pkp_part_queued(const ::Ctx* c, uint64_t object) {
    if (pkp_in_water(c)) queued_parts::note(object, edit.actor, edit.cast, edit.spray);
}

extern "C" void pkp_part_send(const ::Ctx* c, uint64_t msg, uint64_t fp) {
    if (queued_parts::send_remove(c, msg, fp)) return;
    if (!impact.online || fp != impact.writer_fp || !part_removal(c) ||
        msg != fp - L::kRemovePartsMessage || !guest::ok(msg, L::kRemovePartsSize)) {
        pkp_break_stop(c, "part-sender-frame", 0);
        return;
    }
    impact.visitor = true;
    trace::activity(trace::client,
        "RemoveParts move=%u cast=%u cell=%08x part=%u drop=%u mode=%08x flags=%08x member_aux=%08x tail=%08x end=%08x",
        unsigned(impact.move), impact.cast, guest::rd<uint32_t>(msg + L::kRemovePartsCell),
        unsigned(guest::rd<uint16_t>(msg + L::kRemovePartsPart)), unsigned(guest::rd<uint16_t>(msg + L::kRemovePartsDrop)),
        guest::rd<uint32_t>(msg + L::kRemovePartsMode), guest::rd<uint32_t>(msg + L::kRemovePartsFlags),
        guest::rd<uint32_t>(msg + L::kRemovePartsMember), guest::rd<uint32_t>(msg + 0x48), guest::rd<uint32_t>(msg + 0x4c));
    impact.sent = input::route_terrain(c, msg, impact.cast, impact.move, false, false, true);
}

// Water on an object itself: dry tall grass hit directly, or standing on ground that is wet already.
static void water_part(const ::Ctx* c, uint64_t msg) {
    const auto fp = c->x[29];
    const bool ok = !g_owner_depth && edit_current() && msg == fp - L::kReplacePartsFrameOffset && guest::ok(msg, L::kReplacePartsSize) &&
                    guest::deref(fp + 8) == st().base + L::kTerrainEditPartReturn;
    const uint32_t word = ok ? guest::rd<uint32_t>(msg + L::kReplacePartsCell) : 0;
    const bool sent = ok && input::route_terrain(c, msg, edit.cast, L::kWaterGunAbility, false, true);
    if (sent) ++edit.captures;
    ++edit.asked;
    if (!ok) edit_refused("object frame");
    else edit_routed(sent);
    trace::activity(trace::client, "Water Gun on an object cast=%u cell=%08x part=%u becomes=%u water=%u valid=%d sent=%d", edit.cast, word,
                    ok ? unsigned(guest::rd<uint16_t>(msg + L::kReplacePartsOld)) : 0, ok ? unsigned(guest::rd<uint16_t>(msg + L::kReplacePartsNew)) : 0,
                    ok ? unsigned(guest::rd<uint8_t>(msg + L::kReplacePartsWater)) : 0, int(ok), int(sent));
}

// The part turns into another one (a tree into its stump) or gives something and stays. The game's own visitor asks its host for both.
extern "C" void pkp_part_replace(const ::Ctx* c, uint64_t msg) {
    if (queued_parts::send_replace(c, msg)) return;
    if (pkp_in_water(c)) return water_part(c, msg);
    if (!current_part(c) || impact.writer_fp || !guest::ok(msg, L::kReplacePartsSize)) {
        pkp_break_stop(c, "part-replace", 0);
        return;
    }
    impact.writer_fp = c->x[29];
    impact.online = impact.visitor = true;
    trace::activity(trace::client, "part replace cast=%u cell=%08x part=%u becomes=%u gives=%u check=%u", impact.cast,
                    guest::rd<uint32_t>(msg + L::kReplacePartsCell), unsigned(guest::rd<uint16_t>(msg + L::kReplacePartsOld)),
                    unsigned(guest::rd<uint16_t>(msg + L::kReplacePartsNew)), unsigned(guest::rd<uint16_t>(msg + L::kReplacePartsDrop)),
                    unsigned(guest::rd<uint8_t>(msg + L::kReplacePartsCheck)));
    impact.sent = input::route_terrain(c, msg, impact.cast, impact.move, false, true);
}

extern "C" bool pkp_break_scratch(const ::Ctx* c) {
    if (edit.ctx == c) return !g_owner_depth && edit_current();
    if (impact.ctx != c) {
        return false;
    }
    if (impact.part) {
        if (!current_part(c)) return refuse_break(c, "part-scratch");
        impact.scratch = true;
        return true;
    }
    if (!current_impact(c)) return refuse_break(c, "scratch-stale-cast");
    impact.scratch = true;
    return true;
}

static bool current_impact(const ::Ctx* c) {
    return impact.ctx == c && !impact.part && !g_owner_depth && impact.actor == players::in_slot(st().base, 0) &&
           guest::ok(impact.record, 2) && input::registered_break(guest::rd<uint16_t>(impact.record)) == impact.cast;
}

// One rule for every cell edit the game makes inside the own player's running action: it goes to the server as the game built it, and the
// game's own receiver there decides. Which function asked, with which flags, is only logged. Outside such an action nothing is let in,
// because the many other callers of the writer have effects here that belong to the server.
static bool edit_writer(const ::Ctx* c) {
    ++edit.asked;
    const char* why = g_owner_depth                                           ? "the server's state is being applied"
                      : !edit_current()                                       ? "cast no longer current"
                      : !guest::ok(c->x[6], L::kEditDescriptorSize)           ? "descriptor unreadable"
                                                                              : nullptr;
    if (why) {
        trace::activity(trace::client, "%s writer refused cast=%u: %s", edit_name(), edit.cast, why);
        edit_refused(why);
        return false;
    }
    ++edit.writers;
    edit.online = edit.visitor = false;
    edit.writer_fp = c->x[31] - L::kChangeBlockWriterFrame;
    edit.writer_lr = c->x[30];
    edit.descriptor = c->x[6];
    edit.desired = uint16_t(c->x[4]);
    return true;
}

static bool writer_in_scope(const ::Ctx* c) {
    if (edit.ctx == c) return edit_writer(c);
    if (impact.ctx != c) return false;
    if (!current_impact(c)) return refuse_break(c, "stale-cast");
    if (!guest::ok(c->x[6], L::kEditDescriptorSize)) return refuse_break(c, "descriptor-unreadable");
    impact.online = impact.visitor = false;
    impact.writer_fp = c->x[31] - L::kChangeBlockWriterFrame;
    impact.writer_lr = c->x[30];
    impact.descriptor = c->x[6];
    impact.under_water = guest::rd<uint16_t>(c->x[6] + L::kEditDescriptorFlags) & L::kBreakUnderWaterFlag;
    impact.desired = uint16_t(c->x[4]);
    return true;
}

extern "C" bool pkp_break_writer(const ::Ctx* c) {
    liquid::log_writer(c);  // diagnostic, before any decision
    const bool admitted = writer_in_scope(c);
    writer_log::block(c, admitted);
    return admitted;
}

namespace {

bool writer_frame(const ::Ctx* c, uint64_t fp) {
    return impact.writer_fp && fp == impact.writer_fp && guest::deref(fp + 8) == impact.writer_lr &&
           c->x[L::kWriterDescriptorReg] == impact.descriptor && uint32_t(c->x[L::kWriterDesiredReg]) == impact.desired && current_impact(c);
}

// A break whose writer does not look as expected is never sent, and nothing else shows it. The first 16, then every 100th.
void note_writer_frame(const ::Ctx* c, uint64_t fp) {
    pkp_break_stop(c, "writer-frame", 0);
    static std::atomic<uint64_t> hits{0};
    const uint64_t n = hits.fetch_add(1, std::memory_order_relaxed) + 1;
    if (n > 16 && n % 100) return;
    NXLOG_W(kTag, "block break: NOT SENT, the game's cell writer was refused (time %llu): frame %d, descriptor in x%u %d, block %u, cast %u current %d",
            static_cast<unsigned long long>(n), fp == impact.writer_fp, L::kWriterDescriptorReg,
            c->x[L::kWriterDescriptorReg] == impact.descriptor, unsigned(uint32_t(c->x[L::kWriterDesiredReg])), impact.cast, current_impact(c));
}

bool edit_frame(const ::Ctx* c, uint64_t fp) {
    return edit.ctx == c && edit.writer_fp && fp == edit.writer_fp &&
           guest::deref(fp + 8) == edit.writer_lr &&
           c->x[L::kWriterDescriptorReg] == edit.descriptor && uint32_t(c->x[L::kWriterDesiredReg]) == edit.desired &&
           !g_owner_depth && edit_current();
}

bool is_visitor(uint64_t session) { return (session & (L::kSessionHost | L::kSessionVisitor)) == L::kSessionVisitor; }

int break_online(::Ctx* c, uint64_t, void*) {
    const auto helper = c->x[29];
    if (liquid::observe_online(c)) return 0;  // observe only; the native result stands
    if (edit.ctx == c && guest::deref(helper + 8) == st().base + L::kChangeBlockOnlineReturn &&
        edit_frame(c, guest::deref(helper))) {
        edit.online = true;
        writer_log::forced(writer_log::Forced::BlockOnline, c->x[0] & 1);
        c->x[0] = 1;
        return 0;
    }
    if (queued_parts::online(c, guest::deref(helper + 8))) {
        c->x[0] = 1;
        return 0;
    }
    if (pkp_part_contact(c) && guest::deref(helper + 8) == st().base + L::kRemovePartsOnlineReturn) {
        impact.writer_fp = guest::deref(helper);
        if (part_removal(c)) {
            impact.online = true;
            writer_log::forced(writer_log::Forced::PartRemove, writer_log::asks_host());
            c->x[0] = 1;
        } else {
            pkp_break_stop(c, "part-online", 0);
        }
        return 0;
    }
    if (impact.ctx == c && guest::deref(helper + 8) == st().base + L::kChangeBlockOnlineReturn) {
        if (!writer_frame(c, guest::deref(helper))) {
            note_writer_frame(c, guest::deref(helper));
            return 0;
        }
        impact.online = true;
        writer_log::forced(writer_log::Forced::BlockOnline, c->x[0] & 1);
        c->x[0] = 1;  // The native stage restriction still follows this result.
    }
    return 0;
}

int break_visitor(::Ctx* c, uint64_t, void*) {
    if (liquid::observe_visitor(c)) return 0;  // observe only; the native session bits stand
    if (edit.online && edit_frame(c, c->x[29])) {
        edit.visitor = true;
        writer_log::forced(writer_log::Forced::BlockVisitor, is_visitor(c->x[8]));
        c->x[8] = (uint32_t(c->x[8]) & ~2u) | 4u;
        return 0;
    }
    if (impact.online && writer_frame(c, c->x[29])) {
        impact.visitor = true;
        writer_log::forced(writer_log::Forced::BlockVisitor, is_visitor(c->x[8]));
        c->x[8] = (uint32_t(c->x[8]) & ~2u) | 4u;
    }
    return 0;
}

// Install runs before main is mapped. The first game frame can check both code and lifted sites.
bool verify_break_roles(uint64_t base) {
    // The two midhooks, the instructions around them, and the completed ChangeBlock send.
    constexpr HookSite sites[] = {
        {L::kEditOnlineSite - 4, V300(0x97f6a89fu, 0x97f72258u), true},
        {L::kEditOnlineSite, 0x36000140u, false},
        {L::kChangeBlockOnlineReturn - 4, V300(0x9404afb1u, 0x94047e1eu), true},
        {L::kEditVisitorSite - 4, V300(0x3942c108u, 0x39424108u), true},
        {L::kEditVisitorSite, V300(0x37089408u, 0x37080d08u), false},
        {L::kEditVisitorSite + 4, V300(0x36109528u, 0x36100e48u), true},
        {L::kChangeBlockSendDone - 4, V300(0x9406abc9u, 0x9406470bu), true},
    };
    const auto* kind = proto::kind_info(static_cast<uint8_t>(proto::Kind::NativeTunnel));
    if (!kind || !kind->live) {
        NXLOG_W(kTag, "ChangeBlock client disabled: NativeTunnel inactive");
        return false;
    }
    uint32_t word;
    if (const auto* bad = first_bad_site(base, sites, std::size(sites), &word)) {
        NXLOG_W(kTag, "ChangeBlock client disabled: main+0x%llx expected=%08x actual=%08x missing_lift=%d",
                static_cast<unsigned long long>(bad->site), bad->word, word, site_missing_from_lift(*bad, word));
        return false;
    }
    NXLOG_I(kTag, "ChangeBlock client enabled: online, visitor and sender verified");
    return true;
}

// Native requests and authoritative apply own terrain changes. No fallback Place.
int on_native_cell_write(::Ctx* c, uint64_t, void*) {
    if (impact.ctx == c && !g_owner_depth) return 1;
    if (g_owner_depth > 0) return 0;
    return 1;
}

int on_native_part_add(::Ctx* c, uint64_t, void*) {
    // A rejected probe must never fall through to owner-side placement.
    if (g_owner_depth > 0 && leaf.ctx != c) return 0;
    writer_log::part_add(c);
    const uint64_t ok_ptr = c->x[2];
    if (ok_ptr && guest::ok(ok_ptr, 1)) guest::wr<uint8_t>(ok_ptr, 0);
    c->x[0] = 0;
    return 1;
}

// Native Bag (0x8d) drop intercept (0xe70334 selected-slot drop):
// Never mutate R locally; route the drop command to recompia-server when on native 0x8d Bag with a valid cursor slot.
int on_native_bag_drop(::Ctx* c, uint64_t, void*) {
    if (tunnel::active()) {
        const uint32_t count = static_cast<uint32_t>(c->x[1] & 0xffffu);
        if (c->x[2] & 1u) {
            item_requests::note_bag_edit();
            trace::activity(trace::client, "native bag drop -> tunnel kind 0x1d (count=%u direct=1)", count);
            return 0;
        }
        // Only caller 0xff2940 passes direct=0 on a visitor when screen+0x168 (container) or screen+0x146 is nonzero.
        // Never queue the disabled legacy DPadDown command or report fake success.
        const uint64_t base = st().base;
        screens::Top t = base ? screens::top(base, 0) : screens::Top{};
        if (base && t.cls != L::kClassBag) {
            const screens::Top below = screens::top(base, 0, 1);
            if (below.cls == L::kClassBag && below.screen) t = below;
        }
        const int cont = (t.cls == L::kClassBag && t.screen && guest::ok(t.screen + L::kBagContainer, 1))
                             ? static_cast<int>(guest::rd<uint8_t>(t.screen + L::kBagContainer))
                             : -1;
        const int mode146 = (L::kBagDropDirectFlag && t.cls == L::kClassBag && t.screen &&
                             guest::ok(t.screen + L::kBagDropDirectFlag, 1))
                                ? static_cast<int>(guest::rd<uint8_t>(t.screen + L::kBagDropDirectFlag))
                                : -1;
        NXLOG_W(kTag, "write-wall: refused non-direct native Bag drop under active tunnel (count=%u cls=0x%x container=%d flag146=%d)",
                count, unsigned(t.cls), cont, mode146);
        c->x[0] = 0;
        return 1;
    }
    // The native bag tunnel above is the only supported drop route.
    c->x[0] = 0;
    return 1;
}


struct BagEditGuard {
    const bool prev = g_in_bag_edit;
    BagEditGuard() { g_in_bag_edit = true; }
    ~BagEditGuard() { g_in_bag_edit = prev; }
};

// Native box commit (0xe709c0), the other half of moving items between the bag and an open box. The player's game keeps the edit in its own
// copy of the box, as in the game's online play, and sends bag and box to the host when the box closes. The host's check decides.
int on_native_box_commit(::Ctx* c, uint64_t, void*) {
    if (g_in_bag_edit) return 0;
    const uint64_t base = st().base;
    if (!tunnel::active() || !screens::box_open(base)) return refuse_legacy_action(c, 0, nullptr);
    item_requests::note_box_edit();
    const unsigned kind = c->x[1] & 0xffu, type = c->x[3] & 0xffu;
    const BagEditGuard guard;
    const OwnerScope owner;
    c->x[0] = guest::call_n<5>(c, base + L::kContainerCommit, {c->x[0], c->x[1], c->x[2], c->x[3], c->x[4]});
    trace::activity(trace::client, "box commit kind=%u type=%u -> %u", kind, type, unsigned(c->x[0]));
    return 1;
}

// Native Bag staged commit (0xe707c0): on an active tunnel visitor inside plain 0x8d Bag (no container),
// run native commit into client-owned kBagOnline inside narrow TunnelResponseScope so swaps/moves sync via
// kind 0x1d on close. With a box open the same half runs and the box's own request carries it. Other commits are disabled.
int on_native_bag_commit(::Ctx* c, uint64_t, void*) {
    if (g_in_bag_edit) return 0;
    const uint64_t base = st().base;
    const uint8_t kind = static_cast<uint8_t>(c->x[1] & 0xffu);
    const uint8_t container_type = static_cast<uint8_t>(c->x[3] & 0xffu);
    const bool box = tunnel::active() && base && kind == 0 && screens::box_open(base);
    if (box || (tunnel::active() && base && (kind == 0 || kind == 4) && container_type == 0 && screens::plain_bag_open(base))) {
        box ? item_requests::note_box_edit() : item_requests::note_bag_edit();
        const BagEditGuard guard;
        TunnelResponseScope resp_scope;
        c->x[0] = guest::call_n<5>(c, base + L::kBagCommit, {c->x[0], c->x[1], c->x[2], c->x[3], c->x[4]});
        return 1;
    }
    return refuse_legacy_action(c, 0, nullptr);
}

// Native Bag sort (0xe70130): on an active tunnel visitor inside plain 0x8d Bag (player bag kinds 0 and 4),
// run native sort on client-owned kBagOnline inside narrow TunnelResponseScope so kind 0x1d commits the
// sorted order on Bag close. With a box open its sort and the bag's run too; the box's own request carries both.
int on_native_bag_sort(::Ctx* c, uint64_t, void*) {
    if (g_in_bag_edit) return 0;
    const uint64_t base = st().base;
    const uint8_t kind = static_cast<uint8_t>(c->x[1] & 0xffu);
    const uint8_t container_type = static_cast<uint8_t>(c->x[2] & 0xffu);
    const bool box = tunnel::active() && base && screens::box_open(base);
    if (box || (tunnel::active() && base && (kind == 0 || kind == 4) && container_type == 0 && screens::plain_bag_open(base))) {
        box ? item_requests::note_box_edit() : item_requests::note_bag_edit();
        const BagEditGuard guard;
        TunnelResponseScope resp_scope;
        c->x[0] = guest::call(c, base + L::kBagSortR, c->x[0], c->x[1], c->x[2], c->x[3]);
        return 1;
    }
    return 1;
}

// The coins are the server's, also those of a stamp card exchange (pkp_terminal_menu.cpp).
int on_native_money_set(::Ctx* c, uint64_t, void*) {
    static uint32_t cuts = 0;
    if (++cuts <= 5 || cuts % 100 == 0)
        NXLOG_I(kTag, "write-wall: cut client coin write (count=%u)", cuts);
    c->x[0] = 0;
    return 1;
}

void tear_down_region() {
    State& s = st();
    if (s.region) {
        ww::set_write_fault_handler(s.region, nullptr, nullptr);
        ww::region_destroy(s.region);
        s.region = nullptr;
    }
    if (s.alias_view) {
        nxrt::mem::heap_private_view_unmap(s.alias_view);
        s.alias_view = nullptr;
        s.alias_base_off = 0;
        s.alias_size = 0;
    }
    s.root = 0;
    s.first_page = 0;
    s.armed_pages = 0;
    s.is_armed = false;
}

bool center_machine_bit(uint64_t root) { return (guest::rd<uint32_t>(root + L::kCenterMachineWord) & L::kCenterMachineBit) != 0; }

void arm_save_root(uint64_t root) {
    State& s = st();
    tear_down_region();
    s.root = root;
    s.center_server = center_machine_bit(root);   // the area as it came from the server
    s.center_sent = false;
    const uint64_t align_rem = root & (kPage - 1);
    const uint64_t end = root + L::kSaveRootSize;
    const uint64_t end_rem = end & (kPage - 1);

    s.region = ww::region_create(root, L::kSaveRootSize);
    if (!s.region) {
        NXLOG_W(kTag, "write-wall: region_create(R=0x%llx, size=0x%llx) failed",
                static_cast<unsigned long long>(root), static_cast<unsigned long long>(L::kSaveRootSize));
        return;
    }
    ww::set_write_fault_handler(s.region, &on_write_fault, nullptr);

    // Map dual-mapped RW alias view on section-backed heaps (Windows/macOS) for zero-churn apply writes.
    if (nxrt::mem::heap_has_section() && root >= nxrt::mem::kHeapBase) {
        nxrt::mem::heap_materialize(root, L::kSaveRootSize);
        const uint64_t heap_off = root - nxrt::mem::kHeapBase;
        const uint64_t view_off = heap_off & ~(kAllocGran - 1);
        const uint64_t view_end = (heap_off + L::kSaveRootSize + kAllocGran - 1) & ~(kAllocGran - 1);
        const uint64_t view_sz = view_end - view_off;
        s.alias_view = nxrt::mem::heap_private_view(view_off, view_sz);
        if (s.alias_view) {
            s.alias_base_off = view_off;
            s.alias_size = view_sz;
        }
    }

    // Protect all fully-interior 4 KiB pages of R (skip partial head/tail boundary pages if R is not 4 KiB-aligned).
    const uint64_t reg_base = ww::region_base(s.region);
    const uint64_t first_interior = (root + kPage - 1) & ~(kPage - 1);
    const uint64_t last_interior_end = end & ~(kPage - 1);
    if (last_interior_end > first_interior) {
        s.first_page = (first_interior - reg_base) / kPage;
        s.armed_pages = (last_interior_end - first_interior) / kPage;
        s.is_armed = ww::arm(s.region, s.first_page, s.armed_pages);
    }

    NXLOG_I(kTag, "write-wall: ARMED [%s] on R=0x%llx (R&0xFFF=0x%llx, end&0xFFF=0x%llx, %llu interior pages, alias=%s)",
            mode_name(s.mode), static_cast<unsigned long long>(root), static_cast<unsigned long long>(align_rem),
            static_cast<unsigned long long>(end_rem), static_cast<unsigned long long>(s.armed_pages),
            s.alias_view ? "dual-map RW" : "owner_write fallback");
}

}  // namespace

bool break_roles_ready() { return st().break_roles; }

bool writer_scope_active() { return impact.ctx || edit.ctx || leaf.ctx; }

bool capture_edit(const ::Ctx* c) {
    if (edit.ctx != c) return false;
    const auto fp = c->x[29], msg = c->x[0];
    if (edit.visitor && edit_frame(c, fp) && msg == fp - L::kChangeBlockMessage &&
        guest::ok(msg, L::kChangeBlockAux + 1) && guest::rd<uint16_t>(msg + L::kChangeBlockDesired) == edit.desired) {
        ++edit.captures;
        const auto d = msg + L::kChangeBlockDescriptor;
        trace::activity(trace::client,
            "%s ChangeBlock cast=%u cell=%08x old=%u desired=%u part=%u aux=%u "
            "descriptor=%08x/%08x/%08x/%08x/%08x/%04x",
            edit_name(), edit.cast, guest::rd<uint32_t>(msg + L::kChangeBlockCell),
            unsigned(guest::rd<uint16_t>(msg + L::kChangeBlockOld)), unsigned(edit.desired),
            unsigned(guest::rd<uint16_t>(msg + L::kChangeBlockPart)), unsigned(guest::rd<uint8_t>(msg + L::kChangeBlockAux)),
            guest::rd<uint32_t>(d), guest::rd<uint32_t>(d + 4), guest::rd<uint32_t>(d + 8),
            guest::rd<uint32_t>(d + 12), guest::rd<uint32_t>(d + 16), unsigned(guest::rd<uint16_t>(d + L::kEditDescriptorSize - 2)));
        edit_routed(input::route_terrain(c, msg, edit.cast, edit.till ? L::kRototillerAbility : L::kWaterGunAbility));
    } else {
        trace::activity(trace::client, "%s sender refused cast=%u", edit_name(), edit.cast);
        edit_refused("sender check");
    }
    return true;
}

void note_break_sent(const ::Ctx* c) {
    if (impact.ctx == c) impact.sent = true;
}

uint32_t visitor_break_cast(const ::Ctx* c) {
    return impact.visitor && writer_frame(c, c->x[29]) ? impact.cast : 0;
}

void install(HookSet& hooks, uint64_t base, Mode mode) {
    State& s = st();
    tear_down_region();
    s.base = base;
    s.mode = mode;
    liquid::install(base);
    writer_log::install(base);
    queued_parts::install(base);
    cell_log::install(base);
    s.violations.store(0, std::memory_order_relaxed);
    s.logic_violations.store(0, std::memory_order_relaxed);
    s.habitat_tick_skips.store(0, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lk(s.log_mu);
        s.seen.clear();
#if NXRT_TESTTOOLS
        s.entries.clear();
#endif
    }
    s.cached_own_actor = 0;
    s.cached_own_mov_idx = 0xffffu;
    hooks.add_entry(base + L::kMoveIsLocalControlled, &on_move_is_local_controlled);
    hooks.add_entry(base + L::kMoveGraphEval, &on_move_graph_eval);
    hooks.add_entry(base + L::kAbilityActorHit, &guard_resident_hit);
    s.building_role_logged.clear(std::memory_order_relaxed);
    hooks.add_mid(base + L::kBuildingVisitorResult, &building_visitor);
    // This independent trigger commits a date after the popup returns, even for display-only tips.
    hooks.add_entry(base + L::kDailyTipTick, &cut_server_writer);
    hooks.add_entry(base + L::kTipPopupOpenA, &present_tip);
    hooks.add_entry(base + L::kTipUnlockCall, &on_tip_unlock);
    hooks.add_entry(base + L::kRoomInteriorWrite, &cut_outside_owner);
    if (L::kHabitatCountdownTick) hooks.add_entry(base + L::kHabitatCountdownTick, &on_habitat_countdown_tick);
    hooks.add_entry(base + L::kDigSpotReward, &on_dig_spot_reward);
    hooks.add_entry(base + L::kDropSpawnNotice, &cut_server_writer);
    hooks.add_entry(base + L::kTalkStart, &on_talk_start);
    if (L::kSwapStart) hooks.add_entry(base + L::kSwapStart, &on_swap_start);
    if (L::kCraftInspectStart) hooks.add_entry(base + L::kCraftInspectStart, &on_craft_inspect_start);
    hooks.add_entry(base + L::kDropPickup, &guard_native_request);
    hooks.add_entry(base + L::kPartPickUp, &guard_native_request);
    hooks.add_entry(base + L::kAutoPickup, &guard_native_request);
    hooks.add_entry(base + L::kBreakDrop, &observe_drop);
    hooks.add_entry(base + L::kBagDrop, &observe_drop);
    hooks.add_entry(base + L::kDropSpawn, &on_drop_spawn);
    hooks.add_entry(base + L::kDropInit, &observe_drop);
    hooks.add_entry(base + L::kCellWriter, &on_native_cell_write);
    s.break_roles = s.break_pending = false;
    if (base) {
        s.break_pending = hooks.add_mid(base + L::kEditOnlineSite, &break_online) && hooks.add_mid(base + L::kEditVisitorSite, &break_visitor);
        if (!s.break_pending) NXLOG_W(kTag, "ChangeBlock client disabled: incomplete hook registration");
    }
    hooks.add_entry(base + L::kPartAdd, &on_native_part_add);
    hooks.add_entry(base + L::kPartRemove, &cut_outside_owner);
    hooks.add_entry(base + L::kPlacedNotice, &on_placed_notice);
    hooks.add_entry(base + L::kTerrainCandidate, &on_cell_hit);
    if (L::kContentsNotifier) hooks.add_entry(base + L::kContentsNotifier, &on_contents_notice);
    hooks.add_entry(base + L::kBagCommit, &on_native_bag_commit);
    hooks.add_entry(base + L::kContainerCommit, &on_native_box_commit);
    hooks.add_entry(base + L::kBagSortR, &on_native_bag_sort);
    hooks.add_entry(base + L::kBagDrop, &cut_server_writer);
    // Native item-history/toast owner (kItemHistoryMark) runs natively so native pickup toasts enqueue into off-R actor+0x7a80;
    // its server-owned m_itemHistory inline stores are skipped by client_tunnel_stores_201.py, and server-owned progression
    // callees on the ResponseResourceUse path stay cut outside OwnerScope below.
    hooks.add_entry(base + L::kItemAcquireNotice, &cut_outside_owner);
    if (L::kChallengeProgressCommit) hooks.add_entry(base + L::kChallengeProgressCommit, &cut_outside_owner);
    if (L::kItemCatalogUnlock) hooks.add_entry(base + L::kItemCatalogUnlock, &cut_outside_owner);
    if (L::kGuideUnlock) hooks.add_entry(base + L::kGuideUnlock, &cut_outside_owner);
    if (L::kRecipeAutoLearn) hooks.add_entry(base + L::kRecipeAutoLearn, &cut_outside_owner);
    if (L::kItemHintTutorial) hooks.add_entry(base + L::kItemHintTutorial, &cut_outside_owner);
    if (L::kItemHintEvent) hooks.add_entry(base + L::kItemHintEvent, &on_scene_queued);
    hooks.add_entry(base + L::kBagDropSelected, &on_native_bag_drop);
    if (L::kSeenFromScript) hooks.add_entry(base + L::kSeenFromScript, &cut_server_writer);
    challenge_flags::install(hooks, base);
    day::install(hooks, base);
    ui_stores::install(base);
    hooks.add_entry(base + L::kOnlineGiftTake, &cut_server_writer);
    hooks.add_entry(base + L::kCraftExecute, &guard_native_request);
    hooks.add_entry(base + L::kMoneySet, &on_native_money_set);
    hooks.add_entry(base + L::kStampStore, &cut_outside_owner);
    hooks.add_entry(base + L::kArrivalFlagsA, &cut_server_writer);
    hooks.add_entry(base + L::kArrivalFlagsB, &cut_server_writer);
    hooks.add_entry(base + L::kPartyRestore, &cut_server_writer);
    hooks.add_entry(base + L::kSaveLeafA, &cut_server_writer);
    hooks.add_entry(base + L::kSaveLeafB, &cut_server_writer);
    hooks.add_entry(base + L::kSaveLeafC, &cut_server_writer);
    hooks.add_entry(base + L::kSaveLeafD, &cut_server_writer);
    hooks.add_entry(base + L::kSaveLeafE, &cut_server_writer);
    hooks.add_entry(base + L::kEnvSaveLeaf, &cut_server_writer);
    hooks.add_entry(base + L::kStageSaveLeafB, &cut_server_writer);
    hooks.add_entry(base + L::kDailySpawnRefresh, &cut_server_writer);
    NXLOG_I(kTag, "write-wall: installed [%s] (0x980ca0 + 0x2f85f0 + R-writer cuts)", mode_name(mode));
}

void remove() {
    State& s = st();
    s.break_roles = s.break_pending = false;
    const uint64_t v = s.violations.load(std::memory_order_relaxed);
    if (s.base)
        NXLOG_I(kTag, "write-wall: removed (%llu total violations)", static_cast<unsigned long long>(v));
    tear_down_region();
    s.base = 0;
    s.cached_own_actor = 0;
    s.cached_own_mov_idx = 0xffffu;
}

namespace {
void rearm_written_pages() {
    State& s = st();
    if (!s.region || !s.is_armed) return;
    s.written_scratch.clear();
    ww::take_written(s.region, s.written_scratch);
    for (uint64_t pg : s.written_scratch) {
        if (pg >= s.first_page && pg < s.first_page + s.armed_pages)
            ww::arm(s.region, pg, 1);
    }
}
}  // namespace

// The player rested at the Pokemon Center machine: this copy has the bit and the server's does not. The bit itself is compared, because the
// write faults only while its page is closed, and the world's time in the same page opens it for a frame. The game never takes the bit away;
// a value of the server's without it clears it here too (write_save), so an old bit cannot set the server's again.
static void tell_center_machine(State& s) {
    if (!L::kCenterMachineCmd || s.center_server || s.center_sent || !center_machine_bit(s.root) || !tunnel::active()) return;
    s.center_sent = true;
    proto::Intent in;
    in.type = proto::IntentType::Mark;
    in.menu[0] = L::kCenterMachineWord;
    in.menu[1] = L::kCenterMachineBit;
    in.menu[2] = L::kCenterMachineBit;
    input::queue_intent(in);
    NXLOG_I(kTag, "marks: rested at the Pokemon Center machine: save root +0x%x |= 0x%x sent to the server", L::kCenterMachineWord, L::kCenterMachineBit);
}

void game_frame(bool stage_up) {
    State& s = st();
    if (!s.base) return;
    if (s.break_pending) {
        s.break_pending = false;
        s.break_roles = verify_break_roles(s.base);
    }
    const uint64_t root = guest::deref(s.base + L::kSaveRoot);
    if (!stage_up || !root) {
        if (s.region) {
            NXLOG_I(kTag, "write-wall: stage down, disarming R");
            tear_down_region();
        }
        return;
    }
    if (!s.region || s.root != root) {
        arm_save_root(root);
        return;
    }
    rearm_written_pages();
    tell_center_machine(s);
}

OwnerScope::OwnerScope() { ++g_owner_depth; }
OwnerScope::~OwnerScope() { --g_owner_depth; }

TunnelResponseScope::TunnelResponseScope() {
    if (g_tunnel_response_depth == 0) {
        State& s = st();
        if (s.region && s.is_armed) {
            saved_pages_.clear();
            ww::take_written(s.region, saved_pages_);
            for (uint64_t pg : saved_pages_) {
                if (pg >= s.first_page && pg < s.first_page + s.armed_pages)
                    ww::arm(s.region, pg, 1);
            }
        }
    }
    ++g_tunnel_response_depth;
}
TunnelResponseScope::~TunnelResponseScope() {
    if (--g_tunnel_response_depth == 0) {
        rearm_written_pages();
        State& s = st();
        if (s.region && s.is_armed && !saved_pages_.empty()) {
            const uint64_t rbase = ww::region_base(s.region);
            for (uint64_t pg : saved_pages_) {
                if (pg >= s.first_page && pg < s.first_page + s.armed_pages)
                    ww::before_os_write(reinterpret_cast<const void*>(rbase + pg * kPage), kPage);
            }
        }
        saved_pages_.clear();
    }
}

std::optional<uint16_t> apply_pp(::Ctx* c, uint64_t actor, uint16_t pp) {
    if (!g_owner_depth || !L::kSetAbilityPP) return std::nullopt;
    const auto live = players::primary_pp(c, st().base, 0, actor, pp);
    if (live) pp::on_server_pp_applied(*live);
    return live;
}

bool write_save(uint64_t root, uint32_t off, const void* data, size_t len) {
    State& s = st();
    if (!root || root != s.root || !data || len == 0 || static_cast<uint64_t>(off) + len > L::kSaveRootSize) return false;
    if (g_owner_depth > 0 && off <= L::kCenterMachineWord && L::kCenterMachineWord < off + len) {   // the server's value (the bit is in the low byte)
        s.center_server = (static_cast<const uint8_t*>(data)[L::kCenterMachineWord - off] & L::kCenterMachineBit) != 0;
        if (!s.center_server) s.center_sent = false;   // a rest after this is told again
    }
    if (s.alias_view) {
        const uint64_t heap_off = (s.root - nxrt::mem::kHeapBase) + off;
        const uint64_t delta = heap_off - s.alias_base_off;
        if (delta + len <= s.alias_size) {
            std::memcpy(static_cast<uint8_t*>(s.alias_view) + delta, data, len);
            return true;
        }
    }
    if (s.region && s.is_armed) {
        const uint64_t reg_base = ww::region_base(s.region);
        const uint64_t addr = s.root + off;
        const uint64_t p0 = (addr - reg_base) / kPage;
        const uint64_t p1 = (addr + len - 1 - reg_base) / kPage;
        const uint64_t count = p1 - p0 + 1;
        const uint64_t opened = ww::owner_write_begin(s.region, p0, count);
        std::memcpy(reinterpret_cast<void*>(addr), data, len);
        if (opened > 0) ww::owner_write_end(s.region, p0, opened);
        return true;
    }
    std::memcpy(reinterpret_cast<void*>(s.root + off), data, len);
    return true;
}

uint64_t violation_count() { return st().violations.load(std::memory_order_relaxed); }
uint64_t logic_violation_count() { return st().logic_violations.load(std::memory_order_relaxed); }
void record_logic_violation(const char* detail, uint64_t fn_rel) {
    State& s = st();
    const uint64_t n = s.logic_violations.fetch_add(1, std::memory_order_relaxed) + 1;
#if NXRT_TESTTOOLS
    {
        std::lock_guard<std::mutex> lk(s.log_mu);
        if (s.entries.size() < 64)
            s.entries.push_back({true, 0, fn_rel, 1, "logic", detail ? detail : ""});
    }
#endif
    NXLOG_E(kTag, "logic-wall VIOLATION #%llu: %s (main+0x%llx)",
            static_cast<unsigned long long>(n), detail ? detail : "", static_cast<unsigned long long>(fn_rel));
    if (n == 1) trace::report(trace::client, "logic-wall");
}
#if NXRT_TESTTOOLS
std::vector<ViolationEntry> recent_violations() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.log_mu);
    return s.entries;
}
#endif
bool armed() { return st().is_armed; }

}  // namespace nxrt::games::pkp::world::terminal::wall

extern "C" uint32_t pkp_client_talk_line_busy();

// What the client lift answered when the game asked whether a creature can be talked to.
extern "C" void pkp_client_talk_avail_log(uint64_t resident, uint32_t slot, uint32_t result) {
    using namespace nxrt::games::pkp;
    namespace L = layout;
    using world::proto::kTag;
    static uint64_t last_res = 0;
    static uint32_t last_result = 0xffffffffu;
    static uint32_t repeat_count = 0;
    const bool changed = (resident != last_res || result != last_result);
    if (!changed && (++repeat_count % 300u) != 0u) return;
    if (changed) {
        last_res = resident;
        last_result = result;
        repeat_count = 0;
    }
    const uint32_t chara = (resident && guest::ok(resident + L::kResidentCharaField, 4))
                               ? guest::rd<uint32_t>(resident + L::kResidentCharaField)
                               : 0xffffffffu;
    const uint16_t actor_id = (resident && guest::ok(resident + L::kResidentActorIdField, 2))
                                  ? guest::rd<uint16_t>(resident + L::kResidentActorIdField)
                                  : 0u;
    const char* label = result == 0u ? "ok" : result == 2u ? "busy/blocked" : result == 3u ? "non-talkable-state" : "other";
    const auto byte = [&](uint64_t off) { return resident && guest::ok(resident + off, 1) ? guest::rd<uint8_t>(resident + off) : 0u; };
    const uint32_t fades = resident && L::kBodyFades && guest::ok(resident + L::kBodyFades, 4)
                               ? guest::rd<uint32_t>(resident + L::kBodyFades) & 0x7ffffu : 0u;
    NXLOG_I(kTag, "client talk-avail: resident=%u actor=0x%x slot=%u -> %u (%s); action %u, mode %u, fades 0x%05x, draw %u, model %u, own talk line %s%s",
            chara, static_cast<unsigned>(actor_id), slot, result, label, resident ? world::anim::action(resident) : 0u,
            byte(L::kActorRemovedStateOff), fades, byte(L::kActorDrawFlag), byte(L::kActorModelFlag),
            pkp_client_talk_line_busy() ? "taken" : "free", changed ? "" : " (periodic)");
}
