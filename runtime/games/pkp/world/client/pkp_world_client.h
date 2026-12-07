// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the session layer (modding-docs world-server/PLAN.md sections 3.1, 6.2, 8). Connects to the server at world_connect
// with this build's hello and the save's player UUID, logs the welcome (its slot, the server's session), the round trip and the
// bandwidth once a second, and every message kind it does not handle yet. A refusal or a lost connection is logged with its reason and
// shown over the picture; there is no reconnect yet (P2a: the client still plays its own save underneath).
#pragma once
#include <cstdint>
#include <memory>
#include <string>

#include "nxrt/world_link.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::client {

struct Config {
    std::string address;    // [pkp] world_connect
    uint16_t default_port = 0;   // [pkp] world_port, when the address names none
    std::string password;   // [pkp] world_password
};

class Client {
public:
    explicit Client(const Config& cfg) : cfg_(cfg) {}
    // Main thread, once a frame. The first call builds the hello (main's build id is known by then) and connects.
    void frame(double now_s, uint64_t main_base);
    void stop();   // a clean goodbye (kByeClientQuit)

private:
    enum class State : uint8_t { Idle, Connecting, Joined, Ended };
    void connect(uint64_t main_base);
    void end(const std::string& why);
    void on_message(const nxrt::world_link::Event& e);

    Config cfg_;
    State state_ = State::Idle;
    std::unique_ptr<nxrt::world_link::Endpoint> link_;
    nxrt::world_link::ConnId conn_ = 0;
    proto::Welcome welcome_;
    double now_s_ = 0, connect_s_ = 0, joined_s_ = 0, rtt_log_s_ = 0;
    uint64_t unhandled_ = 0, unhandled_logged_ = 0;
    std::string unhandled_last_;
};

}  // namespace nxrt::games::pkp::world::client
