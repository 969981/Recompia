// SPDX-License-Identifier: GPL-3.0-or-later
// Server ActingScope Command Executor (pkp_world_executor.h).
#include "world/server/pkp_world_executor.h"
#include "pkp_world_executor_queue.h"

#include <algorithm>
#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_trace.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_bodies.h"
#include "world/server/pkp_world_player_data.h"
#include "world/server/pkp_world_selection_log.h"
#include "world/server/pkp_world_inhale_trace.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_anim.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::executor {
namespace {

namespace L = layout;
using proto::kTag;

struct State {
    uint64_t base = 0;
    // Confirm in execution order under dispatch. Stage teardown also holds mu against rebind.
    struct Selection {
        bodies::AppliedBody body{};
        uint64_t epoch = 0;
        uint32_t seq = 0;
        uint16_t ability = 0;
        std::string uuid;
    } selected[players::kSlots];
    // Always dispatch before mu. Only dispatch spans synchronous native ability work.
    std::mutex dispatch;
    std::mutex mu;
    uint64_t generation[4] = {};
    bool stage_ready = false;
    InputQueue inputs;
    uint64_t selection_store = 0;  // game thread, only during the replicated setter
    std::vector<PromptOut> prompts;
    std::vector<CueOut> cues;
};

State& st() {
    static State s;
    return s;
}

// Called after drain with dispatch held through synchronous use. A leave or rebind
// may already have won, even for the same UUID. Never nest the body and inbox locks.
uint64_t reserved_body(State& s, const InputReq& req, const char* kind) {
    std::string uuid;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (s.stage_ready) uuid = s.inputs.consume(req, s.generation[req.slot]);
    }
    if (uuid.empty() || !players::world_up(s.base)) {
        trace::activity(req.slot, "%s seq=%u refused: stale stream or stage", kind, req.in.seq);
        return 0;
    }
    auto& selected = s.selected[req.slot];
    selected = {};
    const auto body = bodies::applied_body(static_cast<unsigned>(req.slot), uuid);
    if (!body) {
        trace::activity(req.slot, "%s seq=%u refused: authenticated body not applied", kind, req.in.seq);
        return 0;
    }
    // Still unconfirmed until the native setter has run and its result matches.
    selected.body = *body;
    selected.uuid = uuid;
    selected.epoch = req.in.epoch;
    return body->actor;
}

