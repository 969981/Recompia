// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the shared save regions to every client (pkp_world_regions.h). The regions are kept as one flat copy (region after
// region); a block index runs over that copy, so a block never spans two regions only when a region's size is a multiple of kBlock (the
// last block of a region is short otherwise).
#include "world/server/pkp_world_regions.h"

#include <array>
#include <bit>
#include <cstring>
#include <map>
#include <mutex>
#include <new>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_domains.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::regions {
namespace {

using proto::kTag;
namespace L = layout;

struct Block {
    uint32_t flat;    // offset in the flat copy
    uint32_t at;      // save root offset
    uint16_t size;
    uint8_t region;
};

uint64_t g_base = 0;
// game thread
std::vector<Block> g_blocks;
std::vector<uint8_t> g_shadow;
std::vector<uint8_t> g_now;        // the scan's own copy: trades places with the shadow, so a scan allocates nothing this large
bool g_scanned = false;            // the last scan frame read the regions (false: skipped)
bool g_soon = false;               // the next frame scans, whatever its turn
std::vector<uint16_t> g_hot;       // per block: changed or not in each of the last 16 scans (bit 0 the last)
std::vector<bool> g_off;           // per block: hot, sent whole every kHotSendScans while it goes on changing
std::vector<bool> g_owed;          // per block: hot and changed since it was last sent
bool g_ready = false;
bool g_left = false;   // leave() was called and the area is still up
uint64_t g_frames = 0, g_scans = 0, g_runs_sent = 0, g_bytes_sent = 0;
uint32_t g_seq = 0;
size_t g_flat = 0;
struct Cost {
    uint32_t blocks = 0, bytes = 0;   // changed blocks, and the bytes between each one's first and last change; left-out blocks too
};
std::array<Cost, std::size(L::kSharedRegions)> g_cost{};
uint64_t g_cost_scans = 0;
struct Baseline {
    std::vector<uint8_t> at_ask;
    std::vector<uint8_t> at_copy;   // taken when the autosave finishes copying; catch-up diffs against both
};
std::map<uint32_t, Baseline> g_baselines;   // gen -> the regions at ask (and copy)
// shared (g_mu)
std::mutex g_mu;
std::vector<std::pair<unsigned, uint32_t>> g_streams;   // catch-ups asked
std::vector<Out> g_out;

void build_blocks() {
    g_blocks.clear();
    uint32_t flat = 0;
    for (size_t r = 0; r < std::size(L::kSharedRegions); ++r) {
        const L::SharedRegion& g = L::kSharedRegions[r];
        for (uint32_t at = g.from; at < g.to; at += kBlock) {
            const uint16_t n = static_cast<uint16_t>(g.to - at < kBlock ? g.to - at : kBlock);
            g_blocks.push_back({flat, at, n, static_cast<uint8_t>(r)});
            flat += n;
        }
    }
    g_flat = flat;
}

bool read_live(std::vector<uint8_t>* out) {
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    const L::SharedRegion& last = L::kSharedRegions[std::size(L::kSharedRegions) - 1];
    if (!root || !guest::ok(root + last.to - 1, 1)) return false;
    if (out->size() != g_flat) {
        try {
            out->resize(g_flat);
        } catch (const std::bad_alloc&) {
            static uint64_t failed = 0;   // game thread; the first and then every 120th
            if (failed++ % 120 == 0)
                NXLOG_W(kTag, "regions: no memory for the copy of the shared regions (%zu bytes, failed %llu times): not read this time", g_flat,
                        static_cast<unsigned long long>(failed));
            return false;
        }
    }
    size_t o = 0;
    for (const L::SharedRegion& g : L::kSharedRegions) {
        std::memcpy(out->data() + o, reinterpret_cast<const void*>(root + g.from), g.to - g.from);
        o += g.to - g.from;
    }
    return true;
}

// The runs where `now` differs from `was` (or from `also`, when given). `mark` is the scan every player gets: it keeps the hot counts and holds a hot block back to its turn.
std::vector<proto::FieldRun> diff(const std::vector<uint8_t>& was, const std::vector<uint8_t>& now, bool mark,
                                  const std::vector<uint8_t>* also = nullptr) {
    if (also && also->size() != now.size()) also = nullptr;
    std::vector<proto::FieldRun> runs;
    uint32_t run_at = 0, run_end = 0;   // save root offsets of the open run
    size_t run_flat = 0;
    uint8_t run_region = 0;             // a run never spans two regions: the client checks it against one
    bool open = false;
    auto close = [&]() {
        if (!open) return;
        proto::FieldRun r;
        r.at = run_at;
        r.bytes.assign(now.begin() + static_cast<std::ptrdiff_t>(run_flat), now.begin() + static_cast<std::ptrdiff_t>(run_flat + (run_end - run_at)));
        runs.push_back(std::move(r));
        open = false;
    };
    for (size_t b = 0; b < g_blocks.size(); ++b) {
        const Block& k = g_blocks[b];
        const bool changed = std::memcmp(was.data() + k.flat, now.data() + k.flat, k.size) != 0 ||
                             (also && std::memcmp(also->data() + k.flat, now.data() + k.flat, k.size) != 0);
        if (mark) {
            g_hot[b] = static_cast<uint16_t>((g_hot[b] << 1) | (changed ? 1 : 0));
            if (changed && !g_off[b] && !L::kSharedRegions[k.region].keep && std::popcount(g_hot[b]) >= kHotScans) {
                g_off[b] = true;
                NXLOG_I(kTag, "regions: the block at save root + 0x%x (%u bytes, %s) changed in %d of the last 16 scans: sent every %d scans "
                              "while that goes on",
                        k.at, k.size, L::kSharedRegions[k.region].name, kHotScans, kHotSendScans);
            }
        }
        bool whole = false;   // a hot block's turn, or it went quiet
        if (mark && g_off[b]) {
            if (changed) g_owed[b] = true;
            const bool quiet = !g_hot[b];
            if (quiet) {
                g_off[b] = false;
                NXLOG_I(kTag, "regions: the block at save root + 0x%x went quiet: sent as it changes again", k.at);
            }
            whole = g_owed[b] && (quiet || g_scans % kHotSendScans == 0);
            if (whole) g_owed[b] = false;
        }
        if (!changed && !whole) continue;
        auto same_byte = [&](size_t off) {
            return was[k.flat + off] == now[k.flat + off] && (!also || (*also)[k.flat + off] == now[k.flat + off]);
        };
        size_t first = 0, last = k.size;
        while (!whole && first < k.size && same_byte(first)) ++first;
        while (!whole && last > first && same_byte(last - 1)) --last;
        if (mark) {
            ++g_cost[k.region].blocks;
            g_cost[k.region].bytes += static_cast<uint32_t>(last - first);
            if (g_off[b] && !whole) continue;
        }
        const uint32_t a = k.at + static_cast<uint32_t>(first), e = k.at + static_cast<uint32_t>(last);
        if (open && k.region == run_region && a <= run_end + kMergeGap && a >= run_end && k.flat + first - run_flat == a - run_at) run_end = e;
        else {
            close();
            open = true;
            run_at = a;
            run_end = e;
            run_flat = k.flat + first;
            run_region = k.region;
        }
    }
    close();
    return runs;
}

// Every shared byte, also those that are 0: the player may still hold another value there.
std::vector<proto::FieldRun> whole(const std::vector<uint8_t>& now) {
    constexpr size_t kRunBytes = 64 * 1024;
    std::vector<proto::FieldRun> runs;
    uint8_t region = 0;
    for (const Block& k : g_blocks) {
        if (runs.empty() || k.region != region || runs.back().bytes.size() >= kRunBytes) {
            runs.emplace_back();
            runs.back().at = k.at;
            region = k.region;
        }
        const auto from = now.begin() + static_cast<std::ptrdiff_t>(k.flat);
        runs.back().bytes.insert(runs.back().bytes.end(), from, from + k.size);
    }
    return runs;
}

// What sharing each region costs, whether or not anyone is connected.
void log_cost() {
    if (++g_cost_scans % kCostScans) return;
    std::string s;
    char t[160];
    for (size_t r = 0; r < g_cost.size(); ++r) {
        if (!g_cost[r].blocks) continue;
        std::snprintf(t, sizeof t, "%s%.32s: %u blocks, %u bytes", s.empty() ? "" : "; ", L::kSharedRegions[r].name, g_cost[r].blocks, g_cost[r].bytes);
        s += t;
    }
    NXLOG_I(kTag, "regions: changes seen in the last %llu scans: %s", static_cast<unsigned long long>(kCostScans), s.empty() ? "none" : s.c_str());
    g_cost = {};
}

void emit(int slot, uint8_t flags, std::vector<proto::FieldRun>&& runs, const char* what) {
    size_t bytes = 0, msgs = 0;
    proto::FieldDelta d;
    size_t in = 0;
    auto push = [&]() {
        if (d.runs.empty()) return;
        d.seq = ++g_seq;
        d.flags = flags;
        ++msgs;
        std::lock_guard<std::mutex> lk(g_mu);
        g_out.push_back({slot, std::move(d)});
        d = proto::FieldDelta{};
        in = 0;
    };
    const size_t runs_n = runs.size();
    std::string first;
    char t[96];
    for (size_t i = 0; i < runs.size() && i < 6; ++i) {
        std::snprintf(t, sizeof t, "%s0x%x+%zu", i ? ", " : "", runs[i].at, runs[i].bytes.size());
        first += t;
    }
    for (proto::FieldRun& r : runs) {
        bytes += r.bytes.size();
        in += r.bytes.size() + 8;
        d.runs.push_back(std::move(r));
        if (in >= kMessageBytes || d.runs.size() >= 0xffff) push();
    }
    push();
    g_runs_sent += runs_n;
    g_bytes_sent += bytes;
    static uint64_t live = 0;   // game thread; a catch-up is always logged, a live delta the first 20 and then every 100th
    if (slot < 0 && !(++live <= 20 || live % 100 == 0)) return;
    NXLOG_I(kTag, "regions: %s: %zu runs, %zu bytes in %zu messages (%s%s)", what, runs_n, bytes, msgs, first.c_str(), runs_n > 6 ? ", ..." : "");
}

// Shared bytes the game never saves: the owner's building update sets each build record's worker-at-work byte again every frame, and a
// load leaves it 0. A joiner's catch-up is counted from what its save brings back, so these count as 0 there.
void drop_unsaved(std::vector<uint8_t>* flat) {
    for (uint32_t i = 0; i < L::kBuildRecordCount; ++i) {
        const uint32_t at = static_cast<uint32_t>(L::kBuildRecords + i * L::kBuildRecordSize + L::kBuildRecordWorking);
        for (const Block& k : g_blocks)
            if (at >= k.at && at < k.at + k.size) (*flat)[k.flat + (at - k.at)] = 0;
    }
}

}  // namespace

