// SPDX-License-Identifier: GPL-3.0-or-later
// World server: drift detection & resync (pkp_world_digest.h, H13 / P8, PLAN.md 6.5).
#include "world/server/pkp_world_digest.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>

#include <miniz.h>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_entities.h"
#include "world/server/pkp_world_player_data.h"
#include "world/server/pkp_world_regions.h"
#include "world/shared/pkp_world_cells.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::digest {
namespace {

using proto::kTag;
namespace L = layout;

struct FlightEntry {
    double t = 0;
    std::string tag;
    std::string summary;
};

struct ResyncAsk {
    unsigned slot = 0;
    proto::DigestResync req;
};

struct SlotState {
    bool seated = false;
    std::string who;
    uint32_t digest_seq = 0;
    std::deque<FlightEntry> ring;
};

uint64_t g_base = 0;
std::mutex g_mu;
std::array<SlotState, players::kSlots> g_slots;
std::vector<ResyncAsk> g_asks;
std::vector<OutCheck> g_out_checks;
std::vector<OutResync> g_out_resyncs;

// Game thread state
constexpr size_t kChunksPerFrame = 4;
struct CellPass {
    bool active = false;
    std::vector<uint16_t> chunks;
    size_t cursor = 0;
    std::vector<std::pair<uint16_t, uint64_t>> hashes;
    uint32_t frames = 0;
    double total_ms = 0, max_frame_ms = 0;
};
CellPass g_cell_pass;
std::vector<std::pair<uint16_t, uint64_t>> g_last_cell_hashes;
double g_last_digest_s = 0;
uint64_t g_checks_built = 0, g_resyncs_built = 0;
// Rate budget accounting (under g_mu)
double g_rate_s = 0;
uint64_t g_rate_bytes = 0, g_total_bytes = 0;

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

bool zcompress(const std::vector<uint8_t>& in, std::vector<uint8_t>* out) {
    mz_ulong bound = mz_compressBound(static_cast<mz_ulong>(in.size()));
    out->resize(4 + bound);
    const uint32_t raw_n = static_cast<uint32_t>(in.size());
    std::memcpy(out->data(), &raw_n, 4);
    mz_ulong dst_len = bound;
    if (mz_compress2(out->data() + 4, &dst_len, in.data(), static_cast<mz_ulong>(in.size()), MZ_BEST_SPEED) != MZ_OK) return false;
    out->resize(4 + dst_len);
    return true;
}

uint64_t combine_chunk_hashes(const std::vector<std::pair<uint16_t, uint64_t>>& per_chunk) {
    uint64_t total = proto::kFnvOffset;
    for (const auto& [c, ch] : per_chunk) {
        total = proto::fnv1a_step(total, &c, 2);
        total = proto::fnv1a_step(total, &ch, 8);
    }
    return total;
}

// Step the incremental chunk-hashing pass by at most kChunksPerFrame chunks. Returns true when pass completes.
bool step_cell_pass(uint64_t w, uint64_t* overall_hash) {
    if (!g_cell_pass.active) return false;
    const auto t0 = std::chrono::steady_clock::now();
    const size_t end = std::min(g_cell_pass.cursor + kChunksPerFrame, g_cell_pass.chunks.size());
    for (; g_cell_pass.cursor < end; ++g_cell_pass.cursor) {
        const uint16_t c = g_cell_pass.chunks[g_cell_pass.cursor];
        uint64_t ch = 0;
        if (cells::hash_chunk(w, c, &ch)) g_cell_pass.hashes.push_back({c, ch});
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    ++g_cell_pass.frames;
    g_cell_pass.total_ms += ms;
    if (ms > g_cell_pass.max_frame_ms) g_cell_pass.max_frame_ms = ms;
    if (g_cell_pass.cursor < g_cell_pass.chunks.size()) return false;
    g_cell_pass.active = false;
    g_last_cell_hashes = g_cell_pass.hashes;
    *overall_hash = combine_chunk_hashes(g_last_cell_hashes);
    NXLOG_I(kTag, "server digest: cells pass %zu chunks in %u frames (total %.2f ms, max %.2f ms/frame)",
            g_last_cell_hashes.size(), g_cell_pass.frames, g_cell_pass.total_ms, g_cell_pass.max_frame_ms);
    return true;
}

bool encode_player_data_blob(unsigned slot, std::vector<uint8_t>* out, uint64_t* out_hash) {
    bag::Contents b;
    if (!actions::bag_of(slot, &b)) return false;
    proto::Writer w;
    w.u32(b.money);
    w.u8(static_cast<uint8_t>(b.slots.size()));
    for (const proto::BagSlot& s : b.slots) w.u32(s.item).u8(s.count);
    std::vector<uint16_t> claimed;
    for (uint16_t id = 1; id <= L::kChallengeMax; ++id)
        if (player_data::claimed(slot, id)) claimed.push_back(id);
    w.u16(static_cast<uint16_t>(claimed.size()));
    for (uint16_t id : claimed) w.u16(id);
    const auto frows = player_data::friend_rows(slot);
    w.u16(static_cast<uint16_t>(frows.size()));
    for (const auto& [chara, f] : frows) {
        w.u16(chara).bytes(f.data(), f.size());
    }
    *out = std::move(w.b);
    *out_hash = proto::fnv1a_step(proto::kFnvOffset, out->data(), out->size());
    return true;
}

void hash_entities(uint64_t* out_hash, std::vector<proto::EntitySpawn>* out_spawns) {
    std::vector<proto::EntitySpawn> spawns;
    proto::WorldTime wt;
    bool ht = false;
    entities::current(&spawns, &wt, &ht);
    std::sort(spawns.begin(), spawns.end(), [](const proto::EntitySpawn& a, const proto::EntitySpawn& b) {
        if (a.kind != b.kind) return a.kind < b.kind;
        return a.key < b.key;
    });
    uint64_t h = proto::kFnvOffset;
    for (const proto::EntitySpawn& s : spawns) {
        const uint8_t k = static_cast<uint8_t>(s.kind);
        h = proto::fnv1a_step(h, &k, 1);
        h = proto::fnv1a_step(h, &s.key, 2);
        h = proto::fnv1a_step(h, &s.actor_id, 2);
    }
    *out_hash = h;
    if (out_spawns) *out_spawns = std::move(spawns);
}

bool build_domain_snapshot(unsigned slot, proto::DigestDomain dom, uint16_t sub, proto::DigestResync* out) {
    *out = proto::DigestResync{};
    out->type = proto::ResyncType::Snapshot;
    out->domain = dom;
    out->sub = sub;
    switch (dom) {
        case proto::DigestDomain::SharedRegions: {
            std::vector<uint8_t> flat, hm;
            if (!regions::shadow_snapshot(&flat, &hm)) return false;
            if (!zcompress(flat, &out->payload)) return false;
            out->extra = std::move(hm);
            return true;
        }
        case proto::DigestDomain::WorldCells: {
            const uint64_t w = cells::world(g_base);
            if (!w || sub >= L::kChunkSlots) return false;
            const uint64_t cells_base = guest::rd<uint64_t>(w + L::kWorldCells);
            const uint64_t a = cells_base + uint64_t{sub} * L::kChunkBytes;
            if (!cells_base || !guest::ok(a, L::kChunkBytes)) return false;
            std::vector<uint8_t> raw(L::kChunkBytes);
            std::memcpy(raw.data(), reinterpret_cast<const void*>(a), L::kChunkBytes);
            return zcompress(raw, &out->payload);
        }
        case proto::DigestDomain::PlayerData: {
            uint64_t h = 0;
            std::vector<uint8_t> blob;
            if (!encode_player_data_blob(slot, &blob, &h)) return false;
            out->server_hash = h;
            out->payload = std::move(blob);
            return true;
        }
        case proto::DigestDomain::EntityState: {
            uint64_t h = 0;
            std::vector<proto::EntitySpawn> spawns;
            hash_entities(&h, &spawns);
            proto::Writer w;
            w.u16(static_cast<uint16_t>(spawns.size()));
            for (const proto::EntitySpawn& s : spawns) {
                const std::vector<uint8_t> enc = proto::encode(s);
                w.u16(static_cast<uint16_t>(enc.size())).bytes(enc.data(), enc.size());
            }
            out->server_hash = h;
            return zcompress(w.b, &out->payload);
        }
    }
    return false;
}

}  // namespace

void start(uint64_t base) {
    g_base = base;
    g_cell_pass = CellPass{};
    g_last_cell_hashes.clear();
    g_last_digest_s = 0;
    g_checks_built = g_resyncs_built = 0;
    std::lock_guard<std::mutex> lk(g_mu);
    for (SlotState& s : g_slots) s = SlotState{};
    g_asks.clear();
    g_out_checks.clear();
    g_out_resyncs.clear();
    g_rate_s = now_s();
    g_rate_bytes = g_total_bytes = 0;
    NXLOG_I(kTag, "server digest: up (interval %.0f s, flight ring %.0f s, budget %.0f KB/s)",
            kDigestIntervalSeconds, kFlightSeconds, kBudgetBytesPerSec / 1024.0);
}

void stop() {
    NXLOG_I(kTag, "server digest: stop (%llu checks, %llu resyncs, %llu bytes total)",
            static_cast<unsigned long long>(g_checks_built), static_cast<unsigned long long>(g_resyncs_built),
            static_cast<unsigned long long>(g_total_bytes));
    g_base = 0;
    std::lock_guard<std::mutex> lk(g_mu);
    g_asks.clear();
    g_out_checks.clear();
    g_out_resyncs.clear();
}

void seat(unsigned slot, bool seated, const std::string& who) {
    if (slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_slots[slot].seated = seated;
    g_slots[slot].who = who;
    g_slots[slot].digest_seq = 0;
    if (!seated) g_slots[slot].ring.clear();
}

void on_travel() {
    std::lock_guard<std::mutex> lk(g_mu);
    for (SlotState& s : g_slots) s.digest_seq = 0;
    g_asks.clear();
}

void record_flight(unsigned slot, const char* tag, const std::string& summary) {
    if (slot >= players::kSlots) return;
    const double t = now_s();
    std::lock_guard<std::mutex> lk(g_mu);
    auto& ring = g_slots[slot].ring;
    ring.push_back({t, tag, summary});
    while (ring.size() > kFlightCap || (!ring.empty() && t - ring.front().t > kFlightSeconds)) ring.pop_front();
}

void dump_flight_ring(unsigned slot, const char* why) {
    if (slot >= players::kSlots) return;
    std::deque<FlightEntry> copy;
    std::string who;
    const double t = now_s();
    {
        std::lock_guard<std::mutex> lk(g_mu);
        who = g_slots[slot].who;
        copy = g_slots[slot].ring;
    }
    NXLOG_W(kTag, "server digest: FLIGHT RING DUMP for %s (slot %u, %zu entries in last %.0f s) — %s",
            who.c_str(), slot, copy.size(), kFlightSeconds, why);
    for (const FlightEntry& e : copy) {
        NXLOG_W(kTag, "  [T-%5.2fs] %-8s %s", t - e.t, e.tag.c_str(), e.summary.c_str());
    }
}

void on_resync(unsigned slot, const proto::DigestResync& r) {
    if (slot >= players::kSlots) return;
    std::string who;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        who = g_slots[slot].who;
        g_asks.push_back({slot, r});
    }
    if (r.type == proto::ResyncType::FullRequest) {
        NXLOG_W(kTag, "server digest: FULL RESYNC requested by %s (slot %u, digest seq %u): %s",
                who.c_str(), slot, r.digest_seq, r.detail.c_str());
        dump_flight_ring(slot, "full resync request (reliable seq gap)");
    } else {
        NXLOG_W(kTag, "server digest: MISMATCH REPORT from %s (slot %u): domain %s (sub %u) seq %u client 0x%016llx != server 0x%016llx (%s)",
                who.c_str(), slot, proto::domain_name(r.domain), r.sub, r.digest_seq,
                static_cast<unsigned long long>(r.client_hash), static_cast<unsigned long long>(r.server_hash),
                r.detail.empty() ? "2-in-a-row mismatch" : r.detail.c_str());
        dump_flight_ring(slot, proto::domain_name(r.domain));
    }
}

void game_frame(bool stage_up) {
    if (!g_base || !stage_up) return;
    const double t = now_s();

    // 1. Serve any queued resync snapshot requests immediately on the game thread.
    std::vector<ResyncAsk> asks;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        asks.swap(g_asks);
    }
    for (const ResyncAsk& a : asks) {
        auto send_dom = [&](proto::DigestDomain dom, uint16_t sub) {
            proto::DigestResync snap;
            if (!build_domain_snapshot(a.slot, dom, sub, &snap)) {
                NXLOG_W(kTag, "server digest: could not build %s (sub %u) snapshot for slot %u", proto::domain_name(dom), sub, a.slot);
                return;
            }
            snap.digest_seq = a.req.digest_seq;
            ++g_resyncs_built;
            NXLOG_I(kTag, "server digest: built %s (sub %u) resync snapshot for slot %u (%zu bytes payload)",
                    proto::domain_name(dom), sub, a.slot, snap.payload.size());
            std::lock_guard<std::mutex> lk(g_mu);
            g_out_resyncs.push_back({a.slot, std::move(snap)});
        };
        if (a.req.type == proto::ResyncType::FullRequest) {
            send_dom(proto::DigestDomain::SharedRegions, 0);
            send_dom(proto::DigestDomain::PlayerData, 0);
            send_dom(proto::DigestDomain::EntityState, 0);
            if (!g_last_cell_hashes.empty()) send_dom(proto::DigestDomain::WorldCells, g_last_cell_hashes[0].first);
        } else if (a.req.domain == proto::DigestDomain::WorldCells) {
            // Find the exact differing chunk(s) from client's (u16 chunk, u64 hash) list in a.req.extra.
            std::vector<std::pair<uint16_t, uint64_t>> cli_chunks;
            if (a.req.extra.size() >= 2) {
                proto::Reader cr(a.req.extra.data(), a.req.extra.size());
                const uint16_t n = cr.u16();
                for (uint16_t i = 0; i < n && cr.ok; ++i) {
                    const uint16_t c = cr.u16();
                    const uint64_t h = cr.u64();
                    if (cr.ok) cli_chunks.push_back({c, h});
                }
            }
            const uint64_t w = cells::world(g_base);
            int sent = 0;
            for (const auto& [c, sh_cached] : g_last_cell_hashes) {
                uint64_t sh = sh_cached;
                cells::hash_chunk(w, c, &sh);
                bool match = false;
                for (const auto& [cc, ch] : cli_chunks) {
                    if (cc == c && ch == sh) { match = true; break; }
                }
                if (!match) {
                    send_dom(proto::DigestDomain::WorldCells, c);
                    if (++sent >= 4) break;
                }
            }
            if (!sent && !g_last_cell_hashes.empty()) send_dom(proto::DigestDomain::WorldCells, g_last_cell_hashes[0].first);
        } else {
            send_dom(a.req.domain, a.req.sub);
        }
    }

