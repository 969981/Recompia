// SPDX-License-Identifier: GPL-3.0-or-later
// World server: whether this game version may open the world (pkp_world_game_version.h).
#include "world/server/pkp_world_game_version.h"

#include <cstdint>
#include <fstream>

#include "core/pkp_layout.h"
#include "core/pkp_save_files.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::server::game_version {
namespace {

using proto::kTag;
constexpr const char* kThisGame = kGameBuild == 300 ? "3.0.0" : "2.0.1a";

// The version a save file was written with, 0 when it is none.
uint32_t version_of(const std::filesystem::path& file) {
    uint32_t head[2]{};
    std::ifstream f(file, std::ios::binary);
    if (!f.read(reinterpret_cast<char*>(head), sizeof(head)) || head[0] != layout::kSaveMagic) return 0;
    return head[1] & 0xffff;
}

}  // namespace

bool may_open(const std::filesystem::path& saves, const std::string& marked, std::string* error) {
    unsigned older = 0, same = 0, newer = 0;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(saves, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = save_files::u8(it->path().filename());
        const bool common = name.starts_with("CMNDAT");
        if (!common && !name.starts_with("STGDAT")) continue;
        const uint32_t v = version_of(it->path()), ours = common ? layout::kCommonSaveVersion : layout::kAreaSaveVersion;
        if (v) ++(v < ours ? older : v == ours ? same : newer);
    }
    NXLOG_I(kTag, "game version: this server is game %s; the world has %u files of it, %u older, %u newer; server.toml says '%s'", kThisGame, same,
            older, newer, marked.c_str());
    if (newer || (!marked.empty() && marked != kThisGame)) {
        *error = std::string("this world belongs to another game version than ") + kThisGame + ": start it with the version it was last played in";
        return false;
    }
    // Some areas stay in the old form until somebody goes there, so one file of this version is enough. 2.0.1a is the first version with
    // co-op worlds: what is older still is a solo save it brings up to date.
    if (kGameBuild > 201 && older && !same && marked.empty()) {
        *error = std::string("this world was made with an older game than ") + kThisGame + ", and the older game could never open it again. Copy the "
                 "world folder (the Co-op page does that), then write game_version = \"" + kThisGame + "\" into the copy's server.toml";
        return false;
    }
    return true;
}

}  // namespace nxrt::games::pkp::world::server::game_version
