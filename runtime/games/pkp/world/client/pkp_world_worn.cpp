// SPDX-License-Identifier: GPL-3.0-or-later
// Client: when a creature is drawn with what it wears (pkp_world_worn.h).
#include "world/client/pkp_world_worn.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::client::worn {
namespace {

namespace L = layout;
using proto::kTag;

constexpr double kWaitSeconds = 10.0;    // the server's word did not come: the creature is drawn all the same
constexpr double kEarlySeconds = 2.0;    // its word can overtake the record, which the server sends every half second

uint64_t g_base = 0;
std::vector<uint8_t> g_rows;             // the records as last written
std::map<uint32_t, double> g_waiting;    // chara -> since when its record is new and not drawn
std::map<uint32_t, double> g_word;       // chara -> when the server's word came without a new record here

std::string hex(const uint8_t* p) {
    std::string s;
    char b[4];
    for (uint32_t i = 0; i < L::kWornSize; ++i) {
        std::snprintf(b, sizeof b, "%02x", p[i]);
        s += b;
    }
    return s;
}

double now_s() { return static_cast<double>(qpc::now_ns()) * 1e-9; }

void draw(uint32_t chara, double waited, const char* why) {
    const size_t marked = residents::redraw_worn(g_base, chara, chara + 1);
    NXLOG_I(kTag, "worn: what creature %u wears is new: %zu standing here drawn again after %.2f s, %s", chara, marked, waited, why);
}

const uint8_t* records() {
    const uint64_t root = g_base && L::kWornSize != 0 ? guest::deref(g_base + L::kSaveRoot) : 0;
    return root && guest::ok(root + L::kWorn, uint64_t{L::kCharaCount} * L::kWornSize) ? reinterpret_cast<const uint8_t*>(root + L::kWorn) : nullptr;
}

}  // namespace

void start(uint64_t base) {
    stop();
    g_base = base;
}

void stop() {
    g_base = 0;
    g_rows.clear();
    g_waiting.clear();
    g_word.clear();
}

void world_up() {
    const uint8_t* rows = records();
    if (!rows) return;
    g_waiting.clear();
    g_word.clear();
    g_rows.assign(rows, rows + size_t{L::kCharaCount} * L::kWornSize);
    const size_t marked = residents::redraw_worn(g_base, 0, L::kCharaCount);
    NXLOG_I(kTag, "worn: the world is up: %zu creatures standing here are drawn from their records", marked);
}

void written(uint32_t at, size_t n, bool at_once) {
    if constexpr (L::kWornSize != 0) {
        const uint32_t from = std::max(at, L::kWorn), to = std::min(at + static_cast<uint32_t>(n), L::kWorn + L::kCharaCount * L::kWornSize);
        const uint8_t* rows = from < to ? records() : nullptr;
        if (!rows || g_rows.empty()) return;
        const double now = now_s();
        for (uint32_t i = (from - L::kWorn) / L::kWornSize; i < (to - L::kWorn + L::kWornSize - 1) / L::kWornSize; ++i) {
            uint8_t* was = g_rows.data() + size_t{i} * L::kWornSize;
            const uint8_t* is = rows + size_t{i} * L::kWornSize;
            if (std::memcmp(was, is, L::kWornSize) == 0) continue;
            NXLOG_I(kTag, "worn: creature %u's record from the server: %s -> %s", i, hex(was).c_str(), hex(is).c_str());   // which thing (#1645)
            std::memcpy(was, is, L::kWornSize);
            const auto word = g_word.find(i);
            const bool told = word != g_word.end() && now - word->second < kEarlySeconds;
            if (word != g_word.end()) g_word.erase(word);
            if (at_once || told) {
                g_waiting.erase(i);
                draw(i, 0, at_once ? "a catch-up" : "the server's creature has it on already");
            } else {
                g_waiting.try_emplace(i, now);
            }
        }
    }
}

void on_server(uint32_t chara) {
    const double now = now_s();
    const auto it = g_waiting.find(chara);
    if (it == g_waiting.end()) {
        g_word[chara] = now;
        return;
    }
    draw(chara, now - it->second, "as the server's creature");
    g_waiting.erase(it);
}

void game_frame() {
    if (g_waiting.empty()) return;
    const double now = now_s();
    std::erase_if(g_waiting, [&](const auto& w) {
        if (now - w.second < kWaitSeconds) return false;
        draw(w.first, now - w.second, "the server's creature was not seen putting it on");
        return true;
    });
}

}  // namespace nxrt::games::pkp::world::client::worn
