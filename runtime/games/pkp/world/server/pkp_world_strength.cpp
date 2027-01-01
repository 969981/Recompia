// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server: Strength carry grants and their seat fence (pkp_world_strength.h).
#include "world/server/pkp_world_strength.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_dirty.h"
#include "world/server/pkp_world_server.h"
#include "world/shared/pkp_world_cells.h"
#include "world/shared/pkp_world_placing.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::strength {
namespace {

namespace L = layout;
using proto::kTag;

constexpr uint64_t kNsPerS = 1000000000ull;
constexpr uint64_t kResolveNs = static_cast<uint64_t>(kHoldSeconds * 1e9);   // after a genuine departure
constexpr uint64_t kRetainLogNs = 30 * kNsPerS;

// A reference to native ownership an authenticated pickup gave a member. The game's own map stays authoritative.
struct Grant {
    uint64_t world = 0;
    uint64_t actor = 0;
    uint32_t anchor = 0;
    uint16_t part = 0;
    uint64_t epoch = 0;             // seat stream when granted
    uint32_t load = 0;              // stage-up count when granted
    uint32_t revision = UINT32_MAX; // the server's revision of the anchor cell when granted, for the log
    uint64_t record = 0;            // the game's part record at the anchor when granted, for the log
    uint64_t since_ns = 0;
    bool departure_seen = false;    // the departure's host state was logged
    bool departure_tried = false;   // the native member departure runs at most once
    const char* waiting = nullptr;  // last logged retention reason
    uint64_t logged_ns = 0;
    int seen_part = -1;             // anchored part id last read at the anchor (-1: cell unreadable)
};

struct State {
    // Seat flags, written under the tunnel's seat lock and read by the game thread.
    std::mutex mu;
    std::array<bool, players::kSlots> seated{};
    std::array<bool, players::kSlots> departed{};
    std::array<uint64_t, players::kSlots> departed_ns{};   // first genuine departure since the last seat (0: none)

    std::atomic<uint8_t> granted{0};      // bit i: slot i holds a grant
    std::atomic<uint8_t> inflight{0};     // bit i: a Strength request for slot i is being dispatched
    std::atomic<uint8_t> quarantine{0};   // bit i: slot i's grant missed its deadline; terminal until stop
    std::atomic<uint8_t> drop{0};         // bit i: slot i's visitor carry ended while its grant stayed; the session drops the seat
    std::array<std::atomic<const char*>, players::kSlots> drop_why{};

