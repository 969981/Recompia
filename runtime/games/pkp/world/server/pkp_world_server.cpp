// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the session layer (pkp_world_server.h).
#include "world/shared/pkp_world_cells.h"
#include "world/server/pkp_world_server.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "core/pkp_layout.h"
#include "nxrt/build_id.h"
#include "nxrt/entropy.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_trace.h"
#include "nxrt/text.h"
#include "world/server/pkp_world_ability_credit.h"
#include "world/server/pkp_world_photo_count.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_backups.h"
#include "world/server/pkp_world_bodies.h"
#include "world/server/pkp_world_moments.h"
#include "world/server/pkp_world_dirty.h"
#include "world/server/pkp_world_entities.h"
#include "world/server/pkp_world_executor.h"
#include "world/server/pkp_world_followers.h"
#include "world/server/pkp_world_logs.h"
#include "world/server/pkp_world_player_data.h"
#include "world/server/pkp_world_records.h"
#include "world/server/pkp_world_habitat_sync.h"
#include "world/server/pkp_world_items_sync.h"
#include "world/server/pkp_world_party_sync.h"
#include "world/server/pkp_world_stand_sync.h"
#include "world/server/pkp_world_bubble_sync.h"
#include "world/server/pkp_world_regions.h"
#include "world/server/pkp_world_scene_limits.h"
#include "world/server/pkp_world_snapshot.h"
#include "world/server/pkp_world_state_check.h"
#include "world/server/pkp_world_pc_lesson.h"
#include "world/server/pkp_world_story_moves.h"
#include "world/server/pkp_world_story_players.h"
#include "world/server/pkp_world_strength.h"
#include "world/server/pkp_world_talks.h"
#include "world/server/pkp_world_tunnel.h"
#include "world/shared/pkp_world_ledger.h"
#include "world/shared/pkp_world_msg_policy.h"
#include "world/shared/pkp_world_net_codec.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server {
namespace {

namespace wl = nxrt::world_link;
using proto::kTag;
// Player-manager indices identify bodies. The dedicated process retains host authority for every seat.
constexpr int kNativeMembers = players::kSlots;
constexpr double kStatusLogSeconds = 60.0;   // the status block in the log while players are connected
constexpr float kJumpUnits = 300.0f;         // one position further than this from the last (a run is ~25 units per 50 ms) is logged

std::string short_uuid(const std::string& u) { return u.size() > 8 ? u.substr(0, 8) : u; }

std::string fmt(const char* f, ...) __attribute__((format(printf, 1, 2)));
std::string fmt(const char* f, ...) {
    char b[512];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(b, sizeof b, f, ap);
    va_end(ap);
    return b;
}

}  // namespace

bool Server::start(const Config& cfg, uint64_t main_base, std::string* err) {
    cfg_ = cfg;
    main_base_ = main_base;
    const int limit = cfg.experimental_four_players ? kNativeMembers : kNativeMembers - 1;
    cap_ = std::clamp(cfg.max_players, 1, limit);
    slots_.clear();
    slots_.resize(static_cast<size_t>(std::min(cap_ + 1, kNativeMembers)));
    while (!session_) entropy::fill(&session_, sizeof session_);
    wl::Options o;
    o.log_tag = "wlink";
    o.port = cfg.port;
    o.max_conns = slots_.size() + 2;   // room to answer a full server's extra joins with our own reason
    o.relay_address = cfg.relay_address;
    o.relay_id = cfg.server_id;
    link_ = wl::Endpoint::listen(o, err);
    if (!link_) return false;
    records::load();
    player_data::load();
    if (cfg.max_players > limit)
        NXLOG_W(kTag, "server: world_max_players = %d, capped to %d players by the world settings", cfg.max_players, cap_);
    NXLOG_I(kTag, "server: session %08x on UDP port %u, up to %d players, password %s, protocol %u", session_,
            static_cast<unsigned>(link_->local_port()), cap_, cfg.password.empty() ? "none" : "set", static_cast<unsigned>(proto::kProtocolVersion));
    return true;
}

void Server::ensure_local_hello() {
    if (have_local_) return;
    local_ = proto::local_hello(main_base_);
    have_local_ = !local_.main_build.empty();
    NXLOG_I(kTag, "server: build runtime %s, main %s, sites %s (binary %s)%s", local_.runtime_build.c_str(), local_.main_build.c_str(),
            local_.sites.c_str(), nxrt::runtime_build_id().c_str(),
            have_local_ ? "" : " (main not loaded yet: joins are refused until it is)");
}

Server::Slot* Server::slot_of(wl::ConnId conn) {
    for (Slot& s : slots_)
        if (s.state == Slot::Connected && s.conn == conn) return &s;
    return nullptr;
}

int Server::players() const {
    int n = 0;
    for (const Slot& s : slots_) n += s.state == Slot::Connected;
    return n;
}

int Server::pick_slot(const std::string& uuid) const {
    int seated = 0;
    for (int i = 0; i < static_cast<int>(slots_.size()); ++i) {
        if (slots_[i].state == Slot::Held && slots_[i].uuid == uuid) return i;
        seated += slots_[i].state != Slot::Free;
    }
    if (seated >= cap_) return -1;
    // The configured limit counts visitors, not seat numbers. A fence can force a small server to use a higher native seat.
    // Offer the server's existing body last, and only when the operator enabled every native seat.
    const int candidates = cap_ == kNativeMembers ? kNativeMembers : kNativeMembers - 1;
    for (int n = 1; n <= candidates; ++n) {
        const int i = n % kNativeMembers;
        if (i < static_cast<int>(slots_.size()) && slots_[i].state != Slot::Free) continue;
        if (strength::fenced(static_cast<unsigned>(i))) {
            NXLOG_I(kTag, "server: slot %d skipped for a join: %s", i,
                    strength::quarantined(static_cast<unsigned>(i)) ? "quarantined until the server restarts"
                                                                    : "an unresolved Strength grant or pickup fences it");
            continue;
        }
        return i;
    }
    return -1;
}

// Complete any reserved dispatch before changing the seat. No fence survives this call.
void Server::leave_stream(Slot& s, bool departed) {
    const int slot = static_cast<int>(&s - slots_.data());
    NXLOG_I(kTag, "server: %s (slot %d) ability stream left (epoch %llu): its queued ability work is refused until a new stream is bound", s.name.c_str(),
            slot, static_cast<unsigned long long>(s.ability.epoch));
    executor::on_leave(slot);
    tunnel::unseat(static_cast<unsigned>(slot), departed);
    ledger::abandon(static_cast<unsigned>(slot), 0, "the player's stream ended");
    s.ability.epoch = 0;
}

void Server::free_slot(Slot& s, const char* why) {
    log_unsaved_cells(why);
    leave_stream(s);
    const unsigned slot = static_cast<unsigned>(&s - slots_.data());
    talks::leaving(slot, why);
    followers::unseat(slot, why);   // before the body: letting its followers go needs it
    bodies::unseat(slot, s.name + " " + short_uuid(s.uuid) + " (" + why + ")");
    entities::seat(slot, false);   // its body's despawn goes to every client with the next sample
    actions::unseat(slot);
    logs::gone(slot);
    ability_credit::unseat(slot);
    state_check::unseat(slot);
    ledger::end(slot, why);
    player_data::unseat(slot);
    records::flush(now_s_, true, why);
    player_data::flush(now_s_, true, why);
    s = Slot{};
    arm_empty_save(why);   // after the seat is Free, so the leaving player no longer counts as connected
}

void Server::refuse(wl::ConnId conn, const std::string& peer, const std::string& who, uint16_t code, const std::string& text) {
    NXLOG_I(kTag, "server: join of %s from %s refused: %s (code 0x%x): %s", who.c_str(), peer.c_str(), proto::code_name(code),
            static_cast<unsigned>(code), text.c_str());
    link_->refuse(conn, code, text);
}

