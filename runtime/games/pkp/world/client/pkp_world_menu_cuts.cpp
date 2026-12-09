// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the menu operations' cut points (pkp_world_menu_cuts.h).
#include "world/client/pkp_world_menu_cuts.h"

#include <chrono>
#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/client/pkp_world_apply.h"
#include "world/client/pkp_world_drift.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_container.h"

namespace nxrt::games::pkp::world::client::menu_cuts {
namespace {

using proto::kTag;
namespace L = layout;
constexpr uint32_t kWatchFrames = 6;
constexpr double kReopenSeconds = 0.5;

uint64_t g_base = 0;
std::mutex g_mu;
std::vector<proto::Intent> g_out;
uint32_t g_seq = 0;
struct Watch {   // the open container screen's last-seen slots (game thread)
    bool have = false;
    uint64_t screen = 0;
    uint32_t kind = 0, type = 0, id = 0;
    std::chrono::steady_clock::time_point seen{};
    uint32_t calls = 0;
    std::vector<proto::BagSlot> bag, slots;
};
Watch g_watch;
uint64_t g_buys = 0, g_claims = 0, g_moves = 0, g_gives = 0, g_remote = 0, g_remote_held = 0;
constexpr uint64_t kGiveLogMax = 200;

// The container's slots as the server last wrote them into this client (drift's copy); false when the slice is outside the regions.
bool server_slots(const container::Slice& sl, std::vector<proto::BagSlot>* out) {
    const uint64_t root = guest::deref(g_base + L::kSaveRoot), first = container::first_byte(sl);
    if (!root || first < root || first - root > 0xffffffffull) return false;
    std::vector<uint8_t> raw(container::span(sl));
    if (!drift::server_bytes(static_cast<uint32_t>(first - root), raw.size(), raw.data())) return false;
    *out = container::parse(raw.data(), sl.count);
    return true;
}

void queue(proto::Intent in) {
    std::lock_guard<std::mutex> lk(g_mu);
    in.seq = kSeqBase + ++g_seq;
    g_out.push_back(std::move(in));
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

// The open container screen (entry kContainerScreenFrame, x0 = the screen, game thread). Every kWatchFrames calls (no item held:
// a held item lives in the screen's temp copy until its commit writes the live slots) it reads the container's live slice and the
// bag. The first look at a screen (a new screen, a new container, or kReopenSeconds without a call: it was closed) takes them as
// they are; a change after that is the player's move (A "Add" / "Take", a staged X commit, a sort) and goes to the server as one
// Container intent with both arrays; the server checks the totals and runs the two commits, its record and field deltas come back.
// A bag the server's record just wrote (apply.h) with the container unchanged is taken as it is, not sent.
void watch(::Ctx* c, uint64_t screen) {
    const uint32_t kind = guest::rd<uint8_t>(screen + L::kContainerScreenKind), type = guest::rd<uint8_t>(screen + L::kContainerScreenType),
                   id = guest::rd<uint16_t>(screen + L::kContainerScreenId);
    if (kind == L::kCommitKindBag || kind == L::kCommitKindBag2 || kind == L::kCommitKindNone) return;   // the bag screen: bag orders (cuts.h)
    const auto now = std::chrono::steady_clock::now();
    const bool fresh = !g_watch.have || g_watch.screen != screen || g_watch.kind != kind || g_watch.type != type || g_watch.id != id ||
                       now - g_watch.seen > std::chrono::duration<double>(kReopenSeconds);
    g_watch.seen = now;
    if (!fresh && ++g_watch.calls % kWatchFrames) return;
    const bool held = guest::ok(g_base + L::kItemTempFlag, 1) && guest::rd<uint8_t>(g_base + L::kItemTempFlag);
    if (held && fresh) return;
    container::Slice sl;
    bag::Contents b;
    if (!container::slice(c, g_base, kind, type, id, &sl) || !bag::read(g_base, &b)) {
        if (fresh)
            NXLOG_W(kTag, "menu cuts: container screen (kind %u type %u id %u) without a slice here (store 0x%llx, first %u, count %u) or a bag: "
                          "not watched", kind, type, id, static_cast<unsigned long long>(sl.store), sl.first, sl.count);
        g_watch.have = false;
        return;
    }
    std::vector<proto::BagSlot> slots = container::read(sl);
    if (held) {   // the screen works on staged copies; its commit writes them back over the live slots
        if (slots != g_watch.slots && ++g_remote_held <= 50)
            NXLOG_W(kTag, "menu cuts: container screen (type %u id %u): the container changed while an item is held here (%d -> %d stacks): the "
                          "screen's staged copy is older; its commit will be checked against the server's totals (%llu)",
                    type, id, bag::used(g_watch.slots), bag::used(slots), static_cast<unsigned long long>(g_remote_held));
        return;
    }
    if (fresh) {
        g_watch = Watch{true, screen, kind, type, id, now, 0, b.slots, slots};
        NXLOG_I(kTag, "menu cuts: container screen open: kind %u type %u id %u, slice %u + %u (%d stacks), bag %d stacks: watched", kind, type, id,
                sl.first, sl.count, bag::used(slots), bag::used(b.slots));
        return;
    }
    if (slots == g_watch.slots && b.slots == g_watch.bag) return;
    // The server's change (another player's move, or the echo of an earlier one of ours): the live slice is what the server last wrote
    // here. Before this it went back to the server as this player's own move, and the open screen never showed it (#1275).
    std::vector<proto::BagSlot> theirs;
    if (slots != g_watch.slots && server_slots(sl, &theirs) && theirs == slots) {
        const uint32_t state = guest::rd<uint32_t>(screen + L::kContainerScreenState);
        ++g_remote;
        const bool browsing = state == L::kContainerBrowsing;
        std::vector<proto::BagSlot> bag_record;
        const bool bag_ok = b.slots == g_watch.bag || (apply::server_bag(&bag_record) && bag_record == b.slots);
        const bool can = browsing && bag_ok && (guest::call(c, g_base + L::kContainerScreenCanAct, screen) & 1);
        NXLOG_I(kTag, "menu cuts: container screen (type %u id %u): the server's contents came in (%d -> %d stacks, bag %s, screen state %u): %s (%llu)",
                type, id, bag::used(g_watch.slots), bag::used(slots), b.slots == g_watch.bag ? "unchanged" : bag_ok ? "the server's record" : "moved here too",
                state, can ? "taken, screen refreshed" : !bag_ok ? "the bag moved here too: sent as a move next call" : "taken at the next browsing frame",
                static_cast<unsigned long long>(g_remote));
        if (!can) {
            if (!bag_ok) {
                g_watch.slots = std::move(slots);   // the container is the server's; the bag change is the move sent next call
            }
            return;
        }
        g_watch.slots = std::move(slots);
        g_watch.bag = std::move(b.slots);
        guest::call(c, g_base + L::kContainerScreenRefresh, screen);
        return;
    }
    std::vector<proto::BagSlot> record;
    if (slots == g_watch.slots && apply::server_bag(&record) && record == b.slots) {
        g_watch.bag = b.slots;
        NXLOG_I(kTag, "menu cuts: container screen: the bag became the server's record (%d stacks), the container is unchanged: taken, not sent",
                bag::used(b.slots));
        return;
    }
    proto::Intent in;
    in.type = proto::IntentType::Container;
    in.menu[0] = kind;
    in.menu[1] = type;
    in.menu[2] = id;
    in.menu[3] = L::kCommitKindBag;
    in.slots = slots;
    in.bag = b.slots;
    ++g_moves;
    NXLOG_I(kTag, "menu cuts: container screen move: kind %u type %u id %u, container %d -> %d stacks, bag %d -> %d stacks: sent as a Container "
                  "intent (%llu)",
            kind, type, id, bag::used(g_watch.slots), bag::used(slots), bag::used(g_watch.bag), bag::used(b.slots), static_cast<unsigned long long>(g_moves));
    g_watch.slots = std::move(slots);
    g_watch.bag = std::move(b.slots);
    queue(std::move(in));
}

int on_container_screen(::Ctx* c, uint64_t, void*) {
    if (g_base && !apply::applying() && guest::ok(c->x[0], L::kContainerScreenKind + 1)) watch(c, c->x[0]);
    return 0;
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
    hooks.add_entry(base + L::kContainerScreenFrame, &on_container_screen);
    hooks.add_entry(base + L::kBagGiveFunnel, &on_give);
    NXLOG_I(kTag, "menu cuts: on (shop buy and challenge claim go to the server; the open container screen's moves are sent as they happen)");
}

void remove() {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_base)
        NXLOG_I(kTag, "menu cuts: off: %llu buys, %llu claims, %llu container moves sent", static_cast<unsigned long long>(g_buys),
                static_cast<unsigned long long>(g_claims), static_cast<unsigned long long>(g_moves));
    g_out.clear();
    g_watch = Watch{};
    g_base = 0;
}

std::vector<proto::Intent> take() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<proto::Intent> v;
    v.swap(g_out);
    return v;
}

}  // namespace nxrt::games::pkp::world::client::menu_cuts
