// SPDX-License-Identifier: GPL-3.0-or-later
// World server: building kits and construction tracking (pkp_world_building.h).
#include "world/server/pkp_world_building.h"

#include <array>
#include <cstdio>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/server/pkp_world_tunnel.h"

namespace nxrt::games::pkp::world::server::building {
namespace {

using proto::kTag;
namespace L = layout;
constexpr uint32_t kWatchEveryFrames = 30;   // 1 Hz at 30 ticks/s
constexpr uint64_t kClosingDeadlineNs = 30000000000ull;   // the player's game sends the closing request right after the job's yes
constexpr int8_t kBuildLastUnstarted = 1;                  // states 0 and 1: placed, no work yet
constexpr uint64_t kSessionDeadlineNs = 30000000000ull;    // construction does not wait longer for the server's session

struct RecSnap {
    bool active = false;
    uint16_t x = 0, y = 0, z = 0;
    uint16_t worker = 0;
    int8_t state = -1;
    uint8_t step = 0;
    uint8_t working = 0;
};

// A job the game said yes to, until the closing request that starts the work is answered.
struct Start {
    uint32_t cell = 0;
    unsigned slot = 0;
    uint64_t since_ns = 0;
};

struct State {
    uint64_t base = 0;
    uint32_t frames = 0;
    std::vector<Start> starts;
    uint64_t held_since_ns = 0;   // construction waits for the session since then, 0: it does not wait
    uint64_t held_steps = 0;
    uint64_t held_seen = 0;       // held_steps at the last frame
    bool held_too_long = false;
    std::array<RecSnap, L::kBuildRecordCount> recs{};
};

State& st() {
    static State s;
    return s;
}

// The active build record of the kit at this cell, 0 if there is none.
uint64_t record_at(uint64_t base, uint32_t cell) {
    const uint64_t root = base ? guest::deref(base + L::kSaveRoot) : 0;
    if (!root || !guest::ok(root + L::kBuildRecords, uint64_t{L::kBuildRecordCount} * L::kBuildRecordSize)) return 0;
    for (uint32_t i = 0; i < L::kBuildRecordCount; ++i) {
        const uint64_t rec = root + L::kBuildRecords + uint64_t{i} * L::kBuildRecordSize;
        if ((guest::rd<uint8_t>(rec + L::kBuildRecordActive) & 1) && guest::rd<uint16_t>(rec) == (cell & 0xfffu) &&
            guest::rd<uint16_t>(rec + 2) == ((cell >> 12) & 0xffu) && guest::rd<uint16_t>(rec + 4) == cell >> 20)
            return rec;
    }
    return 0;
}

bool forget_start(uint32_t cell) {
    return std::erase_if(st().starts, [&](const Start& s) { return s.cell == cell; }) != 0;
}

void log_job(unsigned slot, uint64_t msg, const char* what) {
    const uint32_t cell = guest::rd<uint32_t>(msg + L::kNpcTaskCell);
    const uint64_t rec = record_at(st().base, cell);
    std::string creatures;
    for (uint32_t i = 0; i < L::kNpcTaskCreatureMax; ++i) {
        const uint16_t id = guest::rd<uint16_t>(msg + L::kNpcTaskCreatures + i * 2);
        if (!id) continue;
        char one[8];
        std::snprintf(one, sizeof one, " 0x%x", id);
        creatures += one;
    }
    NXLOG_I(kTag, "building job: slot %u, kit at (%u,%u,%u), step %u, creatures%s: %s; record state %d, worker %u", slot, cell & 0xfffu,
            (cell >> 12) & 0xffu, cell >> 20, guest::rd<uint32_t>(msg + L::kNpcTaskStep), creatures.empty() ? " none" : creatures.c_str(), what,
            rec ? int(guest::rd<int8_t>(rec + L::kBuildRecordState)) : -1, rec ? unsigned(guest::rd<uint16_t>(rec + L::kBuildRecordWorker)) : 0u);
}

// The game's construction step of one building: s0 the frame's time, x0 the building.
int on_construction_step(::Ctx* c, uint64_t, void*) {
    if (tunnel::active()) return 0;
    State& s = st();
    const uint64_t now = qpc::now_ns();
    if (!s.held_since_ns) {
        s.held_since_ns = now;
        s.held_steps = s.held_seen = 0;
        s.held_too_long = false;
        const uint64_t obj = c->x[0];
        NXLOG_I(kTag, "building: construction waits for the server's session (first: object %u, %u, %u)",
                guest::ok(obj + L::kBuildObjKey, 6) ? unsigned(guest::rd<uint16_t>(obj + L::kBuildObjKey)) : 0u,
                guest::ok(obj + L::kBuildObjKey, 6) ? unsigned(guest::rd<uint16_t>(obj + L::kBuildObjKey + 2)) : 0u,
                guest::ok(obj + L::kBuildObjKey, 6) ? unsigned(guest::rd<uint16_t>(obj + L::kBuildObjKey + 4)) : 0u);
    }
    if (now - s.held_since_ns < kSessionDeadlineNs) {
        ++s.held_steps;
        return 1;
    }
    if (!s.held_too_long)
        NXLOG_W(kTag, "building: the server's session did not open within %.0f s: construction goes on without it, a house may miss a row of blocks",
                static_cast<double>(kSessionDeadlineNs) / 1e9);
    s.held_too_long = true;
    return 0;
}

void session_wait_ends(bool stage_up) {
    State& s = st();
    if (!s.held_since_ns) return;
    const bool still_asking = s.held_steps != s.held_seen;
    s.held_seen = s.held_steps;
    if (!tunnel::active() && (stage_up || still_asking)) return;   // an area on its way in or out may still take steps
    NXLOG_I(kTag, "building: construction waited %.2f s for the server's session (%llu steps held back): %s",
            static_cast<double>(qpc::now_ns() - s.held_since_ns) / 1e9, static_cast<unsigned long long>(s.held_steps),
            tunnel::active() ? "it is open, construction goes on" : "the area was left");
    s.held_since_ns = 0;
}

}  // namespace

void granted(uint64_t base, unsigned slot, uint32_t cell) {
    const uint64_t rec = record_at(base, cell);
    if (!rec) return;
    const uint8_t before = guest::rd<uint8_t>(rec + L::kBuildRecordMarks);
    if (!(before & L::kBuildUnopened)) return;
    const uint8_t after = before & static_cast<uint8_t>(~L::kBuildUnopened);
    guest::wr<uint8_t>(rec + L::kBuildRecordMarks, after);
    NXLOG_I(kTag, "building: slot %u opens the kit at (%u,%u,%u): it counts as opened in the world's save, marks %02x -> %02x", slot, cell & 0xfffu,
            (cell >> 12) & 0xffu, cell >> 20, unsigned(before), unsigned(after));
}

void job_asked(unsigned slot, uint64_t msg) { log_job(slot, msg, "asked"); }

void job_answered(unsigned slot, uint64_t msg, bool accepted) {
    log_job(slot, msg, accepted ? "the game said yes" : "the game said no");
    if (!accepted) return;
    const uint32_t cell = guest::rd<uint32_t>(msg + L::kNpcTaskCell);
    forget_start(cell);   // who asks last has the kit
    if (guest::rd<uint32_t>(msg + L::kNpcTaskStep) == L::kNpcTaskStart) st().starts.push_back({cell, slot, qpc::now_ns()});
}

void closing_accepted(uint32_t cell) { forget_start(cell); }

void closing_refused(::Ctx* c, uint64_t base, unsigned slot, uint32_t cell) {
    const bool had_job = forget_start(cell);
    const uint64_t rec = L::kBuildSetState ? record_at(base, cell) : 0;
    if (!rec) return;
    const uint64_t sp = guest::scratch(c, 0x400), key = sp + 0x200;
    guest::wr<uint32_t>(key, guest::rd<uint32_t>(rec));
    guest::wr<uint16_t>(key + 4, guest::rd<uint16_t>(rec + 4));
    const uint64_t obj = guest::call(c, base + L::kPlacedObjectByKey, key, 0, 0, 0, 0, sp);
    const uint64_t vt = guest::ok(obj, L::kBuildSlot + 1) ? guest::rd<uint64_t>(obj) : 0;
    if (vt != base + L::kBuildClass0 && vt != base + L::kBuildClass1 && vt != base + L::kBuildClass2) {
        NXLOG_W(kTag, "building: slot %u's kit at %08x was refused, but no building stands there: its state is not sent again", slot, cell);
        return;
    }
    const int8_t state = guest::rd<int8_t>(obj + L::kBuildState);
    if (had_job && state >= 0 && state <= kBuildLastUnstarted) {
        guest::call(c, base + L::kBuildLetGo, obj, 0, 0, 0, 0, sp);
        NXLOG_I(kTag, "building: slot %u's start at %08x did not happen: its creatures are let go", slot, cell);
    }
    guest::call(c, base + L::kBuildSetState, obj, static_cast<uint8_t>(state), 0xff, 1, 0, sp);
    NXLOG_I(kTag, "building: slot %u's kit at %08x was refused: state %d sent to every player again", slot, cell, int(state));
}

void start(uint64_t main_base) {
    State& s = st();
    s = State{};
    s.base = main_base;
    NXLOG_I(kTag, "building: server on (watching %u build records)",
            L::kBuildRecordCount);
}

void install(HookSet& hooks, uint64_t main_base) { hooks.add_entry(main_base + L::kBuildTick7, &on_construction_step); }

void stop() {
    State& s = st();
    s.base = 0;
    s.starts.clear();
    s.held_since_ns = 0;
}

void game_frame(::Ctx* c, bool stage_up) {
    State& s = st();
    if (!stage_up) s.starts.clear();   // the kits are gone with their area
    session_wait_ends(stage_up);
    if (!s.base || !stage_up || (++s.frames % kWatchEveryFrames) != 0) return;
    const uint64_t now = qpc::now_ns();
    for (const Start& p : std::vector<Start>(s.starts)) {
        if (now - p.since_ns < kClosingDeadlineNs) continue;
        NXLOG_W(kTag, "building: slot %u got creatures for the kit at %08x, but its closing request did not come within %.0f s", p.slot, p.cell,
                static_cast<double>(kClosingDeadlineNs) / 1e9);
        closing_refused(c, s.base, p.slot, p.cell);
    }
    const uint64_t root = guest::deref(s.base + L::kSaveRoot);
    if (!root || !guest::ok(root + L::kBuildRecords, uint64_t{L::kBuildRecordCount} * L::kBuildRecordSize)) return;
    for (uint32_t i = 0; i < L::kBuildRecordCount; ++i) {
        const uint64_t rec = root + L::kBuildRecords + uint64_t{i} * L::kBuildRecordSize;
        RecSnap cur;
        cur.active = (guest::rd<uint8_t>(rec + L::kBuildRecordActive) & 1) != 0;
        if (cur.active) {
            cur.x = guest::rd<uint16_t>(rec + 0);
            cur.y = guest::rd<uint16_t>(rec + 2);
            cur.z = guest::rd<uint16_t>(rec + 4);
            cur.worker = guest::rd<uint16_t>(rec + L::kBuildRecordWorker);
            cur.state = guest::rd<int8_t>(rec + L::kBuildRecordState);
            cur.step = guest::rd<uint8_t>(rec + L::kBuildRecordStep);
            cur.working = guest::rd<uint8_t>(rec + L::kBuildRecordWorking);
        }
        const RecSnap& prev = s.recs[i];
        if (cur.active != prev.active || cur.state != prev.state || cur.step != prev.step || cur.worker != prev.worker ||
            cur.working != prev.working) {
            if (cur.active)
                NXLOG_I(kTag, "building watch: slot %u (%u,%u,%u) state %d -> %d, step %u -> %u, worker %u (at_work=%u)",
                        i, cur.x, cur.y, cur.z, static_cast<int>(prev.state), static_cast<int>(cur.state),
                        static_cast<unsigned>(prev.step), static_cast<unsigned>(cur.step),
                        static_cast<unsigned>(cur.worker), static_cast<unsigned>(cur.working));
            else if (prev.active)
                NXLOG_I(kTag, "building watch: slot %u (%u,%u,%u) cleared (was state %d)", i, prev.x, prev.y, prev.z,
                        static_cast<int>(prev.state));
            s.recs[i] = cur;
        }
    }
}

}  // namespace nxrt::games::pkp::world::server::building
