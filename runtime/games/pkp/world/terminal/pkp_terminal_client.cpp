// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client session layer (pkp_terminal_client.h).
#include "world/terminal/pkp_terminal_client.h"

#include <chrono>
#include <cstdio>
#include <thread>

#include "core/pkp_layout.h"
#include "core/pkp_save_files.h"
#include "core/pkp_save_uuid.h"
#include "nxrt/build_id.h"
#include "nxrt/entropy.h"
#include "nxrt/log.h"
#include "nxrt/notices.h"
#include "world/shared/pkp_world_trace.h"
#include "nxrt/play.h"
#include "nxrt/services.h"
#include "nxrt/text.h"
#include "world/client/pkp_world_apply.h"
#include "world/client/pkp_world_logs_reply.h"
#include "world/client/pkp_world_moments.h"
#include "world/client/pkp_world_own_player.h"
#include "world/client/pkp_world_replica.h"
#include "world/client/pkp_world_shared.h"
#include "world/client/pkp_world_state_check.h"
#include "world/shared/pkp_world_ledger.h"
#include "world/shared/pkp_world_msg_policy.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_title.h"
#include "world/terminal/pkp_terminal_carry.h"
#include "world/terminal/pkp_terminal_character.h"
#include "world/terminal/pkp_terminal_follow.h"
#include "world/terminal/pkp_terminal_stands.h"
#include "world/terminal/pkp_terminal_bubbles.h"
#include "world/terminal/pkp_terminal_habitats.h"
#include "world/terminal/pkp_terminal_hud.h"
#include "world/terminal/pkp_terminal_input.h"
#include "world/terminal/pkp_terminal_own_file.h"
#include "world/terminal/pkp_terminal_pc.h"
#include "world/terminal/pkp_terminal_photo_count.h"
#include "world/terminal/pkp_terminal_menu.h"
#include "world/terminal/pkp_terminal_own_waits.h"
#include "world/terminal/pkp_terminal_pp.h"
#include "world/terminal/pkp_terminal_roster.h"
#include "world/terminal/pkp_terminal_talk.h"
#include "world/terminal/pkp_terminal_talk_screen.h"
#include "world/terminal/pkp_terminal_leave.h"
#include "world/terminal/pkp_terminal_travel.h"
#include "world/terminal/pkp_terminal_tunnel.h"
#include "world/terminal/pkp_terminal_world_items.h"

