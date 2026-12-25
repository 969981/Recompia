// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the name or look a player chose on the game's own screens (pkp_world_server.h). The player's record keeps it, so it is
// asked once per world, and its body shows it to everyone. In a world made from a save of the first online co-op a player also gets their
// own character from their own copy of that save, once: name and look where they have chosen none here, bag and coins by pkp_world_carry.h.
#include <algorithm>

#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/text.h"
#include "world/server/pkp_world_carry.h"
#include "world/server/pkp_world_bodies.h"
#include "world/server/pkp_world_player_data.h"
#include "world/server/pkp_world_records.h"
#include "world/server/pkp_world_server.h"

namespace nxrt::games::pkp::world::server {

using proto::kTag;

void Server::on_character(Slot& s, const uint8_t* body, size_t n) {
    const unsigned slot = static_cast<unsigned>(&s - slots_.data());
    proto::Character m;
    std::string why;
    if (!proto::decode(body, n, &m, &why)) {
        NXLOG_W(kTag, "server: name or look from %s (slot %u) refused: %s", s.name.c_str(), slot, why.c_str());
        return;
    }
    if (m.picture && s.picture != m.picture) {
        s.picture = m.picture;
        NXLOG_I(kTag, "server: slot %u '%s' portrait 0x%08x", slot, s.name.c_str(), s.picture);
    }
    if (!m.name.empty() || !m.look.empty()) {
        take_character(s, m.name, m.look, "chosen by the player");
        records::flush(now_s_, true, "a player chose its name or look");
    }
}

void Server::take_character(Slot& s, const std::string& new_name, const std::vector<uint8_t>& look, const char* how) {
    const unsigned slot = static_cast<unsigned>(&s - slots_.data());
    if (const std::string name = text::trim(new_name); !name.empty()) {
        NXLOG_I(kTag, "server: slot %u '%s' is '%s' from now on (%s)", slot, s.name.c_str(), name.c_str(), how);
        s.name = records::touch(s.uuid, name).name;
        records::set_chosen(s.uuid, true, false);
        player_data::rename(slot, s.name, s.name + " " + s.uuid.substr(0, 8));
    }
    if (records::set_look(s.uuid, look, how)) {
        records::set_chosen(s.uuid, false, true);
        bodies::set_look(slot, look);
    }
}

bool Server::offers_carry(const std::string& uuid) const {
    if (cfg_.v2_group.empty()) return false;
    if (const records::Record* r = records::find(uuid); r && !r->carried.empty()) return false;
    return uuid != cfg_.owner || !records::file_held();   // before the world's import the owner's bag is still to come from it
}

void Server::on_carry(Slot& s, const uint8_t* body, size_t n) {
    proto::CarryOver m;
    std::string why;
    if (s.carry.state != Slot::Carry::Offered) {
        NXLOG_W(kTag, "server: an old co-op character from %s ignored: none was asked for, or it came twice", s.name.c_str());
        return;
    }
    if (!proto::decode(body, n, &m, &why)) {
        NXLOG_W(kTag, "server: the old co-op character from %s refused: %s", s.name.c_str(), why.c_str());
        return end_carry(s);
    }
    if (m.found != proto::CarryOver::Yes) {
        NXLOG_I(kTag, "server: %s %s", s.name.c_str(), m.found == proto::CarryOver::None ? "has no character to take over"
                                                       : "has an old co-op save that cannot be read; the next join tries again");
        return end_carry(s);
    }
    NXLOG_I(kTag, "server: %s brings an old co-op character: %d stacks, %u coins, %s name, %s look", s.name.c_str(), bag::used(m.bag), m.money,
            m.name.empty() ? "no" : "a", m.look.empty() ? "no" : "a");
    for (const records::Record* r : records::all()) {
        if (r->uuid == s.uuid || r->carried != m.member) continue;
        NXLOG_W(kTag, "server: that character is '%s' here already: nothing is taken over", r->name.c_str());
        end_carry(s);
        proto::CarryResult no;
        no.outcome = proto::CarryResult::Elsewhere;
        no.name = s.name;
        send_reliable(s, proto::Kind::CarryResult, proto::encode(no));
        return;
    }
    s.carry.state = Slot::Carry::Running;
    s.carry.old_name = m.name == proto::kPlaceholderName ? std::string() : m.name;
    s.carry.old_look = m.look;
    bag::Contents b;
    b.money = m.money;
    b.slots = std::move(m.bag);
    carry::push(s.uuid, m.member, std::move(b));
}

// Nothing (more) comes over: the hello's own name and look count as usual.
void Server::end_carry(Slot& s) {
    records::set_chosen(s.uuid, s.carry.name, s.carry.look);
    s.carry = {};
}

void Server::carry_frame() {
    for (carry::Done& d : carry::take()) {
        const auto at = std::find_if(slots_.begin(), slots_.end(),
                                     [&](const Slot& s) { return s.uuid == d.uuid && s.carry.state == Slot::Carry::Running; });
        if (at == slots_.end()) continue;   // gone meanwhile; the bag is kept, the name and look are asked at the next join
        Slot& s = *at;
        const records::Record* r = records::find(s.uuid);
        if (r && d.result.outcome == proto::CarryResult::Done)
            take_character(s, r->name_chosen ? std::string() : s.carry.old_name, r->look_chosen ? std::vector<uint8_t>{} : s.carry.old_look,
                           "from the first online co-op");
        end_carry(s);
        records::flush(now_s_, true, "a character of the first online co-op");
        if (s.state != Slot::Connected) continue;
        d.result.name = s.name;
        d.result.flags = static_cast<uint8_t>((r && r->name_chosen ? 0 : proto::kWelcomeAskName) | (r && r->look_chosen ? 0 : proto::kWelcomeAskLook));
        send_reliable(s, proto::Kind::CarryResult, proto::encode(d.result));
    }
    for (Slot& s : slots_) {
        if (s.state != Slot::Connected || s.carry.state != Slot::Carry::Offered || now_s_ - s.since_s < kCarryAnswerSeconds) continue;
        NXLOG_W(kTag, "server: %s did not answer in %.0f s whether they have an old co-op character: they go on without it, the next join asks again",
                s.name.c_str(), kCarryAnswerSeconds);
        end_carry(s);
    }
}

}  // namespace nxrt::games::pkp::world::server