void run_input(::Ctx* c, uint64_t base, const InputReq& req, uint64_t reserved_actor) {
    if (req.slot < 0 || req.slot >= 4) return;
    if (req.in.button == proto::RawButton::OpenBag || req.in.button == proto::RawButton::OpenCraft ||
        req.in.button == proto::RawButton::OpenShop || req.in.button == proto::RawButton::OpenClaims) {
        NXLOG_I(kTag, "executor: slot %d ignored legacy %s (native screens run on client)", req.slot, proto::raw_button_name(req.in.button));
        return;
    }

    if (proto::is_selection(req.in.button)) {
        if (req.in.arg > 60) {
            trace::activity(req.slot, "selection seq=%u refused: invalid direct id=%u", req.in.seq, req.in.arg);
            return;
        }
        const unsigned slot = static_cast<unsigned>(req.slot);
        bag::Contents b_ab;
        acting::Scope scope;
        std::string why;
        if (actions::bag_of(slot, &b_ab) && acting::enter(base, slot, b_ab, &scope, &why)) {
            const uint64_t actor = scope.body;
            if (!actor || actor != reserved_actor) {
                bag::Contents after;
                acting::leave(base, scope, &after);
                trace::activity(req.slot, "selection seq=%u refused: acting body changed", req.in.seq);
                return;
            }
            uint8_t cur_ab = 0;
            uint32_t next_ab = 0;
            const uint32_t dir = req.in.button == proto::RawButton::AbilityNext ? 1u : 0u;
            if (actor && guest::ok(actor + L::kPlayerAbilityComp, 0x20)) {
                if (req.in.arg != 0) {
                    next_ab = req.in.arg;
                    selection_log::log_direct(c, base, req.slot, req.in.seq, actor, req.in.arg);
                } else {
                    next_ab = static_cast<uint32_t>(guest::call(c, base + L::kAbilityCycle, actor + L::kPlayerAbilityComp, dir, 1)) & 0xffu;
                }
                if (next_ab >= 1 && next_ab <= 60) {
                    st().selection_store = actor + L::kPlayerAbility;
                    guest::call(c, base + L::kAbilitySet, actor, next_ab);
                    st().selection_store = 0;
                    if (guest::ok(actor + L::kPlayerAbility, 1))
                        cur_ab = guest::rd<uint8_t>(actor + L::kPlayerAbility);
                }
            }
            bag::Contents after;
            acting::leave(base, scope, &after);
            if (!cur_ab || cur_ab != next_ab || (req.in.arg && cur_ab != req.in.arg)) {
                trace::activity(req.slot, "selection seq=%u refused: requested=%u resolved=%u observed=%u",
                                req.in.seq, req.in.arg, next_ab, cur_ab);
                return;
            }
            auto& selected = st().selected[slot];
            selected.seq = req.in.seq;
            selected.ability = cur_ab;
            proto::Cue cue;
            cue.kind = proto::CueKind::AbilitySync;
            cue.id = cur_ab;
            cue.epoch = req.in.epoch;
            cue.selection_seq = req.in.seq;
            executor::cue(req.slot, cue);
            trace::activity(req.slot, "ability selection sync seq=%u id=%u", req.in.seq, cur_ab);
            NXLOG_I(kTag, "executor: slot %d %s -> ability %u", req.slot, dir ? "AbilityNext" : "AbilityPrev", cur_ab);
        } else {
            trace::activity(req.slot, "selection seq=%u refused: %s", req.in.seq, why.empty() ? "no bag" : why.c_str());
            NXLOG_W(kTag, "executor: slot %d ability cycle failed: %s", req.slot, why.c_str());
        }
        return;
    }
}

int visitor_slot(uint64_t actor) {
    if (!actor || !st().base) return -1;
    if (actor == acting::acting_body()) return acting::current_slot();
    for (unsigned i = 0; i < players::kSlots; ++i)
        if (players::in_slot(st().base, i) == actor) return static_cast<int>(i);
    return -1;
}

// In the server lift this entry result routes visitor uses to
// the native cleanup after effective-move resolution. A pristine lift still
// skips the whole writer instead of double-debiting a visitor.
int on_ability_use_save(::Ctx* c, uint64_t, void*) {
    const uint64_t comp = c->x[0];
    const uint64_t actor = comp >= L::kPlayerAbilityComp ? comp - L::kPlayerAbilityComp : 0;
    const int slot = visitor_slot(actor);
    if (slot < 0) return 0;
    trace::activity(slot, "server visitor ability: native cleanup only acting=%d action=%u",
                    acting::current_slot(), anim::action(actor));
    return 1;
}

}  // namespace

// Leave mapping and readback native, without casting again on the host.
extern "C" bool pkp_server_syncing_selection(uint64_t address) {
    return address && st().selection_store == address;
}


void install(HookSet& hooks, uint64_t base) {
    inhale_trace::install(hooks, base);  // log only: the held pickup lifecycle on the host
    if (L::kAbilityUseSave) hooks.add_entry(base + L::kAbilityUseSave, &on_ability_use_save);
}

void start(uint64_t base) {
    State& s = st();
    s.base = base;
    std::lock_guard<std::mutex> lk(s.mu);
    s.inputs.clear();
    s.prompts.clear();
    s.cues.clear();
    NXLOG_I(kTag, "executor: ActingScope command executor up (selection and native edits)");
}

void stop() {
    State& s = st();
    std::lock_guard<std::mutex> fence(s.dispatch);
    std::lock_guard<std::mutex> lk(s.mu);
    s.base = 0;
    s.stage_ready = false;
    s.inputs.clear();
    s.prompts.clear();
    s.cues.clear();
}

