// SPDX-License-Identifier: GPL-3.0-or-later
// World client: building kit cuts and live object sync (pkp_world_building_cuts.h).
#include "world/client/pkp_world_building_cuts.h"

#include <atomic>
#include <cstring>
#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_hook_set.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_bag.h"

namespace nxrt::games::pkp::world::client::building_cuts {
namespace {

using proto::kTag;
namespace L = layout;
constexpr uint64_t kScratchRoom = 0x10000;
constexpr uint32_t kSyncEveryFrames = 10;

uint64_t g_base = 0;
std::atomic<bool> g_logic_off{false};
std::mutex g_mu;
std::vector<proto::Intent> g_out;
uint32_t g_seq = 0;
uint32_t g_frames = 0;
uint64_t g_starts = 0, g_recalls = 0, g_completes = 0, g_syncs = 0;
std::atomic<uint64_t> g_skip_tick7{0}, g_skip_tick8{0};

void queue(proto::Intent in) {
    std::lock_guard<std::mutex> lk(g_mu);
    in.seq = kSeqBase + ++g_seq;
    g_out.push_back(std::move(in));
}

bool read_obj_key(uint64_t obj, int16_t out[3]) {
    if (!guest::ok(obj, L::kBuildSlot + 1)) return false;
    out[0] = static_cast<int16_t>(guest::rd<uint16_t>(obj + L::kBuildObjKey + 0));
    out[1] = static_cast<int16_t>(guest::rd<uint16_t>(obj + L::kBuildObjKey + 2));
    out[2] = static_cast<int16_t>(guest::rd<uint16_t>(obj + L::kBuildObjKey + 4));
    return true;
}

bool is_building_vt(uint64_t vt) {
    return vt == g_base + L::kBuildClass0 || vt == g_base + L::kBuildClass1 || vt == g_base + L::kBuildClass2;
}

uint64_t vt_fn(uint64_t obj, uint64_t slot_off) {
    if (!guest::ok(obj, 8)) return 0;
    const uint64_t vt = guest::rd<uint64_t>(obj);
    if (!is_building_vt(vt) || !guest::ok(vt + slot_off, 8)) return 0;
    return guest::rd<uint64_t>(vt + slot_off);
}

// Entry hook on kBuildKitStart (0x85b430): polled while the kit screen is open.
int on_kit_start(::Ctx* c, uint64_t, void*) {
    if (!g_base || !g_logic_off.load(std::memory_order_relaxed)) return 0;
    const uint64_t obj = c->x[0];
    int16_t key[3] = {};
    if (!read_obj_key(obj, key)) return 0;

    const uint64_t sp = guest::scratch(c, kScratchRoom);
    if (!(guest::call(c, g_base + L::kBuildKitScreenDone, 0, 0, 0, 0, 0, sp) & 1)) return 0;
    if (!(guest::call(c, g_base + L::kBuildKitScreenStarted, 0, 0, 0, 0, 0, sp) & 1)) {
        NXLOG_I(kTag, "building cuts: kit (%d,%d,%d) screen cancelled locally", key[0], key[1], key[2]);
        return 0;   // let the game close the screen and restore +0x52
    }

    const uint8_t before = guest::rd<uint8_t>(obj + L::kBuildBeforeScreen);
    bag::Contents b;
    const bool have_bag = bag::read(g_base, &b);

    // Close the local screen UI and revert to the pre-screen state until the server's build record delta arrives.
    if (const uint64_t close_fn = vt_fn(obj, L::kBuildVtScreenClose)) guest::call(c, close_fn, obj, 0, 0, 0, 0, sp);
    if (const uint64_t set_fn = vt_fn(obj, L::kBuildVtSetState)) guest::call(c, set_fn, obj, before, 0xff, 1, 0, sp);

    proto::Intent in;
    in.type = proto::IntentType::BuildKit;
    in.cell[0] = key[0];
    in.cell[1] = key[1];
    in.cell[2] = key[2];
    in.menu[0] = static_cast<uint32_t>(proto::BuildAction::Start);
    if (have_bag) in.bag = std::move(b.slots);
    ++g_starts;
    NXLOG_I(kTag, "building cuts: kit (%d,%d,%d) Start deposit cut (%d bag stacks, reverted to state %u): sent BuildKit::Start (%llu)",
            key[0], key[1], key[2], have_bag ? bag::used(in.bag) : -1, static_cast<unsigned>(before),
            static_cast<unsigned long long>(g_starts));
    queue(std::move(in));
    return 1;
}

int on_recall(::Ctx* c, uint64_t, void*) {
    if (!g_base || !g_logic_off.load(std::memory_order_relaxed)) return 0;
    const uint64_t obj = c->x[0];
    int16_t key[3] = {};
    if (!read_obj_key(obj, key)) return 0;
    proto::Intent in;
    in.type = proto::IntentType::BuildKit;
    in.cell[0] = key[0];
    in.cell[1] = key[1];
    in.cell[2] = key[2];
    in.menu[0] = static_cast<uint32_t>(proto::BuildAction::Recall);
    ++g_recalls;
    NXLOG_I(kTag, "building cuts: kit (%d,%d,%d) state-9 worker recall press cut: sent BuildKit::Recall (%llu)",
            key[0], key[1], key[2], static_cast<unsigned long long>(g_recalls));
    queue(std::move(in));
    return 1;
}

int on_complete(::Ctx* c, uint64_t, void*) {
    if (!g_base || !g_logic_off.load(std::memory_order_relaxed)) return 0;
    const uint64_t obj = c->x[0];
    int16_t key[3] = {};
    if (!read_obj_key(obj, key)) return 0;
    proto::Intent in;
    in.type = proto::IntentType::BuildKit;
    in.cell[0] = key[0];
    in.cell[1] = key[1];
    in.cell[2] = key[2];
    in.menu[0] = static_cast<uint32_t>(proto::BuildAction::Complete);
    ++g_completes;
    NXLOG_I(kTag, "building cuts: kit (%d,%d,%d) state-9 completion press cut: sent BuildKit::Complete (%llu)",
            key[0], key[1], key[2], static_cast<unsigned long long>(g_completes));
    queue(std::move(in));
    return 1;
}

template <std::atomic<uint64_t>* Count>
int on_skip_tick(::Ctx*, uint64_t, void*) {
    if (!g_logic_off.load(std::memory_order_relaxed)) return 0;
    Count->fetch_add(1, std::memory_order_relaxed);
    return 1;
}

// Reconcile live building objects on the client with the shared build records (R + kBuildRecords) written by FieldDelta.
void sync_from_records(::Ctx* c) {
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    if (!root || !guest::ok(root + L::kBuildRecords, uint64_t{L::kBuildRecordCount} * L::kBuildRecordSize)) return;
    const uint64_t sp = guest::scratch(c, kScratchRoom);
    const uint64_t key_buf = sp + 0x100;
    for (uint32_t i = 0; i < L::kBuildRecordCount; ++i) {
        const uint64_t rec = root + L::kBuildRecords + uint64_t{i} * L::kBuildRecordSize;
        if (!(guest::rd<uint8_t>(rec + L::kBuildRecordActive) & 1)) continue;
        const uint16_t kx = guest::rd<uint16_t>(rec + 0);
        const uint16_t ky = guest::rd<uint16_t>(rec + 2);
        const uint16_t kz = guest::rd<uint16_t>(rec + 4);
        if (!kx && !ky && !kz) continue;
        guest::wr<uint16_t>(key_buf + 0, kx);
        guest::wr<uint16_t>(key_buf + 2, ky);
        guest::wr<uint16_t>(key_buf + 4, kz);
        const uint64_t obj = guest::call(c, g_base + L::kPlacedObjectByKey, key_buf, 0, 0, 0, 0, sp);
        if (!obj || !guest::ok(obj, L::kBuildSlot + 1)) continue;
        const uint64_t set_fn = vt_fn(obj, L::kBuildVtSetState);
        if (!set_fn) continue;
        const int8_t rec_state = guest::rd<int8_t>(rec + L::kBuildRecordState);
        const uint8_t rec_step = guest::rd<uint8_t>(rec + L::kBuildRecordStep);
        const int8_t obj_state = guest::rd<int8_t>(obj + L::kBuildState);
        const uint8_t obj_step = guest::rd<uint8_t>(obj + L::kBuildStep);
        // Do not clobber an open local kit screen (state 3) while the server is still pre-start (< 6).
        if (obj_state == 3 && rec_state < 6) continue;
        if (rec_state >= 0 && obj_state != rec_state) {
            guest::call(c, set_fn, obj, static_cast<uint8_t>(rec_state), 0xff, 1, 0, sp);
            ++g_syncs;
            NXLOG_I(kTag, "building cuts: synced building slot %u (%u,%u,%u) state %d -> %d (step %u -> %u)",
                    i, kx, ky, kz, static_cast<int>(obj_state), static_cast<int>(rec_state),
                    static_cast<unsigned>(obj_step), static_cast<unsigned>(rec_step));
        }
        if (obj_step != rec_step) {
            guest::wr<uint8_t>(obj + L::kBuildStep, rec_step);
            if (obj_state == rec_state)
                NXLOG_I(kTag, "building cuts: synced building slot %u (%u,%u,%u) scaffold step %u -> %u (state %d)",
                        i, kx, ky, kz, static_cast<unsigned>(obj_step), static_cast<unsigned>(rec_step),
                        static_cast<int>(rec_state));
        }
    }
}

}  // namespace

void install(HookSet& hooks, uint64_t main_base) {
    g_base = main_base;
    g_logic_off.store(false, std::memory_order_relaxed);
    g_frames = 0;
    g_starts = g_recalls = g_completes = g_syncs = 0;
    g_skip_tick7 = g_skip_tick8 = 0;
    hooks.add_entry(main_base + L::kBuildKitStart, &on_kit_start);
    hooks.add_entry(main_base + L::kBuildRecall, &on_recall);
    hooks.add_entry(main_base + L::kBuildComplete, &on_complete);
    hooks.add_entry(main_base + L::kBuildTick7, &on_skip_tick<&g_skip_tick7>);
    hooks.add_entry(main_base + L::kBuildTick8, &on_skip_tick<&g_skip_tick8>);
    NXLOG_I(kTag, "building cuts: on (kit deposit/recall/complete sent to server; construction ticks 0x86adb0/0x86b3e0 off on client; live objects sync from build records)");
}

void remove() {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_base)
        NXLOG_I(kTag, "building cuts: off (%llu starts, %llu recalls, %llu completes sent; %llu live syncs; skipped tick7=%llu tick8=%llu)",
                static_cast<unsigned long long>(g_starts), static_cast<unsigned long long>(g_recalls),
                static_cast<unsigned long long>(g_completes), static_cast<unsigned long long>(g_syncs),
                static_cast<unsigned long long>(g_skip_tick7.load()), static_cast<unsigned long long>(g_skip_tick8.load()));
    g_out.clear();
    g_logic_off.store(false, std::memory_order_relaxed);
    g_base = 0;
}

void game_frame(::Ctx* c, bool stage_up, bool logic_off) {
    g_logic_off.store(logic_off, std::memory_order_relaxed);
    if (!g_base || !stage_up || !logic_off) return;
    if (++g_frames % kSyncEveryFrames == 0) sync_from_records(c);
}

std::vector<proto::Intent> take() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<proto::Intent> out;
    out.swap(g_out);
    return out;
}

}  // namespace nxrt::games::pkp::world::client::building_cuts
