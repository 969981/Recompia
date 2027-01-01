// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the players' bodies in the server's game (pkp_world_bodies.h).
#include "world/server/pkp_world_bodies.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_entities.h"
#include "world/server/pkp_world_followers.h"
#include "world/server/pkp_world_room_count.h"
#include "world/server/pkp_world_strength.h"
#include "world/shared/pkp_world_anim.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::bodies {
namespace {

using proto::kTag;
namespace L = layout;
constexpr double kSettleSeconds = 2.0;   // after the stage comes up, before players are made (the stage's own players first)
constexpr float kAwayUnits = 200.0f;     // a driven body found this far from where it was put a frame ago did not stay there
constexpr unsigned kHeldFrames = 90;     // a body that stayed where it was put this many frames in a row is logged once
constexpr float kSpacing = 70.0f;        // units beside slot 0 (~1 cm each; 70 = side by side, G0.1-RUNTIME)
constexpr float kSlot0DriftUnits = 5.0f; // H12: server-logic move on seated slot 0 above this is logged and snapped back
constexpr float kSlot0TurnRad = 0.02f;   // H12: heading-only turn threshold for slot 0

struct Seat {
    // under g_mu
    bool want = false;
    uint32_t gen = 0;            // +1 per seat(): the game thread applies a new seating once
    Seating seating;
    bool have_target = false, target_new = false;
    bool look_new = false;       // seating.look changed while the player sits here
    float target[3] = {}, heading = 0;
    bool idle = false;           // the player's own game counts it as standing idle
    uint8_t emote = 0;           // active emote id reported by the player's game
    uint16_t held_item = 0;      // active held item id (kind 2) reported by the player's game
    // game thread
    uint32_t applied_gen = 0;    // the seating whose look / place / UUID were applied (slot 0) or whose body was made (1..3)
    unsigned uuid_stage = 0;     // the stage load and seating the UUID was written in
    uint32_t uuid_gen = 0;
    bool uuid_ready = false;
    // The desired seat and member table can change before a retained actor is removed.
    // Only a spawn or explicit slot 0 seating establishes the actor's identity.
    AppliedBody body{};
    std::string body_uuid;
    uint64_t applied = 0, warps = 0;
    uint64_t put_on = 0, away = 0;   // the body last put at `put`; how often it was found elsewhere a frame later
    float put[3] = {};
    unsigned held = 0;
    bool made = false;           // we made the player in this slot (and have not seen it go)
    unsigned spawns = 0;
    bool kept_for_grant = false;   // a freed body kept while strength::fenced (logged once)
    uint16_t applied_held_item = 0;
};
std::array<Seat, players::kSlots> g_seats;
std::mutex g_mu;
std::atomic<bool> g_slot0_seated{false};
// Only the game thread changes this binding. A disconnect can close the stream
// inside a native receiver, or leave the visitor's body in use for a draining talk.
std::atomic<bool> g_slot0_mirror{false};
uint64_t g_base = 0;
bool g_up = false;                   // game thread: the stage was up last frame
double g_up_s = 0;
unsigned g_loads = 0;
// H12 (game thread): last position/heading written to seated slot 0, to detect server-logic writes to slot 0.
bool g_slot0_tracked = false;
float g_slot0_last_pos[3] = {}, g_slot0_last_head = 0;
uint64_t g_slot0_drift_logs = 0;
std::string g_slot0_owner;           // game thread: last known owner of slot 0 (for before/after stage load logs)

void release_mirror(uint64_t base) {
    if (g_slot0_mirror.exchange(false, std::memory_order_acq_rel)) bag::invalidate_mirror(base, 0);
}

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

bool uuid_bytes(const std::string& hex, uint8_t out[16]) {
    if (!proto::valid_uuid(hex)) return false;
    for (int i = 0; i < 16; ++i) {
        unsigned v = 0;
        std::sscanf(hex.c_str() + 2 * i, "%2x", &v);
        out[i] = static_cast<uint8_t>(v);
    }
    return true;
}

std::string uuid_hex(const uint8_t* b) {
    char s[33];
    for (int i = 0; i < 16; ++i) std::snprintf(s + 2 * i, 3, "%02x", b[i]);
    return s;
}

// Progress is the world's: the game counts the honey flowers of a day per player, here every row holds the one count.
// The highest is the world's: the game raises one row at a time, and rows of an older save may differ.
uint8_t level_flower_count(uint64_t r) {
    uint8_t* row = reinterpret_cast<uint8_t*>(r + L::kFlowerHoney);
    uint8_t count = 0;
    for (unsigned s = 0; s < players::kSlots; ++s) count = std::max(count, row[s * L::kSlotUuidStride]);
    for (unsigned s = 0; s < players::kSlots; ++s) row[s * L::kSlotUuidStride] = count;
    return count;
}

// The slot's UUID into the stage save's member UUID table (R9 S11), once per stage load and seating, and after a honey flower.
bool write_uuid(unsigned slot, const std::string& uuid) {
    const uint64_t r = guest::deref(g_base + L::kSaveRoot);
    uint8_t u[16];
    if (!guest::ok(r, L::kSlotUuids + players::kSlots * L::kSlotUuidStride) || !uuid_bytes(uuid, u)) {
        NXLOG_W(kTag, "bodies: slot %u's UUID %s not written into the member UUID table (save root 0x%llx)", slot, uuid.c_str(),
                static_cast<unsigned long long>(r));
        return false;
    }
    // Row zero keeps the owner's ID outside a visitor action. The daily count is shared.
    if (slot == 0) {
        level_flower_count(r);
        return true;
    }
    uint8_t* at = reinterpret_cast<uint8_t*>(r + L::kSlotUuids + slot * L::kSlotUuidStride);
    const std::string was = uuid_hex(at);
    std::memcpy(at, u, 16);
    const unsigned had = at[-1];
    const unsigned count = level_flower_count(r);
    NXLOG_I(kTag, "bodies: member UUID table slot %u: %s -> %s; honey flowers taken here today: %u (this row had %u)", slot, was.c_str(),
            uuid.c_str(), count, had);
    return true;
}

}  // namespace

