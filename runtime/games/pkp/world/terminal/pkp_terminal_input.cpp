// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client raw input & camera ray reader (pkp_terminal_input.h).
#include "world/terminal/pkp_terminal_input.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/terminal/pkp_terminal_activity.h"
#include "world/terminal/pkp_terminal_mode.h"
#include "world/terminal/pkp_terminal_moves.h"
#include "world/terminal/pkp_terminal_liquid.h"
#include "world/terminal/pkp_terminal_wall.h"
#include "world/client/pkp_world_own_player.h"
#include "world/shared/pkp_world_trace.h"
#include "world/shared/pkp_world_hits.h"
#include "world/shared/pkp_world_msg_policy.h"
#include "world/shared/pkp_world_net_codec.h"
#include "ui/pkp_screens.h"
#include "world/shared/pkp_world_anim.h"
#include "world/shared/pkp_world_players.h"
#include "world/terminal/pkp_terminal_tunnel.h"

namespace nxrt::games::pkp::world::terminal::input {
namespace {

namespace L = layout;
using proto::kTag;

// Input manager ([main + L::kInputMgr]) per-pad button bytes at + L::kPadBytesOff + code:
// 0 left, 1 right, 2 up, 3 down, 4 Y, 5 A, 6 X, 7 B, 8 minus, 9 plus, 10 L, 11 R, 12 ZL, 13 ZR.

constexpr size_t kMaxSelections = 64;
// A closed ability stream waits for the server's next AbilityStream (sent at stream start, placement, arrival or a returning seat). Past this
// long the wait is logged, and logged again every period, naming what it waits for. No client message asks for a renew (none exists).
constexpr uint64_t kClosedWaitNs = 10000000000ull;

struct State {
    uint64_t base = 0;
    uint64_t seeded_epoch = 0;
    bool terrain_enabled = false;  // The guards around the game's own terrain casts are in place.
    std::atomic<uint32_t> seq{0};
    // Session totals. Native use may precede both the action start and our first ZR sample.
    std::atomic<uint32_t> held_requests{0}, ability_uses{0};
    uint8_t bar_slot = 0;
    uint16_t prev_mask = 0;
    std::mutex mu;
    bool have_ray = false;
    float ray_origin[3] = {};
    float ray_dir[3] = {0, 0, 1};
    std::vector<proto::Intent> intents_out;
    std::vector<proto::RawInput> out;
    // Protected by mu together with out. Never reuse a cast handle across a load.
    uint32_t session = 0, snapshot = 0, cast_serial = 0;
    proto::AbilityStream stream;
    // The game may process this motion event after the action ends. Keep
    // its provenance until that motion consumes it, including across a close
    // so stale work can be refused rather than attributed to a new cast.
    struct PendingEdit {
        proto::AbilityStream stream;
        uint64_t motion = 0, binding = 0, actor = 0;
        uint32_t index = 0, selection = 0, cast = 0;
    } armed_edit, pending;
    uint64_t last_epoch = 0;
    struct Selection {
        uint64_t body = 0;
        uint32_t seq = 0;
        uint16_t ability = 0;
        bool confirmed = false;
        uint64_t sent_ns = 0;  // when it was queued
        uint8_t tries = 0;     // sends of this unconfirmed selection after the first
    } selection;
    uint32_t cast_selection = 0, registered_cast = 0;
    size_t pending_selections = 0;
    bool stage_up = false, world_loaded = false;
    uint8_t cast_ability = 0;
    // A hit of the own body that belongs to no swing (rolling into a block). The game decides when, what and how hard; this is only its request
    // number. Kept apart from the swing's own fields, so a contact never changes a running cast. Set at each impact, used within it.
    struct Contact {
        uint64_t body = 0;
        uint32_t cast = 0, selection = 0;
    } contact;
    Contact spray;   // the same for water without a Water Gun cast
    uint32_t contacts = 0;
    bool paused = false, closed = false;
    // A close the next valid stream reopens (a travel mismatch). The end of the session (leave_stream, stop) is never recoverable.
    bool recoverable = false;
    uint64_t closed_ns = 0, closed_logged_ns = 0;
    const char* closed_why = "";
    // Diagnostics for the open cast, protected by mu. Counts and times only: nothing reads them to decide anything.
    struct CastStats {
        uint64_t start_ns = 0, last_event_ns = 0;
        uint32_t volumes = 0, impacts = 0, requests = 0, impact_refused = 0, send_refused = 0;
    } stats;
    uint64_t refused_logged_ns = 0;
    uint32_t refused_since_log = 0;

    bool bound() const {
        return stream.epoch && stream.session == session && stream.snapshot_id == snapshot && !paused;
    }
    bool ready() const { return bound() && !closed; }
    bool terrain_ready() const { return ready() && terrain_enabled; }

    void close_locked(const char* why, bool can_recover) {
        closed = true;
        recoverable = can_recover;
        closed_why = why;
        closed_ns = closed_logged_ns = qpc::now_ns();
    }

    void invalidate_stream() {
        stream = {};
        discard_stream_work();
    }

    void discard_stream_work() {
        discard_abilities();
        std::erase_if(out, [](const proto::RawInput& command) {
            return proto::uses_ability_stream(command.button);
        });
        pending_selections = 0;
        selection = {};
        seeded_epoch = 0;
    }

