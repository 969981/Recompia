// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: the player's own small file on this PC (pkp_terminal_own_file.h).
#include "world/terminal/pkp_terminal_own_file.h"

#include <algorithm>
#include <fstream>
#include <mutex>
#include <vector>

#include "core/pkp_save_files.h"
#include "nxrt/file_write.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::terminal::own_file {
namespace {

std::mutex g_mu;

std::vector<std::string> read_lines() {
    std::vector<std::string> lines;
    std::ifstream in(save_files::save_dir() / kName);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) lines.push_back(line);
    }
    return lines;
}

}  // namespace

std::optional<std::string> get(const std::string& key) {
    std::lock_guard<std::mutex> lk(g_mu);
    std::optional<std::string> value;
    for (const std::string& line : read_lines())
        if (line.rfind(key + "=", 0) == 0) value = line.substr(key.size() + 1);
    return value;
}

bool set(std::initializer_list<std::pair<std::string, std::string>> changes) {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<std::string> lines = read_lines();
    for (const auto& [key, value] : changes) {
        const std::string start = key + "=";
        const auto same = [&](const std::string& line) { return line.rfind(start, 0) == 0; };
        const auto at = std::find_if(lines.begin(), lines.end(), same);
        if (at == lines.end())
            lines.push_back(start + value);
        else
            *at = start + value;
    }
    std::string body, err;
    for (const std::string& line : lines) body += line + "\n";
    const std::string path = save_files::u8(save_files::save_dir() / kName);
    if (nxrt::write_file_atomic(path, body, &err)) return true;
    NXLOG_W(proto::kTag, "terminal: could not persist %s (%s)", path.c_str(), err.c_str());
    return false;
}

}  // namespace nxrt::games::pkp::world::terminal::own_file