// A new day clears the IDs. Rebind the remote rows and share the count.
// VisitorIdentity lends the visitor row zero during that visitor's request.
void flower_taken(unsigned pm_slot) {
    for (unsigned s = 0; s < players::kSlots; ++s) {
        std::string uuid;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_seats[s].want) uuid = g_seats[s].seating.uuid;
        }
        if (!uuid.empty()) write_uuid(s, uuid);
    }
    NXLOG_I(kTag, "bodies: a honey flower was taken by slot %u: counted for everybody", pm_slot);
}

void start(uint64_t base) {
    g_base = base;
    g_up = false;
    g_loads = 0;
    g_slot0_seated.store(false, std::memory_order_release);
    g_slot0_tracked = false;
    g_slot0_drift_logs = 0;
    g_slot0_owner.clear();
    std::lock_guard<std::mutex> lk(g_mu);
    for (Seat& s : g_seats) s = Seat{};
}

// Only the native bag selectors see an absent host while the visitor uses body zero.
extern "C" uint32_t pkp_server_bag_owner(uint32_t native) {
    return native == 0 && g_slot0_mirror.load(std::memory_order_acquire) ? 0xffu : native;
}

void stop() {
    release_mirror(g_base);
    g_base = 0;
    g_slot0_seated.store(false, std::memory_order_release);
}

bool slot0_seated() { return g_slot0_seated.load(std::memory_order_acquire); }

std::vector<uint8_t> visitor_look(unsigned slot) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (slot >= players::kSlots || !g_seats[slot].want) return {};
    return g_seats[slot].seating.look;
}

bool ready(unsigned pm_slot) {
    if (!g_base || pm_slot >= players::kSlots) return false;
    const Seat& s = g_seats[pm_slot];
    bool want = false;
    uint32_t gen = 0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        want = s.want;
        gen = s.gen;
    }
    const uint64_t actor = players::in_slot(g_base, pm_slot);
    if (!want || !actor) return false;
    if (pm_slot == 0)
        return g_up && s.applied_gen == gen && s.uuid_ready && s.uuid_gen == gen && s.uuid_stage == g_loads &&
               s.body.actor == actor;
    return s.made;
}

