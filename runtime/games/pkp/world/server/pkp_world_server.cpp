// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the session layer (pkp_world_server.h).
#include "world/server/pkp_world_server.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>

#include "nxrt/entropy.h"
#include "nxrt/log.h"

namespace nxrt::games::pkp::world::server {
namespace {

namespace wl = nxrt::world_link;
using proto::kTag;
constexpr double kStatusLogSeconds = 60.0;   // the status block in the log while players are connected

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
    cap_ = std::clamp(cfg.max_players, 1, kPlayerSlots);
    while (!session_) entropy::fill(&session_, sizeof session_);
    wl::Options o;
    o.log_tag = "wlink";
    o.port = cfg.port;
    o.max_conns = static_cast<size_t>(kPlayerSlots) + 2;   // room to answer a full server's extra joins with our own reason
    link_ = wl::Endpoint::listen(o, err);
    if (!link_) return false;
    if (cfg.max_players > kPlayerSlots)
        NXLOG_W(kTag, "server: world_max_players = %d, but players sit in PM slots %d..%d (slot 0 is the server's body): at most %d players",
                cfg.max_players, kFirstPlayerSlot, kFirstPlayerSlot + kPlayerSlots - 1, cap_);
    NXLOG_I(kTag, "server: session %08x on UDP port %u, up to %d players, password %s, protocol %u", session_,
            static_cast<unsigned>(link_->local_port()), cap_, cfg.password.empty() ? "none" : "set", static_cast<unsigned>(proto::kProtocolVersion));
    return true;
}

void Server::ensure_local_hello() {
    if (have_local_) return;
    local_ = proto::local_hello(main_base_);
    have_local_ = !local_.main_build.empty();
    NXLOG_I(kTag, "server: build runtime %s, main %s, sites %s%s", local_.runtime_build.c_str(), local_.main_build.c_str(), local_.sites.c_str(),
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
    for (int i = 0; i < kPlayerSlots; ++i)   // a held slot of the same player first: its rejoin
        if (slots_[i].state == Slot::Held && slots_[i].uuid == uuid) return i;
    int seated = 0;
    for (const Slot& s : slots_) seated += s.state != Slot::Free;
    if (seated >= cap_) return -1;
    for (int i = 0; i < kPlayerSlots; ++i)
        if (slots_[i].state == Slot::Free) return i;
    return -1;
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
    const std::string who = (h.name.empty() ? std::string("(no name)") : h.name) + " " + short_uuid(h.uuid);
    if (!have_local_) return refuse(e.conn, e.peer, who, proto::kRefuseMainBuild, "the server is still starting; try again in a moment");
    if (const uint16_t c = proto::check_build(h, local_, &why)) {
        NXLOG_I(kTag, "server: %s builds: runtime %s main %s sites %s", who.c_str(), h.runtime_build.c_str(), h.main_build.c_str(), h.sites.c_str());
        return refuse(e.conn, e.peer, who, c, why);
    }
    if (!proto::valid_uuid(h.uuid)) return refuse(e.conn, e.peer, who, proto::kRefuseBadUuid, "the player UUID is not 32 hex digits");
    if (!cfg_.password.empty() && h.password != cfg_.password)
        return refuse(e.conn, e.peer, who, proto::kRefusePassword, h.password.empty() ? "this server needs a password" : "wrong password");
    for (const Slot& s : slots_)
        if (s.state == Slot::Connected && s.uuid == h.uuid)
            return refuse(e.conn, e.peer, who, proto::kRefuseSameUuid,
                          fmt("a player with this UUID is already connected (slot %d, from %s)",
                              static_cast<int>(&s - slots_.data()) + kFirstPlayerSlot, s.peer.c_str()));
    const int i = pick_slot(h.uuid);
    if (i < 0) return refuse(e.conn, e.peer, who, proto::kRefuseFull, fmt("the server is full (%d of %d players)", players(), cap_));
    Slot& s = slots_[i];
    const bool rejoin = s.state == Slot::Held;
    const double held = rejoin ? now_s_ - s.since_s : 0;
    s.state = Slot::Connected;
    s.uuid = h.uuid;
    s.name = h.name;
    s.peer = e.peer;
    s.conn = e.conn;
    s.since_s = now_s_;
    ++s.joins;
    proto::Welcome w;
    w.slot = static_cast<uint8_t>(i + kFirstPlayerSlot);
    w.max_players = static_cast<uint8_t>(cap_);
    w.players = static_cast<uint8_t>(players());
    w.session = session_;
    w.tick_hz = static_cast<uint16_t>(tick_hz_ + 0.5);
    if (!link_->accept(e.conn, proto::encode(w))) {
        NXLOG_W(kTag, "server: %s: the link no longer waits for this join (connection %u); slot %d freed", who.c_str(), e.conn, w.slot);
        s = Slot{};
        return;
    }
    if (rejoin)
        NXLOG_I(kTag, "server: %s rejoined slot %d from %s after %.1f s away (join %u; players %d/%d)", who.c_str(), w.slot, e.peer.c_str(),
                held, s.joins, players(), cap_);
    else
        NXLOG_I(kTag, "server: %s (UUID %s) joined slot %d from %s (connection %u; players %d/%d)", who.c_str(), h.uuid.c_str(), w.slot,
                e.peer.c_str(), e.conn, players(), cap_);
}

void Server::on_disconnected(const wl::Event& e) {
    Slot* s = slot_of(e.conn);
    if (!s) {   // a refused join, or one the link refused for us
        NXLOG_D(kTag, "server: connection %u from %s ended before a join: %s (%s)", e.conn, e.peer.c_str(), wl::reason_name(e.reason), e.text.c_str());
        return;
    }
    const int slot = static_cast<int>(s - slots_.data()) + kFirstPlayerSlot;
    const double stayed = now_s_ - s->since_s;
    const bool clean = e.reason == wl::Reason::Closed || (e.reason == wl::Reason::PeerClosed && e.code == proto::kByeClientQuit);
    if (clean) {
        NXLOG_I(kTag, "server: %s %s left slot %d after %.1f s: %s (code 0x%x %s: %s); slot free", s->name.c_str(), short_uuid(s->uuid).c_str(),
                slot, stayed, wl::reason_name(e.reason), static_cast<unsigned>(e.code), proto::code_name(e.code), e.text.c_str());
        *s = Slot{};
    } else {
        NXLOG_I(kTag, "server: %s %s dropped from slot %d after %.1f s: %s (%s); the slot waits %.0f s for a rejoin", s->name.c_str(),
                short_uuid(s->uuid).c_str(), slot, stayed, wl::reason_name(e.reason), e.text.c_str(), kHoldSeconds);
        s->state = Slot::Held;
        s->conn = 0;
        s->since_s = now_s_;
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
    // P2a handles no kind yet (every one is declared for a later phase): counted, one line a second
    ++unhandled_;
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
    }
    ticks_ = ticks;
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
    for (Slot& s : slots_) {
        if (s.state != Slot::Held || now_s - s.since_s < kHoldSeconds) continue;
        NXLOG_I(kTag, "server: %s %s did not come back within %.0f s; slot %d free", s.name.c_str(), short_uuid(s.uuid).c_str(), kHoldSeconds,
                static_cast<int>(&s - slots_.data()) + kFirstPlayerSlot);
        s = Slot{};
    }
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

void Server::stop(uint16_t code, const std::string& text) {
    if (!link_) return;
    NXLOG_I(kTag, "server: stopping (%s): %d players told", text.c_str(), players());
    link_->stop(code, text);
    for (const wl::Event& e : link_->poll())
        if (e.kind == wl::Event::Disconnected) on_disconnected(e);
    link_.reset();
}

std::vector<std::string> Server::list_lines() const {
    std::vector<std::string> v;
    v.push_back(fmt("%d of %d players", players(), cap_));
    for (int i = 0; i < kPlayerSlots; ++i) {
        const Slot& s = slots_[i];
        const int slot = i + kFirstPlayerSlot;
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
    for (int i = 0; i < kPlayerSlots; ++i) {
        const Slot& s = slots_[i];
        wl::Stats st;
        if (s.state != Slot::Connected || !link_ || !link_->stats(s.conn, &st)) continue;
        tx += st.tx_bps;
        rx += st.rx_bps;
        rows.push_back(fmt("  slot %d %s: rtt %.1f ms (min %.1f, var %.1f), up %llu B/s, down %llu B/s, resent %llu, queued %zu B, idle %.0f ms",
                           i + kFirstPlayerSlot, s.name.c_str(), st.rtt_ms, st.rtt_min_ms, st.rtt_var_ms,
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
