// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: area travel together (pkp_terminal_travel.h).
#include "world/terminal/pkp_terminal_travel.h"

#include <atomic>
#include <cstring>
#include <mutex>
#include <utility>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_hook_set.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "nxrt/services_api.h"
#include "world/client/pkp_world_apply.h"
#include "world/client/pkp_world_own_player.h"
#include "world/client/pkp_world_replica.h"
#include "world/client/pkp_world_shared.h"
#include "world/shared/pkp_world_dream.h"
#include "world/shared/pkp_world_trip.h"
#include "world/terminal/pkp_terminal_habitats.h"
#include "world/terminal/pkp_terminal_input.h"
#include "world/terminal/pkp_terminal_marks.h"
#include "world/terminal/pkp_terminal_notice.h"
#include "world/terminal/pkp_terminal_pp.h"
#include "world/terminal/pkp_terminal_tunnel.h"
#include "world/terminal/pkp_terminal_tunnel_session.h"
#include "world/terminal/pkp_terminal_wall.h"
#include "world/terminal/pkp_terminal_world_items.h"

namespace nxrt::games::pkp::world::terminal::travel {
namespace {

namespace L = layout;
namespace fsapi = nxrt::services::fsapi;
namespace wc = nxrt::games::pkp::world::client;
using proto::kTag;

constexpr double kLogSeconds = 5.0;

uint64_t g_base = 0;
std::atomic<bool> g_holding{false}, g_save_in{false}, g_dream_pending{false};
constexpr uint8_t kVoteDreamEnter = 2, kVoteDreamLeave = 3;   // the kinds of kVoteOpen
std::atomic<uint8_t> g_dream_vote{0};                         // the kind of the Dream Island vote that did not open, 0: none
std::atomic<double> g_dream_vote_s{0.0};
std::mutex g_mu;
// shared (g_mu)
uint32_t g_id = 0, g_snapshot = 0;
trip::Move g_move;
bool g_has_dream = false, g_has_join_dream = false;
dream::State g_dream, g_join_dream;
bool g_filed = false;
double g_began_s = 0;
std::string g_end;
double g_asked_s = 0;   // when the request without an answer yet was made; 0: none
bool g_accepted = false;   // the server took that request; the move starts once it can
std::vector<proto::Travel> g_out;
// game thread
uint32_t g_loads = 0;
double g_log_s = 0;

// The unload step's next state reads the save files, so it waits for the new area's (and for any Dream Island state to be applied).
bool may_unload() {
    return !g_holding.load(std::memory_order_acquire) ||
           (g_save_in.load(std::memory_order_acquire) && !g_dream_pending.load(std::memory_order_acquire));
}

void end_session(const std::string& why) {   // g_mu held
    NXLOG_E(kTag, "travel %u: the session cannot go on: %s", g_id, why.c_str());
    g_has_dream = g_has_join_dream = false;
    g_dream_pending.store(false, std::memory_order_release);
    if (g_end.empty()) g_end = why;
}

void request(const trip::Move& m, proto::TravelReason reason) {
    std::lock_guard<std::mutex> lk(g_mu);
    const double t = qpc::seconds();
    if (g_holding.load(std::memory_order_acquire) || (g_asked_s && t - g_asked_s < kAnswerSeconds)) return;
    g_asked_s = t;
    g_accepted = false;
    proto::Travel r;
    r.type = proto::TravelType::Request;
    r.reason = reason;
    r.filer = static_cast<uint8_t>(m.filer);
    r.stage = m.stage;
    r.index = m.index;
    std::memcpy(r.w, m.w, sizeof r.w);
    g_out.push_back(std::move(r));
    NXLOG_I(kTag, "travel: this player wants to go to %s (%s): the server is asked", trip::describe(m).c_str(), proto::reason_name(reason));
}

// A gate the player walked into, or a move its game filed by itself.
void on_own_move(const trip::Move& m, bool gate) { request(m, gate ? proto::TravelReason::Gate : proto::TravelReason::Story); }

[[maybe_unused]] void request_dream_enter(uint32_t seed, uint16_t theme, uint8_t themed, uint16_t param, float scale) {
    std::lock_guard<std::mutex> lk(g_mu);
    const double t = qpc::seconds();
    if (g_holding.load(std::memory_order_acquire) || (g_asked_s && t - g_asked_s < kAnswerSeconds)) return;
    g_asked_s = t;
    g_accepted = false;
    proto::Travel r;
    r.type = proto::TravelType::Request;
    r.reason = proto::TravelReason::DreamEnter;
    r.filer = static_cast<uint8_t>(trip::Filer::ByStage);
    r.stage = L::kStageDreamOffline;
    r.w[2] = 1;
    r.dream_seed = seed;
    r.dream_theme = theme;
    r.dream_themed = themed;
    r.dream_param = param;
    r.dream_scale = scale > 0.0f ? scale : 1.0f;
    r.dream_return_stage = static_cast<uint8_t>(trip::stage(g_base) > 0 ? trip::stage(g_base) : 1);
    g_out.push_back(std::move(r));
    NXLOG_I(kTag, "travel: this player wants to visit Dream Island (seed 0x%08x theme %u themed %u): the server is asked",
            seed, theme, themed);
}

[[maybe_unused]] void request_dream_leave() {
    std::lock_guard<std::mutex> lk(g_mu);
    const double t = qpc::seconds();
    if (g_holding.load(std::memory_order_acquire) || (g_asked_s && t - g_asked_s < kAnswerSeconds)) return;
    g_asked_s = t;
    g_accepted = false;
    proto::Travel r;
    r.type = proto::TravelType::Request;
    r.reason = proto::TravelReason::DreamLeave;
    r.filer = static_cast<uint8_t>(trip::Filer::ByStage);
    r.stage = dream::read_return_stage(g_base);
    r.dream_return_stage = r.stage;
    g_out.push_back(std::move(r));
    NXLOG_I(kTag, "travel: this player wants to leave Dream Island back to stage %u: the server is asked", r.stage);
}

// The map's three departures play the leaving scene and then file the move. Together the server goes first, so the scene is not started.
int depart(uint64_t stage) {
    const auto to = static_cast<uint8_t>(stage);
    if (!g_base || !to || to > trip::kMaxStage ||
        (to == trip::stage(g_base) && !(to == L::kStageDreamOffline && dream::active(g_base))))
        return 0;   // inside this area the game's own relocation runs
    trip::Move m;
    m.stage = to;
    m.w[1] = 1;   // as the departure's own filing; the server's game works out w[0]
    request(m, proto::TravelReason::Map);
    return 1;
}
int on_depart_event(::Ctx* c, uint64_t, void*) {
    const uint32_t event = static_cast<uint32_t>(c->x[1]) & 0xffff;
    return event == L::kDepartPlain || event == L::kDepartOnline ? depart(c->x[3]) : 0;
}
int on_depart_follower(::Ctx* c, uint64_t, void*) { return depart(c->x[3]); }
int on_depart_follower2(::Ctx* c, uint64_t, void*) { return depart(c->x[2]); }

// Return Home list & selectability: a visitor normally seeds only the current stage and uses the current-stage-only live check.
// In co-op every player shares the world's m_stageHistoryVer2 (in kSharedRegions), so use the host path to list all areas with homes.
int on_home_list_visitor(::Ctx* c, uint64_t, void*) {
    if (!tunnel_session::active()) return 0;
    c->x[0] = 0;
    const uint64_t root = g_base ? guest::deref(g_base + L::kSaveRoot) : 0;
    uint32_t mask = 0;
    if (root && guest::ok(root + L::kSaveStageHistory, L::kStageHistoryStages * L::kStageHistoryStride))
        for (uint32_t s = 1; s < L::kStageHistoryStages; ++s)
            if (guest::rd<uint8_t>(root + L::kSaveStageHistory + s * L::kStageHistoryStride) & L::kStageHistoryHome) mask |= 1u << s;
    NXLOG_I(kTag, "travel: Return Home list opened (stage %d, home stages mask 0x%08x)", trip::stage(g_base), mask);
    return 0;
}
int on_home_list_host(::Ctx* c, uint64_t, void*) {
    if (tunnel_session::active()) c->x[0] = 1;
    return 0;
}

// The gate's own test for followers is the plain game's again: the server's game works out who may leave the area, and those come along.
int on_gate_followers(::Ctx* c, uint64_t, void*) {
    if (!tunnel_session::active() || !guest::ok(c->x[0], 16)) return 0;
    const uint64_t n = guest::rd<uint64_t>(c->x[0] + 8);
    if (!n) return 0;
    const uint64_t none = guest::scratch(c) + 0x10;   // read by the next instruction only
    guest::wr<uint64_t>(none, 0);
    guest::wr<uint64_t>(none + 8, 0);
    c->x[0] = none;
    NXLOG_I(kTag, "travel: a gate with %llu creatures following: they do not stop the press", static_cast<unsigned long long>(n));
    return 0;
}

// Online, a script asks all players before some trips and holds this player until the host has counted the votes. The dedicated server
// counts none. Told that no vote opened, the script goes on at once with the game's own result for that case, and the player is free.
int on_vote_open(::Ctx* c, uint64_t, void*) {
    const unsigned kind = unsigned(c->x[1] & 0xff);
    const uint64_t target = c->x[2];
    if (tunnel_session::active() && (kind == kVoteDreamEnter || kind == kVoteDreamLeave)) {
        g_dream_vote_s.store(qpc::seconds(), std::memory_order_release);
        g_dream_vote.store(static_cast<uint8_t>(kind), std::memory_order_release);
    } else {
        g_dream_vote.store(0, std::memory_order_release);
        g_dream_vote_s.store(0.0, std::memory_order_release);
    }
    NXLOG_I(kTag, "travel: the game wanted a vote (kind %u, target %u): none opens, its script goes on", kind,
            guest::ok(target, 1) ? unsigned(guest::rd<uint8_t>(target)) : 0u);
    c->x[0] = 0;
    return 1;
}

// When on_vote_open returns 0, the game's poll fallback (0x4baea8) writes goes=0 into the row of the vote's kind, and the script's check of
// that row (0x4f2400/0x4f2900/0x4f3254 to an island, 0x4f3640 home) queues the event for a cancelled trip instead of 0xfc8. For the Dream
// vote that did not open (within 1 s) the checked register gets 1, so the game's own 0xfc8 script runs.
int pass_dream_vote(::Ctx* c, uint8_t kind, int reg) {
    if (!tunnel_session::active()) return 0;
    uint8_t want = kind;
    if (!g_dream_vote.compare_exchange_strong(want, 0, std::memory_order_acq_rel)) return 0;
    const double dt = qpc::seconds() - g_dream_vote_s.load(std::memory_order_acquire);
    g_dream_vote_s.store(0.0, std::memory_order_release);
    if (dt < 0.0 || dt > 1.0) {
        NXLOG_W(kTag, "travel: Dream vote (kind %u) is too old (%.2f s since it was wanted): not applied", unsigned(kind), dt);
        return 0;
    }
    if ((c->x[reg] & 0xff) == 0) {
        c->x[reg] = 1;
        NXLOG_I(kTag, "travel: Dream vote (kind %u) counts as agreed, %.3f s after it was wanted: the game's own trip script runs", unsigned(kind), dt);
    }
    return 0;
}
int on_dream_vote_result(::Ctx* c, uint64_t, void*) { return pass_dream_vote(c, kVoteDreamEnter, 9); }
int on_dream_leave_vote_result(::Ctx* c, uint64_t, void*) { return pass_dream_vote(c, kVoteDreamLeave, 8); }

// In 0x4f2d68 (enter) and 0x4f3ddc (leave), IsVisitor (0x39f44) skips kDreamIslandEnter / kDreamIslandLeave on native visitors,
// and 0x20f10 sends a duplicate native IslandCommand packet. Clear w0 at both checks while the co-op session is active.
int on_dream_script_clear_x0(::Ctx* c, uint64_t, void*) {
    if (tunnel_session::active()) c->x[0] = 0;
    return 0;
}

// Right after kDreamIslandEnter / kDreamIslandLeave, 0x4f2d68 (L_71004f3068) and 0x4f3ddc (L_71004f3f9c) set
// *(main + kDreamEventLockRoot) + kDreamEventLockOff = 1 and lock the player actor in state 0x15. In co-op the server
// decides whether the trip happens (and may refuse or time out), so clear the lock byte and skip the 0x15 actor lock.
int on_dream_script_skip_lock(::Ctx* c, uint64_t, void*) {
    if (!tunnel_session::active()) return 0;
    if (L::kDreamEventLockRoot) {
        const uint64_t obj = guest::deref(g_base + L::kDreamEventLockRoot);
        if (obj && guest::ok(obj + L::kDreamEventLockOff, 1)) guest::wr<uint8_t>(obj + L::kDreamEventLockOff, 0);
    }
    c->x[0] = 0;
    return 0;
}

void on_begin(const proto::Travel& t) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_holding.load(std::memory_order_acquire)) return end_session("another area move began before the last one was over");
    NXLOG_I(kTag, "travel %u: everyone goes along (%s, asked by player %d)", t.id, proto::reason_name(t.reason),
            t.requester == proto::kTravelByServer ? -1 : int(t.requester));
    g_id = t.id;
    g_asked_s = 0;
    g_dream_vote.store(0, std::memory_order_release);
    g_dream_vote_s.store(0.0, std::memory_order_release);
    notice::clear();   // the fade says it now
    g_snapshot = 0;
    g_move = {};
    g_move.filer = static_cast<trip::Filer>(t.filer);
    g_move.stage = t.stage;
    g_move.index = t.index;
    std::memcpy(g_move.w, t.w, sizeof g_move.w);
    g_has_dream = (t.reason == proto::TravelReason::DreamEnter || trip::dream_mark(g_move)) && (t.dream_seed != 0 || t.dream_theme != 0);
    if (g_has_dream) {
        g_dream = {};
        g_dream.seed = t.dream_seed;
        g_dream.theme = t.dream_theme;
        g_dream.themed = t.dream_themed;
        g_dream.param = t.dream_param;
        g_dream.scale = t.dream_scale > 0.0f ? t.dream_scale : 1.0f;
        g_dream.return_stage = t.dream_return_stage ? t.dream_return_stage : 1;
        g_dream_pending.store(true, std::memory_order_release);
    } else {
        g_dream_pending.store(false, std::memory_order_release);
    }
    g_filed = false;
    g_began_s = qpc::seconds();
    g_save_in.store(false, std::memory_order_release);
    g_holding.store(true, std::memory_order_release);
    input::pause_abilities();
    tunnel::pause();
    pp::on_travel();
    wc::own_player::on_travel();
    wc::replica::on_travel(true);
    wc::shared::on_travel();
    wc::apply::on_travel();
    world_items::on_travel();
    habitats::on_travel();
}