void Server::on_request(const wl::Event& e) {
    ensure_local_hello();
    proto::Hello h;
    std::string why;
    if (!proto::decode(e.data, &h, &why)) return refuse(e.conn, e.peer, "?", proto::kRefuseBadHello, why);
    std::string who = (h.name.empty() ? std::string("(no name)") : h.name) + " " + short_uuid(h.uuid);
    if (!have_local_) return refuse(e.conn, e.peer, who, proto::kRefuseMainBuild, "the server is still starting; try again in a moment");
    if (const uint16_t c = proto::check_build(h, local_, &why)) {
        NXLOG_I(kTag, "server: %s builds: runtime %s main %s sites %s", who.c_str(), h.runtime_build.c_str(), h.main_build.c_str(), h.sites.c_str());
        return refuse(e.conn, e.peer, who, c, why);
    }
    if (!proto::valid_uuid(h.uuid)) return refuse(e.conn, e.peer, who, proto::kRefuseBadUuid, "the player UUID is not 32 hex digits");
    if (!cfg_.password.empty() && h.password != cfg_.password)
        return refuse(e.conn, e.peer, who, proto::kRefusePassword, h.password.empty() ? "this server needs a password" : "wrong password");
    // Check before reading a bag or replacing a still-connected player. Only disclose the server's list after authentication.
    if (local_.shared_mods == proto::kInvalidSharedMods || h.shared_mods == proto::kInvalidSharedMods)
        return refuse(e.conn, e.peer, who, proto::kRefuseMods,
                      local_.shared_mods == proto::kInvalidSharedMods ? "Check the server's co-op mod versions and settings, then restart it."
                                                                    : "Check your co-op mod versions and settings, then restart the game.");
    if (h.shared_mods != local_.shared_mods)
        return refuse(e.conn, e.peer, who, proto::kRefuseMods,
                      local_.shared_mods.empty() ? "This server uses no shared mods. Disable shared mods and restart the game."
                                                 : "Match these co-op mods, versions and settings, then restart the game: " + local_.shared_mods);
    if (const records::Record* prev = records::find(h.uuid); prev && !prev->bag_kept.empty())
        return refuse(e.conn, e.peer, who, proto::kRefuseBadRecord,
                      "your saved bag in players.txt could not be read by this server; it was kept unchanged so nothing is lost");
    // Refuse before replacing an existing connection, including while the server is still on the departure map.
    if (trip_.state != Trip::None && trip_.has_dream)
        return refuse(e.conn, e.peer, who, proto::kRefuseFull, "everyone is travelling to a Dream Island; join again once they return");
    if (dream::active(main_base_)) {
        const int seat = pick_slot(h.uuid);
        const bool held_alone = !players() && seat >= 0 && seat < static_cast<int>(slots_.size()) && slots_[seat].state == Slot::Held;
        return refuse(e.conn, e.peer, who, proto::kRefuseFull,
                      held_alone ? fmt("you disconnected on a Dream Island; the island will close in about %.0f s and return to the mainland — join again then",
                                       kHoldSeconds)
                                 : "everyone is on a Dream Island right now — try again once they return");
    }
    for (Slot& s : slots_) {
        // The same player again while its old connection still counts: a client that crashed or was killed restarts well inside the
        // link's timeout. The new join wins: the old connection is closed and its slot held, so the join below is that slot's rejoin.
        if (s.state != Slot::Connected || s.uuid != h.uuid) continue;
        NXLOG_I(kTag, "server: %s joins again from %s while its old connection %u (slot %d, from %s, %.1f s) still counts: the old one is "
                      "closed and the new one takes the slot", who.c_str(), e.peer.c_str(), s.conn, static_cast<int>(&s - slots_.data()),
                s.peer.c_str(), now_s_ - s.since_s);
        trace::report(static_cast<int>(&s - slots_.data()), "connection-replaced");
        leave_stream(s);
        link_->close(s.conn, proto::kByeSlotLost, "the same player joined again from " + e.peer);
        talks::leaving(static_cast<unsigned>(&s - slots_.data()), "the player joined again");
        s.state = Slot::Held;
        s.conn = 0;
        s.awaiting = false;
        s.streaming = s.travelling = false;
        s.since_s = now_s_;
    }
    const int i = pick_slot(h.uuid);
    if (i < 0) {
        bool fenced = false;
        for (int k = cap_ == kNativeMembers ? 0 : 1; k < kNativeMembers; ++k) fenced = fenced || strength::fenced(static_cast<unsigned>(k));
        return refuse(e.conn, e.peer, who, proto::kRefuseFull,
                      fenced ? fmt("no seat is free (%d of %d players): a seat is still out of use after an interrupted carry", players(), cap_)
                             : fmt("the server is full (%d of %d players)", players(), cap_));
    }
    if (i >= static_cast<int>(slots_.size())) slots_.resize(static_cast<size_t>(i) + 1);
    // A held seat whose native Strength ownership is unresolved is not re-seated, even for its own player. Once the hold ends the
    // seat is freed and a later join gets another one.
    if (slots_[i].state == Slot::Held && strength::fenced(static_cast<unsigned>(i)))
        return refuse(e.conn, e.peer, who, proto::kRefuseSameUuid,
                      fmt("your previous seat is still releasing a carried object; join again in about %.0f s", kHoldSeconds));
    Slot& s = slots_[i];
    const bool rejoin = s.state == Slot::Held;
    const double held = rejoin ? now_s_ - s.since_s : 0;
    const bool talking = rejoin && talks::running(static_cast<unsigned>(i));   // the talk they left still plays, on default answers
    s.draining = false;
    // Both Free and Held seats have retired their prior stream before any new seating.
    s.ability = {};
    s.state = Slot::Connected;
    s.uuid = h.uuid;
    s.name = h.name;
    s.peer = e.peer;
    s.conn = e.conn;
    s.last_pp_seq = 0;
    s.last_credit_seq = 0;
    s.last_photo_seq = 0;
    s.since_s = now_s_;
    ++s.joins;
    const records::Record* prev = records::find(h.uuid);
    const bool existed = prev != nullptr;
    // The world's own record of who this is comes first: the name in hello may only be the launcher profile's. A character this player
    // made before counts as chosen until the world has a choice of its own. The placeholder is no choice: older imports kept it as one.
    const auto real = [](const std::string& n) { return !n.empty() && n != proto::kPlaceholderName; };
    const bool own_name = h.own_name && real(h.name) && !(existed && prev->name_chosen && real(prev->name));
    const std::string want_name = own_name ? h.name : existed && (prev->name_chosen || real(prev->name)) ? prev->name : real(h.name) ? h.name : std::string(proto::kPlaceholderName);
    if (real(h.name) && h.name != want_name)
        NXLOG_I(kTag, "server: slot %zu joined as '%s'; this world knows the player as '%s', which stays", static_cast<size_t>(i), h.name.c_str(), want_name.c_str());
    records::Record& rec = records::touch(h.uuid, want_name);
    const std::string shown = !rec.name.empty() ? rec.name : want_name;
    const bool own_look = !rec.look_chosen && records::set_look(h.uuid, h.look, "sent in the hello");
    s.carry = {};
    if (offers_carry(h.uuid)) {
        s.carry.state = Slot::Carry::Offered;
        s.carry.name = own_name;
        s.carry.look = own_look;
    } else {
        records::set_chosen(h.uuid, own_name, own_look);
    }
    s.name = shown;
    who = shown + " " + short_uuid(h.uuid);
    proto::Welcome w;
    w.slot = static_cast<uint8_t>(i);   // the PM slot = the player's member index
    w.max_players = static_cast<uint8_t>(cap_);
    w.players = static_cast<uint8_t>(players());
    w.session = session_;
    w.tick_hz = static_cast<uint16_t>(tick_hz_ + 0.5);
    w.name = shown;
    w.flags = static_cast<uint8_t>((existed ? proto::kWelcomeKnown : 0) | (rec.name_chosen || own_name ? 0 : proto::kWelcomeAskName) |
                                   (rec.look_chosen || own_look ? 0 : proto::kWelcomeAskLook));
    if (s.carry.state == Slot::Carry::Offered) {
        w.v2_group = cfg_.v2_group;
        if (h.uuid == cfg_.owner) w.flags |= proto::kWelcomeOldBag;
        NXLOG_I(kTag, "server: %s can still take over their character of the first online co-op%s", who.c_str(),
                h.uuid == cfg_.owner ? " (the world's owner: what the save's own bag did not have)" : "");
    }
    for (const msg_policy::Closed& m : msg_policy::closed_here()) w.closed_messages.push_back({m.type, m.kinds});
    if (!link_->accept(e.conn, proto::encode(w))) {
        NXLOG_W(kTag, "server: %s: the link no longer waits for this join (connection %u); slot %d freed", who.c_str(), e.conn, w.slot);
        if (rejoin) free_slot(s, "rejoin lost before the welcome");
        else s = Slot{};
        return;
    }
    trace::begin(i, session_, w.slot);
    ledger::begin(w.slot, session_, who);
    trace::event(i, "connection=%u join=%u", e.conn, s.joins);
    if (rejoin)
        NXLOG_I(kTag, "server: %s rejoined slot %d from %s after %.1f s away (build %s, join %u; players %d/%d)", who.c_str(), w.slot,
                e.peer.c_str(), held, h.runtime_build.c_str(), s.joins, players(), cap_);
    else
        NXLOG_I(kTag, "server: %s (UUID %s) joined slot %d from %s (build %s, connection %u; players %d/%d)", who.c_str(), h.uuid.c_str(),
                w.slot, e.peer.c_str(), h.runtime_build.c_str(), e.conn, players(), cap_);
    if (!existed) records::flush(now_s_, true, "new player record");
    NXLOG_I(kTag, "server: %s: name %s, look %s", who.c_str(), rec.name_chosen ? "chosen" : "not chosen yet: its game asks",
            rec.look_chosen ? "chosen" : rec.look.empty() ? "not chosen yet: the game's random one until then" : "not chosen yet: the recorded one until then");
    bodies::Seating seating;
    seating.who = who;
    seating.uuid = h.uuid;
    seating.look = rec.look;
    seating.has_pos = rec.has_pos;
    std::memcpy(seating.pos, rec.pos, sizeof seating.pos);
    seating.heading = rec.heading;
    bodies::seat(static_cast<unsigned>(i), seating);   // a held slot keeps its body
    // Nobody sees the body before its player stands in the world (on_position): until then it waits at an empty spot.
    // a rejoin of a held slot: the record has its last bag. The bag of a talk that still plays is in use and newer: it stays
    if (!talking) actions::seat(static_cast<unsigned>(i), h.uuid, who, rec.has_bag, rec.bag);
    else NXLOG_I(kTag, "server: %s is back while the talk it left plays to its end: seat, body and bag stay as they are", who.c_str());
    // the talks' <pname;N> tags and the acting scope's m_PlayerName get the player's own name; `who` (name + UUID head) is a log label
    player_data::seat(static_cast<unsigned>(i), h.uuid, shown, who);
    // Followers are seated in on_position once the server body is placed at the player's real position.
    s.placed = s.indoors = false;
    s.unplaced_rx = 0;
    s.have_last = false;
    s.pos_rx = s.pos_rx_logged = s.pos_stale = 0;   // a rejoining client counts its positions from 1 again
    s.pos_seq = 0;
    s.pos_last_s = 0;
    s.absent = false;
    s.streaming = false;
    s.sent.clear();
    s.travelling = false;
    s.awaiting = true;
    s.asked_s = now_s_;
    if (travel_holds_joins()) NXLOG_I(kTag, "server: %s waits for its save until the area move under way is over", who.c_str());
    else ask_world_save((rejoin ? "rejoin of " : "join of ") + who);
}