namespace nxrt::games::pkp::world::terminal {
namespace {

namespace wl = nxrt::world_link;
namespace wc = nxrt::games::pkp::world::client;
using proto::kTag;

constexpr int kPumpMs = 5;
constexpr int kGoodbyeMs = 500;            // the longest a closing window waits for the client's lock
constexpr double kLeaveSeconds = 1.0;       // the longest a chosen way out waits until the server has this player's last messages
constexpr double kWaitLogSeconds = 5.0;
constexpr double kWaitTellSeconds = 15.0;    // a save takes about 5 s: after this long the player is told what the wait is about
constexpr const char* kWaitNotice = "pkp.join_wait";
constexpr double kPositionHz = 30.0;

double now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

bool load_local_identity(std::string* uuid, std::string* name) {
    std::string u = own_file::get("uuid").value_or(""), n = own_file::get("name").value_or("");
    if (!proto::valid_uuid(u)) return false;
    *uuid = std::move(u);
    *name = n.empty() ? std::string(proto::kPlaceholderName) : std::move(n);
    return true;
}

void save_local_identity(const std::string& uuid, const std::string& name) {
    if (!proto::valid_uuid(uuid)) return;
    own_file::set({{"uuid", uuid}, {"name", name.empty() ? std::string(proto::kPlaceholderName) : name}});
}

void identity(std::string* uuid, std::string* name, bool* from_s00, bool* own_name) {
    // Check world_identity.ini first: a clean client with no pre-existing S00 creates a fresh S00/SYDAT.BIN
    // during its first boot (with a game-generated UUID), so world_identity.ini must take precedence on reconnects.
    std::string why;
    if (load_local_identity(uuid, name)) {
        *from_s00 = false;
        NXLOG_I(kTag, "terminal: player UUID %s, name '%s' (from %s)", uuid->c_str(), name->c_str(), own_file::kName);
    } else if (save_identity(uuid, name, &why)) {
        *from_s00 = true;
        NXLOG_I(kTag, "terminal: player UUID %s, name '%s' (from local S00)", uuid->c_str(), name->c_str());
    } else {
        *from_s00 = false;
        uint8_t b[16];
        entropy::fill(b, sizeof b);
        char hex[33];
        for (int i = 0; i < 16; ++i) std::snprintf(hex + 2 * i, 3, "%02x", b[i]);
        *uuid = hex;
        if (name->empty()) *name = proto::kPlaceholderName;
        save_local_identity(*uuid, *name);
        NXLOG_I(kTag, "terminal: no local S00 (%s); generated persistent client UUID %s, name '%s' in %s",
                why.c_str(), uuid->c_str(), name->c_str(), own_file::kName);
    }
    // Port the in-game character name from the active single-player save's CMNDAT.BIN (m_PlayerName) when available,
    // since S00/SYDAT.BIN holds the default profile nickname (kPlaceholderName) rather than the player's character name.
    std::string char_name, name_why;
    if (save_character_name(&char_name, &name_why) && !char_name.empty()) {
        NXLOG_I(kTag, "terminal: ported character name '%s' from single-player CMNDAT (was '%s')",
                char_name.c_str(), name->c_str());
        *name = std::move(char_name);
        *own_name = true;
    }
    // Neither has a real name: the one of the launcher profile this player joins as.
    const std::string& nickname = nxrt::services::profile().user_nickname;
    if ((name->empty() || *name == proto::kPlaceholderName) && !nickname.empty() && nickname != *name) {
        NXLOG_I(kTag, "terminal: this player's save has no name of its own: the profile's '%s' goes with hello", nickname.c_str());
        *name = nickname;
    }
}

}  // namespace

void TerminalClient::connect() {
    proto::Hello h = proto::local_hello(main_base_);
    identity(&h.uuid, &h.name, &from_s00_, &h.own_name);
    uuid_ = h.uuid;
    h.password = cfg_.password;
    std::string why;
    bool look = save_look(&h.look, &why);
    if (look && h.look.size() != layout::kLookBytes) {   // written by another game version than the one that runs
        std::vector<uint8_t> now = players::look_from_201(h.look);
        look = !now.empty();
        if (look)
            NXLOG_I(kTag, "terminal: the look %s is from game 2.0.1a and was converted", text::hex_head(h.look, h.look.size()).c_str());
        else
            why = "a look of " + std::to_string(h.look.size()) + " bytes, this game version has " + std::to_string(layout::kLookBytes);
        h.look = std::move(now);
    }
    if (look)
        NXLOG_I(kTag, "terminal: look %s goes with hello", text::hex_head(h.look, h.look.size()).c_str());
    else
        NXLOG_I(kTag, "terminal: no local look (%s); server keeps its record", why.c_str());
    NXLOG_I(kTag, "terminal: hello: protocol %u, runtime %s (binary %s), main %s, sites %s, password %s", static_cast<unsigned>(h.protocol),
            h.runtime_build.c_str(), nxrt::runtime_build_id().c_str(), h.main_build.c_str(), h.sites.c_str(),
            h.password.empty() ? "none" : "given");
    const bool via_relay = !cfg_.relay_address.empty() && !cfg_.server_id.empty();
    if (!via_relay && cfg_.address.empty()) return end("recompia-world requires --connect HOST[:PORT] or relay settings");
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
    NXLOG_I(kTag, "terminal: connecting to %s", target.c_str());
}

void TerminalClient::know_player(const std::string& name, uint8_t flags) {
    character::begin(flags);   // before the name: with one, the title goes on by itself
    world::title::set_identity(uuid_, name);
    if (!from_s00_) save_local_identity(uuid_, name);
}

void TerminalClient::end(const std::string& why) {
    if (state_ == State::Ended) return;
    NXLOG_W(kTag, "terminal: session ended (%s); quitting (terminal client has no solo mode)", why.c_str());
    state_ = State::Ended;
    input::leave_stream();
    tunnel::leave_stream();
    talk::clear("the session ended");
    talk_screen::clear();
    ledger::end(welcome_.slot, "session ended");
    play::request_quit("recompia-world: session ended");
}

void TerminalClient::on_message(const wl::Event& e) {
    const proto::KindInfo* k = nullptr;
    const uint8_t* body = nullptr;
    size_t n = 0;
    std::string why;
    if (!proto::parse(e.data, e.channel, &k, &body, &n, &why)) {
        if (!e.data.empty() && e.data.front() == static_cast<uint8_t>(proto::Kind::Travel)) {
            input::close_abilities();
            tunnel::close();
        }
        NXLOG_I(kTag, "terminal: message refused: %s", why.c_str());
        return;
    }
    if (k->kind == proto::Kind::Snapshot) {
        if (snapshot_served_ || have_snapshot_) {
            NXLOG_I(kTag, "terminal: duplicate snapshot (%zu B) ignored", n);
            return;
        }
        proto::Snapshot s;
        proto::SnapshotSizes sz;
        if (!proto::decode(body, n, &s, &sz, &why)) {
            link_->close(conn_, proto::kByeBadSnapshot, "snapshot decode failed: " + why);
            return end("server snapshot did not decode (" + why + ")");
        }
        NXLOG_I(kTag, "terminal: snapshot %u (tick %u) in %.2f s: %zu B -> %zu B (%zu files, %.1f ms)",
                s.id, s.tick, now_s_ - joined_s_, n, sz.raw, s.files.size(), sz.ms);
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
            if (s.kind == proto::EntityKind::Player && s.key == welcome_.slot) {
                wc::own_player::on_look(s.look);
                return;
            }
            if (s.kind == proto::EntityKind::Item) return wc::apply::on_item_spawn(s, ++wire_seq_);
            wc::replica::on_spawn(s);
            return;
        }
        case proto::Kind::EntityDespawn: {
            proto::EntityDespawn d;
            if (!proto::decode(body, n, &d, &why)) break;
            ++rx_despawns_;
            // The taker's own game needs the taker too: at the server's answer to an area pick-up it books the item but flies nothing.
            if (d.kind == proto::EntityKind::Item) return wc::apply::on_item_despawn(d.key, d.taker, ++wire_seq_);
            wc::replica::on_despawn(d);
            return;
        }
        case proto::Kind::EntityState: {
            proto::EntityState s;
            if (!proto::decode(body, n, &s, &why)) break;
            ++rx_states_;
            rx_rows_ += s.rows.size();
            rx_state_bytes_ += n;
            wc::replica::on_state(s, now());
            return;
        }
        case proto::Kind::WorldTime: {
            proto::WorldTime t;
            if (!proto::decode(body, n, &t, &why)) break;
            ++rx_times_;
            if (rx_times_ <= 3)
                NXLOG_I(kTag, "terminal: world time %.1f s, day %u, weather %u", t.daytime, t.days, t.weather);
            wc::replica::on_time(t);
            return;
        }
        case proto::Kind::CellDelta: {
            proto::CellDelta d;
            if (!proto::decode(body, n, &d, &why)) break;
            ++rx_cells_;
            if (!d.rows.empty())
                trace::event(trace::client, "received cells rows=%zu first=%08x last=%08x",
                             d.rows.size(), d.rows.front().word, d.rows.back().word);
            wc::apply::on_cells(d, ++wire_seq_);
            return;
        }
        case proto::Kind::PlayerRecord: {
            proto::PlayerRecord r;
            if (!proto::decode(body, n, &r, &why)) break;
            wc::apply::on_record(r, ++wire_seq_);
            return;
        }
        case proto::Kind::FieldDelta: {
            proto::FieldDelta d;
            if (!proto::decode(body, n, &d, &why)) break;
            wc::shared::on_fields(std::move(d), ++wire_seq_);
            return;
        }
        case proto::Kind::StateCheck: {
            proto::StateCheck check;
            if (!proto::decode(body, n, &check, &why)) break;
            wc::state_check::on_check(std::move(check));
            return;
        }
        case proto::Kind::PlayerData: {
            proto::PlayerData p;
            if (!proto::decode(body, n, &p, &why)) break;
            wc::shared::on_player_data(std::move(p));
            return;
        }
        case proto::Kind::Place: {
            proto::Place p;
            if (!proto::decode(body, n, &p, &why)) break;
            wc::own_player::on_place(p);
            return;
        }
        case proto::Kind::Moment: {
            proto::Moment m;
            if (!proto::decode(body, n, &m, &why)) break;
            wc::moments::on_moment(m);
            return;
        }
        case proto::Kind::Logs: {
            proto::Logs l;
            if (!proto::decode(body, n, &l, &why)) break;
            if (l.type == proto::LogsType::Request) wc::logs_reply::on_request(l);
            return;
        }
        case proto::Kind::Refusal: {
            proto::Refusal f;
            if (!proto::decode(body, n, &f, &why)) break;
            trace::activity(trace::client, "refused seq=%u %s", f.seq, proto::intent_name(f.type));
            NXLOG_I(kTag, "terminal: server refused %u (%s): %s", f.seq, proto::intent_name(f.type), f.why.c_str());
            return;
        }
        case proto::Kind::IntentAnswer: {
            proto::IntentAnswer a;
            if (!proto::decode(body, n, &a, &why)) break;
            menu::on_answer(std::move(a));
            return;
        }
        case proto::Kind::Prompt: {
            proto::Prompt pr;
            if (!proto::decode(body, n, &pr, &why)) break;
            hud::on_prompt(pr);
            return;
        }
        case proto::Kind::AbilityStream: {
            proto::AbilityStream stream;
            if (!proto::decode(body, n, &stream, &why)) break;
            if (state_ == State::Joined && stream.session == welcome_.session) {
                input::on_ability_stream(stream);
                tunnel::on_stream(stream);
            }
            return;
        }
        case proto::Kind::NativeTunnel: {
            proto::NativeTunnel nt;
            const bool read = proto::decode(body, n, &nt, &why);
            if (!read || state_ != State::Joined || nt.session != welcome_.session) {
                ledger::Event e;
                e.c2s = false;
                e.type = nt.type_hash;
                e.epoch = nt.epoch;
                e.seq = nt.seq;
                e.reply_to = nt.reply_to;
                e.bytes = static_cast<int>(n);
                e.outcome = ledger::Outcome::Lost;
                e.why = read ? "not joined, or another session's message" : "not readable: " + why;
                ledger::record(e);
            }
            if (!read) break;
            if (state_ == State::Joined && nt.session == welcome_.session) tunnel::on_incoming(std::move(nt), ++wire_seq_);
            return;
        }
        case proto::Kind::GameEvent: {
            proto::GameEvent ev;
            if (!proto::decode(body, n, &ev, &why)) break;
            if (state_ != State::Joined) return;
            if (ev.event == layout::kGameEventParty) follow::on_incoming(ev);
            else if (ev.event == layout::kGameEventStand) stands::on_incoming(ev);
            else if (ev.event == layout::kGameEventBubble) bubbles::on_incoming(ev);
            else if (habitats::carries(ev.event)) habitats::on_incoming(std::move(ev), ++wire_seq_);
            else world_items::on_incoming(std::move(ev), ++wire_seq_);
            return;
        }
        case proto::Kind::Roster: {
            proto::Roster r;
            if (!proto::decode(body, n, &r, &why)) break;
            if (state_ == State::Joined) roster::on_incoming(std::move(r));
            return;
        }
        case proto::Kind::CarryResult: {
            proto::CarryResult r;
            if (!proto::decode(body, n, &r, &why)) break;
            carry::on_result(r);
            if (!r.name.empty() && r.outcome == proto::CarryResult::Done) know_player(r.name, r.flags);
            return;
        }
        case proto::Kind::Cue: {
            proto::Cue cue;
            if (!proto::decode(body, n, &cue, &why)) break;
            hud::on_cue(cue);
            return;
        }
        case proto::Kind::Present: {
            proto::Present p;
            if (!proto::decode(body, n, &p, &why)) break;
            if (state_ != State::Joined) return;
            wc::apply::on_stream_ready(++wire_seq_);
            talk_screen::on_present(p);
            talk::on_present(p);
            return;
        }
        case proto::Kind::Travel: {
            proto::Travel t;
            if (!proto::decode(body, n, &t, &why)) break;
            if (state_ == State::Joined) travel::on_message(std::move(t));
            return;
        }
        case proto::Kind::Photo: {
            NXLOG_W(kTag, "terminal: legacy photo disabled");
            return;
        }
        default:
            ++unhandled_;
            unhandled_last_ = k->name;
            return;
    }
    if (++bad_ <= 10)
        NXLOG_W(kTag, "terminal: %s decode failed (%s), %zu B", k->name, why.c_str(), n);
}

