// SPDX-License-Identifier: GPL-3.0-or-later
// World client: own-bag features that run on the client and send their outcome (pkp_world_outcomes.h).
#include "world/client/pkp_world_outcomes.h"

#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/client/pkp_world_apply.h"
#include "world/shared/pkp_world_bag.h"

namespace nxrt::games::pkp::world::client::outcomes {
namespace {

using proto::kTag;
namespace L = layout;

uint64_t g_base = 0;
std::mutex g_mu;
std::vector<proto::Intent> g_out;
uint32_t g_seq = 0;
// game thread
uint64_t g_frames = 0;
uint64_t g_craft_seen = 0;       // the game frame the crafting screen last ran
uint32_t g_craft_state = 0;      // its state then
bool g_craft_open = false;
bool g_have_base = false;
uint32_t g_base_version = 0;     // the record version the next outcome starts from
bag::Contents g_sent;            // the last outcome sent (one result goes once)
bool g_have_sent = false;
uint64_t g_craft_frames = 0, g_results = 0;

// The crafting screen's per frame (entry, never skipped): seen; its state changes are logged.
int on_craft_frame(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    const uint64_t scr = c->x[0];
    if (!guest::ok(scr, L::kCraftScreenState + 4) || guest::rd<uint64_t>(scr) != g_base + L::kCraftScreenVtable) return 0;
    const uint32_t st = guest::rd<uint32_t>(scr + L::kCraftScreenState);
    ++g_craft_frames;
    if (!g_craft_open || st != g_craft_state)
        NXLOG_I(kTag, "outcomes: crafting screen 0x%llx %s state %u (it runs here; its bag result goes to the server)",
                static_cast<unsigned long long>(scr), g_craft_open ? "now in" : "open, in", st);
    g_craft_open = true;
    g_craft_state = st;
    g_craft_seen = g_frames;
    return 0;
}

void send(const bag::Contents& now, proto::OutcomeKind kind, const char* what) {
    proto::Intent in;
    in.type = proto::IntentType::Outcome;
    in.menu[0] = static_cast<uint32_t>(kind);
    in.menu[1] = now.money;
    in.menu[2] = g_base_version;
    in.bag = now.slots;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        in.seq = kSeqBase + ++g_seq;
        g_out.push_back(std::move(in));
    }
    ++g_results;
    NXLOG_I(kTag, "outcomes: %s changed the bag here (%d stacks, money %u): sent to the server from record version %u (%llu outcomes)", what,
            bag::used(now.slots), now.money, g_base_version, static_cast<unsigned long long>(g_results));
    g_sent = now;
    g_have_sent = true;
    ++g_base_version;   // what the server's acceptance makes; a refusal brings the record back and the base follows it again
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    g_frames = g_craft_seen = 0;
    g_craft_open = g_have_sent = g_have_base = false;
    g_craft_frames = g_results = 0;
    hooks.add_entry(base + L::kCraftScreenFrame, &on_craft_frame);
    NXLOG_I(kTag, "outcomes: crafting runs on this client; its bag result goes to the server as one outcome intent");
}

void remove() {
    NXLOG_I(kTag, "outcomes: off (%llu crafting screen frames, %llu outcomes sent)", static_cast<unsigned long long>(g_craft_frames),
            static_cast<unsigned long long>(g_results));
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.clear();
    g_base = 0;
}

void game_frame(::Ctx*, bool up) {
    if (!g_base || !up) return;
    ++g_frames;
    if (g_frames % kCheckFrames) return;
    std::vector<proto::BagSlot> rec;
    uint32_t ver = 0;
    bag::Contents now;
    if (!apply::server_bag(&rec, &ver) || !bag::read(g_base, &now)) return;
    const bool same = bag::same_items(now.slots, rec);
    if (same && (!g_have_base || ver != g_base_version)) {
        g_base_version = ver;   // the bag is the record: the base follows it
        g_have_base = true;
    }
    if (!g_craft_open) return;
    if (!same && g_have_base && !(g_have_sent && now.slots == g_sent.slots && now.money == g_sent.money))
        send(now, proto::OutcomeKind::Craft, "crafting");
    if (g_frames - g_craft_seen > static_cast<uint64_t>(kSettleFrames)) {
        NXLOG_I(kTag, "outcomes: crafting screen closed (%llu frames ago; last state %u)", static_cast<unsigned long long>(g_frames - g_craft_seen),
                g_craft_state);
        g_craft_open = false;
        g_have_sent = false;
    }
}

std::vector<proto::Intent> take() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<proto::Intent> v;
    v.swap(g_out);
    return v;
}

}  // namespace nxrt::games::pkp::world::client::outcomes
