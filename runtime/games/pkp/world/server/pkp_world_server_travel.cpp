// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the session layer's area travel (pkp_world_server.h). The whole server is in one area, so an accepted move takes everyone:
//   Request (a player's map or area gate), the server's own story, the console -> one move at a time; a refusal goes to the asker (Cancel)
//   Settling   everyone else is told where it goes; the running talk and a world save or backup under way end first; no new talk starts
//              until the new area is saved
//   Leaving    the server's game files the move (pkp_world_travel.h). Nobody was moved yet: a refusal here strands nobody
//   Moving     the server left: every playing client gets Begin and files the same move on its own game, whose menu close and fade play;
//              it waits at black for the new area's save
//   Saving     the server arrived: a world save, which also serves the players who joined meanwhile
//   Following  Go carries that save; the player's stream starts at once, as at a join, and its first placed position ends its trip
// Every wait has a deadline. A player who cannot be carried on is disconnected with its seat held: a rejoin gets the world as it is.
#include "world/server/pkp_world_server.h"

#include <cstdio>
#include <cstring>

#include "core/pkp_layout.h"
#include "core/pkp_port.h"
#include "nxrt/log.h"
#include "world/server/pkp_world_bodies.h"
#include "world/server/pkp_world_entities.h"
#include "world/server/pkp_world_records.h"
#include "world/server/pkp_world_regions.h"
#include "world/server/pkp_world_state_check.h"
#include "world/server/pkp_world_talks.h"