void TerminalClient::pump(double now_s) {
    now_s_ = now_s;
    if (state_ == State::Idle) connect();
    if (!link_ || state_ == State::Ended) return;
    for (const wl::Event& e : link_->poll()) {
        if (e.kind == wl::Event::Connected) {
            std::string why;
            if (!proto::decode(e.data, &welcome_, &why)) {
                link_->close(e.conn, proto::kRefuseBadHello, "bad welcome");
                end("server welcome did not parse (" + why + ")");
                continue;
            }
            state_ = State::Joined;
            member_.store(welcome_.slot, std::memory_order_release);
            joined_s_ = rtt_log_s_ = now_s;
            const std::string resolved = welcome_.name.empty() ? std::string(proto::kPlaceholderName) : welcome_.name;
            know_player(resolved, welcome_.flags);
            trace::begin(trace::client, welcome_.session, welcome_.slot);
            ledger::begin(welcome_.slot, welcome_.session, resolved);
            NXLOG_I(kTag, "terminal: joined session %08x as slot %u '%s' (known=%u; %u/%u players, server tick %u/s) in %.2f s",
                    welcome_.session, welcome_.slot, resolved.c_str(), (welcome_.flags & proto::kWelcomeKnown) ? 1u : 0u,
                    welcome_.players, welcome_.max_players, welcome_.tick_hz, now_s - connect_s_);
            if (!welcome_.v2_group.empty()) {
                const std::vector<uint8_t> body = proto::encode(carry::read(welcome_));
                if (!link_->send(conn_, wl::Channel::Reliable, proto::frame(proto::Kind::CarryOver, body.data(), body.size())))
                    NXLOG_W(kTag, "terminal: the old co-op character could not be sent; the next join tries again");
            }
        } else if (e.kind == wl::Event::Disconnected) {
            if (state_ == State::Joined && e.reason != wl::Reason::Closed) trace::report(trace::client, "disconnected");
            const bool refused = e.reason == wl::Reason::Refused;
            NXLOG_I(kTag, "terminal: %s: %s (code 0x%x %s): %s", refused ? "refused" : "disconnected", wl::reason_name(e.reason),
                    static_cast<unsigned>(e.code), proto::code_name(e.code), e.text.c_str());
            if (e.code == proto::kByeKicked) end("kicked by the server");
            else end((refused ? "refused: " : state_ == State::Joined ? "connection lost: " : "could not join: ") + e.text);
        } else if (e.kind == wl::Event::Message) {
            on_message(e);
        }
    }
}

