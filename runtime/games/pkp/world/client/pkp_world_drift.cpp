// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the client's own writes into the world's shared state, found and put back (pkp_world_drift.h).
#include "world/client/pkp_world_drift.h"

#include <bit>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/client/pkp_world_craft.h"
#include "world/client/pkp_world_photo.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_domains.h"

namespace nxrt::games::pkp::world::client::drift {
namespace {

using proto::kTag;
namespace L = layout;
constexpr uint32_t kBlock = 64;
constexpr uint64_t kLogFirst = 100, kLogEvery = 100;

struct Block {
    uint32_t flat, at;
    uint16_t size;
    uint8_t region;
    uint8_t stable = 0;
    uint16_t own = 0;    // per scan: this client changed it (bit 0 the last)
    uint8_t reverts = 0;
    bool hot = false;
    bool contested = false;   // the client's game writes it back after every revert: left alone, logged once
};
constexpr uint8_t kContestReverts = 3;

uint64_t g_base = 0;
std::vector<Block> g_blocks;
std::vector<uint32_t> g_region_flat;   // per region: its first byte in the flat copies
std::vector<uint8_t> g_server, g_last, g_live;   // the server's copy as this client should hold it; the live regions at the last scan; now
size_t g_flat = 0;
bool g_ready = false, g_up = false;
uint64_t g_frames = 0, g_scans = 0, g_reverts = 0, g_bytes = 0, g_hot = 0, g_noted = 0, g_contested = 0, g_waited = 0;
std::map<std::string, uint64_t> g_by_domain;
domains::Ticker g_ticker("client");

uint64_t root() {
    const uint64_t r = guest::deref(g_base + L::kSaveRoot);
    const L::SharedRegion& last = L::kSharedRegions[std::size(L::kSharedRegions) - 1];
    return r && guest::ok(r + last.to - 1, 1) ? r : 0;
}

void read_live(uint64_t r, std::vector<uint8_t>* out) {
    out->resize(g_flat);
    for (size_t i = 0; i < std::size(L::kSharedRegions); ++i) {
        const L::SharedRegion& g = L::kSharedRegions[i];
        std::memcpy(out->data() + g_region_flat[i], reinterpret_cast<const void*>(r + g.from), g.to - g.from);
    }
}

// Flat offset of save root + at, or -1 outside the regions.
long long flat_of(uint32_t at) {
    for (size_t i = 0; i < std::size(L::kSharedRegions); ++i)
        if (at >= L::kSharedRegions[i].from && at < L::kSharedRegions[i].to) return g_region_flat[i] + (at - L::kSharedRegions[i].from);
    return -1;
}

// The player's own bytes follow the live game in the server's copy.
void follow_own() {
    const long long f = flat_of(L::kClientOwnFrom);
    if (f >= 0) std::memcpy(g_server.data() + f, g_live.data() + f, L::kClientOwnTo - L::kClientOwnFrom);
}

std::string hex(const uint8_t* p, size_t n) {
    std::string s;
    char t[4];
    for (size_t i = 0; i < n && i < 8; ++i) {
        std::snprintf(t, sizeof t, "%02x", p[i]);
        s += t;
    }
    return s;
}

void revert(uint64_t r, Block& b) {
    size_t first = 0, last = b.size;
    while (first < b.size && g_live[b.flat + first] == g_server[b.flat + first]) ++first;
    while (last > first && g_live[b.flat + last - 1] == g_server[b.flat + last - 1]) --last;
    const uint32_t at = b.at + static_cast<uint32_t>(first);
    const size_t n = last - first;
    const char* dom = domains::name_at(at);
    const std::string where = dom ? dom : L::kSharedRegions[b.region].name;
    if (b.reverts >= kContestReverts) {
        // A revert that comes straight back is a per-frame writer on this client (a derived state the client recomputes from
        // its own view): fighting it only churns. The server's copy still wins on the next FieldDelta for these bytes.
        b.contested = true;
        ++g_contested;
        NXLOG_I(kTag, "drift: save root + 0x%x (%zu bytes, %s) came back after %u reverts (now %s, the server's %s): this client's game "
                      "rewrites it, left alone from now on (contested block %llu)",
                at, n, where.c_str(), b.reverts, hex(&g_live[b.flat + first], n).c_str(), hex(&g_server[b.flat + first], n).c_str(),
                static_cast<unsigned long long>(g_contested));
        return;
    }
    ++b.reverts;
    ++g_reverts;
    g_bytes += n;
    const uint64_t k = ++g_by_domain[where];
    if (g_reverts <= kLogFirst || g_reverts % kLogEvery == 0 || k == 1)
        NXLOG_I(kTag, "drift: this client's own write at save root + 0x%x (%zu bytes, %s) differs from the server's copy for %d scans: put back "
                      "(was %s, the server's %s; revert %llu)",
                at, n, where.c_str(), kStableScans, hex(&g_live[b.flat + first], n).c_str(), hex(&g_server[b.flat + first], n).c_str(),
                static_cast<unsigned long long>(g_reverts));
    std::memcpy(reinterpret_cast<void*>(r + b.at), g_server.data() + b.flat, b.size);
    std::memcpy(g_live.data() + b.flat, g_server.data() + b.flat, b.size);
}

void scan(uint64_t r) {
    read_live(r, &g_live);
    follow_own();
    ++g_scans;
    for (Block& b : g_blocks) {
        const bool differs = std::memcmp(g_live.data() + b.flat, g_server.data() + b.flat, b.size) != 0;
        const bool changed = std::memcmp(g_live.data() + b.flat, g_last.data() + b.flat, b.size) != 0;
        b.own = static_cast<uint16_t>((b.own << 1) | (changed ? 1 : 0));
        if (b.hot || b.contested) continue;
        if (changed && std::popcount(b.own) >= kHotScans) {
            b.hot = true;
            ++g_hot;
            const char* dom = domains::name_at(b.at);
            NXLOG_I(kTag, "drift: the block at save root + 0x%x (%u bytes, %s) changed on this client in %d of the last 16 scans: a counter its "
                          "game ticks, left alone from now on",
                    b.at, b.size, dom ? dom : L::kSharedRegions[b.region].name, kHotScans);
            continue;
        }
        if (!differs) {
            b.stable = 0;
            continue;
        }
        b.stable = changed ? 1 : static_cast<uint8_t>(b.stable + 1);
        if (b.stable >= kStableScans) {
            // A craft or photo this client just sent (H14 / H15) writes these bytes on the server too: its FieldDelta settles them
            // (each in-flight tag has a deadline), so they are left alone until then instead of being put back and written again.
            uint32_t seq = 0;
            if (craft::in_flight(b.at, &seq) || photo::in_flight(b.at, &seq)) {
                if (++g_waited <= kLogFirst || g_waited % kLogEvery == 0)
                    NXLOG_I(kTag, "drift: save root + 0x%x (%u bytes) differs while intent seq %u is in flight: left for its FieldDelta "
                                  "(wait %llu)", b.at, b.size, seq, static_cast<unsigned long long>(g_waited));
                continue;
            }
            revert(r, b);
            b.stable = 0;
        }
    }
    g_last = g_live;
}

void log_totals(const char* when) {
    std::string per;
    for (const auto& [d, n] : g_by_domain) per += (per.empty() ? "" : ", ") + d + " " + std::to_string(n);
    NXLOG_I(kTag, "drift (%s): %llu scans, %llu own writes put back (%llu bytes; %s), %llu hot and %llu contested blocks left alone, %llu server "
                  "writes noted",
            when, static_cast<unsigned long long>(g_scans), static_cast<unsigned long long>(g_reverts), static_cast<unsigned long long>(g_bytes),
            per.empty() ? "none" : per.c_str(), static_cast<unsigned long long>(g_hot), static_cast<unsigned long long>(g_contested),
            static_cast<unsigned long long>(g_noted));
}

}  // namespace

void start(uint64_t base) {
    g_base = base;
    g_blocks.clear();
    g_region_flat.clear();
    uint32_t flat = 0;
    for (size_t i = 0; i < std::size(L::kSharedRegions); ++i) {
        const L::SharedRegion& g = L::kSharedRegions[i];
        g_region_flat.push_back(flat);
        for (uint32_t at = g.from; at < g.to; at += kBlock) {
            Block b;
            b.flat = flat + (at - g.from);
            b.at = at;
            b.size = static_cast<uint16_t>(g.to - at < kBlock ? g.to - at : kBlock);
            b.region = static_cast<uint8_t>(i);
            g_blocks.push_back(b);
        }
        flat += g.to - g.from;
    }
    g_flat = flat;
    g_ready = g_up = false;
    g_frames = g_scans = g_reverts = g_bytes = g_hot = g_noted = g_contested = g_waited = 0;
    g_by_domain.clear();
    g_ticker.reset();
    NXLOG_I(kTag, "drift: on: %zu shared regions (%zu bytes, %zu blocks) checked every %d frames against the server's copy", std::size(L::kSharedRegions),
            g_flat, g_blocks.size(), kScanFrames);
}

void stop() {
    if (!g_base) return;
    if (const uint64_t r = root()) g_ticker.tick(r, 0, "stop");
    log_totals("stop");
    g_base = 0;
    g_ready = false;
    g_server.clear();
    g_last.clear();
    g_live.clear();
}

void note(uint32_t at, size_t n) {
    if (!g_ready) return;
    const long long f = flat_of(at);
    const uint64_t r = root();
    if (f < 0 || !r || static_cast<size_t>(f) + n > g_flat) return;
    std::memcpy(g_server.data() + f, reinterpret_cast<const void*>(r + at), n);
    std::memcpy(g_last.data() + f, reinterpret_cast<const void*>(r + at), n);
    ++g_noted;
}

bool server_bytes(uint32_t at, size_t n, uint8_t* out) {
    if (!g_ready || !n) return false;
    const long long f = flat_of(at);
    if (f < 0 || flat_of(at + static_cast<uint32_t>(n - 1)) != f + static_cast<long long>(n - 1)) return false;
    std::memcpy(out, g_server.data() + f, n);
    return true;
}

const char* state_at(uint32_t at) {
    if (L::kClientOwnFrom <= at && at < L::kClientOwnTo) return "own";
    for (const Block& b : g_blocks)   // once per differing block of a replace: a linear walk is fine
        if (at >= b.at && at < b.at + b.size) return b.hot ? "hot" : b.contested ? "contested" : "tracked";
    return "-";
}

void game_frame(bool stage_up, double now_s) {
    if (!g_base) return;
    if (stage_up != g_up) {
        g_up = stage_up;
        if (!stage_up && g_ready) {
            log_totals("stage down");
            g_ready = false;
        }
    }
    if (!stage_up) return;
    const uint64_t r = root();
    if (!r) return;
    if (!g_ready) {
        read_live(r, &g_server);
        g_last = g_server;
        for (Block& b : g_blocks) b.stable = 0, b.own = 0, b.reverts = 0, b.hot = false, b.contested = false;
        g_ready = true;
        NXLOG_I(kTag, "drift: the server's copy taken at this stage's first frame (%zu bytes)", g_flat);
        g_ticker.tick(r, now_s, "stage up");
        return;
    }
    g_ticker.tick(r, now_s);
    if (++g_frames % kScanFrames == 0) scan(r);
}

}  // namespace nxrt::games::pkp::world::client::drift