std::optional<AppliedBody> applied_body(unsigned pm_slot, const std::string& authenticated_uuid) {
    if (!g_base || !g_up || !g_loads || pm_slot >= players::kSlots) return std::nullopt;
    const Seat& s = g_seats[pm_slot];
    const AppliedBody& body = s.body;
    if (!body.actor || body.slot != pm_slot || body.stage_load != g_loads || s.body_uuid != authenticated_uuid ||
        !s.uuid_ready || s.uuid_stage != g_loads || s.uuid_gen != body.seating_generation ||
        s.applied_gen != body.seating_generation || (pm_slot && !s.made) ||
        players::in_slot(g_base, pm_slot) != body.actor)
        return std::nullopt;

    std::lock_guard<std::mutex> lk(g_mu);
    if (!s.want || s.gen != body.seating_generation || s.seating.uuid != authenticated_uuid) return std::nullopt;
    return body;
}

void seat(unsigned pm_slot, const Seating& st) {
    if (pm_slot >= players::kSlots) return;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        Seat& s = g_seats[pm_slot];
        s.want = true;
        s.seating = st;
        ++s.gen;
        s.have_target = false;   // no position until the player sends one
        s.look_new = false;
    }
    if (pm_slot == 0) g_slot0_seated.store(true, std::memory_order_release);
    NXLOG_I(kTag, "bodies: PM slot %u seated for %s (%s), look %s, %s", pm_slot, st.who.c_str(),
            pm_slot == 0 ? "the server's own body" : "a body made once the stage is up", st.look.size() == L::kLookBytes ? "given" : "random",
            st.has_pos ? ("starts at " + std::to_string(st.pos[0]) + " " + std::to_string(st.pos[1]) + " " + std::to_string(st.pos[2])).c_str()
                       : "starts beside slot 0 (no record position)");
}

void set_look(unsigned pm_slot, const std::vector<uint8_t>& look) {
    if (pm_slot >= players::kSlots || look.size() != L::kLookBytes) return;
    std::lock_guard<std::mutex> lk(g_mu);
    Seat& s = g_seats[pm_slot];
    if (!s.want) return;
    s.seating.look = look;   // a body made later gets it too
    s.look_new = pm_slot != 0;   // The server body uses the visitor look only inside an action.
}

void unseat(unsigned pm_slot, const std::string& who) {
    if (pm_slot >= players::kSlots) return;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_seats[pm_slot].want = false;
        g_seats[pm_slot].have_target = false;
    }
    if (pm_slot == 0) {
        g_slot0_seated.store(false, std::memory_order_release);
        NXLOG_I(kTag, "bodies: PM slot 0 (the server's own body) is idle again, left by %s", who.c_str());
    } else NXLOG_I(kTag, "bodies: PM slot %u to be removed (%s left)", pm_slot, who.c_str());
}

void on_travel() {
    std::lock_guard<std::mutex> lk(g_mu);
    unsigned n = 0;
    for (Seat& s : g_seats) {
        n += s.have_target;
        s.have_target = s.target_new = false;
        s.seating.has_pos = false;   // a remake after the move goes beside slot 0, never to the old area's spot
    }
    NXLOG_I(kTag, "bodies: area travel: %u bodies' targets and every seating's place forgotten (they name the old area)", n);
}