    // Game thread.
    std::array<Grant, players::kSlots> grants{};
    std::array<uint64_t, players::kSlots> inflight_epoch{};
    uint32_t loads = 0;
    bool was_up = false;
};

State& st() {
    static State s;
    return s;
}

// Monotonic and independent of the stage (a stalled or reloading stage still advances it).
uint64_t now_ns() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

uint8_t bit(unsigned slot) { return static_cast<uint8_t>(1u << slot); }

unsigned long long age_s(uint64_t now, uint64_t since) {
    return since && now > since ? static_cast<unsigned long long>((now - since) / kNsPerS) : 0ull;
}

uint8_t session_bits(uint64_t base) {
    const uint64_t gm = guest::deref(base + L::kGameState);
    return gm && guest::ok(gm + L::kStateSession, 1) ? guest::rd<uint8_t>(gm + L::kStateSession) : 0;
}

void record(State& s, uint64_t base, unsigned slot, uint64_t world, uint32_t anchor, uint16_t part, bool admitted) {
    Grant& g = s.grants[slot];
    g = {};
    g.world = world;
    g.actor = players::in_slot(base, slot);
    g.anchor = anchor;
    g.part = part;
    g.epoch = s.inflight_epoch[slot];
    g.load = s.loads;
    g.revision = dirty::revision(anchor);
    proto::CellRow cell;
    cell.word = anchor;
    g.record = placing::part_at(base, cell.x(), cell.y(), cell.z(), true);
    g.since_ns = now_ns();
    s.granted.fetch_or(bit(slot), std::memory_order_acq_rel);   // before end_request drops the in-flight fence
    NXLOG_I(kTag, "server strength: grant slot=%u epoch=%llu anchor=%08x part=%u load=%u revision=%u record=%llx admitted=%d: seat fenced "
                  "until verified release",
            slot, static_cast<unsigned long long>(g.epoch), anchor, part, s.loads, g.revision, static_cast<unsigned long long>(g.record),
            int(admitted));
}

void clear(State& s, unsigned slot, const char* why) {
    const Grant& g = s.grants[slot];
    NXLOG_I(kTag, "server strength: grant slot=%u anchor=%08x part=%u ended after %llu s: %s", slot, g.anchor, g.part,
            age_s(now_ns(), g.since_ns), why);
    s.grants[slot] = {};
    s.granted.fetch_and(static_cast<uint8_t>(~bit(slot)), std::memory_order_acq_rel);
}

// The native owner of the grant's original part, or -1 when the query is not evidence now.
// The owner query also answers 0xff without the host session bit, for an invalid part or an absent row.
int owner_now(::Ctx* c, State& s, uint64_t base, Grant& g, bool stage_up, bool host_active, const char** why) {
    *why = nullptr;
    if (!stage_up || !host_active || !(session_bits(base) & L::kSessionHost))
        *why = "host session inactive (stage down or travel)";
    else if (g.load != s.loads)
        *why = "stage reloaded since the grant";
    else if (cells::world(base) != g.world)
        *why = "world changed";
    if (*why) return -1;
    proto::CellRow cell;
    cell.word = g.anchor;
    uint16_t block = 0;
    uint8_t upper = 0;
    const bool readable = cells::read(g.world, cell.x(), cell.y(), cell.z(), &block, &upper);
    g.seen_part = readable ? placing::part_id(placing::part_at(base, cell.x(), cell.y(), cell.z(), true)) : -1;
    if (g.seen_part != g.part) {
        *why = "original part not loaded at its anchor";
        return -1;
    }
    const int owner = carry_owner(c, base, g.world, g.anchor, g.part);
    if (owner < 0) *why = "owner query unavailable";
    return owner;
}

void retain(State& s, unsigned slot, Grant& g, const char* why) {
    const uint64_t now = now_ns();
    if (g.waiting == why && now - g.logged_ns < kRetainLogNs) return;
    g.waiting = why;
    g.logged_ns = now;
    NXLOG_W(kTag, "server strength: grant slot=%u anchor=%08x part=%u retained after %llu s (load %u->%u, tried=%d, anchor_part=%d): %s; seat stays fenced",
            slot, g.anchor, g.part, age_s(now, g.since_ns), g.load, s.loads, int(g.departure_tried), g.seen_part, why);
}

// Terminal for this server's lifetime: the seat stays fenced, nothing polls it again, nothing forces a release.
void quarantine(State& s, unsigned slot, const Grant& g, uint64_t departed_ns, const char* why) {
    s.quarantine.fetch_or(bit(slot), std::memory_order_acq_rel);
    NXLOG_W(kTag, "server strength: QUARANTINE slot=%u epoch=%llu anchor=%08x part=%u: unresolved %llu s after its genuine departure "
                  "(limit %.0f s, tried=%d, anchor_part=%d, last reason: %s). The seat stays out of use until the server restarts; "
                  "no further polling and no forced release",
            slot, static_cast<unsigned long long>(g.epoch), g.anchor, g.part, age_s(now_ns(), departed_ns), kHoldSeconds,
            int(g.departure_tried), g.seen_part, why ? why : "none");
}

// The visitor's carry ended (the game's failure reply) while native ownership stayed. Nothing here releases it: the session
// drops the seat (take_drop), and its genuine departure runs the game's own member departure under the existing deadline.
void request_drop(State& s, unsigned slot, const char* why) {
    s.drop_why[slot].store(why, std::memory_order_release);
    s.drop.fetch_or(bit(slot), std::memory_order_acq_rel);
    NXLOG_W(kTag, "server strength: slot %u carry ended with native ownership in place (%s): the session drops the seat so its "
                  "departure releases it (hold %.0f s, then quarantine)", slot, why ? why : "unknown", kHoldSeconds);
}

}  // namespace

int carry_owner(::Ctx* c, uint64_t base, uint64_t world, uint32_t anchor, uint16_t part) {
    if (!base || !L::kCarryOwnerQuery || !world || !part) return -1;
    const uint64_t sp = guest::scratch(c, 0x100);
    if (!guest::ok(sp, 0x100)) return -1;
    proto::CellRow cell;
    cell.word = anchor;
    const int16_t xyz[3] = {int16_t(cell.x()), int16_t(cell.y()), int16_t(cell.z())};
    std::memcpy(reinterpret_cast<void*>(sp + 0x40), xyz, sizeof xyz);
    return static_cast<uint8_t>(guest::call(c, base + L::kCarryOwnerQuery, world, sp + 0x40, part, 0, 0, sp));
}