void on_go(const proto::Travel& t) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_holding.load(std::memory_order_acquire) || t.id != g_id || g_snapshot) return end_session("a new area came for a move this game is not making");
    proto::Snapshot snap;
    proto::SnapshotSizes sizes;
    std::string why;
    if (!proto::decode(t.snapshot.data(), t.snapshot.size(), &snap, &sizes, &why)) return end_session("the new area did not decode: " + why);
    std::vector<fsapi::SaveImageFile> files;
    files.reserve(snap.files.size());
    for (proto::SnapshotFile& f : snap.files) {
        if (f.path == dream::kSidecarPath) {
            dream::State ds;
            std::string dwhy;
            if (dream::decode_sidecar(f.bytes.data(), f.bytes.size(), &ds, &dwhy)) {
                g_dream = ds;
                g_has_dream = true;
                g_dream_pending.store(true, std::memory_order_release);
                NXLOG_I(kTag, "travel %u: decoded %s (%s)", t.id, dream::kSidecarPath, dream::describe(ds).c_str());
            } else {
                NXLOG_W(kTag, "travel %u: failed to decode %s: %s", t.id, dream::kSidecarPath, dwhy.c_str());
            }
            continue;
        }
        files.push_back({std::move(f.path), std::move(f.bytes)});
    }
    if (!fsapi::update_save_images(files)) return end_session("no save took the new area's files");
    NXLOG_I(kTag, "travel %u: the new area is here (snapshot %u, %zu files, %zu bytes), %.1f s after the start", t.id, snap.id, files.size(), sizes.raw,
            qpc::seconds() - g_began_s);
    g_snapshot = snap.id;
    tunnel::resume(snap.id);   // its stream follows right behind this message
    wc::replica::on_travel(false);
    g_save_in.store(true, std::memory_order_release);
}

