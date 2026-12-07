// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the session layer (modding-docs world-server/PLAN.md sections 3.5, 8). Listens on the world link, checks each hello
// (exact build, password, UUID), binds the player's UUID to a player slot and tracks joins, leaves and drops, each logged with its
// reason. Player slots are PM slots 1..3: slot 0 is the server's own body (G0.1-RUNTIME.md), so at most three players are seated
// whatever world_max_players says (logged at start). A player whose connection drops (timeout, stall) keeps the slot for kHoldSeconds,
// so a rejoin with the same UUID gets it back; a clean quit frees it at once. No game state is touched yet (P2a).
#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "nxrt/world_link.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::server {

inline constexpr int kFirstPlayerSlot = 1, kPlayerSlots = 3;   // PM slots 1..3
inline constexpr double kHoldSeconds = 30.0;                   // PLAN 8: a dropped player's slot waits this long for a rejoin

struct Config {
    uint16_t port = 0;
    int max_players = 4;      // [pkp] world_max_players
    std::string password;     // empty: none
};

class Server {
public:
    // Binds the port. False with *err (logged by the caller).
    bool start(const Config& cfg, uint64_t main_base, std::string* err);
    // Main thread, once a frame: handshakes, leaves, messages, held slots running out, the periodic status line. ticks: the game
    // frames counted so far (the sim tick).
    void frame(double now_s, uint64_t ticks);
    // Goodbye to every player (code, text) and the port closes.
    void stop(uint16_t code, const std::string& text);

    // The console's answers (one line per player / one block).
    std::vector<std::string> list_lines() const;
    std::vector<std::string> status_lines() const;
    int players() const;

private:
    struct Slot {
        enum State : uint8_t { Free, Connected, Held } state = Free;
        std::string uuid, name, peer;
        nxrt::world_link::ConnId conn = 0;
        double since_s = 0;      // joined (Connected) or dropped (Held)
        uint32_t joins = 0;      // this UUID's joins into this slot since the server started
    };
    void on_request(const nxrt::world_link::Event& e);
    void on_disconnected(const nxrt::world_link::Event& e);
    void on_message(const nxrt::world_link::Event& e);
    void refuse(nxrt::world_link::ConnId conn, const std::string& peer, const std::string& who, uint16_t code, const std::string& text);
    Slot* slot_of(nxrt::world_link::ConnId conn);
    int pick_slot(const std::string& uuid) const;   // index into slots_, or -1
    void ensure_local_hello();

    Config cfg_;
    int cap_ = 0;                   // players seated at most: min(max_players, kPlayerSlots)
    uint64_t main_base_ = 0;
    bool have_local_ = false;
    proto::Hello local_;
    uint32_t session_ = 0;
    std::unique_ptr<nxrt::world_link::Endpoint> link_;
    std::array<Slot, kPlayerSlots> slots_{};
    double now_s_ = 0, started_s_ = 0;
    // the sim tick rate, measured once a second
    uint64_t rate_ticks_ = 0;
    double rate_s_ = 0, tick_hz_ = 0;
    uint64_t ticks_ = 0;
    double status_log_s_ = 0;
    // messages of kinds this build does not handle yet: one line a second with the count
    uint64_t unhandled_ = 0, unhandled_logged_ = 0;
    double unhandled_log_s_ = 0;
    std::string unhandled_last_;
};

}  // namespace nxrt::games::pkp::world::server