void start(uint64_t base) {
    g_base = base;
    build_blocks();
    g_hot.assign(g_blocks.size(), 0);
    g_off.assign(g_blocks.size(), false);
    g_owed.assign(g_blocks.size(), false);
    g_ready = false;
    NXLOG_I(kTag, "regions: up: %zu shared regions, %zu bytes in %zu blocks of %zu, scanned every %d frames", std::size(L::kSharedRegions), g_flat,
            g_blocks.size(), kBlock, kScanFrames);
    domains::log_tables("regions");
}

void stop() {
    NXLOG_I(kTag, "regions: stop: %llu scans, %llu runs and %llu bytes sent", static_cast<unsigned long long>(g_scans),
            static_cast<unsigned long long>(g_runs_sent), static_cast<unsigned long long>(g_bytes_sent));
    g_base = 0;
    g_shadow.clear();
    g_now.clear();
    g_scanned = false;
    g_soon = false;
    g_baselines.clear();
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.clear();
    g_streams.clear();
}

void baseline(uint32_t gen) {
    if (!g_base) return;
    std::vector<uint8_t> v;
    if (!read_live(&v)) {
        NXLOG_W(kTag, "regions: not read at the ask of save %u (no save root or no memory): its joiners get every shared byte as their catch-up", gen);
        return;
    }
    drop_unsaved(&v);
    g_baselines[gen] = {std::move(v), {}};
    while (g_baselines.size() > kBaselines) g_baselines.erase(g_baselines.begin());
    NXLOG_I(kTag, "regions: baseline of save ask %u kept (%zu bytes)", gen, g_flat);
}