bool TerminalClient::await_snapshot(double timeout_s, proto::Snapshot* out, std::string* why) {
    std::lock_guard<std::mutex> lk(mu_);
    const double t0 = now();
    double log_s = t0;
    NXLOG_I(kTag, "terminal: boot save mount waiting up to %.0f s for server snapshot", timeout_s);
    for (;;) {
        const double t = now();
        pump(t);
        if (have_snapshot_) {
            *out = std::move(snapshot_);
            snapshot_ = {};
            have_snapshot_ = false;
            snapshot_served_ = true;
            notices::post(kWaitNotice, "", 0);
            if (state_ == State::Joined) {
                std::vector<msg_policy::Closed> closed;
                for (const auto& m : welcome_.closed_messages) closed.push_back({m.type, m.kinds});
                msg_policy::apply(closed);
                msg_policy::report("terminal");
                input::bind_abilities(welcome_.session, out->id);
                tunnel::bind(welcome_.session, out->id);
            }
            NXLOG_I(kTag, "terminal: snapshot served to boot load in %.2f s (%zu files, %zu B)", t - t0, out->files.size(), snapshot_sizes_.raw);
            return true;
        }
        if (state_ == State::Ended) {
            *why = "session ended before snapshot arrived";
            return false;
        }
        if (t - t0 > timeout_s) {
            *why = "no snapshot from server within " + std::to_string(static_cast<int>(timeout_s)) + " s";
            if (link_) link_->close(conn_, proto::kByeNoSnapshot, "no snapshot came");
            end(*why);
            return false;
        }
        if (t - log_s >= kWaitLogSeconds) {
            log_s = t;
            if (state_ == State::Joined && t - joined_s_ > kWaitTellSeconds)
                notices::post(kWaitNotice, "Connected. Waiting for the server to save its world. This takes longer while another player is in a conversation.",
                              3 * kWaitLogSeconds);
            NXLOG_I(kTag, "terminal: still waiting for snapshot (%.0f s; %s)", t - t0,
                    state_ == State::Joined ? "joined, awaiting save" : "connecting");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(kPumpMs));
    }
}