void Server::on_disconnected(const wl::Event& e) {
    Slot* s = slot_of(e.conn);
    if (!s) {   // a refused join, or one the link refused for us
        NXLOG_D(kTag, "server: connection %u from %s ended before a join: %s (%s)", e.conn, e.peer.c_str(), wl::reason_name(e.reason), e.text.c_str());
        return;
    }
    const int slot = static_cast<int>(s - slots_.data());
    const double stayed = now_s_ - s->since_s;
    const bool clean = e.reason == wl::Reason::Closed || (e.reason == wl::Reason::PeerClosed && e.code == proto::kByeClientQuit);
    if (clean) {
        NXLOG_I(kTag, "server: %s %s left slot %d after %.1f s: %s (code 0x%x %s: %s)", s->name.c_str(), short_uuid(s->uuid).c_str(),
                slot, stayed, wl::reason_name(e.reason), static_cast<unsigned>(e.code), proto::code_name(e.code), e.text.c_str());
        if (!drain_seat(*s, "left")) free_slot(*s, "left");
    } else {
        trace::report(slot, wl::reason_name(e.reason));
        NXLOG_I(kTag, "server: %s %s dropped from slot %d after %.1f s: %s (%s); the slot waits %.0f s for a rejoin", s->name.c_str(),
                short_uuid(s->uuid).c_str(), slot, stayed, wl::reason_name(e.reason), e.text.c_str(), kHoldSeconds);
        log_unsaved_cells("a player dropped");
        hold_slot(*s, "dropped (slot held)");
    }
}

// A seat whose connection is gone but whose body and record stay for a rejoin within kHoldSeconds (a drop, or a travel that could not
// carry the player on). The caller closes the connection first when it is still open.
void Server::hold_slot(Slot& s, const char* why) {
    const unsigned slot = static_cast<unsigned>(&s - slots_.data());
    talks::leaving(slot, why);
    leave_stream(s);
    s.state = Slot::Held;   // the body stays for a rejoin
    // ... but nobody sees it until then: it stood streamed at its last spot for the whole hold, and a rejoin moved that "husk" to the
    // new place with its followers walking over. The rejoin's seat shows it again.
    entities::seat(slot, false);
    s.absent = false;
    state_check::unseat(slot);
    ledger::end(slot, why);
    logs::gone(slot);                        // nor a gather-logs
    followers::release(slot, why);           // its followers stop
    s.conn = 0;
    s.awaiting = s.streaming = s.travelling = false;
    s.since_s = now_s_;
    records::flush(now_s_, true, why);
    arm_empty_save(why);
}

bool Server::drain_seat(Slot& s, const char* why) {
    const unsigned slot = static_cast<unsigned>(&s - slots_.data());
    talks::leaving(slot, why);
    if (!talks::running(slot)) return false;
    if (s.state != Slot::Held) hold_slot(s, why);
    s.draining = true;
    NXLOG_I(kTag, "server: %s (slot %u) %s during a talk: seat, body and bag stay until it has played to its end", s.name.c_str(), slot, why);
    return true;
}

void Server::send_talks() {
    for (const talks::Out& o : talks::take()) {
        const std::vector<uint8_t> body = proto::encode(o.present);
        for (size_t i = 0; i < slots_.size(); ++i) {
            Slot& s = slots_[i];
            if ((o.slot != talks::kEveryone && o.slot != static_cast<int>(i)) || s.state != Slot::Connected || !s.streaming) continue;
            const bool ok = send_reliable(s, proto::Kind::Present, body);
            if (!ok) NXLOG_W(kTag, "server: talk %u %s to slot %zu COULD NOT be queued", o.present.talk, proto::present_name(o.present.type), i);
        }
    }
}

void Server::on_message(const wl::Event& e) {
    const proto::KindInfo* k = nullptr;
    const uint8_t* body = nullptr;
    size_t n = 0;
    std::string why;
    Slot* s = slot_of(e.conn);
    const std::string who = s ? s->name + " " + short_uuid(s->uuid) : "connection " + std::to_string(e.conn);
    if (!proto::parse(e.data, e.channel, &k, &body, &n, &why)) {
        NXLOG_I(kTag, "server: message from %s refused: %s", who.c_str(), why.c_str());
        return;
    }
    NXLOG_D(kTag, "server: %s from %s, %zu bytes", k->name, who.c_str(), n);
    if (k->kind == proto::Kind::Position && s) return on_position(*s, body, n);
    if (k->kind == proto::Kind::Intent && s) return on_intent(*s, body, n);
    if (k->kind == proto::Kind::Answer && s) return on_answer(*s, body, n);
    if (k->kind == proto::Kind::Character && s) return on_character(*s, body, n);
    if (k->kind == proto::Kind::CarryOver && s) return on_carry(*s, body, n);
    if (k->kind == proto::Kind::Travel && s) return on_travel(*s, body, n);
    if (k->kind == proto::Kind::Logs && s) {   // gather-logs (pkp_world_logs.h)
        proto::Logs l;
        if (!proto::decode(body, n, &l, &why) || l.type != proto::LogsType::Bundle) {
            NXLOG_I(kTag, "server: Logs from %s refused: %s", who.c_str(), why.empty() ? "not a Bundle" : why.c_str());
            return;
        }
        logs::on_bundle(static_cast<unsigned>(s - slots_.data()), std::move(l), now_s_);
        return;
    }
    if (k->kind == proto::Kind::GameEvent || k->kind == proto::Kind::Roster || k->kind == proto::Kind::CarryResult) {
        NXLOG_W(kTag, "server: %s from %s refused: only the server sends them", k->name, who.c_str());
        return;
    }
    if (k->kind == proto::Kind::Photo && s) {
        proto::Photo photo;
        if (!proto::decode(body, n, &photo, &why)) {
            NXLOG_W(kTag, "server: Photo from %s refused: %s", who.c_str(), why.c_str());
            return;
        }
        if (photo.type == proto::PhotoType::PlaceSlot) {
            NXLOG_I(kTag, "server: manual photo replay disabled for %s", who.c_str());
            return;
        }
        if (photo.seq <= s->last_photo_seq) {
            NXLOG_I(kTag, "server: Photo %u from %s was counted already (last %u)", photo.seq, who.c_str(), s->last_photo_seq);
            return;
        }
        s->last_photo_seq = photo.seq;
        photo_count::push(static_cast<unsigned>(s - slots_.data()), photo);
        return;
    }
    if (k->kind == proto::Kind::NativeTunnel && s) {
        proto::NativeTunnel nt;
        if (!proto::decode(body, n, &nt, &why)) {
            ledger::Event bad;
            bad.slot = static_cast<unsigned>(s - slots_.data());
            bad.type = nt.type_hash;
            bad.bytes = static_cast<int>(n);
            bad.outcome = ledger::Outcome::RefusedByGate;
            bad.why = "not readable: " + why;
            ledger::record(bad);
            NXLOG_I(kTag, "server: NativeTunnel from %s refused: %s", who.c_str(), why.c_str());
            return;
        }
        const int slot = static_cast<int>(s - slots_.data());
        auto& stream = s->ability;
        const bool stream_match = slot >= 0 && slot < static_cast<int>(slots_.size()) &&
                                  nt.session == session_ && nt.snapshot_id == stream.snapshot_id && nt.epoch == stream.epoch;
        const bool seq_fresh = nt.seq > stream.tunnel_rx_seq;
        const uint32_t nt_seq = nt.seq;
        const uint32_t nt_hash = nt.type_hash;
        // A client asks only once its own game has the player in place, and says so with its next position, which can come later or get lost.
        // Entering and leaving a building needs no place: the game's handler takes the member and the room. A refused entry would leave the
        // count of that room one too low once the player leaves.
        const bool early_room = !s->placed && nt_hash == layout::kMsgHashReqRoom;
        ledger::Event le;
        le.slot = static_cast<unsigned>(slot);
        le.type = nt.type_hash;
        le.epoch = nt.epoch;
        le.seq = nt.seq;
        le.bytes = static_cast<int>(nt.payload.size());
        le.outcome = ledger::Outcome::Received;
        // A stale or repeated sequence must not settle the message that really has it.
        const bool own_seq = stream_match && seq_fresh;
        own_seq ? ledger::open(le) : ledger::record(le);
        if (slot < 0 || slot >= static_cast<int>(slots_.size()))
            why = "slot is not a visitor seat";
        else if (!stream_match)
            why = "wrong session, snapshot or epoch";
        else if (!seq_fresh)
            why = "stale or duplicate tunnel sequence";
        else if (!s->streaming || s->awaiting || s->absent || (!s->placed && !early_room))
            why = "player not ready";
        else if (!msg_policy::to_server(nt.type_hash))
            why = msg_policy::why_closed(nt.type_hash);
        else if (nt.liquid_origin && (nt.type_hash != layout::kMsgHashChangeBlock || nt.selection_seq || nt.cast_serial))
            why = "liquid origin on a request that is not a contextual ChangeBlock";  // never paired with a wheel cast
        else if (tunnel::push_incoming(static_cast<unsigned>(slot), std::move(nt), &why)) {
            stream.tunnel_rx_seq = nt_seq;
            if (early_room) NXLOG_I(kTag, "server: room request of slot %d seq=%u taken before its first placed position", slot, nt_seq);
            return;
        }
        if (stream_match && seq_fresh && s->streaming && ledger::reply_type(nt_hash)) {
            stream.tunnel_rx_seq = nt_seq;
            tunnel::push_refused(static_cast<unsigned>(slot), std::move(nt), why);
        }
        le.outcome = msg_policy::to_server(nt_hash) ? ledger::Outcome::RefusedByGate : ledger::Outcome::UnknownType;
        le.why = why;
        own_seq ? ledger::close(le) : ledger::record(le);
        NXLOG_W(kTag, "server: NativeTunnel slot=%d seq=%u type=%s (0x%08x) refused: %s (last_seq=%u)",
                slot, nt_seq, net_codec::type_name(nt_hash), nt_hash, why.c_str(), stream.tunnel_rx_seq);
        return;
    }
    if (k->kind == proto::Kind::StateReport && s) {
        proto::StateReport report;
        if (!proto::decode(body, n, &report, &why)) {
            NXLOG_I(kTag, "server: StateReport from %s refused: %s", who.c_str(), why.c_str());
            return;
        }
        state_check::on_report(static_cast<unsigned>(s - slots_.data()), who, std::move(report));
        return;
    }
    if (k->kind == proto::Kind::AbilityPP && s) {
        proto::AbilityPP msg;
        if (!proto::decode(body, n, &msg, &why)) {
            NXLOG_I(kTag, "server: AbilityPP from %s refused: %s", who.c_str(), why.c_str());
            return;
        }
        const unsigned slot = static_cast<unsigned>(s - slots_.data());
        if (!s->streaming || s->awaiting || !s->placed || s->absent) {
            trace::activity(static_cast<int>(slot), "AbilityPP seq=%u pp=%d refused: player not ready", msg.seq, msg.pp);
            return;
        }
        if (msg.seq <= s->last_pp_seq) {
            trace::activity(static_cast<int>(slot), "AbilityPP seq=%u pp=%d refused: stale or replayed sequence (last=%u)",
                            msg.seq, msg.pp, s->last_pp_seq);
            return;
        }
        s->last_pp_seq = msg.seq;
        if (!player_data::update_pp(slot, msg.pp, &why)) {
            NXLOG_W(kTag, "server: AbilityPP from %s seq=%u pp=%d refused: %s (correction queued)",
                    who.c_str(), msg.seq, msg.pp, why.c_str());
        }
        if (!msg.meal.empty()) player_data::update_meal(slot, std::move(msg.meal));
        return;
    }
    if (k->kind == proto::Kind::AbilityCredit && s) {
        proto::AbilityCredit msg;
        if (!proto::decode(body, n, &msg, &why)) {
            NXLOG_I(kTag, "server: AbilityCredit from %s refused: %s", who.c_str(), why.c_str());
            return;
        }
        const unsigned slot = static_cast<unsigned>(s - slots_.data());
        if (!s->streaming || s->awaiting || !s->placed || s->absent) {
            trace::activity(static_cast<int>(slot), "AbilityCredit seq=%u move=%u refused: player not ready",
                            msg.seq, unsigned(msg.move));
            return;
        }
        if (msg.seq <= s->last_credit_seq) {
            trace::activity(static_cast<int>(slot), "AbilityCredit seq=%u move=%u refused: stale or replayed sequence (last=%u)",
                            msg.seq, unsigned(msg.move), s->last_credit_seq);
            return;
        }
        if (msg.move < 1 || msg.move > layout::kMaxNativeMove) {
            trace::activity(static_cast<int>(slot), "AbilityCredit seq=%u move=%u refused: move out of range",
                            msg.seq, unsigned(msg.move));
            return;
        }
        s->last_credit_seq = msg.seq;
        ability_credit::push(slot, s->uuid, msg);
        return;
    }
    if (k->kind == proto::Kind::RawInput && s) {
        proto::RawInput ri;
        if (!proto::decode(body, n, &ri, &why)) {
            NXLOG_I(kTag, "server: RawInput from %s refused: %s", who.c_str(), why.c_str());
            return;
        }
        trace::command(static_cast<int>(s - slots_.data()), "received", ri);
        const int slot = static_cast<int>(s - slots_.data());
        if (proto::is_selection(ri.button)) {
            auto& stream = s->ability;
            if (!s->streaming || s->awaiting || s->absent ||
                ri.epoch != stream.epoch || ri.seq <= stream.last_selection) {
                trace::activity(slot, "selection seq=%u id=%u refused: stale or inactive stream streaming=%u awaiting=%u absent=%u "
                                      "(epoch %llu, stream %llu; last selection %u)",
                                ri.seq, ri.arg, s->streaming, s->awaiting, s->absent,
                                static_cast<unsigned long long>(ri.epoch), static_cast<unsigned long long>(stream.epoch), stream.last_selection);
                return;
            }
            // A rejected selection cannot authorize casts with the previous sequence.
            stream.last_selection = ri.seq;
            if (const char* reason = executor::on_raw_input(slot, ri))
                trace::activity(slot, "selection seq=%u refused: %s", ri.seq, reason);
            return;
        }
        executor::on_raw_input(slot, ri);
        return;
    }
    ++unhandled_;   // counted, one line a second
    unhandled_last_ = std::string(k->name) + " from " + who;
}

