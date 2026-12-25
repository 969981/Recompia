// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the players' own records (pkp_world_records.h).
// File: line 1 "recompia-world-players 4"; then per player, tab-separated: uuid, has_pos (0/1), x, y, z, heading, look (two hex
// digits a byte, so its length says which game version wrote it, or "-"), seen (unix s), money (or "-": no bag yet), bag (130 slots of
// u32 item word LE + u8 count as hex, or "-"), chosen (1 name + 2 look), carried (Record::carried or "-"), name (the rest of the line;
// tabs and line breaks in it become spaces). Older files are read too: 1 has no money, bag and
// chosen fields, 2 has no chosen field, 3 has no carried field. A named player of an older file counts as having chosen both, so nobody is asked again.
#include "world/server/pkp_world_records.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>

#include "core/pkp_layout.h"
#include "core/pkp_save_files.h"
#include "nxrt/file_write.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::records {
namespace {

using proto::kTag;
constexpr const char* kHead = "recompia-world-players 4";
constexpr const char* kHeadV3 = "recompia-world-players 3";
constexpr const char* kHeadV2 = "recompia-world-players 2";
constexpr const char* kHeadV1 = "recompia-world-players 1";
constexpr size_t kBagHexBytes = proto::kBagSlots * 5;

std::vector<uint8_t> bag_bytes(const bag::Contents& b) {
    std::vector<uint8_t> v;
    for (const proto::BagSlot& s : b.slots)
        for (int k = 0; k < 5; ++k) v.push_back(k < 4 ? static_cast<uint8_t>(s.item >> (8 * k)) : s.count);
    return v;
}

bool bag_from(const std::vector<uint8_t>& v, bag::Contents* b) {
    if (v.size() != kBagHexBytes) return false;
    b->slots.assign(proto::kBagSlots, proto::BagSlot{});
    for (size_t i = 0; i < proto::kBagSlots; ++i) {
        const uint8_t* p = v.data() + i * 5;
        b->slots[i].item = p[0] | (uint32_t{p[1]} << 8) | (uint32_t{p[2]} << 16) | (uint32_t{p[3]} << 24);
        b->slots[i].count = p[4];
    }
    return true;
}

std::map<std::string, Record> g_recs;
std::mutex g_names_mu;
std::map<std::string, std::string> g_names;   // g_names_mu; the names in g_recs, for other threads
std::vector<std::string> g_kept_lines;
bool g_dirty = false;
bool g_file_held = false;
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
    if (s == "-" || s.empty() || s.size() % 2) return b;
    b.reserve(s.size() / 2);
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    for (size_t i = 0; i < s.size(); i += 2) {
        const int hi = nib(s[i]), lo = nib(s[i + 1]);
        if (hi < 0 || lo < 0) return {};
        b.push_back(static_cast<uint8_t>((hi << 4) | lo));
    }
    return b;
}

std::string clean(std::string s) {
    for (char& c : s)
        if (c == '\t' || c == '\n' || c == '\r') c = ' ';
    return s;
}

void keep_name(const Record& r) {
    std::lock_guard<std::mutex> lk(g_names_mu);
    g_names[r.uuid] = r.name;
}

}  // namespace

std::string path() { return save_files::u8(save_files::save_dir() / "world-server" / "players.txt"); }