void drive(unsigned pm_slot, const float pos[3], float heading, bool idle, uint8_t emote, uint16_t held_item) {
    if (pm_slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    Seat& s = g_seats[pm_slot];
    std::memcpy(s.target, pos, sizeof s.target);
    s.heading = heading;
    s.idle = idle;
    s.emote = emote;
    s.held_item = held_item;
    s.have_target = s.target_new = true;
}

bool driven_position(unsigned pm_slot, float out[3]) {
    if (pm_slot >= players::kSlots) return false;
    std::lock_guard<std::mutex> lk(g_mu);
    const Seat& s = g_seats[pm_slot];
    if (!s.want || !s.have_target) return false;
    std::memcpy(out, s.target, sizeof s.target);
    return true;
}

namespace {
// Game thread, before a body is put at its player's newest place: whether it is still where the last frame put it.
void check_held(unsigned slot, Seat& s, uint64_t ch, const float next[3]) {
    float p[4] = {};
    if (s.put_on == ch && players::position(ch, p)) {
        const float dx = p[0] - s.put[0], dy = p[1] - s.put[1], dz = p[2] - s.put[2];
        if (dx * dx + dy * dy + dz * dz > kAwayUnits * kAwayUnits) {
            s.held = 0;
            if (++s.away <= 5 || s.away % 1800 == 0)
                NXLOG_W(kTag, "bodies: PM slot %u's body did not stay where it was put: at %.1f %.1f %.1f, put at %.1f %.1f %.1f (%llu times so far)", slot,
                        p[0], p[1], p[2], s.put[0], s.put[1], s.put[2], static_cast<unsigned long long>(s.away));
        } else if (++s.held == kHeldFrames) {
            NXLOG_I(kTag, "bodies: PM slot %u's body stays where it is put (%u frames in a row, at %.1f %.1f %.1f; found elsewhere %llu times before)", slot,
                    kHeldFrames, p[0], p[1], p[2], static_cast<unsigned long long>(s.away));
        }
    } else {
        s.held = 0;
    }
    s.put_on = ch;
    std::memcpy(s.put, next, sizeof s.put);
}

// Game thread: mirror a seated player's current room into its body's native room-state block so follower AI sees when its leader goes indoors.
void sync_room(::Ctx* c, unsigned slot, uint64_t ch, const float pos[3]) {
    if constexpr (!L::kPlayerRoomState || !L::kPlayerRoomSet) return;
    if (!guest::ok(ch + L::kPlayerRoomState, L::kPlayerRoomId + 1)) return;
    uint32_t room = 0;
    if (pos[0] >= L::kRoomBandX && pos[2] >= L::kRoomBandZ) {
        for (uint32_t r = 1; r <= L::kRoomCountRooms; ++r) {
            if (room_count::counted(g_base, r, slot)) {
                room = r;
                break;
            }
        }
    }
    const uint8_t cur = guest::rd<uint8_t>(ch + L::kPlayerRoomState + L::kPlayerRoomId);
    if (cur == room) return;
    guest::call(c, g_base + L::kPlayerRoomSet, ch + L::kPlayerRoomState, room, 0, 0, 0, guest::scratch(c));
    NXLOG_I(kTag, "bodies: PM slot %u room state %u -> %u", slot, unsigned(cur), room);
}

// Mirrors the player's held item (kind 2) onto the server body so follower AI (e.g. Dowsing Machine readiness in f_710042ad08) sees it.
void sync_held_item(unsigned slot, Seat& s, uint64_t ch, uint16_t held_item) {
    if constexpr (L::kPlayerHeldItemId == 0) return;
    if (!guest::ok(ch + L::kPlayerHeldItemId, 0x10)) return;
    if (held_item == s.applied_held_item && (held_item == 0 || guest::rd<uint16_t>(ch + L::kPlayerHeldItemId) == held_item)) return;
    const uint8_t flags = guest::rd<uint8_t>(ch + L::kPlayerHeldFlags);
    if (held_item != 0) {
        guest::wr<uint16_t>(ch + L::kPlayerHeldItemId, held_item);
        guest::wr<uint8_t>(ch + L::kPlayerHeldState, 0);
        guest::wr<uint8_t>(ch + L::kPlayerHeldFlags, static_cast<uint8_t>(flags | 0x08u));
    } else if (s.applied_held_item != 0) {
        guest::wr<uint16_t>(ch + L::kPlayerHeldItemId, 0);
        guest::wr<uint8_t>(ch + L::kPlayerHeldFlags, static_cast<uint8_t>(flags & ~0x08u));
    }
    NXLOG_I(kTag, "bodies: PM slot %u held item %u -> %u", slot, s.applied_held_item, held_item);
    s.applied_held_item = held_item;
}

// Mirrors the player's Mimic disguise (kPlayerCarried) onto the server body so resident AI perception
// (0x774ca4 / 0x7759fc / 0x77c920 / 0x75d670 / 0xe4320, e.g. Zorua's mimic request #1765) sees it live.
void sync_carried(unsigned slot, uint64_t ch) {
    const proto::Carried want = entities::reported(slot).carried;
    if (anim::show_carried(ch, want))
        NXLOG_I(kTag, "bodies: PM slot %u disguise block=%u part=%u item=%u", slot, want.block, want.part, want.item);
}

// Game thread: each seated body to its player's newest position.
void apply_targets(::Ctx* c) {
    for (unsigned i = 0; i < players::kSlots; ++i) {
        Seat& s = g_seats[i];
        float t[3], h;
        bool fresh, idle;
        uint8_t emote = 0;
        uint16_t held_item = 0;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (!s.have_target || !s.want || s.applied_gen != s.gen) {
                if (i == 0 && !s.want) {
                    if (const uint64_t ch = players::in_slot(g_base, 0)) anim::show_carried(ch, {});
                }
                continue;
            }
            std::memcpy(t, s.target, sizeof t);
            h = s.heading;
            idle = s.idle;
            emote = s.emote;
            held_item = s.held_item;
            fresh = s.target_new;
            s.target_new = false;
        }
        const uint64_t ch = players::in_slot(g_base, i);
        if (!ch) continue;
        if (players::emote(ch) != emote) {
            NXLOG_I(kTag, "bodies: PM slot %u emote %u -> %u", i, players::emote(ch), emote);
            players::set_emote(ch, emote);
        }
        sync_held_item(i, s, ch, held_item);
        sync_carried(i, ch);
        sync_room(c, i, ch, t);
        if (i == 0) {   // the server's own body has a movement controller: warp on a new position, and watch for server-logic drift
            float p[4] = {};
            players::position(ch, p);
            bool drifted = false;
            if (g_slot0_tracked) {
                const float ex = p[0] - g_slot0_last_pos[0], ey = p[1] - g_slot0_last_pos[1], ez = p[2] - g_slot0_last_pos[2];
                const float d2 = ex * ex + ey * ey + ez * ez;
                if (d2 > kSlot0DriftUnits * kSlot0DriftUnits) {
                    drifted = true;
                    if (++g_slot0_drift_logs <= 10 || g_slot0_drift_logs % 600 == 0)
                        NXLOG_W(kTag, "bodies: server logic moved seated PM slot 0 (%s) from (%.1f %.1f %.1f) to (%.1f %.1f %.1f) (delta %.1f u; count %llu) — snapping back to player target",
                                g_slot0_owner.c_str(), g_slot0_last_pos[0], g_slot0_last_pos[1], g_slot0_last_pos[2], p[0], p[1], p[2],
                                std::sqrt(d2), static_cast<unsigned long long>(g_slot0_drift_logs));
                }
            }
            const float dx = p[0] - t[0], dy = p[1] - t[1], dz = p[2] - t[2];
            const bool moved = (fresh || drifted) && dx * dx + dy * dy + dz * dz >= kWarpUnits * kWarpUnits;
            const bool turned = fresh && (!g_slot0_tracked || std::fabs(h - g_slot0_last_head) > kSlot0TurnRad);
            if (!moved && !turned) continue;
            if (moved) {
                players::warp_to(c, g_base, ch, t);
                ++s.warps;
            }
            players::set_heading(c, ch, h);
            players::position(ch, p);
            std::memcpy(g_slot0_last_pos, p, sizeof g_slot0_last_pos);
            g_slot0_last_head = h;
            g_slot0_tracked = true;
        } else {
            check_held(i, s, ch, t);
            players::set_transform(c, g_base, ch, t, h);
            players::set_standing_idle(ch, idle);
        }
        if (++s.applied == 1) NXLOG_I(kTag, "bodies: PM slot %u follows its player's own position now (%.1f %.1f %.1f)", i, t[0], t[1], t[2]);
    }
}

// Game thread: a look its player chose, or got from the game, while its body stands in the world. The entity stream shows it to everyone.
void apply_looks(::Ctx* c) {
    for (unsigned i = 1; i < players::kSlots; ++i) {
        Seat& s = g_seats[i];
        std::vector<uint8_t> look;
        const uint64_t ch = players::in_slot(g_base, i);
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (!s.look_new || !s.want || !ch || s.applied_gen != s.gen) continue;
            s.look_new = false;
            look = s.seating.look;
        }
        const bool ok = players::set_look(c, g_base, ch, look);
        NXLOG_I(kTag, "bodies: PM slot %u: its player's look %s", i, ok ? "is on its body" : "could NOT be put on its body");
    }
}

