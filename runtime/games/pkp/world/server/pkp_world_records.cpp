// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the players' own records (pkp_world_records.h).
// File: line 1 "recompia-world-players 1"; then per player, tab-separated: uuid, has_pos (0/1), x, y, z, heading, look (24 hex digits
// or "-"), seen (unix s), name (the rest of the line; tabs and line breaks in it become spaces).
#include "world/server/pkp_world_records.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

#include "core/pkp_layout.h"
#include "core/pkp_save_files.h"
#include "nxrt/file_write.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::server::records {
namespace {

using proto::kTag;
constexpr const char* kHead = "recompia-world-players 1";

std::map<std::string, Record> g_recs;
bool g_dirty = false;
double g_flushed_s = 0;
uint64_t g_writes = 0;

int64_t unix_now() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string hex(const std::vector<uint8_t>& b) {
    if (b.empty()) return "-";
    std::string s;
    char t[3];
    for (uint8_t v : b) {
        std::snprintf(t, sizeof t, "%02x", v);
        s += t;
    }
    return s;
}

std::vector<uint8_t> unhex(const std::string& s) {
    std::vector<uint8_t> b;
    if (s == "-" || s.size() % 2) return b;
    for (size_t i = 0; i < s.size(); i += 2) b.push_back(static_cast<uint8_t>(std::strtoul(s.substr(i, 2).c_str(), nullptr, 16)));
    return b;
}

std::string clean(std::string s) {
    for (char& c : s)
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    return s;
}

}  // namespace

std::string path() { return save_files::u8(save_files::save_dir() / "world-server" / "players.txt"); }

void load() {
    g_recs.clear();
    g_dirty = false;
    const std::string p = path();
    std::ifstream f(save_files::from_u8(p));
    if (!f) {
        NXLOG_I(kTag, "records: no player records at %s yet (a new world folder): every player starts where the world puts them", p.c_str());
        return;
    }
    std::string line;
    std::getline(f, line);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line != kHead) {
        NXLOG_W(kTag, "records: %s starts with '%s', not '%s': not read (it is kept until the next write replaces it)", p.c_str(), line.c_str(), kHead);
        return;
    }
    size_t bad = 0, with_pos = 0;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        std::vector<std::string> v;
        size_t a = 0;
        for (int i = 0; i < 8; ++i) {
            const size_t b = line.find('\t', a);
            if (b == std::string::npos) break;
            v.push_back(line.substr(a, b - a));
            a = b + 1;
        }
        v.push_back(line.substr(a));
        Record r;
        if (v.size() != 9 || !proto::valid_uuid(v[0])) {
            if (++bad <= 5) NXLOG_W(kTag, "records: a line of %s does not parse (%zu fields): '%s'", p.c_str(), v.size(), line.c_str());
            continue;
        }
        r.uuid = v[0];
        r.has_pos = v[1] == "1";
        r.pos[0] = std::strtof(v[2].c_str(), nullptr);
        r.pos[1] = std::strtof(v[3].c_str(), nullptr);
        r.pos[2] = std::strtof(v[4].c_str(), nullptr);
        r.heading = std::strtof(v[5].c_str(), nullptr);
        r.look = unhex(v[6]);
        if (r.look.size() != layout::kLookBytes) r.look.clear();
        r.seen = std::strtoll(v[7].c_str(), nullptr, 10);
        r.name = v[8];
        with_pos += r.has_pos;
        NXLOG_I(kTag, "records: %s '%s': %s, look %s, last change %lld", r.uuid.c_str(), r.name.c_str(),
                r.has_pos ? ("at " + std::to_string(r.pos[0]) + " " + std::to_string(r.pos[1]) + " " + std::to_string(r.pos[2]) +
                             " heading " + std::to_string(r.heading)).c_str()
                          : "no position",
                hex(r.look).c_str(), static_cast<long long>(r.seen));
        g_recs[r.uuid] = std::move(r);
    }
    NXLOG_I(kTag, "records: %zu player records read from %s (%zu with a position, %zu bad lines skipped)", g_recs.size(), p.c_str(), with_pos, bad);
}

const Record* find(const std::string& uuid) {
    auto it = g_recs.find(uuid);
    return it == g_recs.end() ? nullptr : &it->second;
}

Record& touch(const std::string& uuid, const std::string& name) {
    auto [it, fresh] = g_recs.try_emplace(uuid);
    Record& r = it->second;
    if (fresh) {
        r.uuid = uuid;
        r.seen = unix_now();
        g_dirty = true;
        NXLOG_I(kTag, "records: new player record for %s '%s'", uuid.c_str(), name.c_str());
    }
    if (r.name != clean(name)) {
        r.name = clean(name);
        g_dirty = true;
    }
    return r;
}

void set_position(const std::string& uuid, const float pos[3], float heading) {
    auto it = g_recs.find(uuid);
    if (it == g_recs.end()) return;
    Record& r = it->second;
    r.has_pos = true;
    r.pos[0] = pos[0];
    r.pos[1] = pos[1];
    r.pos[2] = pos[2];
    r.heading = heading;
    r.seen = unix_now();
    g_dirty = true;
}

void set_look(const std::string& uuid, const std::vector<uint8_t>& look, const char* source) {
    auto it = g_recs.find(uuid);
    if (it == g_recs.end() || look.size() != layout::kLookBytes || it->second.look == look) return;
    NXLOG_I(kTag, "records: look of %s '%s' %s -> %s (%s)", uuid.c_str(), it->second.name.c_str(), hex(it->second.look).c_str(), hex(look).c_str(),
            source);
    it->second.look = look;
    g_dirty = true;
}

void flush(double now_s, bool force, const char* why) {
    if (!g_dirty || (!force && now_s - g_flushed_s < kFlushSeconds)) return;
    std::ostringstream o;
    o << kHead << '\n';
    char num[160];
    for (const auto& [u, r] : g_recs) {
        std::snprintf(num, sizeof num, "%d\t%.3f\t%.3f\t%.3f\t%.4f", r.has_pos ? 1 : 0, r.pos[0], r.pos[1], r.pos[2], r.heading);
        o << r.uuid << '\t' << num << '\t' << hex(r.look) << '\t' << r.seen << '\t' << r.name << '\n';
    }
    std::string err;
    const std::string p = path();
    g_flushed_s = now_s;
    if (!write_file_atomic(p, o.str(), &err)) {
        NXLOG_W(kTag, "records: could not write %s (%s): %s; tried again in %.0f s", p.c_str(), why, err.c_str(), kFlushSeconds);
        return;
    }
    g_dirty = false;
    ++g_writes;
    if (force || g_writes <= 3 || g_writes % 60 == 0)
        NXLOG_I(kTag, "records: %zu player records written to %s (%s; write %llu)", g_recs.size(), p.c_str(), why, static_cast<unsigned long long>(g_writes));
}

}  // namespace nxrt::games::pkp::world::server::records
