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
// A refusal, a kick or a lost connection is logged with its reason and shown over the picture. Before the server's world is in, the
// game quits; after, the world feature takes it back to the title (pkp_world_leave.h; a client never plays on in a world of its own).
// P4: the player's actions go to the server as intents (pkp_world_cuts.h); its cell deltas, ground items and bag record go to the apply
// module (pkp_world_apply.h). P5a: talk intents and answers go out, Presents go to the talk player (pkp_world_talk.h).
//
// P2c: the server's entity spawns/despawns/states and world time go to the replica (pkp_world_replica.h); the own player's position
// goes to the server 20/s, unreliable. Counts of both directions are logged once a second.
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
    std::string relay_address;   // [pkp] world_relay (empty: direct UDP)
    std::string server_id;       // [pkp] world_server_id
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
    // The session ended after the game showed the server's world: the world feature takes the game back to the title. Any thread.
    bool ended_in_world() const { return ended_in_world_.load(std::memory_order_acquire); }
    void stop();   // a clean goodbye (kByeClientQuit)

private:
    enum class State : uint8_t { Idle, Connecting, Joined, Ended };
    void connect();
    void end(const std::string& why);
    void pump(double now_s);   // under mu_
    void on_message(const nxrt::world_link::Event& e);
    void send_position(double now_s);   // under mu_, Joined
    void send_intents();                // under mu_, Joined (P4)

    Config cfg_;
    uint64_t main_base_ = 0;
    mutable std::mutex mu_;
    State state_ = State::Idle;
    std::unique_ptr<nxrt::world_link::Endpoint> link_;
    nxrt::world_link::ConnId conn_ = 0;
    proto::Welcome welcome_;
    std::atomic<int> member_{-1};
    std::atomic<bool> ended_in_world_{false};
    // the join snapshot: received (body kept until await_snapshot takes it), and whether the boot load got it
    bool have_snapshot_ = false, snapshot_served_ = false;
    proto::Snapshot snapshot_;
    proto::SnapshotSizes snapshot_sizes_;
    double now_s_ = 0, connect_s_ = 0, joined_s_ = 0, rtt_log_s_ = 0;
    uint64_t unhandled_ = 0, unhandled_logged_ = 0, bad_ = 0;
    // P2c stream counters (totals and the value at the last per-second line)
    uint64_t rx_states_ = 0, rx_rows_ = 0, rx_state_bytes_ = 0, rx_spawns_ = 0, rx_despawns_ = 0, rx_times_ = 0, pos_tx_ = 0, pos_fail_ = 0;
    uint64_t rx_states_log_ = 0, rx_rows_log_ = 0, rx_state_bytes_log_ = 0, rx_spawns_log_ = 0, rx_despawns_log_ = 0, rx_times_log_ = 0,
             pos_tx_log_ = 0;
    uint32_t pos_seq_ = 0;
    uint64_t intents_tx_ = 0, rx_cells_ = 0;   // P4
    bool placed_sent_ = false;
    double pos_s_ = 0;
    std::string unhandled_last_;
};

}  // namespace nxrt::games::pkp::world::client
