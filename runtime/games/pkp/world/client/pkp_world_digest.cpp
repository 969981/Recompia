// SPDX-License-Identifier: GPL-3.0-or-later
// World client: drift detection & resync (pkp_world_digest.h, H13 / P8, PLAN.md 6.5).
#include "world/client/pkp_world_digest.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>

#include <miniz.h>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/client/pkp_world_apply.h"
#include "world/client/pkp_world_drift.h"
#include "world/client/pkp_world_replica.h"
#include "world/client/pkp_world_shared.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_cells.h"
#include "world/shared/pkp_world_domains.h"

namespace nxrt::games::pkp::world::client::digest {
namespace {

using proto::kTag;
namespace L = layout;

constexpr double kInFlightGraceSeconds = 1.0;
constexpr size_t kChunksPerFrame = 4;

struct CellPass {
    bool active = false;
    std::vector<uint16_t> chunks;
    size_t cursor = 0;
    std::vector<std::pair<uint16_t, uint64_t>> hashes;
    uint32_t frames = 0;
    double total_ms = 0, max_frame_ms = 0;
};

uint64_t g_base = 0;
std::mutex g_mu;
std::vector<proto::DigestCheck> g_checks_in;
std::vector<proto::DigestResync> g_snaps_in;
std::vector<proto::DigestResync> g_out;

// Game thread state
bool g_have_pending = false;
proto::DigestCheck g_pending;
double g_pending_since = 0;
CellPass g_cell_pass;
uint32_t g_last_seq = 0;
std::array<unsigned, 5> g_streak{};   // indexed by DigestDomain (1..4)
uint64_t g_checked = 0, g_mismatches = 0, g_replaced = 0;
bool g_corrupt_done = false;
std::string g_corrupt_target;

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

uint64_t combine_chunk_hashes(const std::vector<std::pair<uint16_t, uint64_t>>& per_chunk) {
    uint64_t total = proto::kFnvOffset;
    for (const auto& [c, ch] : per_chunk) {
        total = proto::fnv1a_step(total, &c, 2);
        total = proto::fnv1a_step(total, &ch, 8);
    }
    return total;
}

bool step_cell_pass(uint64_t w, uint64_t* out_hash) {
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
    *out_hash = combine_chunk_hashes(g_cell_pass.hashes);
    NXLOG_I(kTag, "client digest: cells pass %zu chunks in %u frames (total %.2f ms, max %.2f ms/frame)",
            g_cell_pass.hashes.size(), g_cell_pass.frames, g_cell_pass.total_ms, g_cell_pass.max_frame_ms);
    return true;
}

bool zuncompress(const std::vector<uint8_t>& in, std::vector<uint8_t>* out) {
    if (in.size() < 4) return false;
    uint32_t raw_n = 0;
    std::memcpy(&raw_n, in.data(), 4);
    if (raw_n > 16 * 1024 * 1024) return false;
    out->resize(raw_n);
    mz_ulong dst_len = raw_n;
    return mz_uncompress(out->data(), &dst_len, in.data() + 4, static_cast<mz_ulong>(in.size() - 4)) == MZ_OK && dst_len == raw_n;
}

void push_out(proto::DigestResync r) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.push_back(std::move(r));
}

bool hash_shared_regions(const std::vector<uint8_t>& hot_mask, uint64_t* out_hash) {
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    const L::SharedRegion& last = L::kSharedRegions[std::size(L::kSharedRegions) - 1];
    if (!root || !guest::ok(root + last.to - 1, 1)) return false;
    constexpr size_t kBlock = 64;   // matches server::regions::kBlock
    uint64_t h = proto::kFnvOffset;
    size_t b = 0;
    for (const L::SharedRegion& g : L::kSharedRegions) {
        for (uint32_t at = g.from; at < g.to; at += static_cast<uint32_t>(kBlock), ++b) {
            const size_t n = g.to - at < kBlock ? g.to - at : kBlock;
            const bool is_hot = (b >> 3) < hot_mask.size() && ((hot_mask[b >> 3] >> (b & 7)) & 1) != 0;
            if (!is_hot) h = domains::hash_world(h, at, reinterpret_cast<const uint8_t*>(root + at), n);   // the server's hash, same rule
        }
    }
    *out_hash = h;
    return true;
}

bool hash_player_data(uint64_t* out_hash) {
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    bag::Contents b;
    std::vector<uint16_t> claimed;
    if (!root || !bag::read(g_base, &b) || !shared::current_claims(&claimed)) return false;
    proto::Writer w;
    w.u32(b.money);
    w.u8(static_cast<uint8_t>(b.slots.size()));
    for (const proto::BagSlot& s : b.slots) w.u32(s.item).u8(s.count);
    std::sort(claimed.begin(), claimed.end());
    w.u16(static_cast<uint16_t>(claimed.size()));
    for (uint16_t id : claimed) w.u16(id);

    std::vector<std::pair<uint16_t, std::array<uint8_t, proto::kFriendBytes>>> frows;
    for (uint16_t c = 0; c < L::kFriendCount; ++c) {
        const uint64_t rec = root + L::kFriendOwn + uint64_t{c} * L::kFriendSize;
        std::array<uint8_t, proto::kFriendBytes> f{};
        size_t o = 0;
        bool nonzero = false;
        for (const proto::FriendField& ff : proto::kFriendFields) {
            std::memcpy(f.data() + o, reinterpret_cast<const void*>(rec + ff.at), ff.size);
            for (size_t k = 0; k < ff.size; ++k) nonzero |= f[o + k] != 0;
            o += ff.size;
        }
        if (nonzero) frows.push_back({c, f});
    }
    w.u16(static_cast<uint16_t>(frows.size()));
    for (const auto& [c, f] : frows) w.u16(c).bytes(f.data(), f.size());
    *out_hash = proto::fnv1a_step(proto::kFnvOffset, w.b.data(), w.b.size());
    return true;
}

uint64_t hash_entities() {
    std::vector<replica::EntitySummary> ents;
    replica::alive_summary(&ents);
    std::sort(ents.begin(), ents.end(), [](const replica::EntitySummary& a, const replica::EntitySummary& b) {
        if (a.kind != b.kind) return a.kind < b.kind;
        return a.key < b.key;
    });
    uint64_t h = proto::kFnvOffset;
    for (const replica::EntitySummary& e : ents) {
        const uint8_t k = static_cast<uint8_t>(e.kind);
        h = proto::fnv1a_step(h, &k, 1);
        h = proto::fnv1a_step(h, &e.key, 2);
        h = proto::fnv1a_step(h, &e.actor_id, 2);
    }
    return h;
}

void maybe_run_corruption_test() {
    if (g_corrupt_done || g_corrupt_target.empty() || g_checked < 1) return;
    g_corrupt_done = true;
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    if (g_corrupt_target == "regions" && root) {
        const uint32_t off = L::kSharedRegions[0].from;
        const uint8_t was = guest::rd<uint8_t>(root + off);
        guest::wr<uint8_t>(root + off, static_cast<uint8_t>(was ^ 0x5a));
        NXLOG_W(kTag, "client digest test: corrupted 1 byte in domain 'regions' at R+0x%x (0x%02x -> 0x%02x)", off, was, was ^ 0x5a);
    } else if (g_corrupt_target == "cells") {
        const uint64_t w = cells::world(g_base);
        const uint64_t map = w ? guest::rd<uint64_t>(w + L::kWorldChunkMap) : 0;
        const uint64_t cb = w ? guest::rd<uint64_t>(w + L::kWorldCells) : 0;
        if (map && cb) {
            for (size_t i = 0; i < 4096; ++i) {
                const uint16_t ch = guest::rd<uint16_t>(map + i * 2);
                if (ch < L::kChunkSlots && guest::ok(cb + uint64_t{ch} * L::kChunkBytes, L::kChunkBytes)) {
                    const uint64_t a = cb + uint64_t{ch} * L::kChunkBytes;
                    const uint8_t was = guest::rd<uint8_t>(a);
                    guest::wr<uint8_t>(a, static_cast<uint8_t>(was ^ 0x5a));
                    NXLOG_W(kTag, "client digest test: corrupted 1 byte in domain 'cells' chunk %u offset 0 (0x%02x -> 0x%02x)", ch, was, was ^ 0x5a);
                    break;
                }
            }
        }
    } else if (g_corrupt_target == "player" && root) {
        bag::Contents b;
        if (bag::read(g_base, &b)) {
            const uint32_t was = b.money;
            b.money ^= 0x5a;
            bag::write(g_base, b);
            NXLOG_W(kTag, "client digest test: corrupted money in domain 'player' (%u -> %u)", was, b.money);
        }
    } else if (g_corrupt_target == "entities") {
        replica::replace_entities({});
        NXLOG_W(kTag, "client digest test: cleared replica entity table in domain 'entities'");
    }
}

void evaluate_check(const proto::DigestCheck& d, bool have_cell_hash, uint64_t cell_hash,
                    const std::vector<std::pair<uint16_t, uint64_t>>& cell_chunks) {
    if (g_last_seq > 0 && d.digest_seq != g_last_seq + 1) {
        NXLOG_W(kTag, "client digest: reliable sequence gap (%u -> %u): requesting full resync", g_last_seq, d.digest_seq);
        proto::DigestResync req;
        req.type = proto::ResyncType::FullRequest;
        req.domain = proto::DigestDomain::SharedRegions;
        req.digest_seq = d.digest_seq;
        req.detail = "digest_seq gap " + std::to_string(g_last_seq) + " -> " + std::to_string(d.digest_seq);
        push_out(std::move(req));
        g_streak.fill(0);
    }
    g_last_seq = d.digest_seq;
    ++g_checked;

    for (const proto::DigestEntry& e : d.entries) {
        uint64_t local_hash = 0;
        bool ok = false;
        switch (e.domain) {
            case proto::DigestDomain::SharedRegions: ok = hash_shared_regions(d.hot_mask, &local_hash); break;
            case proto::DigestDomain::WorldCells:
                local_hash = cell_hash;
                ok = have_cell_hash;
                break;
            case proto::DigestDomain::PlayerData: ok = hash_player_data(&local_hash); break;
            case proto::DigestDomain::EntityState:
                local_hash = hash_entities();
                ok = true;
                break;
        }
        if (!ok) continue;
        const size_t idx = static_cast<size_t>(e.domain);
        if (local_hash == e.hash) {
            if (g_streak[idx] > 0)
                NXLOG_I(kTag, "client digest: %s matched again on seq %u (was streak %u)", proto::domain_name(e.domain), d.digest_seq, g_streak[idx]);
            g_streak[idx] = 0;
            continue;
        }
        ++g_streak[idx];
        if (g_streak[idx] == 1) {
            NXLOG_I(kTag, "client digest: %s mismatch 1/2 on seq %u (client 0x%016llx != server 0x%016llx) — waiting for confirmation",
                    proto::domain_name(e.domain), d.digest_seq, static_cast<unsigned long long>(local_hash),
                    static_cast<unsigned long long>(e.hash));
        } else {
            ++g_mismatches;
            g_streak[idx] = 0;   // once per pair
            NXLOG_W(kTag, "client digest: %s MISMATCH 2/2 on seq %u (client 0x%016llx != server 0x%016llx) — requesting domain snapshot replace",
                    proto::domain_name(e.domain), d.digest_seq, static_cast<unsigned long long>(local_hash),
                    static_cast<unsigned long long>(e.hash));
            proto::DigestResync req;
            req.type = proto::ResyncType::Request;
            req.domain = e.domain;
            req.sub = e.sub;
            req.digest_seq = d.digest_seq;
            req.client_hash = local_hash;
            req.server_hash = e.hash;
            req.detail = std::string(proto::domain_name(e.domain)) + " 2-in-a-row mismatch";
            if (e.domain == proto::DigestDomain::WorldCells && !cell_chunks.empty()) {
                proto::Writer cw;
                cw.u16(static_cast<uint16_t>(cell_chunks.size()));
                for (const auto& [c, ch] : cell_chunks) cw.u16(c).u64(ch);
                req.extra = std::move(cw.b);
            }
            push_out(std::move(req));
        }
    }
    maybe_run_corruption_test();
}

void apply_snapshot(::Ctx* c, const proto::DigestResync& s) {
    (void)c;
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    switch (s.domain) {
        case proto::DigestDomain::SharedRegions: {
            if (!root) return;
            std::vector<uint8_t> flat;
            if (!zuncompress(s.payload, &flat)) {
                NXLOG_W(kTag, "client digest: SharedRegions snapshot decompress failed");
                return;
            }
            constexpr size_t kBlock = 64;   // matches server::regions::kBlock
            size_t o = 0, b = 0, replaced_bytes = 0, differing_blocks = 0;
            unsigned logged = 0;
            std::string blocks;   // the differing blocks with their domain and what drift does with them (the next log names a writer)
            for (const L::SharedRegion& g : L::kSharedRegions) {
                for (uint32_t at = g.from; at < g.to; at += static_cast<uint32_t>(kBlock), ++b) {
                    const size_t n = g.to - at < kBlock ? g.to - at : kBlock;
                    if (o + n > flat.size()) return;
                    const bool is_hot = (b >> 3) < s.extra.size() && ((s.extra[b >> 3] >> (b & 7)) & 1) != 0;
                    if (!is_hot) {
                        auto* dst = reinterpret_cast<uint8_t*>(root + at);
                        bool differs = false;
                        for (size_t k = 0; k < n && !differs; ++k)
                            differs = dst[k] != flat[o + k] && !domains::client_own(at + static_cast<uint32_t>(k));
                        if (differs && ++differing_blocks <= 24) {
                            char t[128];
                            const char* dom = domains::name_at(at);
                            std::snprintf(t, sizeof t, "%s0x%x (%s, drift %s)", blocks.empty() ? "" : ", ", at, dom ? dom : g.name, drift::state_at(at));
                            blocks += t;
                        }
                        // the first 8 differing bytes that are not a per-player claim state (those are the claims overlay's, and the
                        // snapshot carries the server's own): what the digest really disagreed on
                        for (size_t k = 0; k < n && logged < 8; ++k) {
                            const uint64_t a = uint64_t{at} + k;
                            const bool claim = a > L::kSaveChallenges && (a - L::kSaveChallenges) % L::kChallengeSize == 0 &&
                                               (a - L::kSaveChallenges) / L::kChallengeSize <= L::kChallengeMax;
                            if (dst[k] == flat[o + k] || claim || domains::client_own(static_cast<uint32_t>(a))) continue;
                            NXLOG_W(kTag, "client digest: SharedRegions differing byte %u: %s R+0x%llx client=0x%02x server=0x%02x", logged + 1,
                                    g.name, static_cast<unsigned long long>(a), dst[k], flat[o + k]);
                            ++logged;
                        }
                        // a player's own bytes (the camera) stay this client's; everything else becomes the server's
                        domains::copy_world(dst, flat.data() + o, at, n);
                        // drift's copy of the server's bytes is this snapshot now: without it drift put the old bytes back within
                        // kStableScans scans and the next digests mismatched again (the #1275 resync loop)
                        drift::note(at, n);
                        replaced_bytes += n;
                    }
                    o += n;
                }
            }
            shared::reapply_claims_overlay();
            ++g_replaced;
            NXLOG_I(kTag, "client digest: SharedRegions replaced wholesale (%zu bytes, claims overlay re-applied, drift's copy updated); "
                          "%zu blocks differed%s%s%s (replace %llu)",
                    replaced_bytes, differing_blocks, blocks.empty() ? "" : ": ", blocks.c_str(), differing_blocks > 24 ? ", ..." : "",
                    static_cast<unsigned long long>(g_replaced));
            break;
        }
        case proto::DigestDomain::WorldCells: {
            const uint64_t w = cells::world(g_base);
            if (!w || s.sub >= L::kChunkSlots) return;
            const uint64_t cb = guest::rd<uint64_t>(w + L::kWorldCells);
            const uint64_t a = cb + uint64_t{s.sub} * L::kChunkBytes;
            if (!cb || !guest::ok(a, L::kChunkBytes)) return;
            std::vector<uint8_t> raw;
            if (!zuncompress(s.payload, &raw) || raw.size() != L::kChunkBytes) {
                NXLOG_W(kTag, "client digest: WorldCells chunk %u snapshot decompress failed", s.sub);
                return;
            }
            auto* dst = reinterpret_cast<uint8_t*>(a);
            for (size_t i = 0; i < L::kChunkBytes; i += 3) {
                if (dst[i] != raw[i] || dst[i + 1] != raw[i + 1] || dst[i + 2] != raw[i + 2]) {
                    const size_t idx = i / 3;
                    const unsigned lx = static_cast<unsigned>(idx & 31);
                    const unsigned lz = static_cast<unsigned>((idx >> 5) & 31);
                    const unsigned ly = static_cast<unsigned>(idx >> 10);
                    const uint16_t cw = static_cast<uint16_t>(dst[i] | (dst[i + 1] << 8));
                    const uint16_t sw = static_cast<uint16_t>(raw[i] | (raw[i + 1] << 8));
                    NXLOG_W(kTag, "client digest: WorldCells chunk %u first differing cell local(%u,%u,%u): client=(0x%04x,0x%02x) server=(0x%04x,0x%02x)",
                            s.sub, lx, ly, lz, cw, dst[i + 2], sw, raw[i + 2]);
                    break;
                }
            }
            std::memcpy(dst, raw.data(), L::kChunkBytes);
            ++g_replaced;
            NXLOG_I(kTag, "client digest: WorldCells chunk %u replaced wholesale (%zu bytes)", s.sub, raw.size());
            break;
        }
        case proto::DigestDomain::PlayerData: {
            proto::Reader r(s.payload.data(), s.payload.size());
            bag::Contents srv_bag;
            srv_bag.money = r.u32();
            const uint8_t nslots = r.u8();
            srv_bag.slots.resize(nslots);
            for (proto::BagSlot& bs : srv_bag.slots) {
                bs.item = r.u32();
                bs.count = r.u8();
            }
            proto::PlayerData pd;
            const uint16_t nclaims = r.u16();
            pd.claimed.resize(nclaims);
            for (uint16_t& id : pd.claimed) id = r.u16();
            const uint16_t nfriends = r.u16();
            pd.friends.resize(nfriends);
            for (proto::FriendRow& fr : pd.friends) {
                fr.chara = r.u16();
                r.bytes(fr.bytes, proto::kFriendBytes);
            }
            if (!r.done()) {
                NXLOG_W(kTag, "client digest: PlayerData snapshot parse failed");
                return;
            }
            bag::Contents cli_bag;
            if (bag::read(g_base, &cli_bag)) {
                if (cli_bag.money != srv_bag.money) {
                    NXLOG_W(kTag, "client digest: PlayerData first differing field: money client=%u server=%u", cli_bag.money, srv_bag.money);
                } else {
                    for (size_t i = 0; i < std::min(cli_bag.slots.size(), srv_bag.slots.size()); ++i) {
                        if (cli_bag.slots[i].item != srv_bag.slots[i].item || cli_bag.slots[i].count != srv_bag.slots[i].count) {
                            NXLOG_W(kTag, "client digest: PlayerData first differing field: bag slot %zu client=(0x%x x%u) server=(0x%x x%u)",
                                    i, cli_bag.slots[i].item, cli_bag.slots[i].count, srv_bag.slots[i].item, srv_bag.slots[i].count);
                            break;
                        }
                    }
                }
            }
            bag::write(g_base, srv_bag);
            shared::replace_player_data(pd);
            ++g_replaced;
            NXLOG_I(kTag, "client digest: PlayerData replaced wholesale (money %u, %zu claims, %zu friends)",
                    srv_bag.money, pd.claimed.size(), pd.friends.size());
            break;
        }
        case proto::DigestDomain::EntityState: {
            std::vector<uint8_t> raw;
            if (!zuncompress(s.payload, &raw)) {
                NXLOG_W(kTag, "client digest: EntityState snapshot decompress failed");
                return;
            }
            proto::Reader r(raw.data(), raw.size());
            const uint16_t cnt = r.u16();
            std::vector<proto::EntitySpawn> spawns;
            spawns.reserve(cnt);
            for (uint16_t i = 0; i < cnt && r.ok; ++i) {
                const uint16_t elen = r.u16();
                if (!r.need(elen)) break;
                proto::EntitySpawn sp;
                std::string why;
                if (proto::decode(r.p + r.o, elen, &sp, &why)) spawns.push_back(std::move(sp));
                r.o += elen;
            }
            std::vector<replica::EntitySummary> cur;
            replica::alive_summary(&cur);
            NXLOG_W(kTag, "client digest: EntityState first diff summary: client count=%zu server count=%zu — replacing wholesale",
                    cur.size(), spawns.size());
            replica::replace_entities(spawns);
            ++g_replaced;
            NXLOG_I(kTag, "client digest: EntityState replaced wholesale (%zu entities)", spawns.size());
            break;
        }
    }
    g_streak[static_cast<size_t>(s.domain)] = 0;
}

}  // namespace