// The game records an opened area gate only while it is not online. In co-op the world keeps it, for every player.
int on_gate_opened(::Ctx* c, uint64_t, void*) {
    const uint32_t id = c->x[0] & 0xffu;
    const bool kept = id < L::kGateCount && marks::store(guest::deref(g_base + L::kSaveRoot), L::kSaveGateHistory + id, 1, 1);
    NXLOG_I(kTag, "travel: this player opened area gate %u: %s", id, kept ? "the world keeps it open" : "left to the game");
    return kept ? 1 : 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    stop();
    g_base = base;
    trip::set_may_unload(&may_unload);
    trip::set_on_move(&on_own_move);
    hooks.add_entry(base + L::kDepartEvent, &on_depart_event);
    hooks.add_entry(base + L::kDepartFollower, &on_depart_follower);
    hooks.add_entry(base + L::kDepartFollower2, &on_depart_follower2);
    if (L::kHomeListVisitor) hooks.add_mid(base + L::kHomeListVisitor, &on_home_list_visitor);
    if (L::kHomeListHost) hooks.add_mid(base + L::kHomeListHost, &on_home_list_host);
    if (L::kHomeRowHost) hooks.add_mid(base + L::kHomeRowHost, &on_home_list_host);
    if (L::kHomeConfirmHost) hooks.add_mid(base + L::kHomeConfirmHost, &on_home_list_host);
    if (L::kVoteOpen) hooks.add_entry(base + L::kVoteOpen, &on_vote_open);
    if (L::kDreamVoteResult0) hooks.add_mid(base + L::kDreamVoteResult0, &on_dream_vote_result);
    if (L::kDreamVoteResult1) hooks.add_mid(base + L::kDreamVoteResult1, &on_dream_vote_result);
    if (L::kDreamVoteResult2) hooks.add_mid(base + L::kDreamVoteResult2, &on_dream_vote_result);
    if (L::kDreamLeaveVoteResult) hooks.add_mid(base + L::kDreamLeaveVoteResult, &on_dream_leave_vote_result);
    if (L::kDreamEnterVisitor) hooks.add_mid(base + L::kDreamEnterVisitor, &on_dream_script_clear_x0);
    if (L::kDreamEnterNetSend) hooks.add_mid(base + L::kDreamEnterNetSend, &on_dream_script_clear_x0);
    if (L::kDreamEnterLock) hooks.add_mid(base + L::kDreamEnterLock, &on_dream_script_skip_lock);
    if (L::kDreamLeaveVisitor) hooks.add_mid(base + L::kDreamLeaveVisitor, &on_dream_script_clear_x0);
    if (L::kDreamLeaveNetSend) hooks.add_mid(base + L::kDreamLeaveNetSend, &on_dream_script_clear_x0);
    if (L::kDreamLeaveLock) hooks.add_mid(base + L::kDreamLeaveLock, &on_dream_script_skip_lock);
    if (L::kGateFollowers) hooks.add_mid(base + L::kGateFollowers, &on_gate_followers);
    if (L::kGateOpened) hooks.add_entry(base + L::kGateOpened, &on_gate_opened);
}

