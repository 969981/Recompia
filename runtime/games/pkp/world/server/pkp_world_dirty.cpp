// SPDX-License-Identifier: GPL-3.0-or-later
// World server: every cell the server's world changes (pkp_world_dirty.h).
#include "world/server/pkp_world_dirty.h"

#include <map>
#include <mutex>
#include <unordered_set>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_cells.h"

namespace nxrt::games::pkp::world::server::dirty {
namespace {

using proto::kTag;
namespace L = layout;

constexpr int kKinds = 6;

uint64_t g_base = 0;
std::mutex g_mu;
// shared (g_mu)
std::vector<uint32_t> g_marked;            // in first-mark order
std::unordered_set<uint32_t> g_marked_set;
uint64_t g_kind_marks[kKinds + 1] = {};    // per mark kind (the last: the cell writer's own entry)
proto::CellDelta g_out;
std::map<uint32_t, proto::CellRow> g_sent;   // cell word -> the last row sent for it (the replay)
// game thread
bool g_was_up = false;
uint64_t g_dropped = 0, g_rows = 0, g_same = 0, g_unloaded = 0, g_frames_with_rows = 0;

void mark(uint32_t word, int kind) {
    std::lock_guard<std::mutex> lk(g_mu);
    ++g_kind_marks[kind];
    if (g_marked_set.insert(word).second) g_marked.push_back(word);
}

int on_mark(::Ctx* c, uint64_t, void*) {
    const uint64_t p = c->x[1];
    const uint32_t kind = static_cast<uint32_t>(c->x[2]);
    if (!g_base || !guest::ok(p, 4) || kind >= kKinds) return 0;
    mark(guest::rd<uint32_t>(p), static_cast<int>(kind));
    return 0;
}

int on_writer(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    mark(proto::cell_word(static_cast<int>(static_cast<int32_t>(c->x[1])), static_cast<int>(static_cast<int32_t>(c->x[2])),
                          static_cast<int>(static_cast<int32_t>(c->x[3]))),
         kKinds);
    return 0;
}

std::string kinds_line() {
    std::string s;
    char t[48];
    for (int k = 0; k <= kKinds; ++k) {
        if (!g_kind_marks[k]) continue;
        std::snprintf(t, sizeof t, "%s%s %llu", s.empty() ? "" : ", ", k == kKinds ? "writer" : ("kind " + std::to_string(k)).c_str(),
                      static_cast<unsigned long long>(g_kind_marks[k]));
        s += t;
    }
    return s.empty() ? "none" : s;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    hooks.add_entry(base + L::kCellMark, &on_mark);
    hooks.add_entry(base + L::kCellWriter, &on_writer);
    NXLOG_I(kTag, "dirty: up (the cell mark 0x%llx and the cell writer 0x%llx feed the cell deltas; at most %zu rows a frame)",
            static_cast<unsigned long long>(L::kCellMark), static_cast<unsigned long long>(L::kCellWriter), kRowsPerFrame);
}

void stop() {
    std::lock_guard<std::mutex> lk(g_mu);
    NXLOG_I(kTag, "dirty: stop: %llu rows sent over %llu frames, %llu marked cells unchanged, %llu not loaded, %llu marks before a stage; marks "
                  "by kind: %s; replay %zu cells",
            static_cast<unsigned long long>(g_rows), static_cast<unsigned long long>(g_frames_with_rows), static_cast<unsigned long long>(g_same),
            static_cast<unsigned long long>(g_unloaded), static_cast<unsigned long long>(g_dropped), kinds_line().c_str(), g_sent.size());
    g_marked.clear();
    g_marked_set.clear();
    g_out = {};
    g_sent.clear();
    g_base = 0;
}

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base) return;
    std::vector<uint32_t> work;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!stage_up) {
            g_dropped += g_marked.size();
            g_marked.clear();
            g_marked_set.clear();
            if (g_was_up && (!g_sent.empty() || !g_out.rows.empty()))   // P7: an area move; the old area's cells are in its STGDAT now
                NXLOG_I(kTag, "dirty: the stage went down: the replay of %zu cells and %zu unsent rows of the old area dropped", g_sent.size(),
                        g_out.rows.size());
            g_sent.clear();
            g_out.rows.clear();
            g_was_up = false;
            return;
        }
        const size_t n = g_marked.size() < kRowsPerFrame ? g_marked.size() : kRowsPerFrame;
        work.assign(g_marked.begin(), g_marked.begin() + static_cast<std::ptrdiff_t>(n));
        g_marked.erase(g_marked.begin(), g_marked.begin() + static_cast<std::ptrdiff_t>(n));
        for (uint32_t w : work) g_marked_set.erase(w);
    }
    if (!g_was_up) {
        g_was_up = true;
        NXLOG_I(kTag, "dirty: a stage is up: %llu marks before it dropped (the stage's own load); marks by kind so far: %s",
                static_cast<unsigned long long>(g_dropped), kinds_line().c_str());
    }
    if (work.empty()) return;
    std::vector<proto::CellRow> rows;
    for (uint32_t w : work) {
        proto::CellRow r;
        r.word = w;
        r.flags = cells::kFlagRecord;
        if (!cells::serialize(c, g_base, w, r.flags, &r.bytes)) {
            ++g_unloaded;
            NXLOG_I(kTag, "dirty: cell (%d,%d,%d) marked but not loaded on the server: not sent", r.x(), r.y(), r.z());
            continue;
        }
        {
            std::lock_guard<std::mutex> lk(g_mu);
            auto it = g_sent.find(w);
            if (it != g_sent.end() && it->second.bytes == r.bytes) {
                ++g_same;
                continue;
            }
            g_sent[w] = r;
        }
        uint16_t cell = 0;
        uint8_t b2 = 0;
        cells::read(cells::world(g_base), r.x(), r.y(), r.z(), &cell, &b2);
        const uint16_t part = r.bytes.size() >= 0xc ? static_cast<uint16_t>(r.bytes[0xa] | (r.bytes[0xb] << 8)) : 0;
        if (rows.size() < 64)
            NXLOG_I(kTag, "dirty: cell (%d,%d,%d) now 0x%04x b2 %02x (block 0x%x, anchored part 0x%x): %zu bytes to every client", r.x(), r.y(),
                    r.z(), cell, b2, cell & 0x7ff, part, r.bytes.size());
        rows.push_back(std::move(r));
    }
    if (rows.empty()) return;
    g_rows += rows.size();
    ++g_frames_with_rows;
    if (rows.size() >= 64) NXLOG_I(kTag, "dirty: %zu changed cells this frame (the first 64 logged)", rows.size());
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.rows.insert(g_out.rows.end(), std::make_move_iterator(rows.begin()), std::make_move_iterator(rows.end()));
}

bool take(proto::CellDelta* out) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_out.rows.empty()) return false;
    *out = std::move(g_out);
    g_out = {};
    return true;
}

proto::CellDelta replay() {
    std::lock_guard<std::mutex> lk(g_mu);
    proto::CellDelta d;
    for (const auto& [w, r] : g_sent) d.rows.push_back(r);
    return d;
}

}  // namespace nxrt::games::pkp::world::server::dirty