void Server::frame(double now_s, uint64_t ticks) {
    if (!link_) return;
    now_s_ = now_s;
    if (started_s_ == 0) {
        started_s_ = now_s;
        rate_s_ = now_s;
        rate_ticks_ = ticks;
        status_log_s_ = now_s;
        ensure_local_hello();
        backups_.start({cfg_.autosave_minutes, cfg_.backup_every, cfg_.backups_kept}, now_s);
    }
    ticks_ = ticks;
    ledger::tick();
    ledger::watch(players() ? ticks : 0);
    if (now_s - rate_s_ >= 1.0) {
        tick_hz_ = static_cast<double>(ticks - rate_ticks_) / (now_s - rate_s_);
        rate_s_ = now_s;
        rate_ticks_ = ticks;
    }
    for (const wl::Event& e : link_->poll()) {
        switch (e.kind) {
            case wl::Event::ConnectRequest: on_request(e); break;
            case wl::Event::Disconnected: on_disconnected(e); break;
            case wl::Event::Message: on_message(e); break;
            case wl::Event::Connected: break;   // a client's event; a server never gets it
        }
    }
    // a visitor carry that ended while its native ownership stayed. The seat drops like a lost connection, so its departure
    // runs the game's own member departure under the hold deadline (then quarantine). A fenced seat is never another player's.
    unsigned slot = 0;
    const char* why = nullptr;
    while (strength::take_drop(&slot, &why)) {
        if (slot >= slots_.size()) continue;
        Slot& s = slots_[slot];
        const bool live = s.state == Slot::Connected && strength::fenced(slot);
        NXLOG_W(kTag, "server: %s (slot %u) Strength drop requested (%s): %s", s.name.c_str(), slot, why ? why : "unknown",
                live ? "closing the connection and holding the seat for its departure" : "seat no longer connected or fenced; nothing to drop");
        if (!live) continue;
        trace::report(static_cast<int>(slot), "strength-carry-unresolved");
        link_->close(s.conn, proto::kByeCarryUnresolved, "a carried object could not be put back; join again in a moment");
        hold_slot(s, "Strength carry unresolved (slot held)");
    }
    for (Slot& s : slots_) {
        const unsigned i = static_cast<unsigned>(&s - slots_.data());
        if (s.state != Slot::Held || talks::running(i)) continue;   // a talk ends by its own limits (pkp_world_talks.h)
        if (s.draining) {
            NXLOG_I(kTag, "server: the talk of %s (slot %u) is over %.1f s after they left; slot free", s.name.c_str(), i, now_s - s.since_s);
            free_slot(s, "left, talk over");
            continue;
        }
        if (now_s - s.since_s < kHoldSeconds) continue;
        NXLOG_I(kTag, "server: %s %s did not come back within %.0f s; slot %d free", s.name.c_str(), short_uuid(s.uuid).c_str(), kHoldSeconds,
                static_cast<int>(&s - slots_.data()));
        free_slot(s, "did not come back");
    }
    // A seated player whose client sends no position (at the title through the game's own menu, loading, gone without a goodbye yet):
    // its body is hidden from every client and its followers let go until it sends one (the title case never ended the session).
    for (Slot& s : slots_) {
        if (s.state != Slot::Connected || !s.placed || s.absent || s.pos_last_s <= 0 || now_s - s.pos_last_s < kAbsentSeconds)
            continue;
        const int i = static_cast<int>(&s - slots_.data());
        leave_stream(s, false);
        s.absent = true;
        s.absent_s = now_s;
        entities::seat(static_cast<unsigned>(i), false);
        followers::release(static_cast<unsigned>(i), "absent (no position)");
        NXLOG_I(kTag, "server: %s (slot %d) sent no position for %.1f s: its body is hidden from every client and its followers "
                      "let go until it sends one", s.name.c_str(), i, now_s - s.pos_last_s);
    }
    for (Slot& s : slots_) {
        const bool seated = s.state == Slot::Connected && !s.absent;
        story_players::seat(static_cast<unsigned>(&s - slots_.data()), seated, seated && s.streaming && s.placed,
                            (s.pos_flags & proto::kPosChoosing) != 0, now_s);
        pc_lesson::seat(static_cast<unsigned>(&s - slots_.data()), s.state == Slot::Connected && (s.pos_flags & proto::kPosInPc) != 0);
    }
    if (players() || talks::busy()) played_s_ = now_s;
    keep_saved_bags();   // a save the game started has no result for on_snapshot
    carry_frame();
    travel_frame();
    on_snapshot();
    if (stop_waits_ && !travel_holds_joins() && (!scene_limits::holds_save() || now_s - stop_asked_s_ > kStopTalkSeconds)) {
        stop_waits_ = false;
        NXLOG_I(kTag, "server: stop: %s after %.1f s", scene_limits::holds_save() ? "the running talk or scene did NOT end" : "no talk and no scene runs and no area is being changed", now_s - stop_asked_s_);
        save_for_stop();
    }
    if (!stop_saving_ && !travel_holds_joins() &&
        backups_.autosave_due(now_s, have_local_ && ticks_ > 60, snapshot::busy(), unsaved_play() || cell_rows_unsaved_)) {
        records::flush(now_s, true, "timed autosave");
        player_data::flush(now_s, true, "timed autosave");
        ask_world_save("timed autosave");
    }
    empty_save_frame();
    if (!dream::active(main_base_)) {
        dream_empty_try_s_ = 0;
    } else if (!stop_saving_ && trip_.state == Trip::None && !talks::busy() && have_local_ && ticks_ > 60 && !players()) {
        bool any_held = false;
        for (const Slot& s : slots_)
            if (s.state == Slot::Held) any_held = true;
        if (!any_held && (dream_empty_try_s_ == 0 || now_s - dream_empty_try_s_ >= kDreamEmptyRetrySeconds)) {
            dream_empty_try_s_ = now_s;
            trip::Move m;
            m.filer = trip::Filer::ByStage;
            m.stage = travel::dream_home();
            NXLOG_I(kTag, "server dream: island is empty (no connected or held seats); returning to stage %u", m.stage);
            const std::string why = travel_ask(m, proto::TravelReason::DreamLeave, proto::kTravelByServer);
            if (!why.empty()) NXLOG_W(kTag, "server dream: empty-island return refused: %s (will retry in %.0f s)", why.c_str(), kDreamEmptyRetrySeconds);
        }
    }
    save_alarm_frame();
    stream();
    for (const moments::Outgoing& o : moments::take_out()) {   // H16: send server-queued moments to the acting client
        if (o.slot == moments::kEveryone) {
            const std::vector<uint8_t> body = proto::encode(o.moment);
            for (Slot& s : slots_)
                if (s.state == Slot::Connected && s.streaming) send_reliable(s, proto::Kind::Moment, body);
            continue;
        }
        if (o.slot >= slots_.size() || slots_[o.slot].state != Slot::Connected || slots_[o.slot].awaiting) continue;
        const std::vector<uint8_t> body = proto::encode(o.moment);
        const bool ok = link_->send(slots_[o.slot].conn, wl::Channel::Reliable,
                                    proto::frame(proto::Kind::Moment, body.data(), body.size()));
        NXLOG_I(kTag, "server: sent Moment %s seq %u to slot %u (%s)", proto::moment_type_name(o.moment.type),
                o.moment.seq, o.slot, ok ? "ok" : "COULD NOT be queued");
    }
    send_talks();
    for (const story_moves::Move& m : story_moves::take()) {
        const std::string r = place_player(m.slot, m.pos, m.heading);
        NXLOG_I(kTag, "server: the story moves slot %u: %s", m.slot, r.c_str());
    }
    for (const executor::PromptOut& po : executor::take_prompts()) {
        if (po.slot < 0 || static_cast<size_t>(po.slot) >= slots_.size()) continue;
        Slot& s = slots_[po.slot];
        if (s.state != Slot::Connected || !s.streaming) continue;
        send_reliable(s, proto::Kind::Prompt, proto::encode(po.prompt));
    }
    for (const executor::CueOut& co : executor::take_cues()) {
        const bool scoped = co.cue.kind == proto::CueKind::AbilitySync;
        if (scoped && (co.slot < 0 || !co.cue.epoch)) continue;  // stream acknowledgments are recipient-only
        const std::vector<uint8_t> body = proto::encode(co.cue);
        if (co.slot < 0) {
            for (Slot& s : slots_)
                if (s.state == Slot::Connected && s.streaming) send_reliable(s, proto::Kind::Cue, body);
        } else if (static_cast<size_t>(co.slot) < slots_.size()) {
            Slot& s = slots_[co.slot];
            if (scoped && co.cue.epoch != s.ability.epoch) continue;
            if (s.state != Slot::Connected || !s.streaming) continue;
            send_reliable(s, proto::Kind::Cue, body);
        }
    }
    if (!backups_.busy()) records::flush(now_s, false, "positions moved");
    for (std::string& l : logs::frame(now_s)) notes_.push_back(std::move(l));   // gather-logs: its end when due, its zip's line later
    if (unhandled_ != unhandled_logged_ && now_s - unhandled_log_s_ >= 1.0) {
        NXLOG_I(kTag, "server: %llu messages of kinds this build does not handle yet dropped (last: %s)",
                static_cast<unsigned long long>(unhandled_ - unhandled_logged_), unhandled_last_.c_str());
        unhandled_logged_ = unhandled_;
        unhandled_log_s_ = now_s;
    }
    if (players() && now_s - status_log_s_ >= kStatusLogSeconds) {
        status_log_s_ = now_s;
        for (const std::string& l : status_lines()) NXLOG_I(kTag, "status: %s", l.c_str());
    }
}