// A remote spawn normally supplies a new visitor's initial look. The server body
// already exists, so run the same native generator on a scratch appearance.
// The game writes a profile too for row zero. Use a remote output row on the
// game thread, restoring it before any visitor sees the generated bytes.
std::vector<uint8_t> initial_look(::Ctx* c, uint64_t ch) {
    if (!L::kLookGenerateBytes || !fn_lookup(g_base + L::kLookLoad)) return {};
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    const uint64_t component = guest::scratch(c, L::kLookGenerateBytes);
    constexpr uint32_t row = 1;
    const uint64_t record = root + L::kLookRecords + row * L::kLookRecordSize;
    if (!guest::ok(component, L::kLookGenerateBytes) || !guest::ok(ch + L::kPlayerLook, L::kLookGenerateBytes) ||
        !guest::ok(record, L::kLookRecordSize)) return {};
    std::memcpy(reinterpret_cast<void*>(component), reinterpret_cast<const void*>(ch + L::kPlayerLook), L::kLookGenerateBytes);
    guest::wr<uint32_t>(component + L::kLookIndex, row);
    struct SavedRow {
        uint8_t* at;
        std::array<uint8_t, L::kLookRecordSize> bytes;
        ~SavedRow() { std::memcpy(at, bytes.data(), bytes.size()); }
    } saved{reinterpret_cast<uint8_t*>(record), {}};
    std::memcpy(saved.bytes.data(), saved.at, saved.bytes.size());
    uint8_t* payload = saved.at + L::kLookPayload;
    std::memset(payload, 0, L::kLookBytes);
    guest::call_n<2>(c, g_base + L::kLookLoad, {component, 1}, component);
    return {payload, payload + L::kLookBytes};
}

