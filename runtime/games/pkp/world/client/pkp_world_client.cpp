// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the session layer (pkp_world_client.h).
#include "world/client/pkp_world_client.h"

#include <cstdio>

#include "core/pkp_save_uuid.h"
#include "nxrt/entropy.h"
#include "nxrt/log.h"
#include "nxrt/notices.h"

namespace nxrt::games::pkp::world::client {
namespace {

namespace wl = nxrt::world_link;
using proto::kTag;
constexpr const char* kNotice = "world";   // the notices source (one message up at a time)
constexpr double kNoticeSeconds = 8.0;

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

void Client::connect(uint64_t main_base) {
    proto::Hello h = proto::local_hello(main_base);
    identity(&h.uuid, &h.name);
    h.password = cfg_.password;
    NXLOG_I(kTag, "client: hello: protocol %u, runtime %s, main %s, sites %s, password %s", static_cast<unsigned>(h.protocol),
            h.runtime_build.c_str(), h.main_build.c_str(), h.sites.c_str(), h.password.empty() ? "none" : "given");
    if (cfg_.address.empty()) return end("world_mode = client but world_connect names no server");
    wl::Options o;
    o.log_tag = "wlink";
    o.port = cfg_.default_port;
    std::string err;
    link_ = wl::Endpoint::connect(cfg_.address, proto::encode(h), o, &err);
    if (!link_) return end("cannot connect to '" + cfg_.address + "': " + err);
    const std::vector<wl::ConnId> c = link_->conns();
    conn_ = c.empty() ? 0 : c.front();
    state_ = State::Connecting;
    connect_s_ = now_s_;
    NXLOG_I(kTag, "client: connecting to %s", cfg_.address.c_str());
    notices::post(kNotice, "Connecting to the world server " + cfg_.address + "...", kNoticeSeconds);
}

void Client::end(const std::string& why) {
    NXLOG_W(kTag, "client: %s", why.c_str());
    notices::post(kNotice, "World server: " + why, kNoticeSeconds);
    state_ = State::Ended;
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
    ++unhandled_;   // P2a handles no kind yet: counted, one line a second
    unhandled_last_ = k->name;
}

void Client::frame(double now_s, uint64_t main_base) {
    now_s_ = now_s;
    if (state_ == State::Idle) connect(main_base);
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
            joined_s_ = rtt_log_s_ = now_s;
            NXLOG_I(kTag, "client: joined server session %08x as slot %u (%u/%u players, server tick %u/s) after %.2f s", welcome_.session,
                    welcome_.slot, welcome_.players, welcome_.max_players, welcome_.tick_hz, now_s - connect_s_);
            notices::post(kNotice, "Joined the world server (slot " + std::to_string(welcome_.slot) + ")", kNoticeSeconds);
        } else if (e.kind == wl::Event::Disconnected) {
            const bool refused = e.reason == wl::Reason::Refused;
            NXLOG_I(kTag, "client: %s: %s (code 0x%x %s)", refused ? "refused" : "connection over", wl::reason_name(e.reason),
                    static_cast<unsigned>(e.code), proto::code_name(e.code));
            end((refused ? "refused: " : state_ == State::Joined ? "connection lost: " : "could not join: ") + e.text);
        } else if (e.kind == wl::Event::Message) {
            on_message(e);
        }
    }
    if (state_ != State::Joined) return;
    if (unhandled_ != unhandled_logged_) {
        NXLOG_I(kTag, "client: %llu messages of kinds this build does not handle yet dropped (last: %s)",
                static_cast<unsigned long long>(unhandled_ - unhandled_logged_), unhandled_last_.c_str());
        unhandled_logged_ = unhandled_;
    }
    if (now_s - rtt_log_s_ < 1.0) return;
    rtt_log_s_ = now_s;
    wl::Stats st;
    if (!link_->stats(conn_, &st)) return;
    NXLOG_I(kTag, "client: rtt %.1f ms (min %.1f, var %.1f), up %llu B/s, down %llu B/s, resent %llu, queued %zu B, idle %.0f ms, slot %u, %.0f s in",
            st.rtt_ms, st.rtt_min_ms, st.rtt_var_ms, static_cast<unsigned long long>(st.tx_bps), static_cast<unsigned long long>(st.rx_bps),
            static_cast<unsigned long long>(st.resent), st.queued_bytes, st.idle_ms, welcome_.slot, now_s - joined_s_);
}

void Client::stop() {
    if (!link_) return;
    if (state_ == State::Joined || state_ == State::Connecting) NXLOG_I(kTag, "client: leaving the server (game closing)");
    link_->stop(proto::kByeClientQuit, "the player closed the game");
    link_.reset();
    state_ = State::Ended;
}

}  // namespace nxrt::games::pkp::world::client