    // 2. Periodic digest check spread across frames (kChunksPerFrame chunks/frame, no frame hitch).
    const uint64_t w = cells::world(g_base);
    if (!g_cell_pass.active) {
        if (g_last_digest_s > 0 && t - g_last_digest_s < kDigestIntervalSeconds) return;
        std::array<bool, players::kSlots> seated_check{};
        {
            std::lock_guard<std::mutex> lk(g_mu);
            for (unsigned i = 0; i < players::kSlots; ++i) seated_check[i] = g_slots[i].seated;
        }
        bool any = false;
        for (bool b : seated_check) any |= b;
        if (!any) return;
        g_cell_pass = CellPass{};
        cells::loaded_chunks(w, &g_cell_pass.chunks);
        g_cell_pass.active = true;
    }

    uint64_t cell_hash = 0;
    if (!step_cell_pass(w, &cell_hash)) return;   // still hashing chunks across frames
    g_last_digest_s = t;
    const bool have_cell = !g_last_cell_hashes.empty();

    std::array<bool, players::kSlots> seated{};
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (unsigned i = 0; i < players::kSlots; ++i) seated[i] = g_slots[i].seated;
    }

    uint64_t reg_hash = 0;
    std::vector<uint8_t> hot_mask;
    uint32_t field_seq = 0;
    const bool have_reg = regions::shadow_digest(&reg_hash, &hot_mask, &field_seq);

    uint64_t ent_hash = 0;
    hash_entities(&ent_hash, nullptr);

    for (unsigned s = 0; s < players::kSlots; ++s) {
        if (!seated[s]) continue;
        proto::DigestCheck dc;
        dc.field_seq = field_seq;
        dc.record_ver = actions::record_version(s);
        dc.hot_mask = hot_mask;
        if (have_reg) dc.entries.push_back({proto::DigestDomain::SharedRegions, 0, reg_hash});
        if (have_cell) dc.entries.push_back({proto::DigestDomain::WorldCells, 0, cell_hash});
        std::vector<uint8_t> pblob;
        uint64_t phash = 0;
        if (encode_player_data_blob(s, &pblob, &phash)) dc.entries.push_back({proto::DigestDomain::PlayerData, 0, phash});
        dc.entries.push_back({proto::DigestDomain::EntityState, 0, ent_hash});

        {
            std::lock_guard<std::mutex> lk(g_mu);
            dc.digest_seq = ++g_slots[s].digest_seq;
            g_out_checks.push_back({s, dc});
        }
        ++g_checks_built;
        char sum[160];
        std::snprintf(sum, sizeof sum, "seq=%u fseq=%u rver=%u reg=0x%08llx cells=0x%08llx pdata=0x%08llx ent=0x%08llx",
                      dc.digest_seq, dc.field_seq, dc.record_ver, static_cast<unsigned long long>(reg_hash & 0xffffffff),
                      static_cast<unsigned long long>(cell_hash & 0xffffffff),
                      static_cast<unsigned long long>(phash & 0xffffffff), static_cast<unsigned long long>(ent_hash & 0xffffffff));
        record_flight(s, "digest", sum);
    }
}

bool take(std::vector<OutCheck>* checks, std::vector<OutResync>* resyncs) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_out_checks.empty() && g_out_resyncs.empty()) return false;
    checks->swap(g_out_checks);
    resyncs->swap(g_out_resyncs);
    return true;
}

void note_sent_bytes(size_t bytes) {
    const double t = now_s();
    std::lock_guard<std::mutex> lk(g_mu);
    g_rate_bytes += bytes;
    g_total_bytes += bytes;
    if (t - g_rate_s >= 60.0) {
        const double bps = static_cast<double>(g_rate_bytes) / (t - g_rate_s);
        NXLOG_I(kTag, "server digest: traffic %.1f B/s (budget %.0f B/s, %llu checks, %llu resyncs, %llu B total)",
                bps, kBudgetBytesPerSec, static_cast<unsigned long long>(g_checks_built),
                static_cast<unsigned long long>(g_resyncs_built), static_cast<unsigned long long>(g_total_bytes));
        g_rate_s = t;
        g_rate_bytes = 0;
    }
}

}  // namespace nxrt::games::pkp::world::server::digest
