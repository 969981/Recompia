// SPDX-License-Identifier: GPL-3.0-or-later
// World client: area travel (pkp_world_travel.h).
#include "world/client/pkp_world_travel.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>

#include "core/pkp_hook_set.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/notices.h"
#include "nxrt/services_api.h"
#include "world/client/pkp_world_apply.h"
#include "world/client/pkp_world_own_player.h"
#include "world/client/pkp_world_replica.h"
#include "world/client/pkp_world_travel_prompt.h"
#include "world/shared/pkp_world_dream.h"
#include "world/shared/pkp_world_trip.h"

namespace nxrt::games::pkp::world::client::travel {
namespace {

using proto::kTag;
namespace L = layout;
namespace fsapi = nxrt::services::fsapi;
constexpr const char* kNotice = "world.travel";

enum class Phase : uint8_t { Idle, Begun, Filing, Moving, Arrived };

uint64_t g_base = 0;
std::mutex g_mu;
// shared (g_mu)
std::vector<proto::Travel> g_out;
Phase g_phase = Phase::Idle;
uint32_t g_id = 0;
proto::Travel g_move;         // the move as the server sent it (Begin / Go)
double g_phase_s = 0;
bool g_has_pending_dream = false;
dream::State g_pending_dream;
std::atomic<bool> g_holding{false};
// game thread
trip::Move g_last_cut;
double g_last_cut_s = -1e9;
bool g_saw_down = false;
std::string g_wait_why;   // the last "waits to file" reason logged (a line per change)
uint64_t g_refused = 0;

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

void set_phase(Phase p) {   // under g_mu
    g_phase = p;
    g_phase_s = now_s();
}

void give_up(const std::string& why) {   // under g_mu
    NXLOG_E(kTag, "client travel %u: %s: the client stops waiting (positions go out again); the server's own deadline decides the session",
            g_id, why.c_str());
    notices::post(kNotice, "Travel failed: " + why, 8.0);
    set_phase(Phase::Idle);
    g_holding = false;
    replica::on_travel(false);
}

bool same(const trip::Move& a, const trip::Move& b) { return a.filer == b.filer && a.stage == b.stage && a.index == b.index; }

// A cut press: sent as a Request unless the same one went out within kAskAgainSeconds (a trigger stood in fires every frame).
void request(const trip::Move& m, proto::TravelReason reason, const char* what) {
    const double t = now_s();
    if (same(m, g_last_cut) && t - g_last_cut_s < kAskAgainSeconds) return;
    g_last_cut = m;
    g_last_cut_s = t;
    proto::Travel r;
    r.type = proto::TravelType::Request;
    r.reason = reason;
    r.filer = m.filer == trip::Filer::ByIndex ? 2 : 1;
    r.stage = m.stage;
    r.index = m.index;
    std::memcpy(r.w, m.w, sizeof r.w);
    NXLOG_I(kTag, "client travel: %s cut (%s, from stage %d): asked of the server", what, trip::describe(m).c_str(), trip::stage(g_base));
    notices::post(kNotice, "Asking the others to travel to area " + std::to_string(m.stage) + "...", 6.0);
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.push_back(r);
}

// The map page's departure by event (x1 the event, x3 the stage): plain and online departures are cut, other events go on.
int on_depart_event(::Ctx* c, uint64_t, void*) {
    const uint32_t ev = static_cast<uint32_t>(c->x[1]);
    if (!g_base || (ev != L::kDepartPlain && ev != L::kDepartOnline)) return 0;
    trip::Move m;
    m.stage = static_cast<uint8_t>(c->x[3]);
    m.w[1] = 1;  // H11: map trips ask for home arrival; trip::file keeps w3=1 if R+0xa316a0 has a home, else clears to 0
    if (m.stage == L::kStageCloudIsland || m.stage < 1 || m.stage > trip::kMaxStage) return 0;
    request(m, proto::TravelReason::Map, ev == L::kDepartPlain ? "map departure (event 0xeb1)" : "map departure (event 0xed8)");
    return 1;
}

int on_depart_follower(::Ctx* c, uint64_t addr, void*) {
    if (!g_base) return 0;
    trip::Move m;
    m.stage = static_cast<uint8_t>(addr == g_base + L::kDepartFollower ? c->x[3] : c->x[2]);
    m.w[1] = 1;  // H11: map trips ask for home arrival; trip::file keeps w3=1 if R+0xa316a0 has a home, else clears to 0
    if (m.stage == L::kStageCloudIsland || m.stage < 1 || m.stage > trip::kMaxStage) return 0;
    request(m, proto::TravelReason::Map, "map departure with a follower");
    return 1;
}

// An area gate's entry (x0 the trigger): cut when it leads somewhere (x0 = 0, as a refused entry), sent as a move by index.
int on_gate_entry(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    if (g_holding) {
        c->x[0] = 0;
        return 1;
    }
    uint32_t index = 0xff;
    const uint8_t stage = trip::gate_stage(c, g_base, c->x[0], &index);
    if (!stage || stage == L::kStageCloudIsland) return 0;
    trip::Move m;
    m.filer = trip::Filer::ByIndex;
    m.index = index;
    m.stage = stage;
    request(m, proto::TravelReason::Gate, "area gate entry");
    c->x[0] = 0;
    return 1;
}

// H8: cut Dream Island enter / leave on the client and send as a travel Request.
int on_dream_enter(::Ctx* c, uint64_t, void*) {
    if (!g_base || dream::replaying()) return 0;
    dream::State ds;
    ds.seed = static_cast<uint32_t>(c->x[2]);
    ds.theme = static_cast<uint16_t>(c->x[3]);
    ds.themed = static_cast<uint8_t>(c->x[4] & 1);
    ds.param = static_cast<uint16_t>(c->x[5]);
    ds.scale = c->v[0].f[0] > 0.0f ? c->v[0].f[0] : 1.0f;
    trip::Move m;
    m.stage = L::kStageDreamOffline;
    m.w[2] = 1;
    const double t = now_s();
    if (same(m, g_last_cut) && t - g_last_cut_s < kAskAgainSeconds) return 1;
    g_last_cut = m;
    g_last_cut_s = t;
    proto::Travel r;
    r.type = proto::TravelType::Request;
    r.reason = proto::TravelReason::DreamEnter;
    r.filer = 1;
    r.stage = L::kStageDreamOffline;
    r.w[2] = 1;
    r.dream_seed = ds.seed;
    r.dream_theme = ds.theme;
    r.dream_themed = ds.themed;
    r.dream_param = ds.param;
    r.dream_scale = ds.scale;
    // return_stage is decided by the server (one source of truth)
    NXLOG_I(kTag, "client dream: kDreamIslandEnter cut (%s): asked of the server", dream::describe(ds).c_str());
    notices::post(kNotice, "Asking the others to go to Dream Island...", 6.0);
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.push_back(std::move(r));
    return 1;
}

int on_dream_leave(::Ctx*, uint64_t, void*) {
    if (!g_base || dream::replaying()) return 0;
    const uint8_t ret = dream::read_return_stage(g_base);
    trip::Move m;
    m.stage = ret;
    m.w[2] = 1;
    const double t = now_s();
    if (same(m, g_last_cut) && t - g_last_cut_s < kAskAgainSeconds) return 1;
    g_last_cut = m;
    g_last_cut_s = t;
    proto::Travel r;
    r.type = proto::TravelType::Request;
    r.reason = proto::TravelReason::DreamLeave;
    r.filer = 1;
    r.stage = ret;
    r.w[2] = 1;
    r.dream_return_stage = ret;
    NXLOG_I(kTag, "client dream: kDreamIslandLeave cut (return stage %u): asked of the server", ret);
    notices::post(kNotice, "Asking the others to leave Dream Island...", 6.0);
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.push_back(std::move(r));
    return 1;
}

int on_filer(::Ctx* c, uint64_t addr, void*) {
    if (!g_base || trip::replaying()) return 0;
    c->x[0] = 0;
    if (++g_refused <= 20 || g_refused % 100 == 0)
        NXLOG_I(kTag, "client travel: the client's game filed a move %s (x1 %llu w2 %llu) from main+0x%llx: refused, the server decides moves "
                      "(refusal %llu)", addr == g_base + L::kMoveByIndex ? "by index" : "by stage", static_cast<unsigned long long>(c->x[1]),
                static_cast<unsigned long long>(c->x[2] & 0xffffffff), static_cast<unsigned long long>(c->x[30] - g_base),
                static_cast<unsigned long long>(g_refused));
    return 1;
}

void send(proto::TravelType type, proto::TravelVote vote = proto::TravelVote::None) {   // under g_mu
    proto::Travel t = g_move;
    t.type = type;
    t.vote = vote;
    t.text.clear();
    t.snapshot.clear();
    g_out.push_back(std::move(t));
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    hooks.add_entry(base + L::kDepartEvent, &on_depart_event);
    hooks.add_entry(base + L::kDepartFollower, &on_depart_follower);
    hooks.add_entry(base + L::kDepartFollower2, &on_depart_follower);
    hooks.add_entry(base + L::kGateEntry, &on_gate_entry);
    hooks.add_entry(base + L::kDreamIslandEnter, &on_dream_enter);
    hooks.add_entry(base + L::kDreamIslandLeave, &on_dream_leave);
    hooks.add_entry(base + L::kMoveByStage, &on_filer);
    hooks.add_entry(base + L::kMoveByIndex, &on_filer);
    trip::install(hooks, base, "client");
}

void remove() {
    g_base = 0;
    trip::reset();
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.clear();
    g_phase = Phase::Idle;
    g_holding = false;
}

bool holding() { return g_holding.load(std::memory_order_acquire); }

std::vector<proto::Travel> take_outgoing() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<proto::Travel> v;
    v.swap(g_out);
    return v;
}

void apply_snapshot_dream(const proto::Snapshot& s) {
    for (const proto::SnapshotFile& f : s.files) {
        if (f.path != dream::kSidecarPath) continue;
        dream::State ds;
        std::string why;
        if (dream::decode_sidecar(f.bytes.data(), f.bytes.size(), &ds, &why)) {
            std::lock_guard<std::mutex> lk(g_mu);
            g_pending_dream = ds;
            g_has_pending_dream = true;
            NXLOG_I(kTag, "client dream: queued %s from join snapshot (%s)", f.path.c_str(), dream::describe(ds).c_str());
        } else {
            NXLOG_W(kTag, "client dream: bad %s in join snapshot: %s", f.path.c_str(), why.c_str());
        }
        return;
    }
}

void on_message(const proto::Travel& t) {
    NXLOG_I(kTag, "client travel: %s for move %u (%s, %s stage %u index %u, asked by %u, dream seed 0x%08x theme %u%s%s)",
            proto::travel_name(t.type), t.id, proto::reason_name(t.reason), t.filer == 2 ? "by index" : "by stage", t.stage, t.index, t.requester,
            t.dream_seed, t.dream_theme, t.text.empty() ? "" : ": ", t.text.c_str());
    std::lock_guard<std::mutex> lk(g_mu);
    switch (t.type) {
        case proto::TravelType::Ask:
            g_move = t;
            g_move.snapshot.clear();
            travel_prompt::open(t.id, t.text, t.stage, t.wait_s, t.reason);
            return;
        case proto::TravelType::Cancel:
            travel_prompt::close("Travel to area " + std::to_string(t.stage) + " is off: " + t.text);
            if (g_phase != Phase::Idle && t.id == g_id) {   // the server could not move: the stream runs again where we are
                set_phase(Phase::Idle);
                g_holding = false;
                replica::on_travel(false);
            }
            return;
        case proto::TravelType::Begin:
            travel_prompt::close("Travelling to area " + std::to_string(t.stage) + "...");
            g_move = t;
            g_id = t.id;
            set_phase(Phase::Begun);
            g_holding = true;
            replica::on_travel(true);
            apply::on_travel();
            own_player::on_travel();
            return;
        case proto::TravelType::Go: {
            if (g_phase != Phase::Begun || t.id != g_id) {
                NXLOG_W(kTag, "client travel: Go for move %u while not waiting for one (phase %u, move %u): dropped", t.id,
                        static_cast<unsigned>(g_phase), g_id);
                return;
            }
            proto::Snapshot s;
            proto::SnapshotSizes sz;
            std::string why;
            if (!proto::decode(t.snapshot.data(), t.snapshot.size(), &s, &sz, &why)) return give_up("the new area's save does not decode: " + why);
            std::vector<fsapi::SaveImageFile> files;
            for (proto::SnapshotFile& f : s.files) {
                if (f.path == dream::kSidecarPath) {
                    dream::State ds;
                    std::string dwhy;
                    if (dream::decode_sidecar(f.bytes.data(), f.bytes.size(), &ds, &dwhy)) {
                        g_pending_dream = ds;
                        g_has_pending_dream = true;
                        NXLOG_I(kTag, "client travel %u: decoded %s (%s)", t.id, f.path.c_str(), dream::describe(ds).c_str());
                    } else {
                        NXLOG_W(kTag, "client travel %u: bad %s: %s", t.id, f.path.c_str(), dwhy.c_str());
                    }
                    continue;
                }
                NXLOG_I(kTag, "client travel: new area's file %s: %zu bytes", f.path.c_str(), f.bytes.size());
                files.push_back({std::move(f.path), std::move(f.bytes)});
            }
            const int saves = fsapi::update_save_images(files);
            NXLOG_I(kTag, "client travel %u: the new area's save (snapshot %u: %zu files, %zu bytes, unpacked in %.1f ms) is in %d save image(s) "
                          "%.1f s after Begin; the move is filed once the stage is up",
                    t.id, s.id, files.size(), sz.raw, sz.ms, saves, now_s() - g_phase_s);
            if (!saves) return give_up("no save image took the new area's files");
            g_move = t;
            g_move.snapshot.clear();
            set_phase(Phase::Filing);
            return;
        }
        case proto::TravelType::Done:
            if (t.id != g_id) return;
            NXLOG_I(kTag, "client travel %u: done (the stream runs again) %.1f s after Ready", t.id, now_s() - g_phase_s);
            notices::post(kNotice, "", 0.0);
            set_phase(Phase::Idle);
            g_holding = false;
            replica::on_travel(false);
            return;
        default:
            NXLOG_I(kTag, "client travel: %s from the server is not a server's message: dropped", proto::travel_name(t.type));
            return;
    }
}

void game_frame(::Ctx* c, bool up) {
    if (!g_base) return;
    uint32_t vid = 0;
    proto::TravelVote v = proto::TravelVote::None;
    if (travel_prompt::poll(&vid, &v)) {
        std::lock_guard<std::mutex> lk(g_mu);
        proto::Travel t = g_move;
        t.id = vid;
        t.type = proto::TravelType::Vote;
        t.vote = v;
        t.text.clear();
        g_out.push_back(std::move(t));
    }
    std::lock_guard<std::mutex> lk(g_mu);
    // H8: apply pending Dream Island memory-only state (from join snapshot or Go) as soon as GM exists.
    if (g_has_pending_dream && trip::game_state(g_base)) {
        dream::apply_memory(g_base, g_pending_dream, "client");
        g_has_pending_dream = false;
    }
    const double t = now_s(), in = t - g_phase_s;
    switch (g_phase) {
        case Phase::Idle: return;
        case Phase::Arrived:
            if (in > kDoneWaitSeconds) give_up("no Done from the server within " + std::to_string(static_cast<int>(kDoneWaitSeconds)) + " s of Ready");
            return;
        case Phase::Begun:
            if (in > kGoWaitSeconds) give_up("no Go from the server within " + std::to_string(static_cast<int>(kGoWaitSeconds)) + " s of Begin");
            return;
        case Phase::Filing: {
            std::string busy;
            if (!up || !trip::idle(g_base, &busy)) {
                if (!up) busy = "the stage is not up";
                if (busy != g_wait_why) {
                    NXLOG_I(kTag, "client travel %u: waits to file (%.2f s in): %s", g_id, in, busy.c_str());
                    g_wait_why = busy;
                }
                if (in > kFileWaitSeconds)
                    give_up("the stage was not ready for a move within " + std::to_string(static_cast<int>(kFileWaitSeconds)) + " s: " + busy);
                return;
            }
            g_wait_why.clear();
            trip::Move m;
            m.filer = g_move.filer == 2 ? trip::Filer::ByIndex : trip::Filer::ByStage;
            m.stage = g_move.stage;
            m.index = g_move.index;
            std::memcpy(m.w, g_move.w, sizeof m.w);
            if (g_move.reason == proto::TravelReason::DreamEnter) {
                // #1270: ensure seed/theme/themed + islandState+0x1dc=1 are in memory before filing stage 0xc (w4=1).
                dream::State ds;
                ds.seed = g_move.dream_seed ? g_move.dream_seed : 1u;
                ds.theme = g_move.dream_theme ? g_move.dream_theme : 1u;
                ds.themed = g_move.dream_themed;
                ds.param = g_move.dream_param;
                ds.scale = g_move.dream_scale > 0.0f ? g_move.dream_scale : 1.0f;
                ds.return_stage = g_move.dream_return_stage ? g_move.dream_return_stage : 1;
                dream::apply_memory(g_base, ds, "client enter");
                dream::set_pending_enter(ds);
                g_has_pending_dream = false;
            } else if (g_move.reason == proto::TravelReason::DreamLeave || dream::active(g_base)) {
                dream::clear_pending_enter();
                dream::clear_phases(g_base);
            }
            if (!trip::visited(g_base, m.stage)) trip::set_visited(g_base, m.stage, "the server's area: the act must read its STGDAT");
            std::string why;
            if (!trip::file(c, g_base, m, &why)) return give_up("the filer did not take the move: " + why);
            g_saw_down = false;
            set_phase(Phase::Moving);
            return;
        }
        case Phase::Moving:
            if (!up) g_saw_down = true;
            if (g_saw_down && up) {
                NXLOG_I(kTag, "client travel %u: stage %d is up %.1f s after the filing (the server's: %u): Ready", g_id, trip::stage(g_base), in,
                        g_move.stage);
                send(proto::TravelType::Ready);
                set_phase(Phase::Arrived);
                return;
            }
            if (in > kMoveSeconds) give_up("no new stage came up within " + std::to_string(static_cast<int>(kMoveSeconds)) + " s of the filing");
            return;
    }
}

}  // namespace nxrt::games::pkp::world::client::travel