void load() {
    g_recs.clear();
    {
        std::lock_guard<std::mutex> lk(g_names_mu);
        g_names.clear();
    }
    g_kept_lines.clear();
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
    const bool v1 = line == kHeadV1, v2 = line == kHeadV2, v3 = line == kHeadV3;
    if (line != kHead && !v1 && !v2 && !v3) {
        NXLOG_W(kTag, "records: %s starts with '%s', not '%s': not read (it is kept until the next write replaces it)", p.c_str(), line.c_str(), kHead);
        return;
    }
    const size_t fields = v1 ? 9 : v2 ? 11 : v3 ? 12 : 13;
    size_t bad = 0, with_pos = 0, with_bag = 0, converted = 0, unread = 0;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        std::vector<std::string> v;
        size_t a = 0;
        for (size_t i = 0; i + 1 < fields; ++i) {
            const size_t b = line.find('\t', a);
            if (b == std::string::npos) break;
            v.push_back(line.substr(a, b - a));
            a = b + 1;
        }
        v.push_back(line.substr(a));
        Record r;
        if (v.size() != fields || !proto::valid_uuid(v[0])) {
            if (++bad <= 5) NXLOG_W(kTag, "records: a line of %s does not parse (%zu fields), kept as it is: '%s'", p.c_str(), v.size(), line.c_str());
            g_kept_lines.push_back(line);
            continue;
        }
        r.uuid = v[0];
        r.has_pos = v[1] == "1";
        r.pos[0] = std::strtof(v[2].c_str(), nullptr);
        r.pos[1] = std::strtof(v[3].c_str(), nullptr);
        r.pos[2] = std::strtof(v[4].c_str(), nullptr);
        r.heading = std::strtof(v[5].c_str(), nullptr);
        r.look = unhex(v[6]);
        if (v[6] != "-" && r.look.size() != layout::kLookBytes) {
            std::vector<uint8_t> now = players::look_from_201(r.look);
            if (now.empty()) {
                ++unread;
                r.look_kept = v[6];
                NXLOG_W(kTag, "records: the look of %s has %zu hex digits, this game version's has %zu: not used, and kept in the file as it is: %s",
                        r.uuid.c_str(), v[6].size(), 2 * layout::kLookBytes, v[6].c_str());
            } else {
                ++converted;
                g_dirty = true;
                NXLOG_I(kTag, "records: the look of %s is from game 2.0.1a: %s -> %s", r.uuid.c_str(), v[6].c_str(), hex(now).c_str());
            }
            r.look = std::move(now);
        }
        r.seen = std::strtoll(v[7].c_str(), nullptr, 10);
        r.name = v[fields - 1];
        const int chosen = v1 || v2 ? (r.name.empty() || r.name == proto::kPlaceholderName ? 0 : 3) : std::atoi(v[10].c_str());
        r.name_chosen = chosen & 1;
        r.look_chosen = chosen & 2;
        if (fields == 13 && v[11] != "-") r.carried = v[11];
        if (!r.look.empty() && !players::dressed(r.look)) {
            NXLOG_W(kTag, "records: %s '%s' was saved without hair and clothes: its game asks for the look again", r.uuid.c_str(), r.name.c_str());
            r.look.clear();
            r.look_chosen = false;
        }
        if (!v1 && (v[8] != "-" || v[9] != "-")) {
            char* end = nullptr;
            const unsigned long long money = v[8].empty() || v[8][0] == '-' ? 0 : std::strtoull(v[8].c_str(), &end, 10);
            const bool money_ok = !v[8].empty() && v[8][0] != '-' && end && *end == '\0' && money <= UINT32_MAX;
            r.bag.money = money_ok ? static_cast<uint32_t>(money) : 0;
            r.has_bag = money_ok && bag_from(unhex(v[9]), &r.bag);
            if (r.has_bag) r.saved_bag = {r.bag, r.carried};
            else {
                r.money_kept = v[8];
                r.bag_kept = v[9];
                NXLOG_W(kTag, "records: the bag of %s does not parse (%zu hex digits): kept in the file as it is", r.uuid.c_str(), v[9].size());
            }
        }
        with_pos += r.has_pos;
        with_bag += r.has_bag;
        NXLOG_I(kTag, "records: %s '%s': bag %s", r.uuid.c_str(), r.name.c_str(),
                r.has_bag ? (std::to_string(bag::used(r.bag.slots)) + " stacks, money " + std::to_string(r.bag.money)).c_str() : "none yet");
        NXLOG_I(kTag, "records: %s '%s': %s, look %s, last change %lld", r.uuid.c_str(), r.name.c_str(),
                r.has_pos ? ("at " + std::to_string(r.pos[0]) + " " + std::to_string(r.pos[1]) + " " + std::to_string(r.pos[2]) +
                             " heading " + std::to_string(r.heading)).c_str()
                          : "no position",
                hex(r.look).c_str(), static_cast<long long>(r.seen));
        keep_name(r);
        g_recs[r.uuid] = std::move(r);
    }
    NXLOG_I(kTag, "records: %zu player records read from %s (format %d; %zu with a position, %zu with a bag, %zu bad lines kept, %zu looks converted, "
            "%zu looks not readable)", g_recs.size(), p.c_str(), v1 ? 1 : v2 ? 2 : v3 ? 3 : 4, with_pos, with_bag, bad, converted, unread);
}

const Record* find(const std::string& uuid) {
    auto it = g_recs.find(uuid);
    return it == g_recs.end() ? nullptr : &it->second;
}

std::vector<const Record*> all() {
    std::vector<const Record*> v;
    for (const auto& [uuid, r] : g_recs) v.push_back(&r);
    return v;
}