void Server::keep_saved_bags() {
    const uint32_t written = snapshot::written();
    if (written == bags_kept_ || written != bags_held_) return;
    bags_kept_ = written;
    kept_s_ = held_s_;
    records::keep_bags(written);
    records::flush(now_s_, true, "world save");
    player_data::keep(written);
    player_data::flush(now_s_, true, "world save");
}

void Server::on_snapshot() {
    snapshot::Result r;
    if (!snapshot::take(&r)) return;
    keep_saved_bags();   // before the stop goes on and before a backup of this save is copied
    if (empty_save_inflight_) {
        empty_save_inflight_ = false;
        NXLOG_I(kTag, "server: the world save asked after a player left %s (%.2f s)", r.ok ? "finished" : ("FAILED: " + r.why).c_str(), r.save_s);
    }
    if (r.ok) on_world_saved(r.mark);
    else ++saves_failed_;
    const bool trips = travel_save(r);   // the trip keeps it, or asked for another: joining players wait for the new area's
    // A save of the area that was just left is not the stop's.
    if (stop_saving_ && !stop_waits_ && !stop_saved_ && (!trips || trip_.state == Trip::None)) {
        stop_saved_ = true;
        NXLOG_I(kTag, "server: the stop's world save %s (%.2f s after the stop was asked)", r.ok ? "is written" : ("FAILED: " + r.why).c_str(),
                now_s_ - stop_asked_s_);
    }
    if (trips) {
        if (console_save_) notes_.push_back(r.ok ? "saved" : "save failed: " + r.why);
        console_save_ = false;
        backups_.on_save_finished(r.ok, r.why, r.ok ? r.sizes.raw : 0, r.save_s);
        return;
    }
    int sent = 0, waiting = 0;
    for (Slot& s : slots_) waiting += s.state == Slot::Connected && s.awaiting;
    if (!r.ok) {
        NXLOG_W(kTag, "server: world save failed (%s); %d joining players are closed (no snapshot)", r.why.c_str(), waiting);
        for (Slot& s : slots_) {
            if (s.state != Slot::Connected || !s.awaiting) continue;
            link_->close(s.conn, proto::kByeNoSnapshot, "the server could not save its world for your join: " + r.why);
            s.awaiting = false;   // its Disconnected event frees the slot
        }
        if (console_save_) notes_.push_back("save failed: " + r.why);
        console_save_ = false;
        backups_.on_save_finished(false, r.why, 0, r.save_s);
        return;
    }
    for (Slot& s : slots_) {
        if (s.state != Slot::Connected || !s.awaiting) continue;
        const bool ok = link_->send(s.conn, wl::Channel::Reliable, proto::frame(proto::Kind::Snapshot, r.body->data(), r.body->size()));
        s.awaiting = false;
        NXLOG_I(kTag, "server: snapshot %u (%zu bytes packed, %zu raw, packed in %.0f ms; save %.2f s) %s %s in slot %d, %.2f s after its join",
                r.id, r.body->size(), r.sizes.raw, r.sizes.ms, r.save_s, ok ? "sent to" : "COULD NOT be queued for", s.name.c_str(),
                static_cast<int>(&s - slots_.data()), now_s_ - s.asked_s);
        if (ok) {
            ++sent;
            s.ability = {r.id};
            start_stream(s, r.gen);
        }
        else link_->close(s.conn, proto::kByeNoSnapshot, "the snapshot could not be sent");
    }
    std::string files;
    for (const auto& [p, n] : r.files) files += fmt("%s%s %zu B", files.empty() ? "" : ", ", p.c_str(), n);
    NXLOG_I(kTag, "server: world saved (snapshot %u: %s); sent to %d of %d joining players", r.id, files.c_str(), sent, waiting);
    if (console_save_)
        notes_.push_back(fmt("saved: %zu files, %zu bytes (%zu packed), %.2f s", r.files.size(), r.sizes.raw, r.body->size(), r.save_s));
    console_save_ = false;
    backups_.on_save_finished(true, "", r.sizes.raw, r.save_s);
}

bool Server::send_reliable(Slot& s, proto::Kind k, const std::vector<uint8_t>& body) {
    const bool ok = link_->send(s.conn, wl::Channel::Reliable, proto::frame(k, body.data(), body.size()));
    if (ok) ++s.reliable_tx;
    else NXLOG_W(kTag, "server: %s to %s could not be queued (%zu bytes)", proto::kind_info(static_cast<uint8_t>(k))->name, s.name.c_str(), body.size());
    return ok;
}

void Server::renew_ability_stream(Slot& s, const char* why, bool put_down) {
    const int slot = static_cast<int>(&s - slots_.data());
    auto& stream = s.ability;
    const uint64_t old_epoch = stream.epoch;
    stream.last_selection = 0;
    stream.tunnel_rx_seq = 0;
    stream.tunnel_tx_seq = 0;
    stream.epoch = executor::bind_abilities(slot, session_, stream.snapshot_id, s.uuid);
    if (!stream.epoch || !send_reliable(s, proto::Kind::AbilityStream,
                                       proto::encode(proto::AbilityStream{session_, stream.snapshot_id, stream.epoch}))) {
        stream.epoch = 0;
        trace::activity(slot, "ability stream unavailable or reliable queue full");
        NXLOG_W(kTag, "server: %s (slot %d) ability stream not renewed (%s): no epoch bound or the reliable queue is full; selections and casts stay refused",
                s.name.c_str(), slot, why);
        return;
    }
    tunnel::seat(static_cast<unsigned>(slot), stream.epoch, s.uuid, put_down);
    ledger::abandon(static_cast<unsigned>(slot), stream.epoch, "stream renewed");
    NXLOG_I(kTag, "server: %s (slot %d) ability stream renewed (%s, %s): epoch %llu -> %llu, snapshot %u; older selections and casts lose their binding, "
            "movement, other inputs and pose are not touched",
            s.name.c_str(), slot, why, put_down ? "what it used is free again" : "keeps what it uses", static_cast<unsigned long long>(old_epoch),
            static_cast<unsigned long long>(stream.epoch), stream.snapshot_id);
}