void start(uint64_t base) {
    g_base = base;
    g_have_pending = false;
    g_cell_pass = CellPass{};
    g_last_seq = 0;
    g_streak.fill(0);
    g_checked = g_mismatches = g_replaced = 0;
    g_corrupt_done = false;
    const char* env = std::getenv("NXRT_PKP_WORLD_CORRUPT_DOMAIN");
    g_corrupt_target = env ? env : "";
    std::lock_guard<std::mutex> lk(g_mu);
    g_checks_in.clear();
    g_snaps_in.clear();
    g_out.clear();
    NXLOG_I(kTag, "client digest: on%s%s", g_corrupt_target.empty() ? "" : " (TEST CORRUPTION ARMED: ",
            g_corrupt_target.empty() ? "" : (g_corrupt_target + ")").c_str());
}

void stop() {
    NXLOG_I(kTag, "client digest: off (%llu checks, %llu confirmed mismatches, %llu domains replaced)",
            static_cast<unsigned long long>(g_checked), static_cast<unsigned long long>(g_mismatches),
            static_cast<unsigned long long>(g_replaced));
    g_base = 0;
    std::lock_guard<std::mutex> lk(g_mu);
    g_checks_in.clear();
    g_snaps_in.clear();
    g_out.clear();
}

void on_check(proto::DigestCheck d) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_checks_in.push_back(std::move(d));
}