std::string name_of(const std::string& uuid) {
    std::lock_guard<std::mutex> lk(g_names_mu);
    const auto it = g_names.find(uuid);
    return it == g_names.end() ? std::string() : it->second;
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
        keep_name(r);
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

size_t clear_positions(const char* why) {
    size_t n = 0;
    for (auto& [uuid, r] : g_recs) {
        if (!r.has_pos) continue;
        r.has_pos = false;
        ++n;
    }
    if (n) g_dirty = true;
    NXLOG_I(kTag, "records: %zu players' positions cleared (%s): they belong to the area the world left", n, why);
    return n;
}

bool set_look(const std::string& uuid, const std::vector<uint8_t>& look, const char* source) {
    auto it = g_recs.find(uuid);
    if (it == g_recs.end() || look.size() != layout::kLookBytes) return false;
    if (!players::dressed(look)) {
        NXLOG_W(kTag, "records: look %s of %s '%s' not kept (%s): it has no hair and no clothes", hex(look).c_str(), uuid.c_str(),
                it->second.name.c_str(), source);
        return false;
    }
    if (it->second.look == look) return true;
    NXLOG_I(kTag, "records: look of %s '%s' %s -> %s (%s)", uuid.c_str(), it->second.name.c_str(), hex(it->second.look).c_str(), hex(look).c_str(),
            source);
    it->second.look = look;
    it->second.look_kept.clear();
    g_dirty = true;
    return true;
}

void set_chosen(const std::string& uuid, bool name, bool look) {
    auto it = g_recs.find(uuid);
    if (it == g_recs.end()) return;
    Record& r = it->second;
    if ((!name || r.name_chosen) && (!look || r.look_chosen)) return;
    r.name_chosen |= name;
    r.look_chosen |= look;
    g_dirty = true;
    NXLOG_I(kTag, "records: %s '%s' has chosen: name %d, look %d", uuid.c_str(), r.name.c_str(), r.name_chosen, r.look_chosen);
}

void set_bag(const std::string& uuid, const bag::Contents& b, const std::string& why) {
    auto it = g_recs.find(uuid);
    if (it == g_recs.end() || b.slots.size() != proto::kBagSlots) return;
    Record& r = it->second;
    if (!r.bag_kept.empty()) {
        NXLOG_W(kTag, "records: bag of %s '%s' not replaced (%s): its unreadable bag is kept in the file", uuid.c_str(), r.name.c_str(), why.c_str());
        return;
    }
    NXLOG_I(kTag, "records: bag of %s '%s' %s -> %d stacks, money %u (%s)", uuid.c_str(), r.name.c_str(),
            r.has_bag ? (std::to_string(bag::used(r.bag.slots)) + " stacks, money " + std::to_string(r.bag.money)).c_str() : "none", bag::used(b.slots),
            b.money, why.c_str());
    r.has_bag = true;
    r.bag = b;
    r.seen = unix_now();
    g_dirty = true;
}

void set_carried(const std::string& uuid, const std::string& carried) {
    auto it = g_recs.find(uuid);
    if (it == g_recs.end()) return;
    it->second.carried = carried;
    NXLOG_I(kTag, "records: %s '%s' has their bag of the first online co-op", uuid.c_str(), it->second.name.c_str());
    g_dirty = true;
}

void hold_bags() {
    for (auto& [uuid, r] : g_recs)
        if (r.has_bag) r.held_bag = {r.bag, r.carried};
}

void keep_bags(uint32_t save) {
    size_t kept = 0;
    for (auto& [uuid, r] : g_recs) {
        if (!r.held_bag) continue;
        r.saved_bag = std::move(r.held_bag);
        r.held_bag.reset();
        ++kept;
    }
    if (kept) g_dirty = true;
    NXLOG_I(kTag, "records: world save %u is on disk: %zu players' bags of that moment go with it", save, kept);
}

bool has_unsaved_bags() {
    for (const auto& [u, r] : g_recs) {
        if (!r.has_bag) continue;
        if (!r.saved_bag || r.saved_bag->bag.money != r.bag.money ||
            r.saved_bag->bag.slots.size() != r.bag.slots.size() ||
            r.saved_bag->carried != r.carried) return true;
        for (size_t i = 0; i < r.bag.slots.size(); ++i)
            if (r.saved_bag->bag.slots[i].item != r.bag.slots[i].item ||
                r.saved_bag->bag.slots[i].count != r.bag.slots[i].count) return true;
    }
    return false;
}

void hold_file(bool held) {
    if (g_file_held != held) NXLOG_I(kTag, "records: the file %s", held ? "is not written before the world's import" : "may be written again");
    g_file_held = held;
}

bool file_held() { return g_file_held; }

void flush(double now_s, bool force, const char* why) {
    if (g_file_held) {
        if (g_dirty && force) NXLOG_I(kTag, "records: %zu player records not written yet (%s): the world's import comes first", g_recs.size(), why);
        return;
    }
    if (!g_dirty || (!force && now_s - g_flushed_s < kFlushSeconds)) return;
    std::ostringstream o;
    o << kHead << '\n';
    char num[160];
    for (const auto& [u, r] : g_recs) {
        std::snprintf(num, sizeof num, "%d\t%.3f\t%.3f\t%.3f\t%.4f", r.has_pos ? 1 : 0, r.pos[0], r.pos[1], r.pos[2], r.heading);
        o << r.uuid << '\t' << num << '\t' << (r.look.empty() && !r.look_kept.empty() ? r.look_kept : hex(r.look)) << '\t' << r.seen << '\t';
        if (r.saved_bag) o << r.saved_bag->bag.money << '\t' << hex(bag_bytes(r.saved_bag->bag)) << '\t';
        else if (!r.bag_kept.empty()) o << r.money_kept << '\t' << r.bag_kept << '\t';
        else o << "-\t-\t";
        o << (r.name_chosen ? 1 : 0) + (r.look_chosen ? 2 : 0) << '\t' << (r.saved_bag && !r.saved_bag->carried.empty() ? r.saved_bag->carried : "-") << '\t' << r.name << '\n';
    }
    for (const std::string& l : g_kept_lines) o << l << '\n';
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