void stop() {
    trip::set_may_unload(nullptr);
    std::lock_guard<std::mutex> lk(g_mu);
    g_base = 0;
    g_id = g_snapshot = 0;
    g_filed = false;
    g_has_dream = g_has_join_dream = false;
    g_end.clear();
    g_out.clear();
    g_asked_s = 0;
    g_holding.store(false, std::memory_order_release);
    g_save_in.store(false, std::memory_order_release);
    g_dream_pending.store(false, std::memory_order_release);
    g_dream_vote.store(0, std::memory_order_release);
    g_dream_vote_s.store(0.0, std::memory_order_release);
}

void set_join_dream(const dream::State& s) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_join_dream = s;
    g_has_join_dream = true;
}

bool holding() { return g_holding.load(std::memory_order_acquire); }

void on_message(proto::Travel t) {
    if (!g_base) return;
    switch (t.type) {
        case proto::TravelType::Begin: return on_begin(t);
        case proto::TravelType::Go: return on_go(t);
        case proto::TravelType::Cancel: {   // an answer to this player's request; it never stops a trip that has begun
            std::lock_guard<std::mutex> lk(g_mu);
            g_asked_s = 0;
            NXLOG_I(kTag, "travel: the server says no: %s", t.text.c_str());
            notice::refused("the server refused this player's trip");
            return;
        }
        case proto::TravelType::Notice: {
            std::lock_guard<std::mutex> lk(g_mu);
            const bool own = t.requester != proto::kTravelByServer && t.requester == tunnel_session::member();
            NXLOG_I(kTag, "travel %u: accepted, to stage %u (%s, asked by %s)", t.id, t.stage, proto::reason_name(t.reason), own ? "this player" : "someone else");
            if (own) g_accepted = true;
            else if (t.stage) notice::travelling(t.stage, "another player's trip");
            return;
        }
        default: NXLOG_W(kTag, "travel: a '%s' message has no use here", proto::travel_name(t.type)); return;
    }
}

