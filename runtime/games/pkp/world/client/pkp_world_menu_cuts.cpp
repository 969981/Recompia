// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the menu operations' cut points (pkp_world_menu_cuts.h).
#include "world/client/pkp_world_menu_cuts.h"

#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/client/pkp_world_apply.h"
#include "world/shared/pkp_world_bag.h"

namespace nxrt::games::pkp::world::client::menu_cuts {
namespace {

using proto::kTag;
namespace L = layout;
constexpr uint64_t kSlot = 16, kSlotItem = 8, kSlotCount = 0xc;

uint64_t g_base = 0;
std::mutex g_mu;
std::vector<proto::Intent> g_out;
uint32_t g_seq = 0;
bool g_have_bag = false;                 // the container screen's bag commit, kept for its container commit (game thread)
std::vector<proto::BagSlot> g_bag;
uint32_t g_bag_kind = 0;
uint64_t g_buys = 0, g_claims = 0, g_moves = 0, g_through = 0, g_gives = 0;
constexpr uint64_t kGiveLogMax = 200;

void queue(proto::Intent in) {
    std::lock_guard<std::mutex> lk(g_mu);
    in.seq = kSeqBase + ++g_seq;
    g_out.push_back(std::move(in));
}

// A commit vector {data, length} of 16-byte slots (at most `max`).
std::vector<proto::BagSlot> read_vector(uint64_t vec, size_t max) {
    std::vector<proto::BagSlot> v;
    if (!guest::ok(vec, 16)) return v;
    const uint64_t data = guest::rd<uint64_t>(vec);
    size_t n = guest::rd<uint64_t>(vec + 8);
    if (n > max) n = max;
    if (!n || !guest::ok(data, n * kSlot)) return v;
    v.resize(n);
    for (size_t i = 0; i < n; ++i) {
        v[i].item = guest::rd<uint32_t>(data + i * kSlot + kSlotItem);
        v[i].count = guest::rd<uint8_t>(data + i * kSlot + kSlotCount);
    }
    return v;
}

int on_buy(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    proto::Intent in;
    in.type = proto::IntentType::Buy;
    for (int k = 0; k < 4; ++k) in.menu[k] = static_cast<uint32_t>(c->x[k]);
    ++g_buys;
    NXLOG_I(kTag, "menu cuts: shop buy from 0x%llx: screen player %u, entry %u x%u, flag %u: sent as an intent, not run here (%llu)",
            static_cast<unsigned long long>(c->x[30] - g_base), in.menu[0], in.menu[1], in.menu[2], in.menu[3], static_cast<unsigned long long>(g_buys));
    queue(std::move(in));
    c->x[0] = 1;   // the screen's "bought": the server's record and deltas show the real outcome
    return 1;
}

int on_claim(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    proto::Intent in;
    in.type = proto::IntentType::Claim;
    in.menu[0] = static_cast<uint32_t>(c->x[1]);
    ++g_claims;
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    const unsigned state = root && in.menu[0] && in.menu[0] <= L::kChallengeMax
                               ? guest::rd<uint8_t>(root + L::kSaveChallenges + uint64_t{in.menu[0]} * L::kChallengeSize) : 0;
    NXLOG_I(kTag, "menu cuts: challenge claim from 0x%llx: id %u (shown state %u): sent as an intent, not run here (%llu)",
            static_cast<unsigned long long>(c->x[30] - g_base), in.menu[0], state, static_cast<unsigned long long>(g_claims));
    queue(std::move(in));
    c->x[0] = 1;
    return 1;
}

int on_bag_commit(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    const uint64_t lr = c->x[30] - g_base;
    if (lr != L::kCommitBagLr) {
        ++g_through;
        NXLOG_I(kTag, "menu cuts: bag commit from 0x%llx (kind %u type %u id %u) runs here (%s)", static_cast<unsigned long long>(lr),
                static_cast<unsigned>(c->x[1] & 0xff), static_cast<unsigned>(c->x[3] & 0xff), static_cast<unsigned>(c->x[4] & 0xffff),
                lr == L::kCommitBagOnlyLr ? "the bag screen: a rearranged bag goes as a bag order" : "another caller");
        return 0;
    }
    g_bag = read_vector(c->x[2], proto::kBagSlots);
    g_bag_kind = static_cast<uint32_t>(c->x[1] & 0xff);
    g_have_bag = g_bag.size() == proto::kBagSlots;
    NXLOG_I(kTag, "menu cuts: the container screen's bag commit (kind %u, %zu slots, %d stacks): kept for its container commit, not run here",
            g_bag_kind, g_bag.size(), bag::used(g_bag));
    c->x[0] = 1;
    return 1;
}

int on_container_commit(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    const uint64_t lr = c->x[30] - g_base;
    if (lr != L::kCommitContainerLr) {
        ++g_through;
        NXLOG_I(kTag, "menu cuts: container commit from 0x%llx (kind %u type %u id %u) runs here (another caller)", static_cast<unsigned long long>(lr),
                static_cast<unsigned>(c->x[1] & 0xff), static_cast<unsigned>(c->x[3] & 0xff), static_cast<unsigned>(c->x[4] & 0xffff));
        return 0;
    }
    proto::Intent in;
    in.type = proto::IntentType::Container;
    in.menu[0] = static_cast<uint32_t>(c->x[1] & 0xff);
    in.menu[1] = static_cast<uint32_t>(c->x[3] & 0xff);
    in.menu[2] = static_cast<uint32_t>(c->x[4] & 0xffff);
    in.menu[3] = g_bag_kind;
    in.slots = read_vector(c->x[2], proto::kMaxContainerSlots);
    if (g_have_bag) in.bag = g_bag;
    else {   // no bag commit came first: the bag as it is
        bag::Contents now;
        bag::read(g_base, &now);
        in.bag = now.slots;
        NXLOG_W(kTag, "menu cuts: a container commit without the screen's bag commit before it: the live bag goes with it");
    }
    g_have_bag = false;
    ++g_moves;
    NXLOG_I(kTag, "menu cuts: the container screen's commit: kind %u type %u id %u, %zu container slots (%d stacks), bag %d stacks: sent as an "
                  "intent, not run here (%llu)",
            in.menu[0], in.menu[1], in.menu[2], in.slots.size(), bag::used(in.slots), bag::used(in.bag), static_cast<unsigned long long>(g_moves));
    queue(std::move(in));
    c->x[0] = 1;
    return 1;
}

// The craft probe (log only): an item entering this player's bag that no server record wrote is a local give (a craft at a station,
// most likely, since the P4 cuts send the others); its return address and the three callers above it go to the log, so a tester's
// craft names the commit (R7 O1). The bag drift check (apply.h) puts the server's bag back afterwards.
int on_give(::Ctx* c, uint64_t, void*) {
    if (!g_base || apply::applying() || g_gives >= kGiveLogMax) return 0;
    ++g_gives;
    const uint64_t stack = c->x[1];
    const unsigned item = guest::ok(stack, 0x10) ? guest::rd<uint16_t>(stack + 8) & 0x1fff : 0, count = guest::ok(stack, 0x10) ? guest::rd<uint8_t>(stack + 0xc) : 0;
    uint64_t chain[3] = {};
    uint64_t fp = c->x[29];
    for (uint64_t& r : chain) {
        if (!guest::ok(fp, 16)) break;
        r = guest::rd<uint64_t>(fp + 8);
        fp = guest::rd<uint64_t>(fp);
    }
    auto off = [](uint64_t a) { return static_cast<unsigned long long>(a >= g_base ? a - g_base : 0); };
    NXLOG_I(kTag, "menu cuts: craft probe: a local give of item 0x%x x%u into the bag from 0x%llx (callers 0x%llx < 0x%llx < 0x%llx); not an intent: "
                  "the server's bag comes back (%llu of %llu logged)",
            item, count, off(c->x[30]), off(chain[0]), off(chain[1]), off(chain[2]), static_cast<unsigned long long>(g_gives),
            static_cast<unsigned long long>(kGiveLogMax));
    return 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    hooks.add_entry(base + L::kShopBuy, &on_buy);
    hooks.add_entry(base + L::kChallengeClaim, &on_claim);
    hooks.add_entry(base + L::kBagCommit, &on_bag_commit);
    hooks.add_entry(base + L::kContainerCommit, &on_container_commit);
    hooks.add_entry(base + L::kBagGiveFunnel, &on_give);
    NXLOG_I(kTag, "menu cuts: on (shop buy, challenge claim, the container screen's commits go to the server)");
}

void remove() {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_base)
        NXLOG_I(kTag, "menu cuts: off: %llu buys, %llu claims, %llu container moves sent; %llu commits of other callers let through",
                static_cast<unsigned long long>(g_buys), static_cast<unsigned long long>(g_claims), static_cast<unsigned long long>(g_moves),
                static_cast<unsigned long long>(g_through));
    g_out.clear();
    g_base = 0;
}

std::vector<proto::Intent> take() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<proto::Intent> v;
    v.swap(g_out);
    return v;
}

}  // namespace nxrt::games::pkp::world::client::menu_cuts