void on_seat(unsigned slot) {
    if (slot >= players::kSlots) return;
    State& s = st();
    if (fenced(slot))   // the session layer refuses fenced seats; only a live carry's own stream renewal lands here
        NXLOG_I(kTag, "server strength: slot %u seated while fenced (grant=%d in_flight=%d quarantined=%d)", slot,
                int((s.granted.load() & bit(slot)) != 0), int((s.inflight.load() & bit(slot)) != 0), int(quarantined(slot)));
    std::lock_guard lock(s.mu);
    s.seated[slot] = true;
    s.departed[slot] = false;
    s.departed_ns[slot] = 0;
}

void on_unseat(unsigned slot, bool departed) {
    if (slot >= players::kSlots) return;
    State& s = st();
    std::lock_guard lock(s.mu);
    s.seated[slot] = false;
    if (!departed) return;
    // Kept even without a grant yet: a pickup already in flight may record one. A second unseat (a held seat
    // being freed) keeps the first departure's time, so the deadline is never restarted.
    s.departed[slot] = true;
    if (!s.departed_ns[slot]) s.departed_ns[slot] = now_ns();
    if (fenced(slot))
        NXLOG_I(kTag, "server strength: slot %u departed while fenced (grant=%d in_flight=%d quarantined=%d): native departure "
                      "pending verification, deadline %.0f s", slot, int((s.granted.load() & bit(slot)) != 0),
                int((s.inflight.load() & bit(slot)) != 0), int(quarantined(slot)), kHoldSeconds);
}

void begin_request(unsigned slot, uint64_t epoch) {
    if (slot >= players::kSlots) return;
    State& s = st();
    s.inflight_epoch[slot] = epoch;
    s.inflight.fetch_or(bit(slot), std::memory_order_acq_rel);
}

void end_request(unsigned slot) {
    if (slot >= players::kSlots) return;
    st().inflight.fetch_and(static_cast<uint8_t>(~bit(slot)), std::memory_order_acq_rel);
}

int after_request(::Ctx* c, uint64_t base, unsigned slot, uint8_t mode, uint32_t anchor, uint32_t dest, uint16_t part, bool admitted,
                  bool host_active) {
    if (slot >= players::kSlots) return -1;
    if (quarantined(slot)) return -1;   // terminal: never polled again
    State& s = st();
    const uint64_t world = cells::world(base);
    const int owner = carry_owner(c, base, world, anchor, part);
    Grant& g = s.grants[slot];
    // Any native ownership by this member is fenced, even if its reply was refused or lost.
    if (mode == 1 && owner == int(slot) && !g.world) record(s, base, slot, world, anchor, part, admitted);
    if (mode == 2 && admitted && g.world) {
        const char* why = nullptr;
        const int after = owner_now(c, s, base, g, true, host_active, &why);
        if (after >= 0 && after != int(slot)) clear(s, slot, "cancel verified by native readback");
        else retain(s, slot, g, after < 0 ? why : "cancel left the native owner in place");
    }
    if (mode >= 3 && admitted && g.world && carry_owner(c, base, world, dest, part) == int(slot)) {
        // Moved: the game took the player's ownership along, and the next move or the letting go names the new place.
        NXLOG_I(kTag, "server strength: MOVED op=%u slot=%u part=%u %08x -> %08x, still held", mode, slot, part, anchor, dest);
        record(s, base, slot, world, dest, part, true);
        return slot;
    }
    if (mode >= 3) {
        // The game's failure reply ended the visitor's carry. A move the game refused, or put back, left through its failure arm
        // (native release at the grant's own anchor); one refused before the receiver got no release. Any ownership this seat
        // still holds now outlives the carry, so the session drops the seat and the existing departure handling (native member
        // departure, then the hold deadline and quarantine) bounds it.
        const char* why = nullptr;
        const int after = g.world ? owner_now(c, s, base, g, true, host_active, &why) : owner;
        NXLOG_I(kTag, "server strength: move refused op=%u slot=%u source=%08x dest=%08x grant_anchor=%08x part=%u admitted=%d owner=%d "
                      "owner_after=%d grant=%d",
                mode, slot, anchor, dest, g.anchor, part, int(admitted), owner, after, int(g.world != 0));
        if (g.world && after >= 0 && after != int(slot)) {
            clear(s, slot, admitted ? "move refused by the game; native release verified"
                                    : "move refused before the game saw it; native owner already released");
        } else if (g.world) {
            why = after < 0 ? why : admitted ? "a refused move left the native owner in place"
                                             : "move refused before the game saw it (no native release)";
            retain(s, slot, g, why);
            request_drop(s, slot, why);
        } else if (owner == int(slot)) {
            // Native ownership with no grant recorded: fence it first (the departure and quarantine paths key on the grant), then drop.
            record(s, base, slot, world, anchor, part, admitted);
            request_drop(s, slot, "a move from a seat that owns its source without a grant");
        }
    }
    return owner;
}