    void discard_abilities() {
        armed_edit = {};
        cast_ability = 0;
    }
};

State& st() {
    static State s;
    return s;
}

uint16_t read_pad_mask(uint64_t base) {
    const uint64_t mgr = guest::deref(base + L::kInputMgr);
    if (!mgr || !guest::ok(mgr + L::kPadBytesOff, 16)) return 0;
    uint16_t mask = 0;
    for (int i = 0; i < 16; ++i) {
        if (guest::rd<uint8_t>(mgr + L::kPadBytesOff + static_cast<uint64_t>(i)) != 0)
            mask |= static_cast<uint16_t>(1u << i);
    }
    return mask;
}

void update_ray(uint64_t base) {
    const uint64_t vmgr = guest::deref(base + L::kRenderViewMgr);
    if (!vmgr || !guest::ok(vmgr + L::kRenderViewBase, 8)) return;
    const uint64_t view = guest::rd<uint64_t>(vmgr + L::kRenderViewBase);
    if (!view || !guest::ok(view + L::kViewLookAt, 16)) return;
    float eye[3], look[3];
    for (int i = 0; i < 3; ++i) {
        eye[i] = guest::rd<float>(view + L::kViewEye + static_cast<uint64_t>(i) * 4);
        look[i] = guest::rd<float>(view + L::kViewLookAt + static_cast<uint64_t>(i) * 4);
    }
    float dx = look[0] - eye[0], dy = look[1] - eye[1], dz = look[2] - eye[2];
    const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (len < 1e-4f) return;
    dx /= len; dy /= len; dz /= len;
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    std::memcpy(s.ray_origin, eye, sizeof eye);
    s.ray_dir[0] = dx; s.ray_dir[1] = dy; s.ray_dir[2] = dz;
    s.have_ray = true;
}

// Caller holds mu across selection and cast capture, including any stream change.
bool queue_raw_locked(State& s, proto::RawButton button, uint16_t arg, uint64_t expected_body = 0) {
    proto::RawInput ri;
    ri.seq = ++s.seq;
    ri.button = button;
    ri.bar_slot = s.bar_slot;
    ri.arg = arg;
    if (proto::is_selection(button)) {
        s.selection = {};
        const auto body = s.base ? players::in_slot(s.base, 0) : 0;
        if (!s.bound() || !body || (expected_body && expected_body != body) || !ri.seq ||
            s.pending_selections >= kMaxSelections) {
            trace::activity(trace::client, "selection seq=%u refused: %s", ri.seq,
                            s.pending_selections >= kMaxSelections ? "selection queue full" : "no active stream or body");
            return false;
        }
        ri.epoch = s.stream.epoch;
        s.selection = {body, ri.seq, arg, false, qpc::now_ns(), 0};
        ++s.pending_selections;
    }
    trace::command(trace::client, "input", ri);
    s.out.push_back(ri);
    return true;
}

// The host confirms the selection in FIFO order. A first press need not wait for the echo.
bool select_for_cast(State& s, uint64_t actor, uint16_t ability) {
    if (!s.bound() || !s.base || !actor || players::in_slot(s.base, 0) != actor ||
        !client::own_player::placed() || !ability || ability > 60 ||
        !guest::ok(actor + L::kPlayerAbility, 1) || guest::rd<uint8_t>(actor + L::kPlayerAbility) != ability) {
        trace::activity(trace::client, "cast id=%u refused: stream, body or selection mismatch", ability);
        return false;
    }
    if ((s.selection.confirmed || s.pending_selections) && s.selection.body == actor && s.selection.ability == ability) {
        trace::activity(trace::client, "cast id=%u reuses selection seq=%u confirmed=%u pending=%zu", ability, s.selection.seq,
                        s.selection.confirmed, s.pending_selections);
        return true;
    }
    return queue_raw_locked(s, proto::RawButton::AbilityNext, ability, actor);
}

void queue_raw(proto::RawButton button, uint16_t arg = 0) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!queue_raw_locked(s, button, arg))
        trace::activity(trace::client, "input button=%u id=%u refused at capture", unsigned(button), arg);
}

// Only the native tunnel handles held pickup. Refuse the fallback before mode entry.
int request_inhale(::Ctx* c, uint64_t, void*) {
    const auto base = st().base;
    if (!base) return 0;
    if (tunnel::active()) return 0;
    const auto actor = players::in_slot(base, 0);
    if (c->x[1] != L::kInhaleMode) {
        // Every other mode request of the own actor reaches the native owner and its mode enter (main+0x3ee8fc), which stores the
        // mode into the save root. The mode module logs each distinct request so a later stop names it.
        mode::note_request(c);
        return 0;
    }
    if (!actor || actor != c->x[0]) return 0;
    c->x[0] = 0;
    return 1;
}

// Diagnostic counters only.
int observe_ability(::Ctx* c, uint64_t pc, void*) {
    auto& s = st();
    if (!s.base) return 0;
    const auto actor = players::in_slot(s.base, 0);
    if (!actor) return 0;
    if (pc == s.base + L::kHeldAbilityRequest) {
        if (c->x[0] == actor && !(c->x[1] & 1)) ++s.held_requests;
    } else if (c->x[0] == actor + L::kPlayerAbilityComp) {
        ++s.ability_uses;
        // The native undo prompt's Yes answer reaches the form's exit through this same ability-use owner (the answer poller calls it
        // while the form is active), so an entry in the form is the first sign that the answer was taken.
        uint16_t form = 0;
        if (guest::read(actor + L::kPlayerForm, form) && form == L::kMagnetForm) {
            static uint32_t dropped = 0;
            static uint64_t logged_ns = 0;
            const auto now = qpc::now_ns();
            if (logged_ns && now - logged_ns < 250000000ull) {
                ++dropped;
            } else {
                logged_ns = now;
                trace::activity(trace::client, "ability use entered in form %u (selected=%u, native undo answer or repeat use) uses=%u suppressed=%u",
                                form, unsigned(guest::rd<uint8_t>(actor + L::kPlayerAbility)), s.ability_uses.load(), dropped);
                dropped = 0;
            }
        }
    }
    return 0;
}

// Any thread. Another player's body never has a cast here, so its lines have their own count.
void log_water_refused(uint64_t owner, uint32_t cast) {
    static std::atomic<uint32_t> own_count{0}, other_count{0};
    const bool own = owner && owner == players::in_slot(st().base, 0);
    const uint32_t n = ++(own ? own_count : other_count);
    if (n > 40 && n % 25) return;
    NXLOG_I(kTag, "water gun: the world step of %s is not run here: %s (cast %u), number %u", own ? "the own player's cast" : "another body's cast",
            !st().terrain_enabled ? "terrain edits are not enabled" : "no confirmed cast", cast, n);
}

// Refuse delayed commands while their visitor route is unavailable.
int timeline_execution(::Ctx* c, uint64_t pc, void*) {
    trace::timeline_target(trace::client, c->x[1], -1, pc - st().base);
    if (pc == st().base + L::kLeafExecution) {
        const auto cast = leaf_cast(guest::deref(c->x[1] + L::kActionOwner));
        trace::activity(trace::client, "Leafage timeline cast=%u admitted=%d", cast, int(cast != 0));
        if (cast) return 0;
    }
    if (pc == st().base + L::kWaterExecution) {
        const auto owner = guest::deref(c->x[1] + L::kActionOwner);
        const auto cast = st().terrain_enabled ? water_cast(owner) : 0u;
        trace::activity(trace::client, "Water Gun timeline cast=%u admitted=%d", cast, cast != 0);
        if (cast) return 0;
        log_water_refused(owner, cast);
    }
    c->x[0] = 0;
    return 1;
}

// Verify the native movement controller at action start, before the
// animation event runs on a different thread after the action has ended.
static uint64_t pending_motion(uint64_t base, uint32_t index) {
    if (index >= L::kMovementCount) return 0;
    const auto manager = guest::deref(base + L::kMovementManager);
    const auto component = manager ? guest::deref(manager + L::kMovementComponents + 8ull * index) : 0;
    return component ? component + L::kMoveController : 0;
}