void Server::start_stream(Slot& s, uint32_t gen) {
    renew_ability_stream(s, "stream start", true);  // reliable before Place and the first selection
    std::vector<proto::EntitySpawn> spawns;
    proto::WorldTime t;
    bool have_time = false;
    entities::current(&spawns, &t, &have_time);
    const int slot = static_cast<int>(&s - slots_.data());
    size_t players = 0;
    for (const proto::EntitySpawn& e : spawns) {
        players += e.kind == proto::EntityKind::Player && e.key != slot;
        send_reliable(s, proto::Kind::EntitySpawn, proto::encode(e));
    }
    // Its own body is not shown yet. The client takes only its look from that spawn, and needs it while it still loads.
    if (const records::Record* r = records::find(s.uuid); r && !r->look.empty()) {
        proto::EntitySpawn own;
        own.kind = proto::EntityKind::Player;
        own.key = static_cast<uint16_t>(slot);
        own.look = r->look;
        send_reliable(s, proto::Kind::EntitySpawn, proto::encode(own));
    }
    if (have_time) send_reliable(s, proto::Kind::WorldTime, proto::encode(t));
    proto::Place pl;
    if (const records::Record* r = records::find(s.uuid); r && r->has_pos) {
        pl.has = true;
        std::memcpy(pl.pos, r->pos, sizeof pl.pos);
        pl.heading = r->heading;
    }
    send_reliable(s, proto::Kind::Place, proto::encode(pl));
    const std::vector<proto::EntitySpawn> items = actions::current_items(s.item_snapshot);
    for (const proto::EntitySpawn& e : items) send_reliable(s, proto::Kind::EntitySpawn, proto::encode(e));
    const records::Record* rec = records::find(s.uuid);
    if (rec && rec->has_bag) send_record(s, rec->bag, actions::record_version(static_cast<unsigned>(slot)), "join");
    const proto::CellDelta replay = dirty::replay();
    send_cells(s, replay);
    NXLOG_I(kTag, "server: %s (slot %d) also gets %zu ground items, %s and the replay of %zu cells changed since this area came up",
            s.name.c_str(), slot, items.size(), rec && rec->has_bag ? "its bag record" : "no bag yet (its starter bag follows)", replay.rows.size());
    items_sync::request_snapshot(static_cast<unsigned>(slot));
    party_sync::request_snapshot(static_cast<unsigned>(slot));
    stand_sync::request_snapshot(static_cast<unsigned>(slot));
    bubble_sync::request_snapshot(static_cast<unsigned>(slot));
    habitat_sync::request_snapshot(static_cast<unsigned>(slot));
    regions::stream(static_cast<unsigned>(slot), gen);   // P6a: its catch-up of the shared regions since its save's ask
    player_data::resend(static_cast<unsigned>(slot));    // and its own ability points
    s.streaming = true;
    s.roster_sent.clear();
    send_reliable(s, proto::Kind::Present, proto::encode(talks::line()));
    s.sent.clear();
    s.full_s = 0;
    NXLOG_I(kTag, "server: stream to %s (slot %d) starts: %zu entities (%zu other players), time %s (daytime %.0f, day %u, weather %u); "
                  "place %s (%.1f %.1f %.1f heading %.2f)",
            s.name.c_str(), slot, spawns.size(), players, have_time ? "sent" : "not read yet", t.daytime, t.days, t.weather,
            pl.has ? "from its record" : "none (no record position: it stays where the boot puts it)", pl.pos[0], pl.pos[1], pl.pos[2], pl.heading);
}

namespace {
bool row_changed(const proto::EntityRow& a, const proto::EntityRow& b) {
    constexpr float kMoveUnits = 2.0f, kTurnRad = 0.02f;   // smaller changes wait for the next full refresh
    const float dx = a.pos[0] - b.pos[0], dy = a.pos[1] - b.pos[1], dz = a.pos[2] - b.pos[2];
    return dx * dx + dy * dy + dz * dz > kMoveUnits * kMoveUnits || std::fabs(a.heading - b.heading) > kTurnRad || a.motion != b.motion ||
           a.flags != b.flags || !(a.anim == b.anim) ||   // a pose, form or action change goes at once, not with the 1 s refresh
           !(a.activity == b.activity) || a.photo_pose != b.photo_pose || a.photo_partner != b.photo_partner || a.work_pose != b.work_pose ||
           !(a.offers == b.offers);
}
}  // namespace

void Server::send_cells(Slot& s, const proto::CellDelta& d) {
    for (size_t b = 0; b < d.rows.size(); b += kCellRowsPerMessage) {
        proto::CellDelta part;
        const size_t e = std::min(d.rows.size(), b + kCellRowsPerMessage);
        part.rows.assign(d.rows.begin() + static_cast<std::ptrdiff_t>(b), d.rows.begin() + static_cast<std::ptrdiff_t>(e));
        const bool queued = send_reliable(s, proto::Kind::CellDelta, proto::encode(part));
        trace::event(static_cast<int>(&s - slots_.data()), "cells rows=%zu first=%08x last=%08x queued=%u",
                     part.rows.size(), part.rows.front().word, part.rows.back().word, queued);
    }
}

void Server::send_record(Slot& s, const bag::Contents& b, uint32_t version, const char* why) {
    proto::PlayerRecord r;
    r.version = version;
    r.money = b.money;
    r.bag = b.slots;
    send_reliable(s, proto::Kind::PlayerRecord, proto::encode(r));
    NXLOG_I(kTag, "server: bag record version %u to %s (%s): %d stacks, money %u", version, s.name.c_str(), why, bag::used(b.slots), b.money);
}

void Server::on_intent(Slot& s, const uint8_t* body, size_t n) {
    proto::Intent in;
    std::string why;
    const int slot = static_cast<int>(&s - slots_.data());
    if (!proto::decode(body, n, &in, &why)) {
        NXLOG_I(kTag, "server: intent from %s (slot %d) refused: %s", s.name.c_str(), slot, why.c_str());
        return;
    }
    if (in.type == proto::IntentType::StoryNotice)
        NXLOG_I(kTag, "story trace slot=%d seq=%u arrival kind=%u args=%u,%u,%u", slot, in.seq, in.menu[0], in.menu[1], in.menu[2], in.menu[3]);
    trace::command(slot, "received", in);
    if (!s.streaming) {
        NXLOG_I(kTag, "server: intent %u %s from %s (slot %d) refused: its stream has not started", in.seq, proto::intent_name(in.type), s.name.c_str(), slot);
        return;
    }
    switch (in.type) {
        case proto::IntentType::Break:
        case proto::IntentType::BreakPart:
            NXLOG_I(kTag, "server: intent %u %s from %s (slot %d): w0 %llu cell (%d,%d,%d), x4 0x%llx", in.seq, proto::intent_name(in.type), s.name.c_str(), slot,
                    static_cast<unsigned long long>(in.regs[0] & 0xffffffff), static_cast<int>(static_cast<int32_t>(in.regs[1])),
                    static_cast<int>(static_cast<int32_t>(in.regs[2])), static_cast<int>(static_cast<int32_t>(in.regs[3])),
                    static_cast<unsigned long long>(in.regs[4]));
            break;
        case proto::IntentType::BreakDrop:
            NXLOG_I(kTag, "server: intent %u break-drop from %s (slot %d): item word 0x%x at (%.1f, %.1f, %.1f)", in.seq, s.name.c_str(), slot,
                    static_cast<unsigned>(in.slot[8] | (in.slot[9] << 8) | (in.slot[10] << 16) | (in.slot[11] << 24)), in.at[0], in.at[1], in.at[2]);
            break;
        case proto::IntentType::Place:
        case proto::IntentType::AddPart:
        case proto::IntentType::Pickup:
        case proto::IntentType::PickUpPart:
        case proto::IntentType::Claim:
        case proto::IntentType::Container:
        case proto::IntentType::BuildKit:
        case proto::IntentType::Stamp:
        case proto::IntentType::Mark:
        case proto::IntentType::Follow:
            // Queue only for the existing game-thread refusal and authoritative bag correction.
            break;
        case proto::IntentType::TreeHit:
        case proto::IntentType::DailyFind:
        case proto::IntentType::TakeOut:
        case proto::IntentType::RotomCd:
        case proto::IntentType::StageClear:
        case proto::IntentType::StoryNotice: break;   // logged where it runs
        case proto::IntentType::Talk: return talks::push(static_cast<unsigned>(slot), in);
        case proto::IntentType::Drop:
            NXLOG_I(kTag, "server: intent %u drop from %s (slot %d): bar slot %u item 0x%x x%u", in.seq, s.name.c_str(), slot, in.bar, in.item, in.count);
            break;
        case proto::IntentType::BagOrder:
            NXLOG_I(kTag, "server: intent %u bag-order from %s (slot %d): %zu slots, %d stacks", in.seq, s.name.c_str(), slot, in.bag.size(),
                    bag::used(in.bag));
            break;
        case proto::IntentType::Buy:
            NXLOG_I(kTag, "server: intent %u buy from %s (slot %d): entry %u x%u flag %u (screen player %u)", in.seq, s.name.c_str(), slot, in.menu[1],
                    in.menu[2], in.menu[3], in.menu[0]);
            break;
        case proto::IntentType::Craft:
            NXLOG_I(kTag, "server: intent %u craft from %s (slot %d): recipe %u x%u", in.seq, s.name.c_str(), slot, in.menu[0], in.menu[1]);
            break;
        case proto::IntentType::HabitatFound:
            return habitat_sync::found(static_cast<unsigned>(slot), in.menu[0], in.menu[1], in.menu[2] == 1);
    }
    actions::push(static_cast<unsigned>(slot), in);
}

std::string Server::place_resident(unsigned chara, unsigned slot) {
    if (slot >= slots_.size() || slots_[slot].state == Slot::Free) return "tpnpc: no player in slot " + std::to_string(slot);
    actions::place_resident(chara, slot, slots_[slot].heading);
    return fmt("tpnpc: resident %u goes in front of %s (slot %u, heading %.2f) on the next game frame", chara, slots_[slot].name.c_str(), slot,
               slots_[slot].heading);
}