bool grant_of(unsigned slot, GrantRef* out) {
    if (slot >= players::kSlots || !out) return false;
    const Grant& g = st().grants[slot];
    *out = {g.world, g.actor, g.anchor, g.part};
    return g.world != 0;
}

bool move_permitted(::Ctx* c, uint64_t base, unsigned slot, uint64_t epoch, uint32_t source, uint16_t part,
                       uint32_t revision, const char** why) {
    *why = nullptr;
    if (slot >= players::kSlots || quarantined(slot)) return (*why = "seat out of range or quarantined"), false;
    if (!L::kChunkLoadedQuery) return (*why = "chunk query unmapped for this build"), false;
    const Grant& g = st().grants[slot];
    const uint64_t world = cells::world(base);
    if (!g.world) return (*why = "no grant for this seat"), false;
    if (g.world != world || g.actor != players::in_slot(base, slot)) return (*why = "grant world or body changed"), false;
    if (g.epoch != epoch) return (*why = "grant from another stream epoch"), false;
    if (g.load != st().loads) return (*why = "stage reloaded since the grant"), false;
    if (g.part != part) return (*why = "part differs from the grant"), false;
    // The game moves, or releases, the row at the request's source key, so that key must be the grant's own anchor.
    if (source != g.anchor) {
        NXLOG_W(kTag, "server strength: move slot=%u source=%08x differs from the grant anchor %08x (part %u)", slot, source, g.anchor,
                unsigned(part));
        return (*why = "source is not the grant's anchor"), false;
    }
    proto::CellRow cell;
    cell.word = source;
    const int chunk = cells::chunk_slot(world, cell.x(), cell.z());
    if (chunk < 0) return (*why = "source chunk unmapped"), false;
    if (!(guest::call(c, base + L::kChunkLoadedQuery, world, static_cast<uint64_t>(chunk), 0, 0, 0, guest::scratch(c)) & 1))
        return (*why = "source chunk not loaded"), false;
    uint16_t block = 0;
    uint8_t upper = 0;
    if (!cells::read(world, cell.x(), cell.y(), cell.z(), &block, &upper)) return (*why = "source cell unreadable"), false;
    // The game drops an object's owner when the object is taken away, so the seat still owning this part here is the proof that it is the
    // one it took hold of. Other writes to the cell (water, a neighbour) do not end a carry.
    if (placing::part_id(placing::part_at(base, cell.x(), cell.y(), cell.z(), true)) != part)
        return (*why = "the held object is not at its anchor"), false;
    if (carry_owner(c, base, world, source, part) != int(slot)) return (*why = "anchor not owned by this seat"), false;
    const uint32_t current = dirty::revision(source);
    NXLOG_I(kTag, "server strength: slot=%u anchor=%08x part=%u may move (server revision %u, at the grant %u, visitor %u)", slot, source, part,
            current, g.revision, revision);
    return true;
}

bool take_drop(unsigned* slot, const char** why) {
    State& s = st();
    for (unsigned i = 0; i < players::kSlots; ++i) {
        if (!(s.drop.fetch_and(static_cast<uint8_t>(~bit(i)), std::memory_order_acq_rel) & bit(i))) continue;
        *slot = i;
        *why = s.drop_why[i].load(std::memory_order_acquire);
        return true;
    }
    return false;
}