static bool motion_matches(uint64_t base, uint64_t motion, uint64_t binding, uint32_t index) {
    return motion && binding && pending_motion(base, index) == motion &&
           guest::deref(guest::deref(motion) + L::kMotionPendingSlot) == base + L::kMotionPendingTick &&
           guest::deref(motion + L::kMotionBinding) == binding && guest::ok(binding + L::kMotionBindingIndex, 2) &&
           guest::rd<uint16_t>(binding + L::kMotionBindingIndex) == index;
}

static void arm_edit(::Ctx* c, uint64_t actor, uint32_t cast) {
    auto& s = st();
    const auto index = anim::movement_index(c, s.base, actor);
    const auto motion = pending_motion(s.base, index);
    const auto binding = motion ? guest::deref(motion + L::kMotionBinding) : 0;
    std::lock_guard<std::mutex> lk(s.mu);
    const bool valid = motion_matches(s.base, motion, binding, index);
    if (valid && cast && cast == s.cast_serial && s.terrain_ready() && s.selection.confirmed &&
        s.cast_ability == L::kRototillerAbility && s.selection.seq == s.cast_selection && s.selection.body == actor)
        s.armed_edit = {s.stream, motion, binding, actor, index, s.cast_selection, cast};
    trace::activity(trace::client, "Rototiller action cast=%u index=%u motion=%d tick=%d binding=%d armed=%d",
                    cast, unsigned(index), motion != 0,
                    motion && guest::deref(guest::deref(motion) + L::kMotionPendingSlot) == s.base + L::kMotionPendingTick,
                    valid, s.armed_edit.cast != 0);
}

int on_start(::Ctx* c, uint64_t, void*) {
    moves::learn(c, st().base);
    const int started = uint16_t(c->x[28]);
    const int id = int(moves::ordinary_action(uint32_t(started)));   // the cast of a stronger ability is the ordinary one's
    const bool ability = id >= int(L::kFirstAbility) && id <= int(L::kLastAbility);
    const bool terrain = st().terrain_enabled;
    if (!ability && !terrain) return 0;
    const auto base = st().base;
    const auto actor = guest::deref(c->x[19] + L::kActionOwner);
    if (!base || !actor || actor != players::in_slot(base, 0)) return 0;
    if (terrain) {
        std::lock_guard<std::mutex> lk(st().mu);
        st().armed_edit = {};
    }
    if (!ability) return 0;
    if (started != id) trace::activity(trace::client, "stronger ability: action %d, handled as %d", started, id);
    activity::started(actor, id);
    if (st().terrain_enabled && id == L::kWaterGunAction && wall::break_roles_ready()) {
        const auto cast = begin_ability_cast(L::kWaterGunAbility);
        trace::activity(trace::client, "Water Gun action cast=%u", cast);
    }
    if (terrain && id == L::kLeafageAction && wall::break_roles_ready()) {
        const auto cast = begin_ability_cast(L::kLeafageAbility);
        trace::activity(trace::client, "Leafage action cast=%u", cast);
    }
    if (terrain && id == L::kRototillerAction && wall::break_roles_ready()) {
        const auto cast = begin_ability_cast(L::kRototillerAbility);
        arm_edit(c, actor, cast);
    }
    const bool cut = st().terrain_enabled && id == L::kCutAction;
    if ((id == L::kBrickBreakAction || cut) && wall::break_roles_ready()) {
        const auto cast = begin_ability_cast(cut ? L::kCutAbility : L::kBrickBreakAbility);
        trace::activity(trace::client, "terrain cast start=%u action=%d", cast, id);
    }
    return 0;
}


int register_volume(::Ctx* c, uint64_t, void*) {
    const auto base = st().base;
    const auto actor = base ? players::in_slot(base, 0) : 0;
    if (!actor || !guest::ok(actor + L::kPlayerActorId, 2)) return 0;
    const auto action = moves::ordinary_action(anim::action(actor));
    if (action != L::kBrickBreakAction && action != L::kCutAction) return 0;
    const auto owner = guest::deref(c->x[31]);
    if (!guest::ok(owner, 2) || guest::rd<uint16_t>(owner) != guest::rd<uint16_t>(actor + L::kPlayerActorId)) return 0;
    const auto ac = guest::deref(actor + L::kAction);
    const float elapsed = ac && guest::ok(ac + L::kActionElapsed, sizeof(float))
        ? guest::rd<float>(ac + L::kActionElapsed) : -1.f;
    trace::activity(trace::client, "blocked visitor volume action=%u elapsed=%.3f held_calls=%u uses=%u",
                    action, elapsed, st().held_requests.load(), st().ability_uses.load());
    c->x[0] = L::kNoVolume;
    return 1;
}

}  // namespace

// Diagnostics only: why a native Brick Break volume or impact did not become a cast event. Caller holds mu. At most one line a second,
// carrying the count since the last line, so a hold that keeps overlapping cannot flood the log.
static void note_refused_locked(State& s, bool impact, const char* why) {
    if (impact) ++s.stats.impact_refused;
    ++s.refused_since_log;
    const auto now = qpc::now_ns();
    if (s.refused_logged_ns && now - s.refused_logged_ns < 1000000000ull) return;
    s.refused_logged_ns = now;
    trace::activity(trace::client,
                    "ChangeBlock %s not taken: %s cast=%u ability=%u registered=%u selection=%u cast_selection=%u since_last_line=%u",
                    impact ? "impact" : "volume", why, s.cast_serial, s.cast_ability, s.registered_cast, s.selection.seq,
                    s.cast_selection, s.refused_since_log);
    s.refused_since_log = 0;
}

// Why the own body cannot send a hit now, or null. Caller holds mu. No action, form or ability is asked: the game already decided the hit.
static const char* contact_refusal_locked(State& s, uint64_t body) {
    return !wall::break_roles_ready()                          ? "roles not verified"
           : !s.ready() || !s.base                             ? "stream not ready"
           : !body || players::in_slot(s.base, 0) != body      ? "actor changed"
           : s.selection.body != body || !s.selection.seq      ? "no selection of the own body"
                                                               : nullptr;
}

