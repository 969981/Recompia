// SPDX-License-Identifier: GPL-3.0-or-later
// Passive observations only. Never run a target query or dispatch an action.
#include "world/terminal/pkp_terminal_activity.h"

#include <algorithm>
#include <initializer_list>
#include <string>
#include "core/pkp_port.h"
#include "core/pkp_guest.h"
#include "core/pkp_items.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "ui/pkp_screens.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_anim.h"
#include "world/shared/pkp_world_cells.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_trace.h"
#include "world/terminal/pkp_terminal_item_requests.h"
#include "world/terminal/pkp_terminal_story_notices.h"
#include "world/terminal/pkp_terminal_talk.h"
#include "world/terminal/pkp_terminal_ui_stores.h"

namespace nxrt::games::pkp::world::terminal::activity {
namespace {
namespace L = layout;
struct Observations {
    int action = 0;
    unsigned serial = 0;
    uint32_t container = 0;
    uint64_t offer_window = 0;
    unsigned offers = 0, suppressed = 0;
};
thread_local Observations state;

int ability(uint64_t own) {
    return own && guest::ok(own + L::kPlayerAbility, 1) ? guest::rd<uint8_t>(own + L::kPlayerAbility) : -1;
}

// The aim range includes turn action 884. Never attribute a break solely from selection or action timing.
bool in_range(int id) { return id >= int(L::kFirstAbility) && id <= int(L::kLastAbility); }

const char* action_name(int id) {
    switch (id) {
        case 880: return "Water Gun";
        case L::kBrickBreakAction: return "Brick Break";
        case L::kCutAction: return "Cut";
        case 884: return "turn";
        default: return "unclassified";
    }
}

void record_start(uint64_t actor, int id) {
    if (!in_range(id)) return;
    trace::activity(trace::client, "native start serial=%u action=%d (%s) selected=%d", ++state.serial, id, action_name(id), ability(actor));
}
uint64_t g_base = 0;

// Read-only diagnostics. A line prints when any key value changes; the rest are counted.
struct Edge {
    uint64_t key[16]{};
    bool seen = false;
    unsigned dropped = 0;
};
bool changed(Edge& e, std::initializer_list<uint64_t> v) {
    size_t i = 0;
    bool diff = !e.seen;
    for (auto x : v) diff |= e.key[i++] != x;
    if (!diff) { ++e.dropped; return false; }
    i = 0;
    for (auto x : v) e.key[i++] = x;
    e.seen = true;
    return true;
}
unsigned take(Edge& e) { const auto d = e.dropped; e.dropped = 0; return d; }
template <class T> T peek(uint64_t a, T fallback = T{}) {
    T v = fallback;
    guest::read(a, v);
    return v;
}

// An offer can precede entering a form. Log the caller and record, then
// compare against the queue at the use gate. An offer alone proves no enqueue.
int event_offer(::Ctx* c, uint64_t, void*) {
    const auto record = c->x[2];
    if (!g_base || !record || !guest::ok(record, L::kQueueRecSize)) return 0;
    const auto slot = unsigned(c->x[1]);
    const auto id = peek<uint16_t>(record + L::kQueueRecId);
    // 3.0.0: taking back worn accessories from a creature queues kWornTakeEvent directly instead of kTalkStart.
    // Its end callback gives items and clears the creature's worn record (or tries to send a closed SyncCharacter
    // bit on a visitor), so route it to the server's talk runner and suppress the local enqueue.
    if constexpr (L::kWornTakeEvent != 0 && L::kQueueRecActor != 0) {
        if (slot == 0 && id == L::kWornTakeEvent) {
            const auto actor = peek<uint16_t>(record + L::kQueueRecActor);
            trace::activity(trace::client, "event offer slot=%u id=%u actor=0x%x caller=+%llx -> server talk (worn take)",
                            slot, unsigned(id), unsigned(actor), static_cast<unsigned long long>(c->x[30] - g_base));
            talk::ask_worn_take(g_base, actor);
            c->x[0] = 0;
            return 1;
        }
    }
    // The player's own plate noticed them near its food. The talk's end marks the creature's request as fulfilled, in the server's save.
    if constexpr (L::kPlateFoodStart != 0) {
        const auto item = peek<uint32_t>(record + L::kQueueRecItem);
        if (slot == 0 && item && item < L::kCarriedItems &&
            std::find(std::begin(L::kPlateFoodEvents), std::end(L::kPlateFoodEvents), id) != std::end(L::kPlateFoodEvents)) {
            const auto actor = peek<uint16_t>(record + L::kQueueRecActor);
            trace::activity(trace::client, "event offer slot=%u id=%u actor=0x%x caller=+%llx -> server talk (food 0x%x on a plate)", slot, unsigned(id),
                            unsigned(actor), static_cast<unsigned long long>(c->x[30] - g_base), item);
            talk::ask_plate_food(actor, item);
            c->x[0] = 0;
            return 1;
        }
    }
    // Its end gives an item, which only the server can put into the saved bag, and switches a thing of the world off.
    if constexpr (L::kMachineTalk != 0) {
        if (slot == 0 && id == L::kMachineTalk && story_notices::machine_pressed()) {
            c->x[0] = 0;
            return 1;
        }
    }
    // The Inspect press at a doll asks the save itself whether the tutorial was seen. The save here is the server's copy, and what one player
    // has read is not in it: the tutorial would come again with every press.
    if constexpr (L::kQueueRecTip != 0) {
        if (slot == 0 && id == 0 && peek<uint32_t>(record + L::kQueueRecKind) == L::kTipEventKind) {
            const uint32_t tip = peek<uint32_t>(record + L::kQueueRecTip);
            if (ui_stores::tip_seen(tip)) {
                trace::activity(trace::client, "event offer slot=0: tutorial id=%u was read already: not shown again", tip);
                c->x[0] = 0;
                return 1;
            }
            trace::activity(trace::client, "event offer slot=0: tutorial id=%u not yet seen locally (caller=+%llx)",
                            tip, static_cast<unsigned long long>(c->x[30] - g_base));
        }
    }
    const auto now = qpc::now_ns();
    if (now - state.offer_window >= 1000000000ull) {
        state.offer_window = now;
        state.offers = 0;
    }
    if (++state.offers > 16) {
        ++state.suppressed;
        return 0;
    }
    const auto queue = c->x[0];
    const auto count = queue && slot < 2 ? peek<uint32_t>(queue + slot * L::kQueueSlot + L::kQueuePending, ~0u) : ~0u;
    trace::activity(trace::client, "event offer slot=%u id=%u kind=%u flags=%06x caller=+%llx pending_before=%u suppressed=%u",
                    slot, unsigned(id), peek<uint32_t>(record + L::kQueueRecKind),
                    peek<uint32_t>(record + L::kQueueRecFlags) & 0xffffffu,
                    static_cast<unsigned long long>(c->x[30] - g_base), count, state.suppressed);
    state.suppressed = 0;
    return 0;
}

// The use-press gate of the own input component: the latch the press handler tests, the two ZR hold timers it clears the latch
// from, the hold threshold, the handler's other inputs, plus the event queue/runner, UI stack/modal, and actor state checks. Reads only.
void use_gate(const char* why, uint64_t base, uint64_t actor) {
    const auto gm = guest::deref(base + L::kGameState);
    const auto pctrl = gm ? guest::deref(gm + L::kGmPlayerCtrlOff) : 0;
    const auto comp = pctrl ? guest::deref(pctrl + L::kPlayerCtrlOwnInputOff) : 0;
    if (!comp) return;
    const auto tuning = guest::deref(guest::deref(base + L::kRecoveryTableRoot));
    const auto object = tuning ? guest::deref(tuning + 8) : 0;
    const auto thr_ms = object ? peek<int32_t>(object + L::kHoldThresholdMs, -1) : -1;
    const auto latch = unsigned(peek<uint8_t>(comp + L::kFormExitLatchInput, 0xff));
    const auto comp561 = unsigned(peek<uint8_t>(comp + L::kFormUseGateByte, 0xff));
    const auto popup_a = peek<uint32_t>(comp + L::kFormPopupHandle, 0xffffffffu);
    const auto popup_b = peek<uint32_t>(comp + L::kFormPopupHandleB, 0xffffffffu);
    const auto act = unsigned(anim::action(actor));
    const auto abil = unsigned(peek<uint8_t>(actor + L::kPlayerAbility));
    const auto form = unsigned(peek<uint16_t>(actor + L::kPlayerForm));
    const auto evq = guest::deref(base + L::kEventQueue);
    const auto r0 = guest::deref(base + L::kEventRunners);
    const auto evq0 = evq ? peek<uint32_t>(evq + L::kEventQueueSlot0Count, 0xffffffffu) : 0xffffffffu;
    const auto first = evq0 && evq0 <= L::kQueuePendingMax ? guest::deref(evq + L::kQueuePendingList) : 0;
    const auto record = first ? guest::deref(first + L::kQueueNodeRec) : 0;
    const unsigned pending_id = record ? peek<uint16_t>(record + L::kQueueRecId) : 0;
    const unsigned running_id = r0 ? peek<uint16_t>(r0 + L::kRunnerEvent) : 0;
    const auto rnow = r0 ? peek<uint32_t>(r0 + L::kRunnerNow, 0xffffffffu) : 0xffffffffu;
    const auto rnext = r0 ? peek<uint32_t>(r0 + L::kRunnerNext, 0xffffffffu) : 0xffffffffu;
    const auto ui = guest::deref(base + L::kUiOwner);
    const auto ui_stk0_ptr = ui ? guest::deref(ui + L::kUiStacks) : 0;
    const auto ui_stk0 = ui_stk0_ptr ? peek<uint64_t>(ui_stk0_ptr + 8, ~0ull) : ~0ull;
    const auto ui_modal = (ui && L::kUiModalCount) ? peek<uint64_t>(ui + L::kUiModalCount, ~0ull) : ~0ull;
    const auto gate_state = unsigned(peek<uint8_t>(actor + L::kPlayerPickupStateOff, 0xff));

    static Edge gate_edge;
    static uint64_t gate_log_ns = 0;
    const auto now = qpc::now_ns();
    const uint64_t why_tag = why ? static_cast<uint64_t>(static_cast<unsigned char>(why[0])) : 0;
    const bool diff = changed(gate_edge, {why_tag, latch, comp561, popup_a, popup_b, act, abil, form,
                                          evq0, rnow, rnext, ui_stk0, ui_modal, gate_state, pending_id, running_id});
    if (!diff && gate_log_ns && now - gate_log_ns < 2000000000ull) return;
    gate_log_ns = now;
    trace::activity(trace::client,
                    "use-gate %s latch1797=%u zr_timers=%.3f,%.3f hold_threshold_ms=%d comp561=%u actor_use_float=%.3f "
                    "popup=%u,%u action=%u ability=%u form=%u",
                    why, latch, peek<float>(comp + L::kFormZrTimerA), peek<float>(comp + L::kFormZrTimerB), int(thr_ms),
                    comp561, peek<float>(actor + L::kActorUseFloat), popup_a, popup_b, act, abil, form);
    trace::activity(trace::client,
                    "use-gate queue %s evq0=%u pending_id=%u running_id=%u runner=%u,%u ui_stack0=%llu ui_modal=%llu "
                    "actor_gate_state=0x%02x suppressed=%u",
                    why, evq0, pending_id, running_id, rnow, rnext, static_cast<unsigned long long>(ui_stk0),
                    static_cast<unsigned long long>(ui_modal), gate_state, take(gate_edge));
}

// Passive state of the own player after a form change: a snapshot at 0, 0.5, 1, 2, 5 and 10 s. A wheel, D-pad or cast that stays dead
// after the Undo answer shows in the latches, the input lock, the action and the wanted form. Reads only; no query or call.
void form_exit_state(uint64_t base, uint64_t actor, uint16_t form, uint64_t now) {
    static uint16_t prev_form = 0;
    static uint64_t changed_ns = 0;
    static unsigned stage = 0;
    const auto gm = guest::deref(base + L::kGameState);
    const auto mask = gm ? peek<uint32_t>(gm + L::kGmMaskWord, 0xffffffffu) : 0xffffffffu;
    const auto pctrl = gm ? guest::deref(gm + L::kGmPlayerCtrlOff) : 0;
    const auto comp = pctrl ? guest::deref(pctrl + L::kPlayerCtrlOwnInputOff) : 0;
    const double since = changed_ns ? double(now - changed_ns) / 1e9 : 0.0;
    static const double kAt[] = {0.0, 0.5, 1.0, 2.0, 5.0, 10.0};
    if (prev_form && form != prev_form) {
        trace::activity(trace::client, "own-state form %u -> %u", prev_form, form);
        changed_ns = now;
        stage = 0;
    }
    prev_form = form;
    if (!changed_ns || stage >= sizeof kAt / sizeof kAt[0] || since < kAt[stage]) return;
    auto byte = [&](uint64_t off) { return comp ? unsigned(peek<uint8_t>(comp + off, 0xff)) : 0xffu; };
    trace::activity(trace::client,
                    "own-state +%.1fs form=%u wanted=%u action=%u ability=%u inputlock=%02x actor_latch=%u input_latch1797=%u latch1801=%u latch1802=%u "
                    "latch1786=%u handles=%u,%u mask=%08x screen=%x",
                    kAt[stage], form, unsigned(peek<uint16_t>(actor + L::kPlayerWantedForm)), unsigned(anim::action(actor)),
                    unsigned(peek<uint8_t>(actor + L::kPlayerAbility)), unsigned(peek<uint8_t>(actor + L::kInputLock)),
                    unsigned(peek<uint8_t>(actor + L::kActorExitLatch)), byte(L::kFormExitLatchInput), byte(L::kFormLatchB),
                    byte(L::kFormLatchB + 1), byte(L::kFormLatchSwap),
                    comp ? peek<uint32_t>(comp + L::kFormPopupHandle, 0xffffffffu) : 0xffffffffu,
                    comp ? peek<uint32_t>(comp + L::kFormPopupHandleB, 0xffffffffu) : 0xffffffffu, mask, screens::top(base, 0).cls);
    use_gate("snapshot", base, actor);
    ++stage;
}

// Passive state of the recovery owner while the own player is in the base form: one line per 5 s and on a change of the gauge, the
// session mask or the two recovery flags. The timer falls while the owner runs; the mask bits and the caps against the gauge show which gate
// stops it. Reads only; no query or call.
void recovery_state(uint64_t base, uint64_t actor, uint64_t now) {
    static uint64_t rec_log_ns = 0;
    static Edge rec_edge;
    const auto gm = guest::deref(base + L::kGameState);
    const auto mask = gm ? peek<uint32_t>(gm + L::kGmMaskWord, 0xffffffffu) : 0xffffffffu;
    const auto pp = players::primary_pp(nullptr, base, 0, actor);
    const auto timer = peek<float>(actor + L::kRecoveryTimer);
    const unsigned fa = peek<uint8_t>(actor + L::kRecoveryFlagA), fb = peek<uint8_t>(actor + L::kRecoveryFlagB);
    if (!changed(rec_edge, {uint64_t(pp ? *pp : 0xffffu), mask, fa, fb}) && now - rec_log_ns < 5000000000ull) return;
    if (rec_log_ns && now - rec_log_ns < 1000000000ull) return;
    rec_log_ns = now;
    const auto table = guest::deref(guest::deref(guest::deref(base + L::kRecoveryTableRoot)));
    uint32_t caps[4] = {}, interval = 0, amount = 0;
    for (unsigned i = 0; table && i < L::kRecoveryCapCount; ++i) guest::read(table + L::kRecoveryCaps + 4 * i, caps[i]);
    if (table) {
        guest::read(table + L::kRecoveryInterval, interval);
        guest::read(table + L::kRecoveryAmount, amount);
    }
    const uint32_t lowest = std::min(std::min(caps[0], caps[1]), std::min(caps[2], caps[3]));
    trace::activity(trace::client,
                    "recovery-diag lane=%d pp=%d mask=%08x (bit2 cost gate %u, bit4 recovery gate %u) timer=%.3f flags=%u,%u caps=%u,%u,%u,%u interval_ms=%u "
                    "amount=%u (pp below every cap: %u) suppressed=%u",
                    int(peek<int8_t>(actor + L::kLaneByte, 127)), pp ? int(*pp) : -1, mask, (mask >> 2) & 1, (mask >> 4) & 1, timer, fa, fb, caps[0], caps[1], caps[2], caps[3], interval, amount,
                    pp && *pp < lowest, take(rec_edge));
}

void own_state(uint64_t base) {
    const auto actor = players::in_slot(base, 0);
    if (!actor) return;
    const auto now = qpc::now_ns();
    const uint16_t form = peek<uint16_t>(actor + L::kPlayerForm);
    form_exit_state(base, actor, form, now);
    if (form == L::kBaseForm) recovery_state(base, actor, now);
}
// Placement diagnostics. Log only, the original runs. The player's placement (kPlayerPlace) and the block placement it calls
// (kPlaceBlock) are what the native "Spit Out" button reaches while a placeable is held. A press that logs the button edge but none of
// these lines never reached the native placement (a native refusal before it); a press that logs them but no "native cell write" line was
// refused inside it (target, validity, role). Every line names the caller and whether the player is this client's own actor.
int place_entry(::Ctx* c, uint64_t pc, void*) {
    static unsigned seen = 0;
    ++seen;
    if (seen > 400 && seen % 20) return 0;
    const auto base = g_base;
    const auto fn = pc - base;
    const auto caller = static_cast<unsigned long long>(c->x[30] - base);
    const auto own = players::in_slot(base, 0);
    if (fn == L::kPlayerPlace) {
        trace::activity(trace::client, "native placement entry player_place x0=%llx x1=%llx x2=%u own_actor=%u caller=+%llx count=%u",
                        static_cast<unsigned long long>(c->x[0]), static_cast<unsigned long long>(c->x[1]), unsigned(c->x[2]),
                        own && c->x[1] == own, caller, seen);
        return 0;
    }
    const auto stack = c->x[1], cell = c->x[2];
    const bool item_ok = stack && guest::ok(stack, 12), cell_ok = cell && guest::ok(cell, 6);
    trace::activity(trace::client, "native placement entry place_block item=%08x cell=(%d,%d,%d) caller=+%llx count=%u",
                    item_ok ? guest::rd<uint32_t>(stack + 8) : 0u, cell_ok ? int(guest::rd<int16_t>(cell)) : -1,
                    cell_ok ? int(guest::rd<int16_t>(cell + 2)) : -1, cell_ok ? int(guest::rd<int16_t>(cell + 4)) : -1, caller, seen);
    return 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    if (L::kEventQueueEnqueue) hooks.add_entry(base + L::kEventQueueEnqueue, &event_offer);
    hooks.add_entry(base + L::kPlayerPlace, &place_entry);
    hooks.add_entry(base + L::kPlaceBlock, &place_entry);
}
void started(uint64_t actor, int id) { record_start(actor, id); }
void reset() { state = {}; }

void held(uint64_t base, int bar) {
    if (!base || bar < 0 || bar >= int(proto::kBagSlots)) return;
    const auto root = guest::deref(base + L::kSaveRoot);
    const auto payload = root + L::kSaveCommon + L::kBagOffline + bar * items::kSlotSize + items::kSlotPayload;
    if (root && guest::ok(payload, 5))
        trace::activity(trace::client, "bag context bar=%d item=%08x stack=%u", bar, guest::rd<uint32_t>(payload), guest::rd<uint8_t>(payload + 4));
}

// The events this player's own game plays, and the script command each of their tracks is at.
std::string own_events(uint64_t base) {
    const auto runners = guest::deref(base + L::kEventRunners);
    if (!runners || !guest::ok(runners, 2 * L::kRunnerSize)) return "no event runner";
    std::string s;
    char b[160];
    for (unsigned lane = 0; lane < 2; ++lane) {
        const auto r = runners + lane * L::kRunnerSize;
        const auto now = guest::rd<uint32_t>(r + L::kRunnerNow), next = guest::rd<uint32_t>(r + L::kRunnerNext);
        if (now >= L::kRunnerIdleFrom && next >= L::kRunnerIdleFrom) continue;
        std::snprintf(b, sizeof b, "%slane %u event %u scene %d state %u/%u, actors %llu, waits for the answer about its items: %u",
                      s.empty() ? "" : "; ", lane, unsigned(guest::rd<uint16_t>(r + L::kRunnerEvent)),
                      int(guest::rd<uint32_t>(r + L::kRunnerScene)), now, next,
                      static_cast<unsigned long long>(guest::rd<uint64_t>(r + L::kRunnerActorCount)),
                      L::kRunnerAnswerWait ? unsigned(guest::rd<uint8_t>(r + L::kRunnerAnswerWait)) : 0u);
        s += b;
        const auto n = std::min(guest::rd<uint32_t>(r + L::kRunnerTrackCount), L::kRunnerTrackMax);
        for (uint32_t i = 0; i < n && now == L::kRunnerScript && s.size() < 400; ++i) {
            const auto track = r + L::kRunnerTracks + i * proto::kTrackBytes, script = guest::rd<uint64_t>(track + L::kTrackScript);
            if (!guest::ok(script, L::kScriptCommandCount + 4)) continue;
            const auto at = guest::rd<uint32_t>(track + L::kTrackCommandIndex), all = guest::rd<uint32_t>(script + L::kScriptCommandCount);
            const auto cmd = guest::rd<uint64_t>(script + L::kScriptCommandArray) + uint64_t{at} * L::kScriptCommandSize;
            if (at >= all || !guest::ok(cmd, 4)) continue;
            std::snprintf(b, sizeof b, ", track %u at command 0x%x (%u of %u) step %u", i, guest::rd<uint32_t>(cmd), at, all,
                          guest::rd<uint32_t>(track + L::kTrackHandlerStep));
            s += b;
        }
    }
    return s.empty() ? "no event of its own" : s;
}

// Log only. A player held for kHeldNs outside a talk: which event holds them and what is still waited for, once per kHeldNs. Nothing is let go.
static void long_hold(uint64_t base, uint32_t locks) {
    constexpr uint64_t kHeldNs = 20'000'000'000;
    static uint64_t since = 0, next = 0;
    const auto now = qpc::now_ns();
    if (!locks || talk::talking()) {
        if (next && now - since >= kHeldNs) NXLOG_I(proto::kTag, "held: over after %.1f s", double(now - since) / 1e9);
        since = next = 0;
        return;
    }
    if (!next) since = now, next = now + kHeldNs;
    if (now < next) return;
    next = now + kHeldNs;
    NXLOG_I(proto::kTag, "held: the player is held for %.0f s without a talk, locks=%06x: %s", double(now - since) / 1e9, locks,
            own_events(base).c_str());
    const auto world = guest::deref(base + L::kWorld), queue = guest::deref(base + L::kEventQueue);
    const auto q = [world](unsigned i) { return world ? unsigned(peek<uint16_t>(world + L::kWorldRequests + i * 2, 0xffff)) : 0xffffu; };
    NXLOG_I(proto::kTag, "held: item requests sent %u answered %u waits for kind 0x%x; events queued %u; top screen %u", q(0), q(1), q(4),
            queue ? peek<uint32_t>(queue + L::kEventQueueSlot0Count, ~0u) : ~0u, screens::top(base, 0).cls);
}

// Log only. What holds the own player: the lock bits (bit i = lock id i) with the step of the room sequence, on each change, and again every
// kLockedFrames while a hold lasts. A player who cannot move names the lock and the step here.
static void input_locks(uint64_t base, uint64_t own) {
    constexpr unsigned kLockedFrames = 300;
    static Edge edge;
    static unsigned frames = 0;
    if (!own) return long_hold(base, 0);
    const uint32_t locks = peek<uint8_t>(own + L::kInputLockBytes) | uint32_t{peek<uint8_t>(own + L::kInputLockBytes + 1)} << 8 |
                           uint32_t{peek<uint8_t>(own + L::kInputLockBytes + 2)} << 16;
    const auto rooms = guest::deref(base + L::kRoomMgr);
    const auto step = rooms ? peek<uint32_t>(rooms + L::kRoomSeq + L::kRoomSeqState, ~0u) : ~0u;
    long_hold(base, locks);
    const bool edge_now = changed(edge, {locks, step});
    frames = edge_now || !locks ? 0 : frames + 1;
    if (!edge_now && (!locks || frames % kLockedFrames != 0)) return;
    trace::activity(trace::client, "input locks=%06x room step=%d action=%d%s", locks, int(step), anim::action(own),
                    edge_now ? "" : " (still held)");
}

// Log only. A motion that waits for an answer holds the player without an input lock. Each one longer than kLongNs is named once, with what
// the item requests wait for, and its end. Sitting, sleeping and the like print here too.
static void long_motion(uint64_t base, int id) {
    constexpr uint64_t kLongNs = 3'000'000'000;
    static int now_id = 0;
    static uint64_t since = 0;
    static bool told = false;
    const auto now = qpc::now_ns();
    if (id != now_id) {
        if (told) NXLOG_I(proto::kTag, "long motion: action %d over after %.1f s, next %d", now_id, double(now - since) / 1e9, id);
        now_id = id;
        since = now;
        told = false;
    }
    if (told || !id || anim::is_base(uint16_t(id)) || talk::talking() || now - since < kLongNs) return;
    told = true;
    const auto world = guest::deref(base + L::kWorld);
    const auto q = [world](unsigned i) { return world ? unsigned(peek<uint16_t>(world + L::kWorldRequests + i * 2, 0xffff)) : 0xffffu; };
    NXLOG_I(proto::kTag, "long motion: the player is in action %d for %.1f s; item requests sent %u answered %u waits for kind 0x%x; last request not "
                         "sent: %s", id, double(now - since) / 1e9, q(0), q(1), q(4), item_requests::last_not_sent().c_str());
}

void action(uint64_t base) {
    const auto own = players::in_slot(base, 0);
    input_locks(base, own);
    const int id = own ? anim::action(own) : 0;
    long_motion(base, id);
    if (id == state.action) return;
    if (in_range(state.action))
        trace::activity(trace::client, "native action left serial=%u action=%d next=%d", state.serial, state.action, id);
    state.action = id;
    if (in_range(id)) {
        trace::activity(trace::client, "native action entered serial=%u action=%d selected=%d", state.serial, id, ability(own));
    }
}

// Log only. While a wheel ability beyond the tools (Cut is 5) is selected, print each change of the local form, the form asked for and
// the action, so one rendered cast shows which native state a form or disguise ability changes (Camouflage left the form at 1 in the
// reported animation). Base locomotion actions are folded into one value so walking does not print.
static void form_state(uint64_t base) {
    const auto own = players::in_slot(base, 0);
    const int selected = ability(own);
    if (selected <= int(L::kCutAbility)) return;
    static Edge edge;
    const auto form = peek<uint16_t>(own + L::kPlayerForm), wanted = peek<uint16_t>(own + L::kPlayerWantedForm);
    const int act = anim::action(own);
    if (!changed(edge, {uint64_t(selected), form, wanted, uint64_t(anim::is_base(uint16_t(act)) ? 0 : act)})) return;
    trace::activity(trace::client, "form-diag state selected=%d form=%u wanted=%u action=%d suppressed=%u", selected, form, wanted, act,
                    take(edge));
}

void frame(uint64_t base, uint16_t rising, uint8_t bar) {
    const auto top = screens::top(base, 0);
    uint32_t container = 0;
    if (top.cls == L::kClassBag && top.screen && guest::ok(top.screen, L::kBagContainer + 1)) {
        const auto kind = guest::rd<uint8_t>(top.screen + L::kBagContainer);
        if (kind) container = (uint32_t(kind) << 24) | (uint32_t(guest::rd<uint8_t>(top.screen + L::kContainerScreenType)) << 16)
                              | guest::rd<uint16_t>(top.screen + L::kContainerScreenId);
    }
    if (container != state.container) {
        if (state.container) trace::activity(trace::client, "container panel closed kind/type/id=%08x", state.container);
        if (container) trace::activity(trace::client, "container panel opened kind/type/id=%08x", container);
        state.container = container;
    }
    if (rising & 0x3030) {
        trace::activity(trace::client, "button edge ZR=%u ZL=%u Y=%u A=%u selected=%d bar=%u screen=%x",
                        (rising >> 13) & 1, (rising >> 12) & 1, (rising >> 4) & 1, (rising >> 5) & 1,
                        ability(players::in_slot(base, 0)), bar, top.cls);
        held(base, bar);
        if (const auto own = players::in_slot(base, 0); own && (rising & 0x2000) && ported(Part::Abilities)) use_gate("zr-press", base, own);
    }
    action(base);
    if (!ported(Part::Abilities)) return;
    form_state(base);
    own_state(base);
}

void intent(uint64_t base, uint32_t seq) {
    if (!base) return;
    action(base);
    trace::activity(trace::client, "native request seq=%u action=%d serial=%u selected=%d", seq, state.action,
                    in_range(state.action) ? state.serial : 0, ability(players::in_slot(base, 0)));
}

}  // namespace nxrt::games::pkp::world::terminal::activity
