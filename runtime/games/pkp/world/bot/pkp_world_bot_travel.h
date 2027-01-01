// SPDX-License-Identifier: GPL-3.0-or-later
// World bot: area travel (P7, modding-docs world-server/P7-NOTES.md). A bot asks for a move (`travel <stage>`: a map departure by stage)
// and answers the server's Ask by its vote policy (`vote yes|no|none`, default yes; none = no answer, the server counts it as yes after
// its wait), kAnswerDelay after the Ask. Begin stops its walk (the bot drops what it saw of the old area); on the current server Go has
// no Ready or Done handshake, so the bot holds position after a matching Go until `land <move-id> <x> <y> <z>` places it and resumes
// normal position sends. Every message logged.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::bot {

class Traveller {
public:
    static constexpr double kAnswerDelay = 1.0;
    explicit Traveller(std::string name) : name_(std::move(name)) {}
    void policy(proto::TravelVote v);
    proto::Travel request(uint8_t stage) const;
    // H8: Dream Island enter / leave requests.
    proto::Travel dream_enter(uint32_t seed, uint16_t theme, uint8_t themed) const;
    proto::Travel dream_leave() const;
    // A Travel from the server: *began set on a Begin (the caller forgets the old area).
    std::vector<proto::Travel> on_message(const proto::Travel& t, double now_s, bool* began);
    std::vector<proto::Travel> due(double now_s);   // a vote whose delay ran out
    // Completes a travel hold once after a matching Go. False (with *why) if not waiting to land or move_id does not match.
    bool land(uint32_t move_id, double now_s, std::string* why);
    void reset();
    bool holding() const { return phase_ != Phase::Idle; }

private:
    enum class Phase { Idle, WaitingGo, WaitingLand };
    std::string name_;
    proto::TravelVote policy_ = proto::TravelVote::Yes;
    Phase phase_ = Phase::Idle;
    uint32_t move_id_ = 0;
    bool vote_due_ = false;
    double vote_at_ = 0, begin_s_ = 0;
    proto::Travel ask_;
};

}  // namespace nxrt::games::pkp::world::bot