// Called only by the client source transform. The normal entry cut remains closed on an old lift.
extern "C" bool pkp_visitor_volume(const ::Ctx* c) {
    State& s = st();
    if (!wall::break_roles_ready() || !s.base) return false;
    const auto actor = players::in_slot(s.base, 0);
    const auto owner = guest::deref(c->x[31]);
    if (!actor) return false;
    const auto action = moves::ordinary_action(anim::action(actor));
    const bool cut = s.terrain_enabled && action == L::kCutAction;
    if ((!cut && action != L::kBrickBreakAction) || !guest::ok(owner, 2) ||
        !guest::ok(actor + L::kPlayerActorId, 2) || guest::rd<uint16_t>(owner) != guest::rd<uint16_t>(actor + L::kPlayerActorId))
        return false;
    std::lock_guard<std::mutex> lk(s.mu);
    if (const char* why = !s.ready()                                  ? "stream not ready"
                          : s.cast_ability != (cut ? L::kCutAbility : L::kBrickBreakAbility) ? "wrong terrain cast"
                          : s.selection.body != actor                 ? "selection body is not the own actor"
                          : s.selection.seq != s.cast_selection       ? "selection changed since cast start"
                                                                      : nullptr) {
        note_refused_locked(s, false, why);
        return false;
    }
    s.registered_cast = s.cast_serial;
    ++s.stats.volumes;
    s.stats.last_event_ns = qpc::now_ns();
    trace::activity(trace::client, "ChangeBlock volume cast=%u", s.registered_cast);
    return true;
}

// Only the mapped ordinary break producer owns this stack message. Other users
// of the shared network sender, including manual placement, keep their route.
extern "C" void pkp_send_break(const ::Ctx* c) {
    // An admitted liquid writer sends its own request, never through the wheel cast route.
    if (liquid::capture(c) || wall::capture_edit(c)) return;
    State& s = st();
    const auto fp = c->x[29], message = c->x[0];
    if (!s.base || c->x[30] != s.base + L::kChangeBlockSendDone) return;
    // One line when the game sends a block edit, one for what becomes of it: the first 16 of each, then every 100th.
    static std::atomic<uint64_t> built{0}, taken{0}, left{0};
    const auto shown = [](std::atomic<uint64_t>& count, uint64_t* n) {
        *n = count.fetch_add(1, std::memory_order_relaxed) + 1;
        return *n <= 16 || *n % 100 == 0;
    };
    const bool readable = message == fp - L::kChangeBlockMessage && guest::ok(message, L::kChangeBlockAux + 1);
    const uint32_t cell = readable ? guest::rd<uint32_t>(message + L::kChangeBlockCell) : 0;
    const uint16_t desired = readable ? guest::rd<uint16_t>(message + L::kChangeBlockDesired) : uint16_t{0};
    uint64_t n = 0;
    if (shown(built, &n))
        NXLOG_I(kTag, "block edit: the game sends one (time %llu): cell=%08x old=%u desired=%u message %s", static_cast<unsigned long long>(n), cell,
                readable ? unsigned(guest::rd<uint16_t>(message + L::kChangeBlockOld)) : 0u, unsigned(desired), readable ? "in place" : "NOT WHERE EXPECTED");
    const char* why = readable ? nullptr : "message not where expected";
    if (!why) {
        const uint32_t cast = wall::visitor_break_cast(c);
        if (route_terrain(c, message, cast, L::kBrickBreakAbility)) {
            wall::note_break_sent(c);
            if (shown(taken, &n))
                NXLOG_I(kTag, "block edit: taken for the server (time %llu): cell=%08x cast=%u", static_cast<unsigned long long>(n), cell, cast);
            return;
        }
        why = cast ? "the route refused it" : "no break of this player is running";
    }
    if (shown(left, &n))
        NXLOG_I(kTag, "block edit: not taken as a break (time %llu): cell=%08x: %s", static_cast<unsigned long long>(n), cell, why);
}

bool route_terrain(const ::Ctx* c, uint64_t message, uint32_t cast, uint8_t move, bool activation, bool replace, bool remove) {
    State& s = st();
    const bool brick = move == L::kBrickBreakAbility;
    const bool add = move == L::kLeafageAbility;
    uint32_t cell = 0;
    if (add) {
        if (!net_codec::add_parts_cell(message, &cell)) return false;
    } else {
        cell = guest::rd<uint32_t>(message + (activation ? L::kActivateCell : replace ? L::kReplacePartsCell : remove ? L::kRemovePartsCell : L::kChangeBlockCell));
    }
    uint32_t selection = 0;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        const auto actor = s.selection.body;
        const State::Contact own = brick ? s.contact : move == L::kWaterGunAbility ? s.spray : State::Contact{};
        const bool contact = cast && cast == own.cast;
        if (contact && tunnel::active() && L::kSendToHost && !contact_refusal_locked(s, own.body)) {
            selection = own.selection;
        } else if (!contact && tunnel::active() && L::kSendToHost && cast && cast == s.cast_serial && s.ready() &&
            (brick || s.terrain_ready()) &&
            s.cast_ability == move && s.selection.seq == s.cast_selection && actor &&
            players::in_slot(s.base, 0) == actor && (brick ? moves::ordinary_action(anim::action(actor)) == L::kBrickBreakAction
                                                        : s.selection.confirmed && s.selection.ability == move)) {
            ++s.stats.requests;
            s.stats.last_event_ns = qpc::now_ns();
            selection = s.cast_selection;
        } else {
            ++s.stats.send_refused;
            trace::activity(trace::client, "terrain refused: no active tunnel or invalid cast=%u", cast);
            return false;
        }
    }
    auto* mut_c = const_cast<::Ctx*>(c);
    tunnel::OutboundCastScope cast_scope(selection, cast, move);
    guest::call(mut_c, s.base + L::kSendToHost, message, 0, 0, 0, 0, guest::scratch(mut_c, 0x400));
    const proto::CellRow row{cell, 0, {}};
    trace::activity(trace::client, "%s routed via NativeTunnel sel=%u cast=%u cell=%08x (%d,%d,%d)",
                    add ? "AddParts" : activation ? "SyncPartsActivate" : replace ? "ReplaceParts" : remove ? "RemoveParts" : "ChangeBlock", selection, cast, cell, row.x(), row.y(), row.z());
    return true;
}

void install(HookSet& hooks, uint64_t base) {
    if (L::kPickupModeRequest) hooks.add_entry(base + L::kPickupModeRequest, &request_inhale);
    bool water_guard = false;
    for (const auto& cmd : L::kTimelineAbilities) {
        if (!cmd.execution) continue;
        const auto hook = hooks.add_entry(base + cmd.execution, &timeline_execution);
        if (cmd.execution == L::kWaterExecution) water_guard = hook != 0;
    }
    if (L::kHeldAbilityRequest) {
        hooks.add_entry(base + L::kHeldAbilityRequest, &observe_ability);
        hooks.add_entry(base + L::kAbilityUse, &observe_ability);
    }
    const auto action_hook = hooks.add_mid(base + L::kActionStart, &on_start);
    const auto volume_hook = hooks.add_entry(base + L::kVolumeRegister, &register_volume);
    st().terrain_enabled = water_guard && action_hook && volume_hook;
    if (!st().terrain_enabled)
        NXLOG_W(kTag, "native visitor terrain off: guards water=%d action=%d volume=%d", int(water_guard), int(action_hook != 0), int(volume_hook != 0));
}

