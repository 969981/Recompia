// SPDX-License-Identifier: GPL-3.0-or-later
// World server: per-world server.toml configuration (modding-docs world-server/PLAN.md section 9).
// Lives at <world>/server.toml. Precedence: env (NXRT_*) > command line (--port, --password, --max-players) > server.toml > pkp.ini
// > defaults. When missing, a default server.toml is written so an operator has a ready file to edit.
#pragma once
#include <string>

namespace nxrt::games::pkp::world::server::server_config {

struct Values {
    std::string world_name = "My World";
    int port = 47620;
    bool experimental_four_players = false;
    int max_players = 3;
    std::string password;
    int autosave_minutes = 3;
    int backup_every = 20;
    int backups_kept = 10;
    bool pause_when_empty = false;
    std::string log_level = "info";
    std::string relay;
    std::string server_id;
    std::string import_uuid;
    std::string game_version;      // the launcher writes it into a copy made for a newer game (pkp_world_game_version.h)
    std::string v2_group;          // the launcher writes it into a world made from a co-op v2 save: the ID all copies of that save share
    std::string closed_messages;   // test runs: message types of the game to refuse (pkp_world_msg_policy.h)
};

// Reads <world>/server.toml (writing a default file when missing) and applies its values to nxrt::config for any key not already set
// by env or command line. Returns the parsed (or default) values.
Values load();

}  // namespace nxrt::games::pkp::world::server::server_config