void game_frame(::Ctx* c, uint64_t base, bool stage_up, bool host_active) {
    State& s = st();
    if (!base) return;
    if (stage_up && !s.was_up) ++s.loads;
    s.was_up = stage_up;
    const uint8_t open = static_cast<uint8_t>(s.granted.load(std::memory_order_acquire) & ~s.quarantine.load(std::memory_order_acquire));
    if (!open) return;
    for (unsigned slot = 0; slot < players::kSlots; ++slot) {
        if (!(open & bit(slot))) continue;
        Grant& g = s.grants[slot];
        bool seated = false, departed = false;
        uint64_t departed_ns = 0;
        {
            std::lock_guard lock(s.mu);
            seated = s.seated[slot];
            departed = s.departed[slot];
            departed_ns = s.departed_ns[slot];
        }
        const bool gone = departed && !seated;
        if (gone && !g.departure_seen) {
            g.departure_seen = true;
            NXLOG_I(kTag, "server strength: slot %u departure observed with its grant: stage_up=%d host_active=%d session=0x%02x (read only)",
                    slot, int(stage_up), int(host_active), static_cast<unsigned>(session_bits(base)));
        }
        // The verified resolution first, so a long stall that clears on this frame is not quarantined.
        const char* why = nullptr;
        const int owner = owner_now(c, s, base, g, stage_up, host_active, &why);
        if (owner >= 0 && owner != int(slot)) {
            clear(s, slot, owner == 0xff ? "verified native release" : "part now held by another member");
            continue;
        }
        if (seated) continue;   // active play: a live carry the visitor cancels natively, never timed out
        if (owner == int(slot)) {
            if (!departed) why = "seat paused without a departure";
            else if (g.departure_tried) why = "native departure did not release";
            else if (players::in_slot(base, slot) != g.actor) why = "original body gone";
            else {
                g.departure_tried = true;
                NXLOG_I(kTag, "server strength: native member departure slot=%u anchor=%08x part=%u (host_active=%d session=0x%02x)", slot,
                        g.anchor, g.part, int(host_active), static_cast<unsigned>(session_bits(base)));
                guest::call(c, base + L::kMemberDeparture, g.world, slot, 0, 0, 0, guest::scratch(c));
                const int after = owner_now(c, s, base, g, stage_up, host_active, &why);
                NXLOG_I(kTag, "server strength: departure slot=%u anchor=%08x part=%u owner_before=%d owner_after=%d", slot, g.anchor,
                        g.part, owner, after);
                if (after >= 0 && after != int(slot)) {
                    clear(s, slot, "native departure released");
                    continue;
                }
                if (after >= 0) why = "native departure did not release";
            }
        }
        if (gone && departed_ns && now_ns() - departed_ns >= kResolveNs) {
            quarantine(s, slot, g, departed_ns, why);
            continue;
        }
        retain(s, slot, g, why);
    }
}

bool fenced(unsigned slot) {
    if (slot >= players::kSlots) return false;
    const State& s = st();
    // Sequenced reads, in the reverse of the writer's order (inflight set, granted set, inflight cleared). Reading inflight
    // first with acquire means a cleared in-flight bit makes the grant published before it visible to the granted read.
    // A quarantined slot keeps its granted bit, so the quarantine read is a last, redundant check.
    if (s.inflight.load(std::memory_order_acquire) & bit(slot)) return true;
    if (s.granted.load(std::memory_order_acquire) & bit(slot)) return true;
    return (s.quarantine.load(std::memory_order_acquire) & bit(slot)) != 0;
}

bool quarantined(unsigned slot) {
    return slot < players::kSlots && (st().quarantine.load(std::memory_order_acquire) & bit(slot));
}

void stop() {
    State& s = st();
    // Server stop tears down the original world: the only end for an unverified or quarantined grant.
    for (unsigned slot = 0; slot < players::kSlots; ++slot)
        if (s.grants[slot].world)
            NXLOG_W(kTag, "server strength: grant slot=%u anchor=%08x part=%u ends with the server stop (tried=%d quarantined=%d)", slot,
                    s.grants[slot].anchor, s.grants[slot].part, int(s.grants[slot].departure_tried), int(quarantined(slot)));
    s.grants = {};
    s.inflight_epoch = {};
    s.granted.store(0, std::memory_order_release);
    s.inflight.store(0, std::memory_order_release);
    s.quarantine.store(0, std::memory_order_release);
    s.drop.store(0, std::memory_order_release);
    s.loads = 0;
    s.was_up = false;
    std::lock_guard lock(s.mu);
    s.seated = {};
    s.departed = {};
    s.departed_ns = {};
}

}  // namespace nxrt::games::pkp::world::server::strength