void start(uint64_t base) {
    State& s = st();
    s.base = base;
    activity::reset();
    s.seq = 0;
    s.held_requests = 0;
    s.ability_uses = 0;
    s.bar_slot = 0;
    s.prev_mask = 0;
    std::lock_guard<std::mutex> lk(s.mu);
    s.have_ray = false;
    s.out.clear();
    s.invalidate_stream();
    s.last_epoch = 0;
    s.stage_up = s.world_loaded = false;
    s.session = s.snapshot = 0;
    s.closed = s.paused = s.recoverable = false;
}

void stop() {
    State& s = st();
    s.base = 0;
    std::lock_guard<std::mutex> lk(s.mu);
    s.have_ray = false;
    s.closed = true;
    s.recoverable = false;
    s.invalidate_stream();
    s.out.clear();
}

void game_frame(::Ctx* c, bool stage_up) {
    State& s = st();
    if (!s.base || !stage_up) {
        activity::reset();
        // A pad gate can lower stage_ready before the world actually goes away.
        const bool teardown = s.world_loaded && (!s.base || !players::world_up(s.base));
        if (s.stage_up || teardown) {
            std::lock_guard<std::mutex> lk(s.mu);
            if (teardown && !s.paused) s.invalidate_stream();
            else s.discard_stream_work();  // Begin already retired the departing stream
            s.stage_up = false;
            if (teardown) s.world_loaded = false;
        }
        s.prev_mask = 0;
        return;
    }
    s.stage_up = s.world_loaded = true;
    update_ray(s.base);
    // Sync bar_slot from R + kSelectedSlot when the game's cursor changes (covers both bag 0..119 and handy bar 120..129).
    static uint16_t last_r_slot = 0xffff;
    if (const uint64_t root = guest::deref(s.base + L::kSaveRoot); root && guest::ok(root + L::kSelectedSlot, 2)) {
        const uint16_t cur = guest::rd<uint16_t>(root + L::kSelectedSlot);
        if (cur != last_r_slot) {
            last_r_slot = cur;
            s.bar_slot = cur < proto::kBagSlots ? static_cast<uint8_t>(cur) : static_cast<uint8_t>(0xff);
        }
    }
    const uint16_t mask = read_pad_mask(s.base);
    if ((mask ^ s.prev_mask) & (1u << 13))
        trace::activity(trace::client, "ZR down=%u held_calls=%u uses=%u", (mask >> 13) & 1u,
                        s.held_requests.load(), s.ability_uses.load());
    // Issue 20: every pad edge beside the own actor's pickup mode pair, so a hold of Y reads against the 40 and 2 requests logged by
    // request_inhale (the neutral request alone does not identify the release).
    if (mask != s.prev_mask) {
        const auto own = players::in_slot(s.base, 0);
        const bool modes = own && guest::ok(own + L::kPlayerPickupStateOff, 1) && guest::ok(own + L::kPendingPickupMode, 1);
        const auto hand = players::hand(own);   // liquid hand state beside the mode pair (read only)
        trace::activity(trace::client, "pad edge mask=0x%04x prev=0x%04x own mode=%u pending=%u hand=%d state=%u item=%u timer=%u", mask,
                        s.prev_mask, modes ? guest::rd<uint8_t>(own + L::kPlayerPickupStateOff) : 0u,
                        modes ? guest::rd<uint8_t>(own + L::kPendingPickupMode) : 0u, int(hand.ok), hand.state, unsigned(hand.item),
                        unsigned(hand.timer));
    }
    const uint16_t rising = static_cast<uint16_t>(mask & ~s.prev_mask);
    s.prev_mask = mask;
    activity::frame(s.base, rising, s.bar_slot);
    if (s.terrain_enabled && client::own_player::placed()) {
        std::lock_guard<std::mutex> lk(s.mu);
        if (s.terrain_ready() && s.seeded_epoch != s.stream.epoch && !s.selection.seq && !s.pending_selections) {
            const auto own = players::in_slot(s.base, 0);
            uint8_t move = 0;
            if (own && guest::read(own + L::kPlayerAbility, move) && move && move <= 60) {
                s.seeded_epoch = s.stream.epoch;
                const bool queued = select_for_cast(s, own, move);
                trace::activity(trace::client, "initial terrain selection move=%u queued=%d", unsigned(move), int(queued));
            }
        }
    }
    if (!rising) return;
    trace::event(trace::client, "pad rising=0x%04x bar=%u", rising, s.bar_slot);

    // While a native 0xa9 / 0x27 talk window or native game screen (e.g. 0x8d Bag) is up,
    // let the game's UI InputMgr handle A/B/Y/D-pad natively without sending gameplay RawInput.
    if (screens::menu_up(s.base)) return;

    // A (interact/PC/chest/workbench/door/bed/talk/pickup), B (jump/cancel), X (Bag), Y (use/place),
    // ZR/ZL (abilities), D-Pad L/R (ability wheel), L/R (hotbar), and + (Main Menu) all run through
    // Pokopia's native player controller; world/R-mutating leaves are intercepted in pkp_terminal_wall.cpp
    // and routed authoritatively to recompia-server.
}

bool confirm_ability(uint64_t body, const proto::Cue& cue) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    auto& selected = s.selection;
    if (!s.bound() || !body || body != selected.body || cue.epoch != s.stream.epoch ||
        selected.confirmed || cue.selection_seq != selected.seq || !cue.id ||
        (selected.ability && cue.id != selected.ability)) return false;
    selected.ability = cue.id;
    selected.confirmed = true;
    return true;
}

void notify_ability(uint8_t ability) {
    if (!ability) {
        // The host reads a zero argument as its native cycle, so a setter call with 0 must never go up as a selection.
        trace::activity(trace::client, "native ability select id=0 not sent: the host would cycle the wheel");
        return;
    }
    queue_raw(proto::RawButton::AbilityNext, ability);
}

bool camera_ray(float origin[3], float dir[3]) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!s.have_ray) return false;
    std::memcpy(origin, s.ray_origin, sizeof s.ray_origin);
    std::memcpy(dir, s.ray_dir, sizeof s.ray_dir);
    return true;
}

