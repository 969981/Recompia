// SPDX-License-Identifier: GPL-3.0-or-later
// World client: own-bag features that run on the client and send their outcome (pkp_world_outcomes.h).
#include "world/client/pkp_world_outcomes.h"

#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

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
uint64_t g_stamp_seen = 0, g_stamp_frames = 0;   // the stamp rally screen: the game frame it last ran, frames seen
bool g_stamp_open = false;
std::vector<uint8_t> g_stamp_sent;                // the card bytes the last stamp outcome carried (or the card at the screen's open)

std::vector<uint8_t> read_stamp() {
    const uint64_t r = guest::deref(g_base + L::kSaveRoot);
    std::vector<uint8_t> v;
    if (!r || !guest::ok(r + L::kStampCard, L::kStampCardEnd - L::kStampCard)) return v;
    v.resize(L::kStampCardEnd - L::kStampCard);
    std::memcpy(v.data(), reinterpret_cast<const void*>(r + L::kStampCard), v.size());
    return v;
}

std::string hex(uint64_t at, size_t n) {
    std::string s;
    char t[4];
    for (size_t i = 0; i < n; ++i) {
        std::snprintf(t, sizeof t, "%02x", guest::rd<uint8_t>(at + i));
        s += t;
    }
    return s;
}

// The stamp rally screen's per-frame update (entry, never skipped): seen; the card and the coins it changes go up from game_frame.
// The stamp rally ran here but its card sat in a shared region (drift put the server's back within ~2 s) and its coins were a local
// money write (the bag record put the old money back): #1275 "can't claim the stamp card in the PC".
int on_stamp_frame(::Ctx*, uint64_t, void*) {
    if (!g_base) return 0;
    ++g_stamp_frames;
    if (!g_stamp_open) {
        g_stamp_sent = read_stamp();
        const uint64_t r = guest::deref(g_base + L::kSaveRoot);
        NXLOG_I(kTag, "outcomes: stamp rally screen open (it runs here; card %s, byte 0x%02x, flags 0x%02x; its card and coins go to the server); "
                      "R+0x741690..0x7416c0 %s",
                g_stamp_sent.empty() ? "unreadable" : "read", g_stamp_sent.empty() ? 0 : g_stamp_sent[0],
                g_stamp_sent.size() > 0xa1 ? g_stamp_sent[0xa1] : 0, r && guest::ok(r + 0x741690, 0x30) ? hex(r + 0x741690, 0x30).c_str() : "-");
    }
    g_stamp_open = true;
    g_stamp_seen = g_frames;
    return 0;
}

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

void send(const bag::Contents& now, proto::OutcomeKind kind, const char* what, std::vector<uint8_t> blob = {}) {
    proto::Intent in;
    in.type = proto::IntentType::Outcome;
    in.menu[0] = static_cast<uint32_t>(kind);
    in.menu[1] = now.money;
    in.menu[2] = g_base_version;
    in.bag = now.slots;
    in.blob = std::move(blob);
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
    g_stamp_open = false;
    g_stamp_seen = g_stamp_frames = 0;
    hooks.add_entry(base + L::kCraftScreenFrame, &on_craft_frame);
    hooks.add_entry(base + L::kStampScreen, &on_stamp_frame);
    NXLOG_I(kTag, "outcomes: crafting and the stamp rally run on this client; their results go to the server as one outcome intent each");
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
    if (g_stamp_open) {
        // Only the coins and the card change here (no items): the money against the record, the card against what went last.
        uint32_t rec_money = 0;
        const bool have_money = apply::server_money(&rec_money);
        std::vector<uint8_t> card = read_stamp();
        const bool card_moved = !card.empty() && card != g_stamp_sent;
        const bool coins_moved = have_money && now.money != rec_money && same && !(g_have_sent && now.money == g_sent.money);
        if (g_have_base && (card_moved || coins_moved)) {
            NXLOG_I(kTag, "outcomes: stamp rally: card %s (byte %u -> %u, flags 0x%02x -> 0x%02x), coins %u here, %u in the record", card_moved ? "changed" : "unchanged",
                    g_stamp_sent.empty() ? 0 : g_stamp_sent[0], card.empty() ? 0 : card[0], g_stamp_sent.size() > 0xa1 ? g_stamp_sent[0xa1] : 0,
                    card.size() > 0xa1 ? card[0xa1] : 0, now.money, rec_money);
            g_stamp_sent = card;
            send(now, proto::OutcomeKind::StampRally, "the stamp rally", card);
        }
        if (g_frames - g_stamp_seen > static_cast<uint64_t>(kSettleFrames)) {
            NXLOG_I(kTag, "outcomes: stamp rally screen closed (%llu frames seen)", static_cast<unsigned long long>(g_stamp_frames));
            g_stamp_open = false;
            g_have_sent = false;
        }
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