std::string Server::place_player(unsigned slot, const float pos[3], float heading) {
    if (slot >= slots_.size() || slots_[slot].state != Slot::Connected || !slots_[slot].streaming)
        return "tp: no streaming player in slot " + std::to_string(slot);
    Slot& s = slots_[slot];
    proto::Place pl;
    pl.has = true;
    std::memcpy(pl.pos, pos, sizeof pl.pos);
    pl.heading = heading;
    // Same seat and world. Fence only ability work before resetting placement.
    if (!s.absent) renew_ability_stream(s, "placement", true);  // absent seats are already retired
    s.placed = false;   // its positions are the old spot until the client says the new place holds
    const bool ok = send_reliable(s, proto::Kind::Place, proto::encode(pl));
    return fmt("tp: %s (slot %u) %s to %.1f %.1f %.1f heading %.2f", s.name.c_str(), slot, ok ? "gets a Place" : "could not be sent a Place", pos[0],
               pos[1], pos[2], heading);
}

void Server::on_answer(Slot& s, const uint8_t* body, size_t n) {
    proto::Answer a;
    std::string why;
    const int slot = static_cast<int>(&s - slots_.data());
    if (!proto::decode(body, n, &a, &why)) {
        NXLOG_I(kTag, "server: answer from %s (slot %d) refused: %s", s.name.c_str(), slot, why.c_str());
        return;
    }
    if (a.type != proto::AnswerType::StillUp)
        NXLOG_I(kTag, "server: answer from %s (slot %d): talk %u seq %u type %u index %u text 0x%x", s.name.c_str(), slot, a.talk, a.seq,
                static_cast<unsigned>(a.type), a.index, a.text_id);
    talks::answer(static_cast<unsigned>(slot), a);
}

void Server::stream() {
    world_deltas();
    game_deltas();
    send_roster();
    entities::Out out;
    if (!entities::take(&out)) return;
    if (out.have_state) ++states_out_;
    for (const proto::EntitySpawn& e : out.spawns) {   // a body made with the game's random look: that look is the player's from now on
        if (e.kind != proto::EntityKind::Player || e.key >= slots_.size() || slots_[e.key].state == Slot::Free) continue;
        const records::Record* r = records::find(slots_[e.key].uuid);
        if (r && r->look.empty() && r->look_kept.empty() && records::set_look(r->uuid, e.look, "the look its body got from the game"))
            bodies::set_look(e.key, e.look);   // an area trip makes the body again: with this look, not another random one
    }
    for (Slot& s : slots_) {
        if (s.state != Slot::Connected || !s.streaming) continue;
        const int slot = static_cast<int>(&s - slots_.data());
        for (const proto::EntitySpawn& e : out.spawns) send_reliable(s, proto::Kind::EntitySpawn, proto::encode(e));   // own: its look
        for (const proto::EntityDespawn& d : out.despawns) {
            s.sent.erase((static_cast<uint32_t>(d.kind) << 16) | d.key);
            if (!(d.kind == proto::EntityKind::Player && d.key == slot)) send_reliable(s, proto::Kind::EntityDespawn, proto::encode(d));
        }
        if (out.time_changed) send_reliable(s, proto::Kind::WorldTime, proto::encode(out.time));
        if (!out.have_state) continue;
        const bool full = now_s_ - s.full_s >= 1.0;
        if (full) s.full_s = now_s_;
        std::vector<proto::EntityRow> rows;
        for (const proto::EntityRow& r : out.state.rows) {
            if (r.kind == proto::EntityKind::Player && r.key == slot) continue;
            const uint32_t key = (static_cast<uint32_t>(r.kind) << 16) | r.key;
            auto it = s.sent.find(key);
            if (!full && it != s.sent.end() && !row_changed(r, it->second)) continue;
            s.sent[key] = r;
            rows.push_back(r);
        }
        if (rows.empty()) continue;
        const size_t parts = (rows.size() + proto::kRowsPerPart - 1) / proto::kRowsPerPart;
        for (size_t p = 0; p < parts; ++p) {
            proto::EntityState st;
            st.seq = out.state.seq;
            st.tick = out.state.tick;
            st.part = static_cast<uint8_t>(p);
            st.parts = static_cast<uint8_t>(parts);
            const size_t b = p * proto::kRowsPerPart, e = std::min(rows.size(), b + proto::kRowsPerPart);
            st.rows.assign(rows.begin() + static_cast<std::ptrdiff_t>(b), rows.begin() + static_cast<std::ptrdiff_t>(e));
            const std::vector<uint8_t> body = proto::encode(st);
            if (link_->send(s.conn, wl::Channel::Unreliable, proto::frame(proto::Kind::EntityState, body.data(), body.size()))) {
                ++s.state_tx;
                s.state_bytes += body.size() + proto::kFrameHead;
                s.rows_tx += st.rows.size();
            }
            if (s.state_tx == 1) NXLOG_I(kTag, "server: first entity state to %s: seq %u, %zu rows, %zu bytes", s.name.c_str(), st.seq, st.rows.size(), body.size());
        }
    }
    if (now_s_ - stream_log_s_ < 1.0) return;
    stream_log_s_ = now_s_;
    for (Slot& s : slots_) {
        if (s.state != Slot::Connected || !s.streaming) continue;
        NXLOG_I(kTag, "server: stream to %s: %llu entity datagrams, %llu rows, %llu B in the last second (%llu reliable entity/time messages so far); "
                      "position from it: %llu in the last second (%llu in all, %llu stale), last %.0f ms ago at %.1f %.1f %.1f",
                s.name.c_str(), static_cast<unsigned long long>(s.state_tx), static_cast<unsigned long long>(s.rows_tx),
                static_cast<unsigned long long>(s.state_bytes), static_cast<unsigned long long>(s.reliable_tx),
                static_cast<unsigned long long>(s.pos_rx - s.pos_rx_logged), static_cast<unsigned long long>(s.pos_rx),
                static_cast<unsigned long long>(s.pos_stale), s.pos_last_s > 0 ? (now_s_ - s.pos_last_s) * 1000.0 : -1.0, s.pos[0], s.pos[1], s.pos[2]);
        s.state_tx = s.rows_tx = s.state_bytes = 0;
        s.pos_rx_logged = s.pos_rx;
    }
}

void Server::on_position(Slot& s, const uint8_t* body, size_t n) {
    proto::Position p;
    std::string why;
    if (!proto::decode(body, n, &p, &why)) {
        NXLOG_I(kTag, "server: position from %s refused: %s", s.name.c_str(), why.c_str());
        return;
    }
    if (s.pos_rx && p.seq <= s.pos_seq) {   // the link drops older datagrams already; a restarted client starts again at 1
        ++s.pos_stale;
        return;
    }
    if (s.travelling && !s.go_s) return;   // sent before it heard of the area move: a spot in the area everyone left
    const int slot = static_cast<int>(&s - slots_.data());
    if (!s.pos_rx) {
        s.pos_first_s = now_s_;
        NXLOG_I(kTag, "server: first position from %s (slot %d): seq %u at %.1f %.1f %.1f heading %.2f, %.1f s after its join", s.name.c_str(), slot,
                p.seq, p.pos[0], p.pos[1], p.pos[2], p.heading, now_s_ - s.since_s);
    }
    ++s.pos_rx;
    s.pos_seq = p.seq;
    s.pos_last_s = now_s_;
    s.pos_flags = p.flags;
    std::memcpy(s.pos, p.pos, sizeof s.pos);
    s.heading = p.heading;
    const bool idle = (p.flags & proto::kPosIdle) != 0;
    const uint16_t held_item = p.anim.held.kind == 2 && layout::dowses(p.anim.held.id) ? p.anim.held.id : 0;
    entities::report(static_cast<unsigned>(slot), p.anim, (p.flags & proto::kPosAirborne) != 0);   // its rows carry its own client's pose
    story_players::camera(static_cast<unsigned>(slot), p.cam_pos, p.cam_dir, (p.flags & proto::kPosHasRay) != 0);
    story_players::holds(static_cast<unsigned>(slot), p.hand_item);
    if (!(p.flags & proto::kPosPlaced)) {   // still the boot's spawn point: the record keeps the place the client is about to be put at
        if (++s.unplaced_rx == 1 || s.unplaced_rx % 100 == 0)
            NXLOG_I(kTag, "server: %s (slot %d) is not placed yet (%llu positions so far, now at %.1f %.1f %.1f): record and body wait", s.name.c_str(),
                    slot, static_cast<unsigned long long>(s.unplaced_rx), p.pos[0], p.pos[1], p.pos[2]);
        return;
    }
    if (s.absent) {
        renew_ability_stream(s, "seat is back", !s.placed);   // not placed: it was put down elsewhere while it was silent
        s.absent = false;
        bodies::drive(static_cast<unsigned>(slot), p.pos, p.heading, idle, p.emote, held_item);
        entities::seat(static_cast<unsigned>(slot), true);
        followers::seat(static_cast<unsigned>(slot), s.uuid, s.name + " " + short_uuid(s.uuid));   // the restore gives its followers back
        NXLOG_I(kTag, "server: %s (slot %d) is back after %.1f s with no position: shown again at %.1f %.1f %.1f", s.name.c_str(), slot,
                now_s_ - s.absent_s, p.pos[0], p.pos[1], p.pos[2]);
    }
    if (!s.placed) {
        s.placed = true;
        if (s.travelling) travel_arrived(s);
        entities::seat(static_cast<unsigned>(slot), true);
        bodies::drive(static_cast<unsigned>(slot), p.pos, p.heading, idle, p.emote, held_item);
        followers::seat(static_cast<unsigned>(slot), s.uuid, s.name + " " + short_uuid(s.uuid));
        NXLOG_I(kTag, "server: %s (slot %d) is placed at %.1f %.1f %.1f heading %.2f (after %llu unplaced positions, %.1f s after its join); its body "
                      "and record follow it now",
                s.name.c_str(), slot, p.pos[0], p.pos[1], p.pos[2], p.heading, static_cast<unsigned long long>(s.unplaced_rx), now_s_ - s.since_s);
    }
    if (s.have_last) {   // no check, a log line only (a prototype accepts every position)
        const float dx = p.pos[0] - s.last[0], dy = p.pos[1] - s.last[1], dz = p.pos[2] - s.last[2];
        const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (d > kJumpUnits && ++s.jumps <= 20)
            NXLOG_I(kTag, "server: %s (slot %d) moved %.0f units in one position (seq %u): %.1f %.1f %.1f -> %.1f %.1f %.1f (jump %llu)", s.name.c_str(),
                    slot, d, p.seq, s.last[0], s.last[1], s.last[2], p.pos[0], p.pos[1], p.pos[2], static_cast<unsigned long long>(s.jumps));
    }
    s.have_last = true;
    std::memcpy(s.last, p.pos, sizeof s.last);
    // Inside a building the record keeps the last spot outside, at the door: a return never starts in a room its game has not entered.
    const bool indoors = p.pos[0] >= layout::kRoomBandX && p.pos[2] >= layout::kRoomBandZ;
    if (indoors != s.indoors) {
        s.indoors = indoors;
        NXLOG_I(kTag, "server: %s (slot %d) is %s a building at %.1f %.1f %.1f: its place for a return %s", s.name.c_str(), slot,
                indoors ? "inside" : "outside", p.pos[0], p.pos[1], p.pos[2], indoors ? "stays at the door" : "follows it again");
    }
    if (!indoors && !dream::active(main_base_)) records::set_position(s.uuid, p.pos, p.heading);
    bodies::drive(static_cast<unsigned>(slot), p.pos, p.heading, idle, p.emote, held_item);
}