void baseline_copied(uint32_t gen) {
    if (!g_base) return;
    auto it = g_baselines.find(gen);
    if (it == g_baselines.end()) return;
    std::vector<uint8_t> v;
    if (!read_live(&v)) {
        NXLOG_W(kTag, "regions: copy baseline of save ask %u not read (no save root or no memory)", gen);
        return;
    }
    drop_unsaved(&v);
    it->second.at_copy = std::move(v);
    NXLOG_I(kTag, "regions: copy baseline of save ask %u kept (%zu bytes)", gen, g_flat);
}

void stream(unsigned slot, uint32_t gen) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_streams.push_back({slot, gen});
}

void leave() {
    if (!g_ready) return;
    Baseline& b = g_baselines[kLeftGen];
    b.at_ask = std::move(g_shadow);
    b.at_copy.clear();
    drop_unsaved(&b.at_ask);
    g_shadow.clear();
    g_ready = false;
    g_left = true;
    NXLOG_I(kTag, "regions: the area is left: its last state is kept for the travelling players' catch-up; a new shadow copy follows in the next area");
}

void stay() { g_left = false; }

void game_frame(bool stage_up) {
    if (!g_base) return;
    if (!stage_up) {
        leave();
        g_left = false;
        return;
    }
    if (g_left) return;   // the players were told to go: nothing more of this area is sent
    if (g_soon) g_frames = 0;   // this scan is brought forward; the next one comes kScanFrames later
    else ++g_frames;
    if (g_frames % kScanFrames) return;
    g_soon = false;
    g_scanned = read_live(&g_now);
    if (!g_scanned) return;   // the next scan finds the same changes
    ++g_scans;
    if (!g_ready) {
        g_shadow.swap(g_now);
        g_ready = true;
        NXLOG_I(kTag, "regions: first scan: shadow copy taken (%zu bytes); changes from now on go to the clients", g_flat);
        return;
    }
    std::vector<proto::FieldRun> runs = diff(g_shadow, g_now, true);
    log_cost();
    if (!runs.empty()) emit(-1, 0, std::move(runs), "changes to every streaming player");
    std::vector<std::pair<unsigned, uint32_t>> asks;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        asks.swap(g_streams);
    }
    for (const auto& [slot, gen] : asks) {
        auto it = g_baselines.find(gen);
        if (it == g_baselines.end()) {
            NXLOG_W(kTag, "regions: slot %u's snapshot came from save ask %u, whose baseline is gone: it gets every shared byte as its catch-up", slot, gen);
            emit(static_cast<int>(slot), proto::kFieldCatchUp, whole(g_now), "full catch-up");
            continue;
        }
        const std::vector<uint8_t>* copy = it->second.at_copy.empty() ? nullptr : &it->second.at_copy;
        std::vector<proto::FieldRun> c = diff(it->second.at_ask, g_now, false, copy);
        char what[96];
        std::snprintf(what, sizeof what, "catch-up of slot %u since save ask %u", slot, gen);
        if (c.empty()) NXLOG_I(kTag, "regions: %s: nothing changed", what);
        else emit(static_cast<int>(slot), proto::kFieldCatchUp, std::move(c), what);
    }
    g_shadow.swap(g_now);
}

std::vector<Out> take() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<Out> v;
    v.swap(g_out);
    return v;
}

void scan_soon() { g_soon = true; }

uint64_t scans() { return g_scans; }

bool groups(uint32_t group, std::vector<Group>* out, uint32_t* seq) {
    if (!g_ready || !g_scanned || g_frames % kScanFrames || g_shadow.size() != g_flat) return false;
    out->clear();
    uint8_t region = 0;
    for (size_t b = 0; b < g_blocks.size(); ++b) {
        const Block& k = g_blocks[b];
        const uint32_t from = L::kSharedRegions[k.region].from;
        if (out->empty() || k.region != region || (k.at - from) % group == 0) out->push_back({k.at, 0});
        region = k.region;
        if (g_off[b]) out->back().hot |= static_cast<uint16_t>(1u << ((k.at - from) % group / kBlock));
    }
    *seq = g_seq;
    return true;
}

}  // namespace nxrt::games::pkp::world::server::regions
