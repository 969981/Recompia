// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the name or look a player chose on the game's own screens (pkp_world_server.h). The player's record keeps it, so it is
// asked once per world, and its body shows it to everyone.
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/text.h"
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
    if (const std::string name = text::trim(m.name); !name.empty()) {
        NXLOG_I(kTag, "server: slot %u '%s' is '%s' from now on (chosen by the player)", slot, s.name.c_str(), name.c_str());
        s.name = records::touch(s.uuid, name).name;
        records::set_chosen(s.uuid, true, false);
        player_data::rename(slot, s.name, s.name + " " + s.uuid.substr(0, 8));
    }
    if (records::set_look(s.uuid, m.look, "chosen by the player")) {
        records::set_chosen(s.uuid, false, true);
        bodies::set_look(slot, m.look);
    }
    records::flush(now_s_, true, "a player chose its name or look");
}

}  // namespace nxrt::games::pkp::world::server