std::string Server::kick(const std::string& who) {
    if (!link_) return "the server is not running";
    const std::string want = text::lower_trim(who);
    if (want.empty()) return "usage: kick <name or UUID start>";
    Slot* hit = nullptr;
    int hits = 0;
    for (Slot& s : slots_) {
        if (s.state == Slot::Free) continue;
        if (text::lower(s.name) == want || text::lower(s.uuid).rfind(want, 0) == 0) {
            hit = &s;
            ++hits;
        }
    }
    if (!hits) return "no player named " + who;
    if (hits > 1) return "more than one player matches " + who + "; give more of the UUID";
    const int slot = static_cast<int>(hit - slots_.data());
    const std::string name = hit->name;
    NXLOG_I(kTag, "server: console kicks %s %s from slot %d (%s)", name.c_str(), short_uuid(hit->uuid).c_str(), slot,
            hit->state == Slot::Held ? "held: slot freed" : "connected");
    if (hit->state == Slot::Held) {
        if (!drain_seat(*hit, "kicked")) free_slot(*hit, "kicked");
    } else {
        const auto conn = hit->conn;
        if (!drain_seat(*hit, "kicked")) free_slot(*hit, "kicked");   // no rejoin hold for a kick
        link_->close(conn, proto::kByeKicked, "kicked by the server");
    }
    return fmt("kicked %s (slot %d)", name.c_str(), slot);
}

std::string Server::save() {
    if (travel_holds_joins()) return "the server is changing areas; the arrival saves the world";
    records::flush(now_s_, true, "console save");
    player_data::flush(now_s_, true, "console save");
    console_save_ = true;
    ask_world_save("console save");
    return snapshot::busy() ? "saving the world (the result follows)" : "save asked";
}

std::string Server::backup() {
    if (travel_holds_joins()) return "the server is changing areas; ask again after the arrival";
    backups_.request_manual_backup();
    records::flush(now_s_, true, "console backup");
    player_data::flush(now_s_, true, "console backup");
    ask_world_save("console backup");
    return "saving the world before backup (the result follows)";
}

void Server::begin_stop() {
    if (stop_saving_) return;
    stop_saving_ = true;
    stop_asked_s_ = now_s_;
    talks::finish("the server is stopping");
    if (scene_limits::stuck()) {   // no save can be written: nothing to wait for
        stop_saved_ = true;
        NXLOG_E(kTag, "server: stop asked: the world cannot be saved (a scene is stuck); what was played in the last %.0f s is LOST, the next start "
                      "goes on from the last save", last_save_ok_s_ > 0 ? now_s_ - last_save_ok_s_ : now_s_ - started_s_);
        return;
    }
    scene_limits::stopping();
    if (trip_.state == Trip::Settling) travel_refuse("the server is stopping");   // nobody has left yet
    const bool plays = talks::busy() || scene_limits::holds_save();
    stop_waits_ = plays || travel_holds_joins();
    if (!stop_waits_) return save_for_stop();
    if (plays) NXLOG_I(kTag, "server: stop asked: a talk or a scene runs; it is brought to its end, at most %.0f s", kStopTalkSeconds);
    if (travel_holds_joins()) NXLOG_I(kTag, "server: stop asked while the area changes: the arrival comes first, then the save");
}

void Server::save_for_stop() {
    records::flush(now_s_, true, "server stop");
    player_data::flush(now_s_, true, "server stop");
    log_unsaved_cells("server stop asked");
    ask_world_save("server stop");
    NXLOG_I(kTag, "server: stop asked: the world is saved first (the cells players changed live in it), at most %.0f s", kStopSaveSeconds);
}

bool Server::stop_ready() const {
    if (!stop_saving_ || (stop_saved_ && !snapshot::busy())) return true;   // never while another save is being written
    if (now_s_ - stop_asked_s_ < kStopSaveSeconds) return false;
    if (travel_holds_joins()) NXLOG_W(kTag, "server: stop: the area change did not end in time; the old area was saved when it was left");
    NXLOG_W(kTag, "server: the world save asked for the stop did not finish within %.0f s; stopping without it", kStopSaveSeconds);
    return true;
}

std::string Server::gather_logs() {
    std::vector<logs::Player> players;
    for (size_t i = 0; i < slots_.size(); ++i)
        if (slots_[i].state == Slot::Connected) players.push_back({static_cast<unsigned>(i), slots_[i].name, slots_[i].uuid});
    std::vector<proto::Logs> requests;
    const std::string line = logs::begin(players, now_s_, &requests);
    for (size_t i = 0; i < requests.size() && i < players.size(); ++i) {
        Slot& s = slots_[players[i].slot];
        const bool ok = send_reliable(s, proto::Kind::Logs, proto::encode(requests[i]));
        NXLOG_I(kTag, "logs: request %u to %s (slot %u) %s", requests[i].id, s.name.c_str(), players[i].slot, ok ? "sent" : "COULD NOT be queued");
        if (!ok) logs::gone(players[i].slot);
    }
    return line;
}

std::vector<std::string> Server::take_notes() {
    std::vector<std::string> v;
    v.swap(notes_);
    std::vector<std::string> b = backups_.take_notes();
    v.insert(v.end(), std::make_move_iterator(b.begin()), std::make_move_iterator(b.end()));
    return v;
}

void Server::stop(uint16_t code, const std::string& text) {
    if (!link_) return;
    NXLOG_I(kTag, "server: stopping (%s): %d players told", text.c_str(), players());
    for (Slot& s : slots_)
        if (s.state == Slot::Connected) leave_stream(s);
    for (unsigned slot = 0; slot < slots_.size(); ++slot) ledger::end(slot, "server stopping");
    ledger::end(ledger::kUnseated, "server stopping");
    link_->stop(code, text);
    for (const wl::Event& e : link_->poll())
        if (e.kind == wl::Event::Disconnected) on_disconnected(e);
    records::flush(now_s_, true, "server stop");
    backups_.stop();
    link_.reset();
}

std::vector<std::string> Server::list_lines() const {
    std::vector<std::string> v;
    v.push_back(fmt("%d of %d players", players(), cap_));
    for (int i = 0; i < static_cast<int>(slots_.size()); ++i) {
        const Slot& s = slots_[i];
        const int slot = i;
        if (!slot && cap_ < kNativeMembers && s.state == Slot::Free) continue;
        if (s.state == Slot::Free) {
            v.push_back(fmt("  slot %d: free", slot));
        } else if (s.state == Slot::Held) {
            v.push_back(fmt("  slot %d: held for %s %s (dropped %.0f s ago, freed in %.0f s)", slot, s.name.c_str(), s.uuid.c_str(),
                            now_s_ - s.since_s, kHoldSeconds - (now_s_ - s.since_s)));
        } else {
            v.push_back(fmt("  slot %d: %s %s from %s, %.0f s", slot, s.name.c_str(), s.uuid.c_str(), s.peer.c_str(), now_s_ - s.since_s));
        }
    }
    return v;
}

std::vector<std::string> Server::status_lines() const {
    std::vector<std::string> v;
    uint64_t tx = 0, rx = 0;
    std::vector<std::string> rows;
    for (int i = 0; i < static_cast<int>(slots_.size()); ++i) {
        const Slot& s = slots_[i];
        wl::Stats st;
        if (s.state != Slot::Connected || !link_ || !link_->stats(s.conn, &st)) continue;
        tx += st.tx_bps;
        rx += st.rx_bps;
        rows.push_back(fmt("  slot %d %s: rtt %.1f ms (min %.1f, var %.1f), up %llu B/s, down %llu B/s, resent %llu, queued %zu B, idle %.0f ms",
                           i, s.name.c_str(), st.rtt_ms, st.rtt_min_ms, st.rtt_var_ms,
                           static_cast<unsigned long long>(st.tx_bps), static_cast<unsigned long long>(st.rx_bps),
                           static_cast<unsigned long long>(st.resent), st.queued_bytes, st.idle_ms));
    }
    v.push_back(fmt("session %08x, up %.0f s, port %u, tick %.1f/s (%llu ticks), players %d/%d, sending %llu B/s, receiving %llu B/s", session_,
                    now_s_ - started_s_, link_ ? static_cast<unsigned>(link_->local_port()) : 0u, tick_hz_,
                    static_cast<unsigned long long>(ticks_), players(), cap_, static_cast<unsigned long long>(tx),
                    static_cast<unsigned long long>(rx)));
    v.insert(v.end(), rows.begin(), rows.end());
    return v;
}

}  // namespace nxrt::games::pkp::world::server