uint32_t queue_intent(const proto::Intent& in) {
    State& s = st();
    proto::Intent copy = in;
    {   // the number and the place in the queue together: some of the game's steps that ask for something run on other threads
        std::lock_guard<std::mutex> lk(s.mu);
        copy.seq = ++s.seq;
        s.intents_out.push_back(copy);
    }
    activity::intent(s.base, copy.seq);
    trace::command(trace::client, "input", copy);
    return copy.seq;
}

// Reliable delivery can precede the boot mount or travel Done. Only the served snapshot unlocks capture.
void on_ability_stream(const proto::AbilityStream& stream) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    const bool reopen = s.closed && s.recoverable;
    if (stream.epoch <= s.last_epoch || (s.session && stream.session != s.session) ||
        (!reopen && !s.paused && s.snapshot && stream.snapshot_id != s.snapshot)) {
        trace::activity(trace::client, "ability stream epoch=%llu snapshot=%u ignored (last epoch %llu, snapshot %u, paused %d)",
                        static_cast<unsigned long long>(stream.epoch), stream.snapshot_id, static_cast<unsigned long long>(s.last_epoch),
                        s.snapshot, s.paused ? 1 : 0);
        return;
    }
    trace::activity(trace::client, "ability stream epoch=%llu snapshot=%u accepted (paused %d): %zu pending selections "
                    "discarded, selection seq=%u confirmed=%d dropped", static_cast<unsigned long long>(stream.epoch), stream.snapshot_id,
                    s.paused ? 1 : 0, s.pending_selections, s.selection.seq, s.selection.confirmed ? 1 : 0);
    s.invalidate_stream();
    s.last_epoch = stream.epoch;
    s.stream = stream;
    if (reopen) {
        // The server bound this stream for the seat's current area: adopt its snapshot and counters, as a resume at arrival does.
        trace::activity(trace::client, "ability stream reopened by the server's epoch=%llu snapshot=%u after %.1f s closed (%s; snapshot was %u, paused %d)",
                        static_cast<unsigned long long>(stream.epoch), stream.snapshot_id,
                        static_cast<double>(qpc::now_ns() - s.closed_ns) / 1e9, s.closed_why, s.snapshot, s.paused ? 1 : 0);
        s.snapshot = stream.snapshot_id;
        s.paused = false;
        s.closed = s.recoverable = false;
    }
}

void bind_abilities(uint32_t session, uint32_t snapshot) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!session || !snapshot || s.session) {
        s.close_locked("boot bind mismatch", true);
        s.discard_abilities();
        return;
    }
    s.session = session;
    s.snapshot = snapshot;
}

void pause_abilities() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    trace::activity(trace::client, "ability stream paused for area travel: %zu pending selections, selection seq=%u "
                    "confirmed=%d dropped; no selection or cast is taken until the new area's stream arrives", s.pending_selections,
                    s.selection.seq, s.selection.confirmed ? 1 : 0);
    s.paused = true;
    s.invalidate_stream();
}

void resume_abilities(uint32_t snapshot) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    trace::activity(trace::client, "ability stream resume snapshot=%u (current %u, paused %d, stream epoch %llu)", snapshot, s.snapshot,
                    s.paused ? 1 : 0, static_cast<unsigned long long>(s.stream.epoch));
    if (snapshot) {
        if (!s.paused || snapshot <= s.snapshot) {
            trace::activity(trace::client, "ability stream closed: resume refused");
            s.close_locked("resume refused", true);
            s.discard_abilities();
            return;
        }
        s.snapshot = snapshot;
    }
    s.paused = false;
}

void close_abilities() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    trace::activity(trace::client, "ability stream closed until the server sends the next AbilityStream (travel or stream mismatch, snapshot %u, paused %d)", s.snapshot,
                    s.paused ? 1 : 0);
    s.close_locked("travel or stream mismatch", true);
    s.discard_abilities();
}

void leave_stream() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.closed = true;
    s.recoverable = false;
    s.invalidate_stream();
}

// Why a native impact is not this cast's break, or null. Caller holds mu. The one decision, shared with the diagnostics.
static const char* break_refusal_locked(State& s, uint16_t owner, bool cut = false) {
    const auto actor = s.selection.body;
    return !wall::break_roles_ready()                        ? "roles not verified"
           : !s.ready() || !s.base                           ? "stream not ready"
           : !actor                                          ? "no selected body"
           : cut && (!s.selection.confirmed || s.selection.ability != L::kCutAbility) ? "unconfirmed Cut"
           : s.cast_ability != (cut ? L::kCutAbility : L::kBrickBreakAbility) ? "wrong terrain cast"
           : s.registered_cast != s.cast_serial              ? "no volume registered for this cast"
           : s.selection.seq != s.cast_selection             ? "selection changed since cast start"
           : players::in_slot(s.base, 0) != actor            ? "actor changed"
           : !guest::ok(actor + L::kPlayerActorId, 2) ||
                   guest::rd<uint16_t>(actor + L::kPlayerActorId) != owner ? "impact owner is not the own actor"
           : moves::ordinary_action(anim::action(actor)) != (cut ? L::kCutAction : L::kBrickBreakAction) ? "wrong terrain action"
                                                             : nullptr;
}

uint32_t registered_break(uint16_t owner) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (s.contact.cast) return contact_refusal_locked(s, s.contact.body) ? 0 : s.contact.cast;
    return break_refusal_locked(s, owner) ? 0 : s.registered_cast;
}

uint32_t registered_cut(uint16_t owner) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    return !s.terrain_ready() || break_refusal_locked(s, owner, true) ? 0 : s.registered_cast;
}


static uint32_t material_cast_locked(State& s, uint64_t actor, uint8_t move) {
    if (!s.terrain_ready() || !wall::break_roles_ready() || !s.base || !actor ||
        s.cast_ability != move || !s.selection.confirmed || s.selection.body != actor ||
        s.selection.ability != s.cast_ability || s.selection.seq != s.cast_selection ||
        players::in_slot(s.base, 0) != actor || !guest::ok(actor + L::kPlayerAbility, 1) ||
        guest::rd<uint8_t>(actor + L::kPlayerAbility) != move) return 0;
    return s.cast_serial;
}

bool live_terrain_ready() {
    State& s = st();
    std::lock_guard lock(s.mu);
    return s.terrain_ready();
}

uint32_t leaf_cast(uint64_t actor) {
    auto& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    return material_cast_locked(s, actor, L::kLeafageAbility);
}

uint32_t water_cast(uint64_t actor) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (s.spray.cast) return s.spray.body == actor && !contact_refusal_locked(s, actor) ? s.spray.cast : 0;
    return material_cast_locked(s, actor, L::kWaterGunAbility);
}

