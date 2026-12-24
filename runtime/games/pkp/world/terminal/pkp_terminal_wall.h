// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client write wall: protects R (CMNDAT/STGDAT) as a read-only render buffer owned exclusively by apply.
// Modes:
//   Census     (F3)     log-only with per-frame re-arm so every unauthorized writer is discovered across walking & transitions.
//   HardFail   (F4-F8)  trap/abort immediately on any unauthorized write (zero instruction skipping).
//   DetectLog  (F9)     log once per (page, guest_fn) and re-arm at frame end.
// Also installs hot-page elimination hooks (SetBlock 0x980ca0 side-effect cut).
// The places of players and resident creatures stay out of R through the client lift (client_actor_place_201.py), not through a hook.
#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/pkp_hook_set.h"

struct Ctx;

namespace nxrt::games::pkp::world::terminal::wall {

// Only the transformed 201 impact can own a visitor writer and its synchronous send.
bool break_roles_ready();
uint32_t visitor_break_cast(const ::Ctx* c);
void note_break_sent(const ::Ctx* c);   // the running impact asked the server, so its effect may show
bool capture_edit(const ::Ctx* c);
// True while a Brick Break impact, material edit or Leafage writer scope is open on any context (liquid admission refuses then).
bool writer_scope_active();

enum class Mode : uint8_t {
    Census,     // F3: log-only + per-frame re-arm
    HardFail,   // F4-F8: dev/QA hard-fail (abort on violation)
    DetectLog,  // F9: release detect-and-log once per (page, guest_fn)
};

void install(HookSet& hooks, uint64_t base, Mode mode);
void remove();

// Game thread, once per frame: arms R when stage_up (logging R & 0xFFF once), disarms on stage down, and re-arms any released pages
// in Census / DetectLog mode so every writer is captured.
void game_frame(bool stage_up);

// Game thread, inside OwnerScope: apply the server's stored primary PP to the own actor (join / refusal correction).
std::optional<uint16_t> apply_pp(::Ctx* c, uint64_t actor, uint16_t pp);

// The wall's only save-root writer: writes [data, data + len) to root + off through the dual-mapped RW alias view when heap_has_section()
// is available (zero VirtualProtect churn), falling back to owner_write_begin/end otherwise.
bool write_save(uint64_t root, uint32_t off, const void* data, size_t len);

// Thread-local scope for server-driven apply/replica/own_player/moments/shared writes (including lifted calls like kItemBarRefresh,
// kZoneUpdate, bag::write, apply_time): write faults on the owning thread inside OwnerScope release the page without counting a violation,
// and the wall re-arms those pages at the next frame boundary.
class OwnerScope {
public:
    OwnerScope();
    ~OwnerScope();
    OwnerScope(const OwnerScope&) = delete;
    OwnerScope& operator=(const OwnerScope&) = delete;
};

// Narrow thread-local scope for native visitor ResponseResourceUse dispatch (OUTSIDE OwnerScope):
// on entry, remembers and temporarily re-arms any pages already released by OwnerScope this frame so the full save
// root is guarded; allows ONLY the client-owned in-memory online working bag (R + kSaveCommon + kBagOnline, 130 slots)
// and local hotbar cursor (R + kSelectedSlot); on exit, re-arms pages released by the response and restores the
// remembered OwnerScope pages via write-watch's release path so the next frame boundary re-arms them.
// Known limit (page granularity): the write wall uses VirtualProtect per 4 KB page, so once a bag/cursor page is
// released inside TunnelResponseScope, any other write on that same page is not caught until re-arm on scope exit.
// Server-owned domains on all other pages remain HardFail-protected.
class TunnelResponseScope {
public:
    TunnelResponseScope();
    ~TunnelResponseScope();
    TunnelResponseScope(const TunnelResponseScope&) = delete;
    TunnelResponseScope& operator=(const TunnelResponseScope&) = delete;
private:
    std::vector<uint64_t> saved_pages_;
};

// Runtime stats for F3 census / F4 / M2+ gate verification.
uint64_t violation_count();
uint64_t logic_violation_count();
void record_logic_violation(const char* detail, uint64_t fn_rel = 0);
#if NXRT_TESTTOOLS
struct ViolationEntry {
    bool is_logic = false;
    uint32_t r_off = 0;
    uint64_t fn_rel = 0;
    uint64_t hits = 0;
    std::string domain;
    std::string detail;
};
std::vector<ViolationEntry> recent_violations();
#endif
bool armed();

}  // namespace nxrt::games::pkp::world::terminal::wall