void on_leave(int slot) {
    if (slot < 0 || slot >= 4) return;
    std::lock_guard<std::mutex> fence(st().dispatch);
    std::lock_guard<std::mutex> lk(st().mu);
    trace::activity(slot, "ability stream left: selection %s discarded, %zu queued or counted ability commands dropped, generation %llu -> %llu",
                    st().selected[slot].seq ? "seq set" : "none", st().inputs.ability_work(slot),
                    static_cast<unsigned long long>(st().generation[slot]), static_cast<unsigned long long>(st().generation[slot] + 1));
    st().selected[slot] = {};
    ++st().generation[slot];
    st().inputs.leave(slot);
}

const char* on_raw_input(int slot, proto::RawInput in) {
    if (slot < 0 || slot >= 4) return "invalid slot";
    std::lock_guard<std::mutex> lk(st().mu);
    if (in.button == proto::RawButton::Inhale || in.button == proto::RawButton::DPadUp ||
        in.button == proto::RawButton::DPadDown || in.button == proto::RawButton::Interact ||
        in.button == proto::RawButton::Secondary) return "legacy action disabled";
    if (!st().stage_ready && proto::uses_ability_stream(in.button)) return "stage unavailable";
    return st().inputs.push({slot, std::move(in), st().generation[slot]});
}

uint64_t bind_abilities(int slot, uint32_t session, uint32_t snapshot, const std::string& uuid) {
    if (slot < 0 || slot >= 4 || !session || !snapshot || uuid.empty()) return 0;
    State& s = st();
    std::lock_guard<std::mutex> fence(s.dispatch);
    std::lock_guard<std::mutex> lk(s.mu);
    trace::activity(slot, "ability stream bound (snapshot %u): previous selection %s discarded, %zu queued or counted ability commands dropped, "
                    "generation %llu kept so other inputs are not dropped", snapshot, s.selected[slot].seq ? "seq set" : "none",
                    s.inputs.ability_work(slot), static_cast<unsigned long long>(s.generation[slot]));
    s.selected[slot] = {};
    return s.inputs.bind(slot, session, snapshot, s.generation[slot], uuid);
}

void game_frame(::Ctx* c, bool stage_up) {
    State& s = st();
    if (!s.base) return;
    std::vector<InputReq> inputs;
    {
        std::unique_lock<std::mutex> teardown(s.dispatch, std::defer_lock);
        if (!stage_up) teardown.lock();
        std::lock_guard<std::mutex> lk(s.mu);
        if (!stage_up) {
            if (s.stage_ready) {
                std::erase_if(s.cues, [](const CueOut& out) { return out.cue.kind == proto::CueKind::AbilitySync; });
            }
            for (auto& selected : s.selected) selected = {};
            s.inputs.stage_down(s.stage_ready);
            s.stage_ready = false;
            return;
        }
        s.stage_ready = true;
        s.inputs.drain(inputs);
    }
    for (const auto& req : inputs) {
        std::unique_lock<std::mutex> fence(s.dispatch, std::defer_lock);
        uint64_t actor = 0;
        if (proto::is_selection(req.in.button)) {
            fence.lock();
            actor = reserved_body(s, req, "selection");
            if (!actor) continue;
        } else {
            std::lock_guard<std::mutex> lk(s.mu);
            if (req.generation != s.generation[req.slot]) continue;
        }
        trace::command(req.slot, "execute", req.in);
        run_input(c, s.base, req, actor);
        trace::command(req.slot, "returned", req.in);
    }

}

std::vector<PromptOut> take_prompts() {
    std::lock_guard<std::mutex> lk(st().mu);
    std::vector<PromptOut> out;
    out.swap(st().prompts);
    return out;
}

void cue(int slot, proto::Cue c) {
    std::lock_guard<std::mutex> lk(st().mu);
    st().cues.push_back({slot, std::move(c)});
}

std::vector<CueOut> take_cues() {
    std::lock_guard<std::mutex> lk(st().mu);
    std::vector<CueOut> out;
    out.swap(st().cues);
    return out;
}

}  // namespace nxrt::games::pkp::world::server::executor
