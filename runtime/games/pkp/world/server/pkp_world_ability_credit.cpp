// SPDX-License-Identifier: GPL-3.0-or-later
// World server: single authoritative owner for ability-use credit (pkp_world_ability_credit.h).
#include "world/server/pkp_world_ability_credit.h"

#include <algorithm>
#include <mutex>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/dispatch.h"
#include "nxrt/log.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_bodies.h"
#include "world/server/pkp_world_player_data.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_trace.h"

namespace nxrt::games::pkp::world::server::ability_credit {
namespace {

namespace L = layout;
using proto::kTag;

constexpr size_t kMaxPending = 128;

struct Pending {
    unsigned slot = 0;
    std::string uuid;
    proto::AbilityCredit in;
};

std::mutex g_mu;
std::vector<Pending> g_queue;

// A report belongs to exactly one synchronous call. Take it before any
// native event can re-enter the owner, even for the same visitor.
struct CreditCall {
    ::Ctx* context;
    uint64_t component;
    const Pending& pending;
};
thread_local const CreditCall* active_call = nullptr;

void run_one(::Ctx* c, uint64_t base, const Pending& p) {
    if (!c || !base || p.slot >= players::kSlots || p.uuid.empty()) return;
    if (!p.in.move || p.in.move > L::kMaxNativeMove) return;
    if (player_data::uuid(p.slot) != p.uuid) return;
    const auto body = bodies::applied_body(p.slot, p.uuid);
    if (!body || players::in_slot(base, p.slot) != body->actor) {
        trace::activity(static_cast<int>(p.slot), "AbilityCredit seq=%u move=%u skipped: body not applied",
                        p.in.seq, unsigned(p.in.move));
        return;
    }
    bag::Contents before;
    if (!actions::bag_of(p.slot, &before)) {
        trace::activity(static_cast<int>(p.slot), "AbilityCredit seq=%u move=%u skipped: no player record",
                        p.in.seq, unsigned(p.in.move));
        return;
    }
    acting::Scope scope;
    std::string why;
    if (!acting::enter(base, p.slot, before, &scope, &why)) {
        trace::activity(static_cast<int>(p.slot), "AbilityCredit seq=%u move=%u skipped: %s",
                        p.in.seq, unsigned(p.in.move), why.c_str());
        return;
    }

    // The native owner assumes live managers. Refuse the entire report
    // before entering it if the stage has already lost a required target.
    const auto gm = guest::deref(guest::deref(base + L::kGameManagerGot));
    const auto root = guest::deref(base + L::kSaveRoot);
    const auto quest = guest::deref(base + L::kQuestEventGot);
    const auto history = root + L::kSkillHistoryCount + uint64_t(p.in.move) * L::kSkillHistoryStride;
    const CreditCall call{c, scope.body + L::kPlayerAbilityComp, p};
    bool consumed = false;
    if (scope.body == body->actor && !active_call && L::kAbilityUseSave && fn_lookup(base + L::kAbilityUseSave) &&
        gm && guest::deref(gm + L::kContentsScheduler) && quest && guest::deref(quest) &&
        (!p.in.write_count || (root && guest::ok(history, sizeof(uint32_t))))) {
        active_call = &call;
        guest::call(c, base + L::kAbilityUseSave, call.component);
        consumed = !active_call;
        active_call = nullptr;
    }

    bag::Contents after;
    acting::leave(base, scope, &after);
    if (after.slots.size() == proto::kBagSlots && (after.money != before.money || after.slots != before.slots))
        actions::commit_bag(p.slot, after, "ability credit");

    trace::activity(static_cast<int>(p.slot), "AbilityCredit seq=%u move=%u count_requested=%u %s",
                    p.in.seq, unsigned(p.in.move), unsigned(p.in.write_count),
                    consumed ? "native owner returned" : "skipped: targets unavailable or server lift missing");
}

}  // namespace

extern "C" uint32_t pkp_server_take_credit(::Ctx* c, uint8_t* count) {
    const auto* call = active_call;
    if (!call || call->context != c || call->component != c->x[0] ||
        acting::current_slot() != static_cast<int>(call->pending.slot) ||
        acting::acting_body() + L::kPlayerAbilityComp != call->component) return 0;
    active_call = nullptr;
    *count = call->pending.in.write_count;
    return call->pending.in.move;
}

void push(unsigned slot, const std::string& uuid, const proto::AbilityCredit& in) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_queue.size() >= kMaxPending) {
        NXLOG_W(kTag, "ability credit: queue full, dropping slot %u seq=%u move=%u", slot, in.seq, unsigned(in.move));
        return;
    }
    g_queue.push_back(Pending{slot, uuid, in});
}

void unseat(unsigned slot) {
    std::lock_guard<std::mutex> lk(g_mu);
    std::erase_if(g_queue, [slot](const Pending& p) { return p.slot == slot; });
}

void game_frame(::Ctx* c, uint64_t base, bool stage_up) {
    std::vector<Pending> work;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!stage_up) {
            g_queue.clear();
            return;
        }
        work.swap(g_queue);
    }
    for (const Pending& p : work) run_one(c, base, p);
}

void stop() {
    std::lock_guard<std::mutex> lk(g_mu);
    g_queue.clear();
}

}  // namespace nxrt::games::pkp::world::server::ability_credit