uint32_t begin_spray(uint64_t actor) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    const char* why = s.terrain_enabled ? contact_refusal_locked(s, actor) : "terrain edits are not enabled";
    if (!why) {
        s.contacts = (s.contacts + 1) & 0x7fffffffu;
        s.spray = {actor, 0x80000000u | s.contacts, s.selection.seq};
    }
    static uint32_t count = 0;
    if (const uint32_t n = ++count; n <= 40 || n % 25 == 0)
        NXLOG_I(kTag, "water gun: the own body sprays without a cast, number %u, action %u, cast %u%s%s", n, unsigned(anim::action(actor)),
                why ? 0u : s.spray.cast, why ? ", refused: " : "", why ? why : "");
    return why ? 0 : s.spray.cast;
}

void end_spray() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.spray = {};
}

uint32_t rototiller_cast(uint64_t actor) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    return material_cast_locked(s, actor, L::kRototillerAbility);
}

extern "C" bool pkp_pending_edit(uint64_t motion, uint64_t actor, uint32_t index, bool already_pending) {
    auto& s = st();
    if (!s.terrain_enabled || !actor || players::in_slot(s.base, 0) != actor) return true;
    std::lock_guard<std::mutex> lk(s.mu);
    const auto action = anim::action(actor);
    if (action != L::kRototillerAction && s.cast_ability != L::kRototillerAbility) return true;
    const auto cast = material_cast_locked(s, actor, L::kRototillerAbility);
    const auto& a = s.armed_edit;
    const char* why = !cast ? "unconfirmed" : already_pending ? "pending-bit" :
        s.pending.cast == cast ? "repeat" : !a.cast ? "not-armed" :
        a.cast != cast || a.selection != s.selection.seq || a.actor != actor ? "cast" :
        a.stream.epoch != s.stream.epoch || a.stream.session != s.session || a.stream.snapshot_id != s.snapshot ? "stream" :
        a.motion != motion ? "motion" : a.index != index ? "index" :
        !motion_matches(s.base, motion, a.binding, index) ? "binding" :
        s.pending.motion && s.pending.stream.epoch == s.stream.epoch ? "busy" : nullptr;
    if (why) {
        trace::activity(trace::client, "Rototiller pending refused cast=%u action=%u index=%u reason=%s",
                        cast, unsigned(action), index, why);
        return false;
    }
    s.pending = a;
    s.armed_edit = {};
    trace::activity(trace::client, "Rototiller pending cast=%u selection=%u", cast, s.cast_selection);
    return true;
}

// Leave unrelated native pending actions alone. A matching event is spent
// before the worker runs, even if validation or the material query fails.
extern "C" bool pkp_take_edit(const ::Ctx* c, uint32_t* cast, uint64_t* actor) {
    auto& s = st();
    if (!s.terrain_enabled) return true;
    std::lock_guard<std::mutex> lk(s.mu);
    const auto p = s.pending;
    if (!p.motion || p.motion != c->x[0]) return true;
    s.pending.motion = 0;
    if (c->x[30] != s.base + L::kPendingWorkerReturn || p.stream.epoch != s.stream.epoch ||
        p.stream.session != s.session || p.stream.snapshot_id != s.snapshot || p.selection != s.selection.seq ||
        p.cast != material_cast_locked(s, p.actor, L::kRototillerAbility) ||
        !motion_matches(s.base, p.motion, p.binding, p.index)) {
        trace::activity(trace::client, "Rototiller stale pending cast=%u", p.cast);
        return false;
    }
    *actor = p.actor;
    *cast = p.cast;
    trace::activity(trace::client, "Rototiller worker cast=%u action=%u", p.cast, unsigned(anim::action(p.actor)));
    return true;
}

// The game reached its break for a hit that is neither the Rock Smash nor the Cut swing. Each one is a request of its own, so the server applies
// it once and the next one again. The high bit keeps these numbers apart from the swings'. Caller holds mu.
static uint32_t begin_contact_locked(State& s, uint64_t record, uint16_t owner, uint8_t kind) {
    const auto own = s.base ? players::in_slot(s.base, 0) : 0;
    const char* why = !own || !guest::ok(own + L::kPlayerActorId, 2) || guest::rd<uint16_t>(own + L::kPlayerActorId) != owner
                          ? "contact owner is not the own actor"
                          : contact_refusal_locked(s, own);
    if (why) {
        note_refused_locked(s, true, why);
        return 0;
    }
    s.contacts = (s.contacts + 1) & 0x7fffffffu;
    s.contact = {own, 0x80000000u | s.contacts, s.selection.seq};
    const auto cell = record + L::kDamageCell;
    trace::activity(trace::client,
                    "break contact cast=%u selection=%u kind=%u level=%u power=%u flags=%x tool=%u sub=%u action=%u form=%u ability=%u cell=(%d,%d,%d)",
                    s.contact.cast, s.contact.selection, unsigned(kind), unsigned(guest::rd<uint8_t>(record + 41)),
                    unsigned(guest::rd<uint16_t>(record + 28)), guest::rd<uint32_t>(record + L::kDamageFlags),
                    unsigned(guest::rd<uint8_t>(record + 26)), unsigned(guest::rd<uint8_t>(record + 30)), unsigned(anim::action(own)),
                    guest::ok(own + L::kPlayerForm, 2) ? unsigned(guest::rd<uint16_t>(own + L::kPlayerForm)) : 0,
                    guest::ok(own + L::kPlayerAbility, 1) ? unsigned(guest::rd<uint8_t>(own + L::kPlayerAbility)) : 0,
                    guest::rd<int32_t>(cell), guest::rd<int32_t>(cell + 4), guest::rd<int32_t>(cell + 8));
    return s.contact.cast;
}

uint32_t begin_break_impact(uint64_t record) {
    if (!guest::ok(record, 0x2c)) return 0;
    const auto owner = guest::rd<uint16_t>(record);
    const auto kind = guest::rd<uint8_t>(record + 0x28);
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.contact = {};
    // The volume can outlive its action. Never attribute a delayed Cut to a later Brick Break. Every other hit is no part of a swing's cast:
    // each asks for its block by itself, a stronger Rock Smash's too. A stronger Cut's may not, because objects go the way of the Cut cast.
    const bool cuts = moves::cuts(kind), cut = s.terrain_enabled && cuts;
    if (s.terrain_enabled && kind != 6 && !cut) return begin_contact_locked(s, record, owner, kind);
    if (cuts && (!cut || !s.terrain_ready())) return 0;
    if (const char* why = break_refusal_locked(s, owner, cut)) {
        note_refused_locked(s, true, why);
        // The game has decided this hit. Without its swing's number it asks for its block by itself, like every other hit of the own player.
        return s.terrain_enabled && !cut ? begin_contact_locked(s, record, owner, kind) : 0;
    }
    ++s.stats.impacts;
    s.stats.last_event_ns = qpc::now_ns();
    if (cut) {
        const auto cell = record + L::kDamageCell;
        trace::activity(trace::client,
            "Cut impact cast=%u selection=%u owner=%u cell=(%d,%d,%d) flags=%x tool=%u sub=%u hit=%u level=%u serial=%u",
            s.cast_serial, s.cast_selection, unsigned(owner), guest::rd<int32_t>(cell), guest::rd<int32_t>(cell + 4),
            guest::rd<int32_t>(cell + 8), guest::rd<uint32_t>(record + L::kDamageFlags), unsigned(guest::rd<uint8_t>(record + 26)),
            unsigned(guest::rd<uint8_t>(record + 30)), unsigned(kind), unsigned(guest::rd<uint8_t>(record + 41)),
            guest::rd<uint32_t>(record + 36));
    }
    return s.registered_cast;
}