namespace nxrt::games::pkp::world::server {
namespace {
using proto::kTag;
constexpr double kSettleSeconds = 30.0;    // Settling
constexpr double kNoticeSeconds = 3.0;     // Settling, at least, when others read the notice
constexpr double kSaveSeconds = 120.0;     // Saving
constexpr double kArriveSeconds = 240.0;   // Go -> the player's first placed position
constexpr double kLogSeconds = 10.0;
constexpr double kIslandHomeSeconds = 120.0;   // after an arrival that failed: the way home must have begun
constexpr double kIslandHomeRetrySeconds = 5.0;
}  // namespace

std::string Server::travel(const trip::Move& m) {
    const std::string why = travel_ask(m, proto::TravelReason::Console, proto::kTravelByServer);
    return why.empty() ? "travelling to " + trip::describe(m) + " (the arrival follows)" : "travel: " + why;
}

// Starts a move; the answer says why not.
std::string Server::travel_ask(const trip::Move& m, proto::TravelReason reason, uint8_t requester, const dream::State* dream_in) {
    const int here = trip::stage(main_base_);
    const bool dream = trip::dream_mark(m);
    std::string why;
    if (!ported(Part::Travel)) why = "area travel is not on for this game version yet";
    else if (trip_.state != Trip::None) why = "another trip is under way";
    else if (stop_saving_) why = "the server is stopping";
    else if (m.filer == trip::Filer::ByStage && (!m.stage || m.stage > trip::kMaxStage)) why = "there is no such area";
    else if (m.stage == layout::kStageCloudIsland || m.stage == layout::kStageDreamIsland)
        why = "that island cannot be visited together yet";
    else if (dream && (!dream_in || dream_in->seed == 0))
        why = "Dream Island trip has no island data";
    else if (m.stage && m.stage == here && !(m.stage == layout::kStageDreamOffline && (dream != dream::active(main_base_))))
        why = "everyone is in that area already";
    NXLOG_I(kTag, "server travel: %s asked by %s from stage %d to %s: %s", proto::reason_name(reason),
            requester < slots_.size() ? slots_[requester].name.c_str() : "the server", here, trip::describe(m).c_str(),
            why.empty() ? "accepted" : why.c_str());
    if (m.stage == layout::kPaletteTown)
        NXLOG_I(kTag, "server travel: stage %u is the free-build town or the offline Dream Island: dream mark %d, so it is %s", m.stage, dream ? 1 : 0,
                dream ? "the island" : "the town");
    if (!why.empty()) return why;
    ++trip_.id;
    trip_.move = m;
    trip_.reason = reason;
    trip_.requester = requester;
    trip_.requester_conn = requester < slots_.size() ? slots_[requester].conn : 0;
    trip_.has_dream = dream_in != nullptr;
    trip_.dream = dream_in ? *dream_in : dream::State{};
    trip_.told = false;
    travel_state(Trip::Settling);
    for (size_t i = 0; i < slots_.size(); ++i)
        if (slots_[i].state == Slot::Connected && slots_[i].streaming && travel_send(slots_[i], proto::TravelType::Notice) && i != requester)
            trip_.told = true;
    return {};
}

// A trip to a Dream Island, or home from it: asked by a player's game, or by the talk the server's game runs for a player.
std::string Server::dream_ask(bool enter, dream::State ds, uint8_t requester) {
    trip::Move m;
    m.filer = trip::Filer::ByStage;
    if (!enter) {
        if (!dream::active(main_base_)) return "everyone is not on a Dream Island";
        m.stage = travel::dream_home();
        return travel_ask(m, proto::TravelReason::DreamLeave, requester);
    }
    if (dream::active(main_base_)) return "return from this Dream Island before visiting another";
    if (ds.seed == 0) return "Dream Island seed cannot be 0";
    // The island snapshot carries the island map but starts a restarted world back home. A fresh join cannot use it.
    for (const Slot& s : slots_)
        if (s.state == Slot::Connected && (s.awaiting || !s.streaming || !s.placed))
            return "wait for everyone to finish joining before visiting a Dream Island";
    m.stage = layout::kStageDreamOffline;
    m.w[2] = 1;   // offline Dream Island dream mark
    ds.themed = ds.themed || ds.theme ? 1 : 0;
    if (!(ds.scale > 0.0f)) ds.scale = 1.0f;
    const int here = trip::stage(main_base_);
    ds.return_stage = (here >= 1 && here <= trip::kMaxStage && here != layout::kStageDreamIsland) ? static_cast<uint8_t>(here) : 1;
    return travel_ask(m, proto::TravelReason::DreamEnter, requester, &ds);
}

void Server::on_travel(Slot& s, const uint8_t* body, size_t n) {
    proto::Travel t;
    std::string why;
    if (!proto::decode(body, n, &t, &why) || t.type != proto::TravelType::Request) {
        NXLOG_W(kTag, "server: Travel from %s refused: %s", s.name.c_str(), why.empty() ? "only a request comes from a player" : why.c_str());
        return;
    }
    const uint8_t slot = static_cast<uint8_t>(&s - slots_.data());
    // Only a failed local landing carries the entry trip id. The player has loaded this area, but may have no
    // valid position for travel_arrived. Finish waiting for that seat and use the same group return as a host failure.
    if (t.reason == proto::TravelReason::DreamLeave && t.id) {
        if (s.streaming && !s.awaiting && t.id == trip_.id && trip_.has_dream &&
            (trip_.state == Trip::Following || trip_.state == Trip::None) && dream::active(main_base_)) {
            s.travelling = false;
            island_failed_ = true;
            NXLOG_W(kTag, "server travel %u: slot %u could not land on the island, everyone will return home", t.id, slot);
        } else {
            NXLOG_W(kTag, "server travel: ignored stale island landing failure from slot %u for trip %u", slot, t.id);
        }
        return;
    }
    if (!s.streaming || s.travelling || s.awaiting) why = "you are still arriving";
    else if (t.reason == proto::TravelReason::DreamEnter) {
        dream::State ds;
        ds.seed = t.dream_seed;
        ds.theme = t.dream_theme;
        ds.themed = t.dream_themed;
        ds.param = t.dream_param;
        ds.scale = t.dream_scale;
        why = dream_ask(true, ds, slot);
    } else if (t.reason == proto::TravelReason::DreamLeave) {
        why = dream_ask(false, {}, slot);
    } else {
        trip::Move m;
        m.filer = static_cast<trip::Filer>(t.filer);
        m.stage = t.stage;
        m.index = t.index;
        std::memcpy(m.w, t.w, sizeof m.w);
        why = travel_ask(m, t.reason, slot);
    }
    if (!why.empty()) travel_cancel(s, why);
}

void Server::travel_cancel(Slot& s, const std::string& why) {
    proto::Travel no;
    no.type = proto::TravelType::Cancel;
    no.text = why;
    send_reliable(s, proto::Kind::Travel, proto::encode(no));
}

void Server::travel_state(Trip::State to) {
    if (to == Trip::Settling) talks::finish("everyone travels to another area");
    else if ((to == Trip::Following || to == Trip::None) && !stop_saving_) talks::resume();   // a stop keeps them closed
    trip_.state = to;
    trip_.since_s = trip_.log_s = now_s_;
    trip_.asked_again = false;
}

bool Server::travel_send(Slot& s, proto::TravelType type, const std::vector<uint8_t>* save) {
    proto::Travel t;
    t.id = trip_.id;
    t.type = type;
    t.reason = trip_.reason;
    t.requester = trip_.requester;
    t.filer = static_cast<uint8_t>(trip_.move.filer);
    t.stage = trip_.move.stage;
    t.index = trip_.move.index;
    std::memcpy(t.w, trip_.move.w, sizeof t.w);
    if (trip_.has_dream) {
        t.dream_seed = trip_.dream.seed;
        t.dream_theme = trip_.dream.theme;
        t.dream_themed = trip_.dream.themed;
        t.dream_param = trip_.dream.param;
        t.dream_scale = trip_.dream.scale;
        t.dream_return_stage = trip_.dream.return_stage;
    }
    if (save) t.snapshot = *save;
    return send_reliable(s, proto::Kind::Travel, proto::encode(t));
}

void Server::travel_drop(Slot& s, const std::string& why) {
    NXLOG_W(kTag, "server travel %u: %s (slot %d) cannot be carried on: %s; the seat is held %.0f s for a rejoin", trip_.id, s.name.c_str(),
            static_cast<int>(&s - slots_.data()), why.c_str(), kHoldSeconds);
    link_->close(s.conn, proto::kByeSlotLost, why);
    hold_slot(s, "area travel (slot held)");
}

// The move will not happen and nobody was moved: the asker is told, and joins that waited get their save now.
void Server::travel_refuse(const std::string& why) {
    notes_.push_back("travel " + std::to_string(trip_.id) + " refused: " + why);
    NXLOG_I(kTag, "server travel %u: refused: %s", trip_.id, why.c_str());
    if (trip_.requester < slots_.size() && slots_[trip_.requester].state == Slot::Connected &&
        slots_[trip_.requester].conn == trip_.requester_conn) {
        proto::Travel no;
        no.id = trip_.id;
        no.type = proto::TravelType::Cancel;
        no.text = why;
        send_reliable(slots_[trip_.requester], proto::Kind::Travel, proto::encode(no));
    }
    travel_state(Trip::None);
    for (const Slot& s : slots_)
        if (s.state == Slot::Connected && s.awaiting) return ask_world_save("a join that waited for a trip");
}

void Server::travel_fail(const std::string& why) {
    notes_.push_back("travel " + std::to_string(trip_.id) + " failed: " + why);
    for (Slot& s : slots_)
        if (s.state == Slot::Connected && s.travelling) travel_drop(s, "the area move failed: " + why);
    travel_state(Trip::None);
    for (const Slot& s : slots_)
        if (s.state == Slot::Connected && s.awaiting) return ask_world_save("a join that waited for a trip");
}

// The server's game leaves the area for certain: every playing client goes too.
void Server::travel_left() {
    game_deltas();   // up to here the players' shared records are the server's (regions::leave)
    int n = 0;
    for (Slot& s : slots_) {
        if (s.state != Slot::Connected || !s.streaming) continue;
        const unsigned slot = static_cast<unsigned>(&s - slots_.data());
        leave_stream(s, false);
        s.streaming = s.placed = s.have_last = s.absent = false;
        s.travelling = true;
        s.go_s = 0;
        s.sent.clear();
        entities::seat(slot, false);   // nobody sees its body until it stands in the new area
        state_check::unseat(slot);
        if (travel_send(s, proto::TravelType::Begin)) ++n;
        else travel_drop(s, "the start of the area move could not be sent");
    }
    records::clear_positions("area travel");
    bodies::on_travel();
    NXLOG_I(kTag, "server travel %u: the server leaves the area; %d players go along", trip_.id, n);
    travel_state(Trip::Moving);
}

bool Server::travel_holds_joins() const { return trip_.state == Trip::Leaving || trip_.state == Trip::Moving; }

// A finished world save: true when it is the trip's and usable, or when a trip keeps it from the players.
bool Server::travel_save(const snapshot::Result& r) {
    if (trip_.state == Trip::Leaving || trip_.state == Trip::Moving) return true;   // the old area's
    if (trip_.state != Trip::Saving) return false;
    char want[32];
    std::snprintf(want, sizeof want, "STGDAT%02d.BIN", trip::stage(main_base_));
    bool has = false;
    for (const auto& [path, bytes] : r.files) has |= path.size() >= std::strlen(want) && path.ends_with(want);
    if (!r.ok || !has) {
        const std::string why = r.ok ? std::string("the save has no ") + want : r.why;
        if (trip_.asked_again) {
            travel_fail("the new area could not be saved: " + why);
            return true;
        }
        NXLOG_W(kTag, "server travel %u: the arrival's save is not usable (%s): asked once more", trip_.id, why.c_str());
        trip_.asked_again = true;
        ask_world_save("area travel arrival, second try");
        return true;
    }
    for (Slot& s : slots_) {
        if (s.state != Slot::Connected || !s.travelling) continue;
        if (!travel_send(s, proto::TravelType::Go, r.body.get())) {
            travel_drop(s, "the new area could not be sent");
            continue;
        }
        s.go_s = now_s_;
        s.ability = {r.id};
        start_stream(s, r.gen);
        // The game reads only the area's file on a move: what changed in the shared records since the player left comes on top.
        regions::stream(static_cast<unsigned>(&s - slots_.data()), regions::kLeftGen);
        NXLOG_I(kTag, "server travel %u: %s (slot %d) gets the new area (snapshot %u, %zu bytes) and its stream", trip_.id, s.name.c_str(),
                static_cast<int>(&s - slots_.data()), r.id, r.body->size());
    }
    travel_state(Trip::Following);
    return false;   // the players who joined meanwhile are served from it as at any join
}

void Server::travel_arrived(Slot& s) {
    s.travelling = false;
    NXLOG_I(kTag, "server travel %u: %s (slot %d) stands in the new area, %.1f s after its save went out", trip_.id, s.name.c_str(),
            static_cast<int>(&s - slots_.data()), now_s_ - s.go_s);
}

// Nobody could land on the Dream Island. The arrival itself is carried to its end like any other, so that every player's game is in the same
// area as the server, then all go home together.
void Server::island_home_frame() {
    if (!island_failed_ || trip_.state != Trip::None || stop_saving_) return;
    if (!dream::active(main_base_)) {
        NXLOG_I(kTag, "server dream: after the failed arrival the group is in area %d", trip::stage(main_base_));
        island_failed_ = false;
        island_home_since_s_ = island_home_try_s_ = 0;
        return;
    }
    if (!island_home_since_s_) island_home_since_s_ = now_s_;
    if (now_s_ - island_home_since_s_ > kIslandHomeSeconds) {
        NXLOG_E(kTag, "server dream: the way home from the failed arrival did not begin within %.0f s: the players are disconnected, and the empty "
                "island closes by itself", kIslandHomeSeconds);
        for (Slot& s : slots_)
            if (s.state == Slot::Connected) travel_drop(s, "the way home from the island did not begin");
        island_failed_ = false;
        island_home_since_s_ = island_home_try_s_ = 0;
        return;
    }
    if (island_home_try_s_ && now_s_ - island_home_try_s_ < kIslandHomeRetrySeconds) return;
    island_home_try_s_ = now_s_;
    const std::string why = dream_ask(false, {}, proto::kTravelByServer);
    if (!why.empty()) NXLOG_W(kTag, "server dream: the way home is refused: %s (asked again in %.0f s)", why.c_str(), kIslandHomeRetrySeconds);
}

void Server::travel_frame() {
    island_home_frame();
    for (const trip::Move& m : travel::take_requests()) travel_ask(m, proto::TravelReason::Story, proto::kTravelByServer);
    for (const travel::DreamRequest& r : travel::take_dream_requests()) {
        // A talk holds its seat through its end. A disconnected speaker cannot take the party along or receive a late reply.
        if (r.slot != proto::kTravelByServer && (r.slot >= slots_.size() || slots_[r.slot].state != Slot::Connected ||
                !slots_[r.slot].streaming || slots_[r.slot].awaiting || slots_[r.slot].travelling)) {
            NXLOG_W(kTag, "server dream: discarded request from departed or moving speaker in slot %u", r.slot);
            continue;
        }
        const std::string why = dream_ask(r.enter, r.dream, r.slot);
        if (!why.empty() && r.slot < slots_.size() && slots_[r.slot].state == Slot::Connected) travel_cancel(slots_[r.slot], why);
    }
    travel::Report r;
    while (travel::take_report(&r)) {
        if (r.id != trip_.id || trip_.state == Trip::None) continue;
        switch (r.kind) {
            case travel::Report::Refused: travel_refuse(r.why); break;
            case travel::Report::Failed: trip_.state == Trip::Leaving ? travel_refuse(r.why) : travel_fail(r.why); break;
            case travel::Report::Left:
                trip_.move = r.move;
                travel_left();
                break;
            case travel::Report::Arrived:
                island_failed_ = r.island_failed;
                notes_.push_back("travel " + std::to_string(trip_.id) + ": the server is in stage " + std::to_string(r.stage));
                travel_state(Trip::Saving);
                records::flush(now_s_, true, "area travel arrival");
                ask_world_save("area travel arrival");
                break;
        }
    }
    const double waited = now_s_ - trip_.since_s;
    switch (trip_.state) {
        case Trip::None: return;
        case Trip::Settling:
            if (trip_.told && waited < kNoticeSeconds) return;
            if (!talks::busy() && !snapshot::busy() && !backups_.busy()) {
                travel_state(Trip::Leaving);
                return travel::begin(trip_.id, trip_.move, trip_.reason == proto::TravelReason::Map, trip_.has_dream ? &trip_.dream : nullptr);
            }
            if (waited > kSettleSeconds) return travel_refuse(talks::busy() ? "a conversation did not end" : "the server is still saving the world");
            break;
        case Trip::Leaving:
        case Trip::Moving: break;   // pkp_world_travel.h ends both with a report
        case Trip::Saving:
            if (waited > kSaveSeconds) return travel_fail("the new area's save did not finish");
            break;
        case Trip::Following: {
            bool left = false;
            for (Slot& s : slots_) {
                if (s.state != Slot::Connected || !s.travelling) continue;
                if (now_s_ - s.go_s > kArriveSeconds) travel_drop(s, "did not arrive in the new area in time");
                else left = true;
            }
            if (left) break;
            NXLOG_I(kTag, "server travel %u: over: nobody is on the way any more", trip_.id);
            return travel_state(Trip::None);
        }
    }
    if (now_s_ - trip_.log_s < kLogSeconds) return;
    trip_.log_s = now_s_;
    std::string who;
    for (const Slot& s : slots_)
        if (s.state == Slot::Connected && s.travelling) who += (who.empty() ? "" : ", ") + s.name;
    static constexpr const char* kNames[] = {"none", "waiting for a save", "leaving", "moving", "saving the new area", "waiting for players"};
    NXLOG_I(kTag, "server travel %u: %s for %.0f s; on the way: %s", trip_.id, kNames[trip_.state], waited, who.empty() ? "nobody" : who.c_str());
}

}  // namespace nxrt::games::pkp::world::server
