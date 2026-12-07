// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the session layer (modding-docs world-server/PLAN.md sections 3.1, 6.2, 8). Connects to the server at world_connect
// with this build's hello and the save's player UUID, logs the welcome (its slot = the member index the server gave this player), the
// round trip and the bandwidth once a second, and every message kind it does not handle yet.
//
// The join snapshot: the game's boot load asks the runtime's save image provider (nxrt/services_api.h) for the save's files; the
// world feature answers with await_snapshot(), which connects (when the main thread has not yet), pumps the link on the asking thread
// until the server's Snapshot message is in, and hands its files over. The game then boots into the server's world; nothing of it is
// written to this PC's disk (only S00, the system data, stays local).
//
// A refusal, a kick or a lost connection is logged with its reason and shown over the picture, and the game quits (the game has no
// known "back to the title" call; a client never plays on in a world of its own). Spectator only: it sends no world actions (P2b).
#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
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
    Client(const Config& cfg, uint64_t main_base) : cfg_(cfg), main_base_(main_base) {}
    // Main thread, once a frame. The first call connects (unless await_snapshot did). Skipped while await_snapshot pumps.
    void frame(double now_s);
    // The save mount's thread, during the boot load: connects if needed and waits (pumping the link) for the join snapshot, at most
    // timeout_s. True with its files; false with *why (the game is told to quit).
    bool await_snapshot(double timeout_s, proto::Snapshot* out, std::string* why);
    // The welcome's slot (the server's member index of this player); -1 before the welcome. Any thread, never waits.
    int member() const { return member_.load(std::memory_order_acquire); }
    void stop();   // a clean goodbye (kByeClientQuit)

private:
    enum class State : uint8_t { Idle, Connecting, Joined, Ended };
    void connect();
    void end(const std::string& why);
    void pump(double now_s);   // under mu_
    void on_message(const nxrt::world_link::Event& e);

    Config cfg_;
    uint64_t main_base_ = 0;
    mutable std::mutex mu_;
    State state_ = State::Idle;
    std::unique_ptr<nxrt::world_link::Endpoint> link_;
    nxrt::world_link::ConnId conn_ = 0;
    proto::Welcome welcome_;
    std::atomic<int> member_{-1};
    // the join snapshot: received (body kept until await_snapshot takes it), and whether the boot load got it
    bool have_snapshot_ = false, snapshot_served_ = false;
    proto::Snapshot snapshot_;
    proto::SnapshotSizes snapshot_sizes_;
    double now_s_ = 0, connect_s_ = 0, joined_s_ = 0, rtt_log_s_ = 0;
    uint64_t unhandled_ = 0, unhandled_logged_ = 0;
    std::string unhandled_last_;
};

}  // namespace nxrt::games::pkp::world::client