void note_impact_refused(const char* why) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    note_refused_locked(s, true, why);
}

uint32_t begin_ability_cast(uint8_t ability) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    const auto& cs = s.stats;
    if (s.cast_serial && (cs.volumes || cs.impacts || cs.requests || cs.impact_refused || cs.send_refused))
        trace::activity(trace::client,
                        "ChangeBlock cast=%u summary ability=%u volumes=%u impacts=%u requests=%u impact_refused=%u send_refused=%u "
                        "span_ms=%lld",
                        s.cast_serial, s.cast_ability, cs.volumes, cs.impacts, cs.requests, cs.impact_refused, cs.send_refused,
                        cs.start_ns && cs.last_event_ns > cs.start_ns ? static_cast<long long>((cs.last_event_ns - cs.start_ns) / 1000000) : 0ll);
    s.stats = {};
    s.cast_ability = 0;
    if (!s.ready() || !ability || s.cast_serial == UINT32_MAX ||
        ((ability == L::kCutAbility || ability == L::kWaterGunAbility || ability == L::kRototillerAbility || ability == L::kLeafageAbility) && !s.terrain_ready())) {
        trace::activity(trace::client, "cast id=%u refused: inactive stream, invalid ID or exhausted serial", ability);
        return 0;
    }
    if (!select_for_cast(s, s.base ? players::in_slot(s.base, 0) : 0, ability)) return 0;
    s.cast_selection = s.selection.seq;
    s.cast_ability = ability;
    s.stats.start_ns = qpc::now_ns();
    return ++s.cast_serial;
}

std::vector<proto::RawInput> take_inputs() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    std::vector<proto::RawInput> r;
    s.pending_selections = 0;
    if (s.closed && s.recoverable) {
        const auto now = qpc::now_ns();
        if (now - s.closed_logged_ns >= kClosedWaitNs) {
            s.closed_logged_ns = now;
            trace::activity(trace::client, "ability stream still closed after %.1f s (%s): waiting for the server's next AbilityStream (sent at stream start, "
                            "placement, area arrival or a returning seat) with epoch above %llu for session %08x; casts and selections stay refused until it arrives",
                            static_cast<double>(now - s.closed_ns) / 1e9, s.closed_why, static_cast<unsigned long long>(s.last_epoch), s.session);
        }
    }
    r.swap(s.out);
    return r;
}

std::vector<proto::Intent> take_intents() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    std::vector<proto::Intent> r;
    r.swap(s.intents_out);
    return r;
}

// Leave native cleanup intact while the diagnostic prevents both debit and credit.
extern "C" void pkp_cut_trace(uint64_t record, uint32_t material, uint32_t decision, uint32_t output,
                              uint64_t prior, bool use) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!s.terrain_ready() || s.cast_ability != L::kCutAbility || !guest::ok(record, 44)) return;
    trace::activity(trace::client, "Cut %s cast=%u owner=%u cell=(%d,%d,%d) material=%u flags=%x kind=%u "
                    "decision=%u output=%08x prior=%llu",
                    use ? "use" : "candidate", s.cast_serial, unsigned(guest::rd<uint16_t>(record)),
                    guest::rd<int32_t>(record + 12), guest::rd<int32_t>(record + 16), guest::rd<int32_t>(record + 20),
                    material, guest::rd<uint32_t>(record + 4), unsigned(guest::rd<uint8_t>(record + 40)),
                    decision, output, static_cast<unsigned long long>(prior));
}

extern "C" bool pkp_client_dry_use(uint64_t component, uint32_t cast_move) {
    const uint32_t move = moves::ordinary(cast_move);
    if (move != L::kWaterGunAbility && move != L::kCutAbility && move != L::kRototillerAbility && move != L::kLeafageAbility) return false;
    auto& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!s.base || (s.terrain_ready() && wall::break_roles_ready())) return false;
    const auto own = players::in_slot(s.base, 0);
    if (!own || component != own + L::kPlayerAbilityComp) return false;
    trace::activity(trace::client, "unavailable use move=%u skipped debit and credit", cast_move);
    return true;
}

// The message a terrain move ends in. A cast whose message the policy has closed never starts, so nothing is spent or shown.
static bool move_open(uint32_t move) {
    return msg_policy::open(move == L::kCutAbility       ? L::kMsgHashRemoveParts
                            : move == L::kLeafageAbility ? L::kMsgHashAddParts
                                                         : L::kMsgHashChangeBlock);
}

// Moves without a route, or whose message is closed, do not start.
extern "C" bool pkp_client_cast_unavailable(uint64_t actor, uint32_t cast_move) {
    const auto base = st().base;
    if (!base || !actor || actor != players::in_slot(base, 0)) return false;
    uint8_t wheel = 0;
    if (guest::read(actor + L::kPlayerAbility, wheel) && wheel) moves::note_cast(cast_move, wheel);
    const uint32_t move = moves::ordinary(cast_move);
    if (move != L::kCutAbility && move != L::kWaterGunAbility && move != L::kLeafageAbility && move != L::kRototillerAbility) return false;
    if (st().terrain_enabled && wall::break_roles_ready() &&
        (move == L::kCutAbility || move == L::kWaterGunAbility || move == L::kRototillerAbility ||
         move == L::kLeafageAbility) && move_open(move)) {
        auto& s = st();
        std::lock_guard<std::mutex> lk(s.mu);
        if (s.terrain_ready() && s.selection.confirmed && s.selection.body == actor && s.selection.ability == move) {
            trace::activity(trace::client, "native terrain cast move=%u as %u selection=%u", cast_move, move, s.selection.seq);
            return false;
        }
    }
    trace::activity(trace::client, "visitor cast unavailable before start move=%u as %u", cast_move, move);
    return true;
}

}  // namespace nxrt::games::pkp::world::terminal::input