void on_resync(proto::DigestResync r) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_snaps_in.push_back(std::move(r));
}

void on_travel() {
    std::lock_guard<std::mutex> lk(g_mu);
    g_checks_in.clear();
    g_snaps_in.clear();
    g_have_pending = false;
    g_cell_pass = CellPass{};
    g_last_seq = 0;
    g_streak.fill(0);
}

bool take_out(std::vector<proto::DigestResync>* out) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_out.empty()) return false;
    out->swap(g_out);
    return true;
}

void game_frame(::Ctx* c, bool stage_up, bool logic_off) {
    if (!g_base || !stage_up || !logic_off) return;
    std::vector<proto::DigestCheck> checks;
    std::vector<proto::DigestResync> snaps;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        checks.swap(g_checks_in);
        snaps.swap(g_snaps_in);
    }
    for (const proto::DigestResync& s : snaps)
        if (s.type == proto::ResyncType::Snapshot) apply_snapshot(c, s);

    const double t = now_s();
    for (proto::DigestCheck& d : checks) {
        g_pending = std::move(d);
        g_have_pending = true;
        g_pending_since = t;
        g_cell_pass = CellPass{};
    }
    if (g_have_pending) {
        uint32_t cur_rver = 0;
        std::vector<proto::BagSlot> tmp;
        apply::server_bag(&tmp, &cur_rver);
        const bool caught_up = shared::last_field_seq() >= g_pending.field_seq && cur_rver >= g_pending.record_ver;
        if (!caught_up && t - g_pending_since < kInFlightGraceSeconds) return;
        const uint64_t w = cells::world(g_base);
        if (!g_cell_pass.active) {
            g_cell_pass = CellPass{};
            cells::loaded_chunks(w, &g_cell_pass.chunks);
            g_cell_pass.active = true;
        }
        uint64_t cell_hash = 0;
        if (!step_cell_pass(w, &cell_hash)) return;   // spread across frames
        evaluate_check(g_pending, !g_cell_pass.hashes.empty(), cell_hash, g_cell_pass.hashes);
        g_have_pending = false;
    }
}

}  // namespace nxrt::games::pkp::world::client::digest
