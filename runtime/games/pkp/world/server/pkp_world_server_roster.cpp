// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the list of connected players (Kind::Roster), for the player list in the game's own pause menu.
#include "nxrt/log.h"
#include "world/server/pkp_world_records.h"
#include "world/server/pkp_world_server.h"

namespace nxrt::games::pkp::world::server {
namespace {

// The name cut to the game's limit, never inside a character.
std::string fit(const std::string& name) {
    size_t n = name.size();
    if (n > proto::kMaxRosterName) {
        n = proto::kMaxRosterName;
        while (n && (static_cast<uint8_t>(name[n]) & 0xc0) == 0x80) --n;
    }
    return name.substr(0, n);
}

}  // namespace

void Server::send_roster() {
    proto::Roster all;
    for (size_t i = 1; i < slots_.size(); ++i) {
        const Slot& s = slots_[i];
        proto::Roster::Player p;
        if (s.state != Slot::Connected || !proto::parse_uuid(s.uuid, p.uid)) continue;
        p.member = static_cast<uint8_t>(i);
        p.name = fit(s.name);
        p.picture = s.picture;
        if (const records::Record* r = records::find(s.uuid); r && !r->look.empty()) p.sex = r->look[0];
        all.players.push_back(std::move(p));
    }
    const std::vector<uint8_t> body = proto::encode(all);
    for (Slot& s : slots_) {
        if (s.state != Slot::Connected || !s.streaming || s.roster_sent == body) continue;
        const bool ok = send_reliable(s, proto::Kind::Roster, body);
        if (ok) s.roster_sent = body;
        NXLOG_I(proto::kTag, "server: the list of %zu connected players to %s%s", all.players.size(), s.name.c_str(),
                ok ? "" : ": the link refused it, sent again");
    }
}

}  // namespace nxrt::games::pkp::world::server