void TerminalClient::send_position(double now_s) {
    if (now_s - pos_s_ < 1.0 / kPositionHz) return;
    proto::Position p;
    bool air = false, idle = false;
    if (!wc::replica::own_position(p.pos, &p.heading, &air, &idle, &p.anim, &p.hand_item, &p.emote)) return;
    pos_s_ = now_s;
    p.seq = ++pos_seq_;
    const bool placed = wc::own_player::placed() && !wc::own_player::hazard_active();
    p.flags = static_cast<uint8_t>((placed ? proto::kPosPlaced : 0) | (air ? proto::kPosAirborne : 0) | (idle ? proto::kPosIdle : 0) |
                                   (pc::in_menu() ? proto::kPosInPc : 0) | (character::choosing() ? proto::kPosChoosing : 0));
    if (input::camera_ray(p.cam_pos, p.cam_dir)) p.flags |= proto::kPosHasRay;
    if ((p.flags & proto::kPosPlaced) && !placed_sent_) {
        placed_sent_ = true;
        NXLOG_I(kTag, "terminal: first placed position %u: (%.1f, %.1f, %.1f)", p.seq, p.pos[0], p.pos[1], p.pos[2]);
    }
    const std::vector<uint8_t> body = proto::encode(p);
    if (!link_->send(conn_, wl::Channel::Unreliable, proto::frame(proto::Kind::Position, body.data(), body.size()))) {
        if (++pos_fail_ <= 5) NXLOG_W(kTag, "terminal: position %u send failed", p.seq);
        return;
    }
    ++pos_tx_;
}