std::vector<proto::Travel> take_outgoing() {
    std::lock_guard<std::mutex> lk(g_mu);
    return std::exchange(g_out, {});
}

bool take_session_end(std::string* why) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_end.empty()) return false;
    *why = std::exchange(g_end, {});
    return true;
}

void game_frame(::Ctx* c, bool ready) {
    if (!g_base) return;
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_has_join_dream) {
        wall::OwnerScope own;
        if (dream::apply_memory(g_base, g_join_dream, "client join")) g_has_join_dream = false;
    }
    // Apply Dream Island memory only after Go has arrived (g_save_in), right before unload, so a refused/failed trip never mutates the old area.
    if (g_has_dream && g_save_in.load(std::memory_order_acquire)) {
        wall::OwnerScope own;
        if (dream::apply_memory(g_base, g_dream, "client travel")) {
            g_has_dream = false;
            g_dream_pending.store(false, std::memory_order_release);
        }
    }
    const double t = qpc::seconds();
    if (!holding()) {
        if (g_asked_s && t - g_asked_s >= kAnswerSeconds) {
            NXLOG_W(kTag, "travel: the request got %s within %.0f s; the player may ask again", g_accepted ? "accepted but no start" : "no answer", kAnswerSeconds);
            g_asked_s = 0;
            notice::refused("no answer to this player's trip");
        }
        return;
    }
    std::string wait;
    if (!g_filed) {
        if (!ready) wait = "this game's own area is still loading";
        else if (tunnel::active()) wait = "the visitor session is closing";
        else if (trip::idle(g_base, &wait)) {
            if (g_move.stage && !trip::dream_mark(g_move)) trip::set_visited(g_base, g_move.stage);   // an area read from its file, not built new
            g_loads = trip::area_loads();
            g_filed = trip::file(c, g_base, &g_move, &wait);
            g_log_s = t;
        }
    } else if (trip::area_loads() != g_loads && ready && trip::idle(g_base) && g_snapshot) {
        input::resume_abilities(g_snapshot);
        g_holding.store(false, std::memory_order_release);
        NXLOG_I(kTag, "travel %u: this player's game is in stage %d, %.1f s after the start", g_id, trip::stage(g_base), t - g_began_s);
        return;
    } else {
        wait = "record phase " + std::to_string(trip::phase(g_base)) + ", loader state " + std::to_string(trip::loader_state()) + ", scene " +
               (trip::scene_running(g_base) ? "running" : "free") + ", new area " + (g_snapshot ? "here" : "not here yet");
    }
    if (t - g_log_s >= kLogSeconds) {
        g_log_s = t;
        NXLOG_I(kTag, "travel %u: %.0f s: %s; waits: %s", g_id, t - g_began_s, g_filed ? "under way" : "not filed yet", wait.c_str());
    }
    if (t - g_began_s > kTripSeconds) end_session("the area move did not finish in time: " + wait);
}

