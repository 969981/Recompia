// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client server-driven area travel follower (pkp_terminal_travel.h).
#include "world/terminal/pkp_terminal_travel.h"

#include <atomic>
#include <mutex>
#include <string>

#include "nxrt/log.h"
#include "nxrt/services_api.h"
#include "world/client/pkp_world_apply.h"
#include "world/client/pkp_world_own_player.h"
#include "world/client/pkp_world_replica.h"
#include "world/shared/pkp_world_trip.h"

namespace nxrt::games::pkp::world::terminal::travel {
namespace {

namespace fsapi = nxrt::services::fsapi;
namespace wc = nxrt::games::pkp::world::client;
using proto::kTag;

enum class Phase : uint8_t { Idle, WaitGo, NeedFile, Moving, WaitDone };

struct State {
    uint64_t base = 0;
    std::mutex mu;
    Phase phase = Phase::Idle;
    uint32_t travel_id = 0;
    trip::Move pending_move;
    int from_stage = -1;
    std::atomic<bool> holding{false};
    std::vector<proto::Travel> out;
};

State& st() {
    static State s;
    return s;
}

}  // namespace

void start(uint64_t base) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.base = base;
    s.phase = Phase::Idle;
    s.travel_id = 0;
    s.from_stage = -1;
    s.holding.store(false, std::memory_order_release);
    s.out.clear();
}

void stop() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.base = 0;
    s.phase = Phase::Idle;
    s.holding.store(false, std::memory_order_release);
    s.out.clear();
}

bool holding() { return st().holding.load(std::memory_order_acquire); }

void on_message(const proto::Travel& t) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    switch (t.type) {
        case proto::TravelType::Ask: {
            // Terminal client agrees to server-coordinated area travel.
            proto::Travel v;
            v.type = proto::TravelType::Vote;
            v.id = t.id;
            v.vote = proto::TravelVote::Yes;
            s.out.push_back(std::move(v));
            NXLOG_I(kTag, "terminal travel: voted Yes on travel #%u (stage %u)", t.id, static_cast<unsigned>(t.stage));
            break;
        }
        case proto::TravelType::Begin: {
            s.phase = Phase::WaitGo;
            s.travel_id = t.id;
            s.holding.store(true, std::memory_order_release);
            wc::own_player::on_travel();
            wc::replica::on_travel(true);
            wc::apply::on_travel();
            NXLOG_I(kTag, "terminal travel: Begin #%u (stage %u); holding positions", t.id, static_cast<unsigned>(t.stage));
            break;
        }
        case proto::TravelType::Go: {
            if (!t.snapshot.empty()) {
                proto::Snapshot snap;
                proto::SnapshotSizes sz;
                std::string why;
                if (proto::decode(t.snapshot.data(), t.snapshot.size(), &snap, &sz, &why)) {
                    std::vector<fsapi::SaveImageFile> files;
                    files.reserve(snap.files.size());
                    for (proto::SnapshotFile& f : snap.files) files.push_back({std::move(f.path), std::move(f.bytes)});
                    fsapi::update_save_images(std::move(files));
                } else {
                    NXLOG_W(kTag, "terminal travel: Go #%u snapshot decode failed: %s", t.id, why.c_str());
                }
            }
            s.travel_id = t.id;
            s.pending_move.filer = static_cast<trip::Filer>(t.filer);
            s.pending_move.stage = t.stage;
            s.pending_move.index = t.index;
            for (int i = 0; i < 4; ++i) s.pending_move.w[i] = t.w[i];
            s.from_stage = s.base ? trip::stage(s.base) : -1;
            s.phase = Phase::NeedFile;
            NXLOG_I(kTag, "terminal travel: Go #%u -> %s", t.id, trip::describe(s.pending_move).c_str());
            break;
        }
        case proto::TravelType::Cancel:
        case proto::TravelType::Done: {
            s.phase = Phase::Idle;
            s.holding.store(false, std::memory_order_release);
            wc::replica::on_travel(false);
            NXLOG_I(kTag, "terminal travel: %s #%u", t.type == proto::TravelType::Done ? "Done" : "Cancel", t.id);
            break;
        }
        default:
            break;
    }
}

std::vector<proto::Travel> take_outgoing() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    std::vector<proto::Travel> r;
    r.swap(s.out);
    return r;
}

void game_frame(::Ctx* c, bool stage_up) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!s.base) return;
    if (s.phase == Phase::NeedFile && stage_up) {
        std::string why;
        if (trip::idle(s.base, &why)) {
            if (s.pending_move.stage > 0 && s.pending_move.stage <= trip::kMaxStage)
                trip::set_visited(s.base, s.pending_move.stage, "server travel Go");
            if (trip::file(c, s.base, s.pending_move, &why)) {
                s.phase = Phase::Moving;
                NXLOG_I(kTag, "terminal travel: filed #%u (%s)", s.travel_id, trip::describe(s.pending_move).c_str());
            } else {
                NXLOG_W(kTag, "terminal travel: file #%u refused (%s)", s.travel_id, why.c_str());
            }
        }
    } else if (s.phase == Phase::Moving && stage_up) {
        const int cur = trip::stage(s.base);
        if (cur >= 0 && (cur != s.from_stage || cur == static_cast<int>(s.pending_move.stage)) && trip::idle(s.base)) {
            proto::Travel r;
            r.type = proto::TravelType::Ready;
            r.id = s.travel_id;
            r.stage = static_cast<uint8_t>(cur);
            s.out.push_back(std::move(r));
            s.phase = Phase::WaitDone;
            NXLOG_I(kTag, "terminal travel: arrived at stage %d, sent Ready for #%u", cur, s.travel_id);
        }
    }
}

}  // namespace nxrt::games::pkp::world::terminal::travel