void TerminalClient::send_replies() {
    proto::Logs bundle;
    while (wc::logs_reply::take(&bundle)) {
        const std::vector<uint8_t> body = proto::encode(bundle);
        link_->send(conn_, wl::Channel::Reliable, proto::frame(proto::Kind::Logs, body.data(), body.size()));
    }
    for (const auto& ri : input::take_inputs()) {
        const auto body = proto::encode(ri);
        const bool queued = !body.empty() && link_->send(conn_, wl::Channel::Reliable,
                                                        proto::frame(proto::Kind::RawInput, body.data(), body.size()));
        trace::command(trace::client, queued ? "link-queued" : "link-rejected", ri);
    }
    for (const proto::Intent& in : input::take_intents()) {
        const std::vector<uint8_t> body = proto::encode(in);
        const bool queued = link_->send(conn_, wl::Channel::Reliable, proto::frame(proto::Kind::Intent, body.data(), body.size()));
        if (in.type == proto::IntentType::StoryNotice)
            NXLOG_I(kTag, "story trace seq=%u %s kind=%u", in.seq, queued ? "send" : "drop link rejected", in.menu[0]);
        trace::command(trace::client, queued ? "link-queued" : "link-rejected", in);
        if (in.type == proto::IntentType::Place) {
            // Log the actual serialized payload separately from the intercepted writer arguments.
            proto::Intent wire;
            std::string why;
            if (proto::decode(body.data(), body.size(), &wire, &why))
                trace::command(trace::client, "encoded", wire);
            else
                trace::activity(trace::client, "encode check seq=%u failed: %s", in.seq, why.c_str());
        }
    }
    std::vector<proto::Answer> answers = talk::take_answers();
    for (proto::Answer& a : talk_screen::take_answers()) answers.push_back(std::move(a));
    for (const proto::Answer& a : answers) {
        const std::vector<uint8_t> body = proto::encode(a);
        if (!link_->send(conn_, wl::Channel::Reliable, proto::frame(proto::Kind::Answer, body.data(), body.size())))
            NXLOG_W(kTag, "terminal: answer to talk %u, %u could not be sent", a.talk, a.seq);
    }
    for (const proto::NativeTunnel& nt : tunnel::take_outgoing()) {
        const std::vector<uint8_t> body = proto::encode(nt);
        const bool sent = !body.empty() && link_->send(conn_, wl::Channel::Reliable,
                                                       proto::frame(proto::Kind::NativeTunnel, body.data(), body.size()));
        tunnel::note_link(nt, sent);
    }
    for (const proto::Travel& t : travel::take_outgoing()) {
        const std::vector<uint8_t> body = proto::encode(t);
        link_->send(conn_, wl::Channel::Reliable, proto::frame(proto::Kind::Travel, body.data(), body.size()));
    }
    for (const proto::StateReport& report : wc::state_check::take()) {
        const std::vector<uint8_t> body = proto::encode(report);
        link_->send(conn_, wl::Channel::Reliable, proto::frame(proto::Kind::StateReport, body.data(), body.size()));
    }
    for (const proto::Character& msg : character::take()) {
        const std::vector<uint8_t> body = proto::encode(msg);
        const bool sent = link_->send(conn_, wl::Channel::Reliable, proto::frame(proto::Kind::Character, body.data(), body.size()));
        NXLOG_I(kTag, "terminal: chosen name '%s', look of %zu bytes %s", msg.name.c_str(), msg.look.size(), sent ? "sent" : "NOT sent");
        if (!msg.name.empty() && !from_s00_) save_local_identity(uuid_, msg.name);
    }
    for (const proto::AbilityPP& msg : pp::take_pp()) {
        const std::vector<uint8_t> body = proto::encode(msg);
        if (!body.empty())
            link_->send(conn_, wl::Channel::Reliable, proto::frame(proto::Kind::AbilityPP, body.data(), body.size()));
    }
    for (const proto::AbilityCredit& msg : pp::take_credits()) {
        const std::vector<uint8_t> body = proto::encode(msg);
        if (!body.empty())
            link_->send(conn_, wl::Channel::Reliable, proto::frame(proto::Kind::AbilityCredit, body.data(), body.size()));
    }
    for (const proto::Photo& msg : photo_count::take()) {
        const std::vector<uint8_t> body = proto::encode(msg);
        if (!link_->send(conn_, wl::Channel::Reliable, proto::frame(proto::Kind::Photo, body.data(), body.size())))
            NXLOG_W(kTag, "photo count: report %u NOT sent", msg.seq);
    }
}