// Called from the client lift (recomp/games/pkp/client_gate_road_201.py) when the player steps onto the road through an area gate. True:
// a story creature is along and the game's own refusal plays. Otherwise the server is asked and the game turns the player back meanwhile.
static bool gate_road(::Ctx* c, uint32_t slot, uint32_t index) {
    const uint64_t base = g_base;
    index &= 0xff;
    if (base && !tunnel_session::active()) {   // just placed here, not walked: the turn back alone
        NXLOG_I(kTag, "travel: on the road through an area gate (destination %u) before the session is open: the player turns back", index);
        return false;
    }
    if (!base || (slot & 0xff) || index > trip::kMaxStage) {   // slot 0: this game's own player
        NXLOG_I(kTag, "travel: on the road through an area gate (destination %u, player slot %u): not asked", index, slot & 0xff);
        return false;
    }
    const auto story = static_cast<uint32_t>(guest::call(c, base + L::kStoryFollowers, 0, 0, 0, 0, 0, guest::scratch(c)));
    NXLOG_I(kTag, "travel: on the road through an area gate (destination %u): %s", index,
            story ? "a story creature is along, the game refuses" : "the server is asked, the player turns back meanwhile");
    if (story) return true;
    trip::gate_move(c, index);
    return false;
}

}  // namespace nxrt::games::pkp::world::terminal::travel

extern "C" bool pkp_terminal_gate_road(::Ctx* c, uint32_t slot, uint32_t index) {
    return nxrt::games::pkp::world::terminal::travel::gate_road(c, slot, index);
}