// Slot 0 (a 4th player in the server's own body): the player's place, once per seating and per stage load.
void seat_slot0(::Ctx* c, Seat& seat, const Seating& st, uint32_t gen) {
    const uint64_t ch = players::in_slot(g_base, 0);
    if (!ch) return;
    if (st.look.empty()) {
        auto generated = initial_look(c, ch);
        std::lock_guard<std::mutex> lk(g_mu);
        if (!seat.want || seat.gen != gen || seat.seating.uuid != st.uuid) return;
        if (seat.seating.look.empty()) {
            if (players::dressed(generated)) {
                seat.seating.look = std::move(generated);
                NXLOG_I(kTag, "bodies: native starting look for visitor 0 (load %u, gen %u)", g_loads, gen);
            } else {
                NXLOG_W(kTag, "bodies: native starting look unavailable for visitor 0 (load %u, gen %u)", g_loads, gen);
            }
        }
    }
    if (!g_slot0_mirror.load(std::memory_order_acquire)) {
        bag::invalidate_mirror(g_base, 0);
        g_slot0_mirror.store(true, std::memory_order_release);
    }
    seat.applied_gen = gen;
    g_slot0_owner = st.who;
    if (st.has_pos) {
        players::warp_to(c, g_base, ch, st.pos);
        players::set_heading(c, ch, st.heading);
    }
    float p[4] = {};
    players::position(ch, p);
    std::memcpy(g_slot0_last_pos, p, sizeof g_slot0_last_pos);
    g_slot0_last_head = st.has_pos ? st.heading : 0.f;
    g_slot0_tracked = true;
    seat.body = {0, ch, g_loads, gen};
    seat.body_uuid = st.uuid;
    NXLOG_I(kTag, "bodies: PM slot 0 is %s's body now (load %u, gen %u, body 0x%llx): look %s, %s (at %.1f %.1f %.1f)", st.who.c_str(),
            g_loads, gen, static_cast<unsigned long long>(ch), st.look.empty() ? "new visitor" : "sent separately",
            st.has_pos ? "warped to its record's place" : "where it stood", p[0], p[1], p[2]);
}
}  // namespace

