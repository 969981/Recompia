// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the session layer (pkp_world_client.h).
#include "world/client/pkp_world_client.h"

#include <chrono>
#include <cstdio>
#include <thread>

#include "core/pkp_save_uuid.h"
#include "nxrt/build_id.h"
#include "nxrt/entropy.h"
#include "nxrt/log.h"
#include "nxrt/notices.h"
#include "nxrt/play.h"
#include "nxrt/text.h"
#include "world/client/pkp_world_apply.h"
#include "world/client/pkp_world_building_cuts.h"
#include "world/client/pkp_world_follow_call.h"
#include "world/client/pkp_world_craft.h"
#include "world/client/pkp_world_cuts.h"
#include "world/client/pkp_world_menu_cuts.h"
#include "world/client/pkp_world_digest.h"
#include "world/client/pkp_world_logs_reply.h"
#include "world/client/pkp_world_moments.h"
#include "world/client/pkp_world_outcomes.h"
#include "world/client/pkp_world_own_player.h"
#include "world/client/pkp_world_photo.h"
#include "world/client/pkp_world_replica.h"
#include "world/client/pkp_world_shared.h"
#include "world/client/pkp_world_talk.h"
#include "world/client/pkp_world_travel.h"

namespace nxrt::games::pkp::world::client {
namespace {

namespace wl = nxrt::world_link;
using proto::kTag;
constexpr const char* kNotice = "world";   // the notices source (one message up at a time)
constexpr double kNoticeSeconds = 8.0;
constexpr int kPumpMs = 5;                 // await_snapshot's poll interval
constexpr double kWaitLogSeconds = 5.0;
constexpr double kPositionHz = 20.0;

double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

// The player's UUID and name from the save; a save without one (a new install) gets a random UUID for this launch, logged, so the
// server can still seat the player (it then has no record of them).
void identity(std::string* uuid, std::string* name) {
    std::string why;
    if (save_identity(uuid, name, &why)) {
        NXLOG_I(kTag, "client: player UUID %s, name '%s' (from the save)", uuid->c_str(), name->c_str());
        return;
    }
    uint8_t b[16];
    entropy::fill(b, sizeof b);
    char hex[33];
    for (int i = 0; i < 16; ++i) std::snprintf(hex + 2 * i, 3, "%02x", b[i]);
    *uuid = hex;
    if (name->empty()) *name = "Player";
    NXLOG_W(kTag, "client: no player UUID in the save (%s); this launch uses %s, so the server will not know this player again", why.c_str(),
            uuid->c_str());
}

}  // namespace

void Client::connect() {
    proto::Hello h = proto::local_hello(main_base_);
    identity(&h.uuid, &h.name);
    h.password = cfg_.password;
    std::string why;
    if (save_look(&h.look, &why))
        NXLOG_I(kTag, "client: look %s from this PC's own save goes with the hello", text::hex_head(h.look, h.look.size()).c_str());
    else
        NXLOG_I(kTag, "client: no look from this PC's own save (%s): the server keeps its record of this player's look, or gives it one", why.c_str());
    NXLOG_I(kTag, "client: hello: protocol %u, runtime %s (binary %s), main %s, sites %s, password %s", static_cast<unsigned>(h.protocol),
            h.runtime_build.c_str(), nxrt::runtime_build_id().c_str(), h.main_build.c_str(), h.sites.c_str(),
            h.password.empty() ? "none" : "given");
    const bool via_relay = !cfg_.relay_address.empty() && !cfg_.server_id.empty();
    if (!via_relay && cfg_.address.empty()) return end("world_mode = client but world_connect names no server");
    wl::Options o;
    o.log_tag = "wlink";
    o.port = cfg_.default_port;
    o.relay_address = cfg_.relay_address;
    o.relay_id = cfg_.server_id;
    const std::string target = via_relay ? (cfg_.relay_address + " / " + cfg_.server_id) : cfg_.address;
    std::string err;
    link_ = wl::Endpoint::connect(cfg_.address, proto::encode(h), o, &err);
    if (!link_) return end("cannot connect to '" + target + "': " + err);
    const std::vector<wl::ConnId> c = link_->conns();
    conn_ = c.empty() ? 0 : c.front();
    state_ = State::Connecting;
    connect_s_ = now_s_;
    NXLOG_I(kTag, "client: connecting to %s", target.c_str());
    notices::post(kNotice, "Connecting to the world server " + target + "...", kNoticeSeconds);
}

// An end before the server's world was in ends the game (the boot load is waiting for it). An end in the server's world goes back to the
// title (the world feature does it on the game thread, pkp_world_leave.h): a client never plays on in a world of its own.
void Client::end(const std::string& why) {
    if (state_ == State::Ended) return;
    const bool in_world = snapshot_served_;
    NXLOG_W(kTag, "client: %s; %s", why.c_str(), in_world ? "back to the title (it showed the server's world)" : "the game quits (before the server's world was in)");
    notices::post(kNotice, "World server: " + why, kNoticeSeconds);
    state_ = State::Ended;
    if (in_world) {
        ended_in_world_.store(true, std::memory_order_release);
        return;
    }
    play::request_quit("world client: the session with the world server ended");
}

void Client::on_message(const wl::Event& e) {
    const proto::KindInfo* k = nullptr;
    const uint8_t* body = nullptr;
    size_t n = 0;
    std::string why;
    if (!proto::parse(e.data, e.channel, &k, &body, &n, &why)) {
        NXLOG_I(kTag, "client: message from the server refused: %s", why.c_str());
        return;
    }
    NXLOG_D(kTag, "client: %s from the server, %zu bytes", k->name, n);
    if (k->kind == proto::Kind::Snapshot) {
        if (snapshot_served_ || have_snapshot_) {
            NXLOG_I(kTag, "client: another snapshot (%zu bytes) after the one the boot used: ignored (one world per launch)", n);
            return;
        }
        proto::Snapshot s;
        proto::SnapshotSizes sz;
        if (!proto::decode(body, n, &s, &sz, &why)) {
            link_->close(conn_, proto::kByeBadSnapshot, "the snapshot does not decode: " + why);
            return end("the server's snapshot does not decode (" + why + ")");
        }
        NXLOG_I(kTag, "client: snapshot %u (server tick %u) in %.2f s after the welcome: %zu bytes -> %zu bytes of %zu files, unpacked in %.1f ms",
                s.id, s.tick, now_s_ - joined_s_, n, sz.raw, s.files.size(), sz.ms);
        for (const proto::SnapshotFile& f : s.files) NXLOG_I(kTag, "client: snapshot file %s: %zu bytes", f.path.c_str(), f.bytes.size());
        travel::apply_snapshot_dream(s);
        snapshot_ = std::move(s);
        snapshot_sizes_ = sz;
        have_snapshot_ = true;
        return;
    }
    switch (k->kind) {
        case proto::Kind::EntitySpawn: {
            proto::EntitySpawn s;
            if (!proto::decode(body, n, &s, &why)) break;
            ++rx_spawns_;
            if (s.kind == proto::EntityKind::Player && s.key == welcome_.slot) {   // this player's own body on the server: its look only
                NXLOG_I(kTag, "client: the server's spawn of this player's own body (member %u, server actor 0x%04x): its look %s", s.key, s.actor_id,
                        text::hex_head(s.look, s.look.size()).c_str());
                own_player::on_look(s.look);
                return;
            }
            if (s.kind == proto::EntityKind::Item) return apply::on_item_spawn(s);
            replica::on_spawn(s);
            return;
        }
        case proto::Kind::CellDelta: {
            proto::CellDelta d;
            if (!proto::decode(body, n, &d, &why)) break;
            ++rx_cells_;
            NXLOG_I(kTag, "client: cell delta of %zu cells (delta %llu)", d.rows.size(), static_cast<unsigned long long>(rx_cells_));
            apply::on_cells(d);
            return;
        }
        case proto::Kind::PlayerRecord: {
            proto::PlayerRecord r;
            if (!proto::decode(body, n, &r, &why)) break;
            NXLOG_I(kTag, "client: bag record from the server: %zu slots, money %u", r.bag.size(), r.money);
            apply::on_record(r);
            return;
        }
        case proto::Kind::FieldDelta: {   // P6a
            proto::FieldDelta d;
            if (!proto::decode(body, n, &d, &why)) break;
            craft::on_field_delta(d);   // H14: clear in-flight craft drift-guard tags
            photo::on_field_delta(d);   // H15: clear in-flight photo-history drift-guard tags
            shared::on_fields(std::move(d));
            return;
        }
        case proto::Kind::PlayerData: {
            proto::PlayerData p;
            if (!proto::decode(body, n, &p, &why)) break;
            NXLOG_I(kTag, "client: player data from the server: %zu claimed challenges, %zu friendship rows", p.claimed.size(), p.friends.size());
            shared::on_player_data(std::move(p));
            return;
        }
        case proto::Kind::Refusal: {
            proto::Refusal f;
            if (!proto::decode(body, n, &f, &why)) break;
            NXLOG_I(kTag, "client: the server refused intent %u (%s): %s", f.seq, proto::intent_name(f.type), f.why.c_str());
            notices::post(kNotice, std::string("Not done: ") + f.why, kNoticeSeconds);
            return;
        }
        case proto::Kind::Place: {
            proto::Place p;
            if (!proto::decode(body, n, &p, &why)) break;
            own_player::on_place(p);
            return;
        }
        case proto::Kind::Present: {
            proto::Present p;
            if (!proto::decode(body, n, &p, &why)) break;
            talk::on_present(p);
            return;
        }
        case proto::Kind::Travel: {   // P7
            proto::Travel t;
            if (!proto::decode(body, n, &t, &why)) break;
            travel::on_message(t);
            digest::on_travel();   // H13: an area move restarts the digest run (a new world image is coming)
            return;
        }
        case proto::Kind::DigestCheck: {   // H13
            proto::DigestCheck d;
            if (!proto::decode(body, n, &d, &why)) break;
            digest::on_check(std::move(d));
            return;
        }
        case proto::Kind::DigestResync: {   // H13: the server's domain snapshot for a mismatch this client reported
            proto::DigestResync r;
            if (!proto::decode(body, n, &r, &why)) break;
            digest::on_resync(std::move(r));
            return;
        }
        case proto::Kind::Photo: {    // H15
            proto::Photo p;
            if (!proto::decode(body, n, &p, &why)) break;
            photo::on_photo(std::move(p));
            return;
        }
        case proto::Kind::Moment: {   // H16
            proto::Moment m;
            if (!proto::decode(body, n, &m, &why)) break;
            moments::on_moment(m);
            return;
        }
        case proto::Kind::Logs: {   // the server's gather-logs
            proto::Logs l;
            if (!proto::decode(body, n, &l, &why)) break;
            if (l.type == proto::LogsType::Request) logs_reply::on_request(l);
            return;
        }
        case proto::Kind::EntityDespawn: {
            proto::EntityDespawn d;
            if (!proto::decode(body, n, &d, &why)) break;
            ++rx_despawns_;
            if (d.kind == proto::EntityKind::Item) return apply::on_item_despawn(d.key);
            replica::on_despawn(d);
            return;
        }
        case proto::Kind::EntityState: {
            proto::EntityState s;
            if (!proto::decode(body, n, &s, &why)) break;
            ++rx_states_;
            rx_rows_ += s.rows.size();
            rx_state_bytes_ += n;
            replica::on_state(s, now());
            return;
        }
        case proto::Kind::WorldTime: {
            proto::WorldTime t;
            if (!proto::decode(body, n, &t, &why)) break;
            ++rx_times_;
            if (rx_times_ <= 3) NXLOG_I(kTag, "client: world time %.1f s, day %u, weather %u (time message %llu)", t.daytime, t.days, t.weather,
                                        static_cast<unsigned long long>(rx_times_));
            replica::on_time(t);
            return;
        }
        default:
            ++unhandled_;   // counted, one line a second
            unhandled_last_ = k->name;
            return;
    }
    if (++bad_ <= 10) NXLOG_W(kTag, "client: %s from the server does not decode (%s), %zu bytes: dropped (%llu so far)", k->name, why.c_str(), n,
                              static_cast<unsigned long long>(bad_));
}

void Client::pump(double now_s) {
    now_s_ = now_s;
    if (state_ == State::Idle) connect();
    if (!link_ || state_ == State::Ended) return;
    for (const wl::Event& e : link_->poll()) {
        if (e.kind == wl::Event::Connected) {
            std::string why;
            if (!proto::decode(e.data, &welcome_, &why)) {
                link_->close(e.conn, proto::kRefuseBadHello, "bad welcome");
                end("the server's welcome does not parse (" + why + ")");
                continue;
            }
            state_ = State::Joined;
            member_.store(welcome_.slot, std::memory_order_release);
            joined_s_ = rtt_log_s_ = now_s;
            NXLOG_I(kTag, "client: joined server session %08x as slot %u = member index %u (%u/%u players, server tick %u/s) after %.2f s",
                    welcome_.session, welcome_.slot, welcome_.slot, welcome_.players, welcome_.max_players, welcome_.tick_hz, now_s - connect_s_);
            notices::post(kNotice, "Joined the world server (slot " + std::to_string(welcome_.slot) + ")", kNoticeSeconds);
        } else if (e.kind == wl::Event::Disconnected) {
            const bool refused = e.reason == wl::Reason::Refused;
            NXLOG_I(kTag, "client: %s: %s (code 0x%x %s): %s", refused ? "refused" : "connection over", wl::reason_name(e.reason),
                    static_cast<unsigned>(e.code), proto::code_name(e.code), e.text.c_str());
            if (e.code == proto::kByeKicked) end("kicked by the server");
            else end((refused ? "refused: " : state_ == State::Joined ? "connection lost: " : "could not join: ") + e.text);
        } else if (e.kind == wl::Event::Message) {
            on_message(e);
        }
    }
}

bool Client::await_snapshot(double timeout_s, proto::Snapshot* out, std::string* why) {
    std::lock_guard<std::mutex> lk(mu_);
    const double t0 = now();
    double log_s = t0;
    NXLOG_I(kTag, "client: the boot load asks for the save: waiting up to %.0f s for the server's snapshot", timeout_s);
    for (;;) {
        const double t = now();
        pump(t);
        if (have_snapshot_) {
            *out = std::move(snapshot_);
            snapshot_ = {};
            have_snapshot_ = false;
            snapshot_served_ = true;
            NXLOG_I(kTag, "client: snapshot handed to the boot load %.2f s after it asked (%zu files, %zu bytes)", t - t0, out->files.size(),
                    snapshot_sizes_.raw);
            return true;
        }
        if (state_ == State::Ended) {
            *why = "the session with the server ended before its snapshot came";
            return false;
        }
        if (t - t0 > timeout_s) {
            *why = "no snapshot from the server within " + std::to_string(static_cast<int>(timeout_s)) + " s";
            if (link_) link_->close(conn_, proto::kByeNoSnapshot, "no snapshot came");
            end(*why);
            return false;
        }
        if (t - log_s >= kWaitLogSeconds) {
            log_s = t;
            NXLOG_I(kTag, "client: still waiting for the snapshot (%.0f s; %s)", t - t0,
                    state_ == State::Joined ? "joined, the server is saving its world" : "connecting");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(kPumpMs));
    }
}

// The own player's position to the server at kPositionHz, unreliable (the server keeps only the newest seq; D1: the client walks its own avatar).
void Client::send_position(double now_s) {
    if (now_s - pos_s_ < 1.0 / kPositionHz || travel::holding()) return;   // P7: none during an area travel
    proto::Position p;
    bool air = false;
    if (!replica::own_position(p.pos, &p.heading, &air, &p.anim)) return;
    pos_s_ = now_s;
    p.seq = ++pos_seq_;
    p.flags = static_cast<uint8_t>((own_player::placed() ? proto::kPosPlaced : 0) | (air ? proto::kPosAirborne : 0));
    if (p.flags & proto::kPosPlaced && !placed_sent_) {
        placed_sent_ = true;
        NXLOG_I(kTag, "client: position %u is the first placed one: (%.1f, %.1f, %.1f)", p.seq, p.pos[0], p.pos[1], p.pos[2]);
    }
    const std::vector<uint8_t> body = proto::encode(p);
    if (!link_->send(conn_, wl::Channel::Unreliable, proto::frame(proto::Kind::Position, body.data(), body.size()))) {
        if (++pos_fail_ <= 5) NXLOG_W(kTag, "client: position %u not sent (link refused it; %llu so far)", p.seq, static_cast<unsigned long long>(pos_fail_));
        return;
    }
    ++pos_tx_;
    if (p.seq == 1) NXLOG_I(kTag, "client: first own position to the server: (%.1f, %.1f, %.1f) heading %.2f, %.0f/s from now", p.pos[0], p.pos[1], p.pos[2],
                            p.heading, kPositionHz);
}

// P4: the actions the cut points captured (cuts::take), reliable, in order; P5a: the talk intents and the talk answers (talk::take_*).
void Client::send_intents() {
    std::vector<proto::Intent> ins = cuts::take();
    for (proto::Intent& in : talk::take_intents()) ins.push_back(std::move(in));
    for (proto::Intent& in : menu_cuts::take()) ins.push_back(std::move(in));   // P6a
    for (proto::Intent& in : outcomes::take()) ins.push_back(std::move(in));    // P6c
    for (proto::Intent& in : building_cuts::take()) ins.push_back(std::move(in)); // H6
    for (proto::Intent& in : follow_call::take()) ins.push_back(std::move(in));   // the d-pad follow call
    for (const proto::Intent& in : ins) {
        const std::vector<uint8_t> body = proto::encode(in);
        const bool ok = link_->send(conn_, wl::Channel::Reliable, proto::frame(proto::Kind::Intent, body.data(), body.size()));
        ++intents_tx_;
        NXLOG_I(kTag, "client: intent %u %s %s (%zu bytes; %llu sent)", in.seq, proto::intent_name(in.type), ok ? "sent" : "COULD NOT be queued",
                body.size(), static_cast<unsigned long long>(intents_tx_));
    }
    for (const proto::Answer& a : talk::take_answers()) {
        const std::vector<uint8_t> body = proto::encode(a);
        const bool ok = link_->send(conn_, wl::Channel::Reliable, proto::frame(proto::Kind::Answer, body.data(), body.size()));
        NXLOG_I(kTag, "client: answer to talk %u seq %u (type %u index %u) %s", a.talk, a.seq, static_cast<unsigned>(a.type), a.index,
                ok ? "sent" : "COULD NOT be queued");
    }
    for (const proto::Travel& t : travel::take_outgoing()) {   // P7
        const std::vector<uint8_t> body = proto::encode(t);
        const bool ok = link_->send(conn_, wl::Channel::Reliable, proto::frame(proto::Kind::Travel, body.data(), body.size()));
        NXLOG_I(kTag, "client: travel %s for move %u (stage %u) %s", proto::travel_name(t.type), t.id, t.stage, ok ? "sent" : "COULD NOT be queued");
    }
    for (const proto::CraftResult& cr : craft::take_out()) {   // H14
        const std::vector<uint8_t> body = proto::encode(cr);
        const bool ok = link_->send(conn_, wl::Channel::Reliable, proto::frame(proto::Kind::CraftResult, body.data(), body.size()));
        NXLOG_I(kTag, "client: CraftResult seq %u (recipe %u x%u) %s", cr.seq, static_cast<unsigned>(cr.recipe_id),
                static_cast<unsigned>(cr.count), ok ? "sent" : "COULD NOT be queued");
    }
    for (const proto::Photo& p : photo::take_out()) {   // H15
        const std::vector<uint8_t> body = proto::encode(p);
        const bool ok = link_->send(conn_, wl::Channel::Reliable, proto::frame(proto::Kind::Photo, body.data(), body.size()));
        NXLOG_I(kTag, "client: Photo %s seq %u (arg %u, %zu B) %s", proto::photo_type_name(p.type), p.seq,
                static_cast<unsigned>(p.subject_or_slot), p.image.size(), ok ? "sent" : "COULD NOT be queued");
    }
    proto::Logs bundle;   // the answer to a gather-logs, once its worker zipped it
    while (logs_reply::take(&bundle)) {
        const std::vector<uint8_t> body = proto::encode(bundle);
        const bool ok = link_->send(conn_, wl::Channel::Reliable, proto::frame(proto::Kind::Logs, body.data(), body.size()));
        NXLOG_I(kTag, "client: logs for gather %u (%zu bytes) %s", bundle.id, body.size(), ok ? "sent" : "COULD NOT be queued");
    }
    std::vector<proto::DigestResync> resyncs;   // H13: this client's mismatch reports, each asking for one domain's snapshot
    if (digest::take_out(&resyncs)) {
        for (const proto::DigestResync& r : resyncs) {
            const std::vector<uint8_t> body = proto::encode(r);
            const bool ok = link_->send(conn_, wl::Channel::Reliable, proto::frame(proto::Kind::DigestResync, body.data(), body.size()));
            NXLOG_I(kTag, "client: DigestResync request (%zu bytes) %s", body.size(), ok ? "sent" : "COULD NOT be queued");
        }
    }
}

void Client::frame(double now_s) {
    std::unique_lock<std::mutex> lk(mu_, std::try_to_lock);
    if (!lk.owns_lock()) return;   // await_snapshot is pumping
    pump(now_s);
    if (state_ != State::Joined) return;
    if (unhandled_ != unhandled_logged_) {
        NXLOG_I(kTag, "client: %llu messages of kinds this build does not handle yet dropped (last: %s)",
                static_cast<unsigned long long>(unhandled_ - unhandled_logged_), unhandled_last_.c_str());
        unhandled_logged_ = unhandled_;
    }
    send_position(now_s);
    send_intents();
    if (now_s - rtt_log_s_ < 1.0) return;
    rtt_log_s_ = now_s;
    NXLOG_I(kTag, "client: last second: %llu entity states (%llu rows, %llu B), %llu spawns, %llu despawns, %llu times in; %llu positions out "
                  "(%u in all)",
            static_cast<unsigned long long>(rx_states_ - rx_states_log_), static_cast<unsigned long long>(rx_rows_ - rx_rows_log_),
            static_cast<unsigned long long>(rx_state_bytes_ - rx_state_bytes_log_), static_cast<unsigned long long>(rx_spawns_ - rx_spawns_log_),
            static_cast<unsigned long long>(rx_despawns_ - rx_despawns_log_), static_cast<unsigned long long>(rx_times_ - rx_times_log_),
            static_cast<unsigned long long>(pos_tx_ - pos_tx_log_), pos_seq_);
    rx_states_log_ = rx_states_;
    rx_rows_log_ = rx_rows_;
    rx_state_bytes_log_ = rx_state_bytes_;
    rx_spawns_log_ = rx_spawns_;
    rx_despawns_log_ = rx_despawns_;
    rx_times_log_ = rx_times_;
    pos_tx_log_ = pos_tx_;
    wl::Stats st;
    if (!link_->stats(conn_, &st)) return;
    NXLOG_I(kTag, "client: rtt %.1f ms (min %.1f, var %.1f), up %llu B/s, down %llu B/s, resent %llu, queued %zu B, idle %.0f ms, slot %u, %.0f s in",
            st.rtt_ms, st.rtt_min_ms, st.rtt_var_ms, static_cast<unsigned long long>(st.tx_bps), static_cast<unsigned long long>(st.rx_bps),
            static_cast<unsigned long long>(st.resent), st.queued_bytes, st.idle_ms, welcome_.slot, now_s - joined_s_);
}

void Client::stop() {
    std::lock_guard<std::mutex> lk(mu_);
    if (!link_) return;
    if (state_ == State::Joined || state_ == State::Connecting) NXLOG_I(kTag, "client: leaving the server (game closing)");
    link_->stop(proto::kByeClientQuit, "the player closed the game");
    link_.reset();
    state_ = State::Ended;
}

}  // namespace nxrt::games::pkp::world::client
