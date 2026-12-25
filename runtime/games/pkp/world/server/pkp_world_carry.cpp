// SPDX-License-Identifier: GPL-3.0-or-later
// World server: a player's bag and coins from the first online co-op (pkp_world_carry.h).
#include "world/server/pkp_world_carry.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <mutex>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_items.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_shared_bags.h"
#include "world/server/pkp_world_talks.h"

namespace nxrt::games::pkp::world::server::carry {
namespace {

using proto::kTag;
using proto::CarryResult;
namespace L = layout;

struct Op {
    std::string uuid, member;
    bag::Contents bag;
    double since_s = 0;   // since when an area is loaded for it
};
uint64_t g_base = 0;
std::mutex g_mu;
std::vector<Op> g_in;
std::vector<Done> g_done;
// game thread
std::vector<Op> g_waiting;
std::map<std::string, std::string> g_taken;   // old player -> who has it here, since the start: ahead of the records

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

void done(const Op& op, CarryResult r) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_done.push_back({op.uuid, std::move(r)});
}

bool known_items(::Ctx* c, const bag::Contents& b) {
    for (const proto::BagSlot& s : b.slots) {
        const uint32_t id = s.item & items::kIdMask;
        if (!id || !s.count || items::record(c, g_base, id)) continue;
        NXLOG_W(kTag, "carry: the old bag holds item 0x%x, which this game does not have", id);
        return false;
    }
    return true;
}

// The stacks in places this world has not unlocked move to free ones it has. How many stay where nobody sees them yet.
uint8_t into_unlocked(std::vector<proto::BagSlot>* slots, uint32_t usable) {
    uint32_t to = 0;
    uint8_t locked = 0;
    for (uint32_t from = usable; from < L::kBagSlots; ++from) {
        if (!(*slots)[from].count) continue;
        while (to < usable && (*slots)[to].count) ++to;
        if (to < usable) std::swap((*slots)[from], (*slots)[to]);
        else ++locked;
    }
    return locked;
}

// False: not possible right now (*why).
bool run(::Ctx* c, const Op& op, CarryResult* r, std::string* why) {
    const int seat = actions::seat_of(op.uuid);
    if (seat < 0) {
        *why = "the player has no seat with a bag";
        return false;
    }
    const unsigned slot = static_cast<unsigned>(seat);
    if (talks::running(slot)) {
        *why = "a talk they left still plays";
        return false;
    }
    if (const auto it = g_taken.find(op.member); it != g_taken.end()) {
        r->outcome = it->second == op.uuid ? CarryResult::Done : CarryResult::Elsewhere;
        NXLOG_W(kTag, "carry: %s asks for a character that was given out before: nothing changes", actions::who_in(slot).c_str());
        return true;
    }
    if (!known_items(c, op.bag)) return true;   // Failed
    bag::Contents before;
    actions::bag_of(slot, &before);
    bag::Contents after = before;
    if (!bag::used(before.slots)) {
        after.slots = op.bag.slots;
        const uint32_t usable = std::min<uint32_t>(guest::call(c, g_base + L::kBagCapacity, 0) & 0xff, L::kBagSlots);
        r->locked = into_unlocked(&after.slots, usable);
        const uint32_t game_max = L::kMaxStack ? static_cast<uint32_t>(guest::call(c, g_base + L::kMaxStack, 0) & 0xffffu) : 0u;
        const uint8_t cap = game_max && game_max <= 255u ? static_cast<uint8_t>(game_max) : bag::kDefaultMaxStack;
        const bag::NormalizeStats st = bag::normalize_stacks(&after.slots, cap, usable);
        if (st.split)
            NXLOG_W(kTag, "carry: %s: %zu bag stack(s) above %u: moved %zu item(s) within %u unlocked slots (%zu stack(s) / %zu item(s) kept over cap)",
                    actions::who_in(slot).c_str(), st.split, unsigned(cap), st.spilled, usable, st.still_over, st.kept_over);
        NXLOG_I(kTag, "carry: the bag of %s is empty and becomes the old one; %u places are unlocked here, %u stacks lie beyond them",
                actions::who_in(slot).c_str(), usable, r->locked);
    } else {
        bool fits = false;
        if (!actions::act(c, slot, 0, "the old co-op bag", [&] { fits = shared_bags::store_all(c, op.bag.slots, &after.slots); }, why)) return false;
        if (!fits) {
            r->outcome = CarryResult::NoRoom;
            return true;
        }
    }
    const uint32_t room = L::kMoneyMax - std::min(before.money, L::kMoneyMax);
    r->coins_over = op.bag.money > room ? op.bag.money - room : 0;
    after.money = before.money + (op.bag.money - r->coins_over);
    actions::commit_bag(slot, after, "their character of the first online co-op", op.member);
    g_taken[op.member] = op.uuid;
    r->outcome = CarryResult::Done;
    return true;
}

}  // namespace

void start(uint64_t base) { g_base = base; }

void stop() {
    std::lock_guard<std::mutex> lk(g_mu);
    g_base = 0;
    g_in.clear();
    g_done.clear();
}

void push(const std::string& uuid, const std::string& member, bag::Contents bag) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_in.push_back({uuid, member, std::move(bag)});
}

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base) return;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (Op& op : g_in) g_waiting.push_back(std::move(op));
        g_in.clear();
    }
    if (!stage_up || g_waiting.empty()) return;
    const double now = now_s();
    std::erase_if(g_waiting, [&](Op& op) {
        if (!op.since_s) op.since_s = now;
        CarryResult r;
        std::string why;
        if (run(c, op, &r, &why)) {
            static constexpr const char* kSay[] = {"taken over", "NOT taken over: no room", "NOT taken over: another player here has it",
                                                   "NOT taken over: it holds what this game does not have"};
            NXLOG_I(kTag, "carry: %.8s: the old bag (%d stacks, %u coins) is %s; %u coins above the limit, %u stacks in locked places", op.uuid.c_str(),
                    bag::used(op.bag.slots), op.bag.money, kSay[r.outcome], r.coins_over, r.locked);
        } else {
            if (now - op.since_s < kWaitSeconds) return false;
            NXLOG_W(kTag, "carry: %.8s: the old bag is NOT taken over: %s for %.0f s; the next join tries again", op.uuid.c_str(), why.c_str(), kWaitSeconds);
        }
        done(op, std::move(r));
        return true;
    });
}

std::vector<Done> take() {
    std::lock_guard<std::mutex> lk(g_mu);
    return std::exchange(g_done, {});
}

}  // namespace nxrt::games::pkp::world::server::carry