void TerminalClient::frame(double now_s) {
    std::unique_lock<std::mutex> lk(mu_, std::try_to_lock);
    if (!lk.owns_lock()) return;
    pump(now_s);
    ledger::tick();
    if (state_ != State::Joined) return;
    if (std::string why; tunnel::take_session_end(&why)) return end("Strength wait expired: " + why);
    if (std::string why; travel::take_session_end(&why)) return end("area travel: " + why);
    if (std::string why; own_waits::take_session_end(&why)) return end(why);
    if (unhandled_ != unhandled_logged_) {
        NXLOG_I(kTag, "terminal: %llu unhandled messages (last: %s)",
                static_cast<unsigned long long>(unhandled_ - unhandled_logged_), unhandled_last_.c_str());
        unhandled_logged_ = unhandled_;
    }
    carry::frame(wc::own_player::placed());
    send_position(now_s);
    send_replies();
    if (leave::take()) leave_s_ = now_s;   // after the last changes went out
    if (leave_s_) return leave_when_sent(now_s);
    if (now_s - rtt_log_s_ < 1.0) return;
    rtt_log_s_ = now_s;
    NXLOG_I(kTag, "terminal: 1s: %llu states (%llu rows, %llu B), %llu spawns, %llu despawns, %llu times; %llu pos out (%u total)",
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
}

// The server frees the seat and saves at the goodbye, so what this player did last has to be there first: the link's goodbye does not wait
// for messages still on their way. No thread waits here; the game keeps drawing.
void TerminalClient::leave_when_sent(double now_s) {
    wl::Stats st;
    const bool known = link_->stats(conn_, &st);
    const double waited = now_s - *leave_s_;
    if (known && st.queued_bytes && waited < kLeaveSeconds) return;
    if (known && st.queued_bytes)
        NXLOG_W(kTag, "terminal: leaving without waiting any longer: the server has not confirmed %zu bytes (%zu frames) after %.2f s", st.queued_bytes,
                st.in_flight, waited);
    else
        NXLOG_I(kTag, "terminal: leaving: the server has everything this player sent, after %.2f s", waited);
    say_goodbye("the player left from the pause menu");
    end("the player left from the pause menu");
}

void TerminalClient::stop() {
    std::lock_guard<std::mutex> lk(mu_);
    input::leave_stream();
    tunnel::leave_stream();
    talk::clear("the client stopped");
    talk_screen::clear();
    ledger::end(welcome_.slot, "client stopped");
    if (!link_) return;
    if (state_ == State::Joined || state_ == State::Connecting) NXLOG_I(kTag, "terminal: closing session");
    link_->stop(proto::kByeClientQuit, "player closed recompia-world");
    link_.reset();
    state_ = State::Ended;
}

void TerminalClient::goodbye(const char* why) {
    std::unique_lock<std::mutex> lk(mu_, std::try_to_lock);
    for (int waited = 0; !lk.owns_lock() && waited < kGoodbyeMs; waited += 5) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        (void)lk.try_lock();
    }
    if (!lk.owns_lock()) {
        NXLOG_W(kTag, "terminal: no goodbye to the server (%s): waited %d ms for the client's lock; the server sees a timeout instead", why, kGoodbyeMs);
        return;
    }
    if (!link_ || state_ == State::Ended) {
        NXLOG_I(kTag, "terminal: no goodbye to the server (%s): the session had already ended", why);
        return;
    }
    say_goodbye(why);
    state_ = State::Ended;
}

// The link sends its goodbye twice before it returns. Other threads may still hold messages for it, so it is stopped, not freed.
void TerminalClient::say_goodbye(const char* why) {
    link_->stop(proto::kByeClientQuit, "player closed recompia-world");
    NXLOG_I(kTag, "terminal: goodbye sent to the server (%s)", why);
}

}  // namespace nxrt::games::pkp::world::terminal