void game_frame(::Ctx* c, bool up) {
    if (!g_base) return;
    if (up) apply_targets(c);
    if (up) apply_looks(c);
    const double t = now_s();
    if (up != g_up) {
        release_mirror(g_base);
        g_up = up;
        if (up) {
            g_up_s = t;
            ++g_loads;
            g_seats[0].applied_gen = 0;   // the stage start made slot 0 again (0xb2920): the visitor is bound again
            g_slot0_tracked = false;
            std::string s0_who = "(idle)";
            {
                std::lock_guard<std::mutex> lk(g_mu);
                if (g_seats[0].want) s0_who = g_seats[0].seating.who;
            }
            NXLOG_I(kTag, "bodies: stage up (%u); PM slots 0..3 0x%llx 0x%llx 0x%llx 0x%llx; slot 0 owner after load: %s", g_loads,
                    static_cast<unsigned long long>(players::in_slot(g_base, 0)), static_cast<unsigned long long>(players::in_slot(g_base, 1)),
                    static_cast<unsigned long long>(players::in_slot(g_base, 2)), static_cast<unsigned long long>(players::in_slot(g_base, 3)),
                    s0_who.c_str());
        } else {
            std::string s0_who = "(idle)";
            {
                std::lock_guard<std::mutex> lk(g_mu);
                if (g_seats[0].want) s0_who = g_seats[0].seating.who;
            }
            g_slot0_tracked = false;
            NXLOG_I(kTag, "bodies: stage down (load %u, an area load): slot 0 owner before load: %s (body 0x%llx); slots 1..3 are made again when it is back",
                    g_loads, s0_who.c_str(), static_cast<unsigned long long>(players::in_slot(g_base, 0)));
        }
    }
    if (!up || t - g_up_s < kSettleSeconds) return;
    for (unsigned s = 0; s < players::kSlots; ++s) {
        if (followers::waiting(s)) continue;   // the creatures that follow this body are let go later in this frame, and that needs it
        Seat& seat = g_seats[s];
        bool want;
        uint32_t gen;
        Seating st;
        uint64_t ch = s ? players::in_slot(g_base, s) : 0;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            want = seat.want;
            gen = seat.gen;
            if (want && (seat.applied_gen != gen || seat.uuid_stage != g_loads || seat.uuid_gen != gen || (s && !ch)))
                st = seat.seating;
        }
        // A seat freed and given to a different visitor before this frame removed the first one's body (the unseat and the seat both
        // landed between two frames) is not a rejoin: the body is the first visitor's (look and place). Remove it so the new
        // visitor's own body is made below, as for a fresh join. A rejoin of the same player (same UUID) keeps its body (below).
        if (s && want && ch && seat.made && seat.applied_gen != gen && !seat.body_uuid.empty() && seat.body_uuid != st.uuid) {
            NXLOG_W(kTag, "bodies: PM slot %u was freed and given to %s (%s) before the body of the previous occupant (%s) was removed: removing it, a new body is made (made %u times, load %u, gen %u -> %u)",
                    s, st.who.c_str(), st.uuid.c_str(), seat.body_uuid.c_str(), seat.spawns, g_loads, seat.applied_gen, gen);
            players::remove(c, g_base, s);
            seat.body = {};
            seat.body_uuid.clear();
            seat.made = false;
            seat.spawns = 0;
            ch = players::in_slot(g_base, s);
            if (ch)   // not expected (the removal is synchronous): the seat then has no authenticated body, as before this replacement
                NXLOG_W(kTag, "bodies: PM slot %u still holds actor 0x%llx after the previous occupant's body was removed", s, static_cast<unsigned long long>(ch));
        }
        // A replacement can arrive between frames without an intervening empty seat.
        // A rejoin during a draining talk keeps the same UUID and its live mirror.
        if (!s && want && seat.applied_gen != gen && seat.body_uuid != st.uuid) release_mirror(g_base);
        if (want && (seat.uuid_stage != g_loads || seat.uuid_gen != gen || (s == 0 && !seat.uuid_ready))) {
            seat.uuid_stage = g_loads;
            seat.uuid_gen = gen;
            seat.uuid_ready = write_uuid(s, st.uuid);
        }
        if (s == 0) {
            if (want && seat.uuid_ready && seat.applied_gen != gen) seat_slot0(c, seat, st, gen);
            else if (!want) {
                release_mirror(g_base);
                seat.body = {};
                seat.body_uuid.clear();
                g_slot0_tracked = false;
                g_slot0_owner.clear();
            }
            continue;
        }
        if (want && !ch) {
            float at[4] = {};
            if (st.has_pos && seat.spawns == 0) {
                std::memcpy(at, st.pos, sizeof st.pos);
            } else {   // no record, or a respawn after an area load (the record's place belongs to the old stage)
                if (!players::position(players::in_slot(g_base, 0), at)) continue;
                at[0] += kSpacing * static_cast<float>(s);
            }
            at[3] = 1.f;
            if (seat.made) NXLOG_I(kTag, "bodies: PM slot %u (%s) is gone (an area load wiped it): making it again", s, st.who.c_str());
            if (const uint64_t made = players::spawn_remote(c, g_base, s, s, at, st.look)) {
                seat.made = true;
                seat.applied_gen = gen;
                seat.body = {s, made, g_loads, gen};
                seat.body_uuid = st.uuid;
                ++seat.spawns;
                players::set_heading(c, made, st.heading);
                NXLOG_I(kTag, "bodies: PM slot %u is %s's body (made %u times) at %.1f %.1f %.1f", s, st.who.c_str(), seat.spawns, at[0], at[1], at[2]);
            } else {
                std::lock_guard<std::mutex> lk(g_mu);
                seat.want = false;   // logged by spawn_remote; not tried every frame
                NXLOG_W(kTag, "bodies: PM slot %u for %s could not be made; the player is seated without a body", s, st.who.c_str());
            }
        } else if (want && ch && seat.applied_gen != gen) {
            // A held actor can follow its own visitor across a reconnect, never another visitor.
            if (seat.body.actor == ch && seat.body.stage_load == g_loads && seat.body_uuid == st.uuid)
                seat.body.seating_generation = gen;
            else
                seat.body = {};
            seat.applied_gen = gen;   // a rejoin into a held slot: the body stays where it was
            NXLOG_I(kTag, "bodies: PM slot %u keeps its body for %s (a rejoin within the hold)", s, st.who.c_str());
        } else if (!want && seat.made && strength::fenced(s)) {
            // The native member departure needs the original actor; keep it until the grant resolves.
            if (!seat.kept_for_grant)
                NXLOG_I(kTag, "bodies: PM slot %u keeps its freed body 0x%llx: an unresolved or quarantined Strength grant fences it", s,
                        static_cast<unsigned long long>(ch));
            seat.kept_for_grant = true;
        } else if (!want && seat.made) {
            seat.kept_for_grant = false;
            if (ch) players::remove(c, g_base, s);
            seat.body = {};
            seat.body_uuid.clear();
            seat.made = false;
            seat.spawns = 0;
            seat.uuid_stage = 0;
        }
    }
}

}  // namespace nxrt::games::pkp::world::server::bodies
