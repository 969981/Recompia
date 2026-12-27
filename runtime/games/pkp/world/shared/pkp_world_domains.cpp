// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the world-state domains (pkp_world_domains.h).
#include "world/shared/pkp_world_domains.h"

#include <cstdio>
#include <functional>
#include <string_view>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::domains {
namespace {

using proto::kTag;
namespace L = layout;

// Folds numbers into an FNV-1a hash, low byte first: the same on every machine.
struct TableHash {
    uint64_t h = 0xcbf29ce484222325ull;
    constexpr void add(uint64_t v) {
        for (int i = 0; i < 8; ++i) h = (h ^ ((v >> (8 * i)) & 0xff)) * 0x100000001b3ull;
    }
};

constexpr uint64_t tables_hash() {
    TableHash t;
    for (const L::SharedRegion& r : L::kSharedRegions) t.add(r.from), t.add(r.to), t.add(r.keep);
    for (const L::HostCopy& r : L::kHostCopies) t.add(r.from), t.add(r.to), t.add(r.copy), t.add(r.row);
    for (const L::WorldDomain& r : L::kWorldDomains) t.add(r.from), t.add(r.to);
    for (const L::OwnBytes& r : L::kClientOwn) t.add(r.from), t.add(r.to);
    if (kGameBuild != 201)
        for (const L::OwnBits& r : L::kClientOwnBits) t.add(r.at), t.add(r.bits);
    for (const L::ListMark& r : L::kListMarks) t.add(r.from), t.add(r.to), t.add(r.step), t.add(r.width), t.add(r.bits), t.add(r.span), t.add(r.flags), t.add(r.set_only);
    return t.h;
}

constexpr bool in_a_region(uint32_t from, uint32_t to) {
    for (const L::SharedRegion& r : L::kSharedRegions)
        if (from >= r.from && to <= r.to) return true;
    return false;
}

// No row is empty, no two regions overlap, and every host copy and mark lies inside one region. What an event brings is in none.
constexpr bool tables_fit() {
    for (const L::SharedRegion& a : L::kSharedRegions) {
        if (a.from >= a.to) return false;
        for (const L::SharedRegion& b : L::kSharedRegions)
            if (&a != &b && a.from < b.to && b.from < a.to) return false;
    }
    for (const L::HostCopy& r : L::kHostCopies)
        if (r.from >= r.to || !in_a_region(r.from, r.to)) return false;
    if (kGameBuild != 201)
        for (const L::NotShared& e : L::kFromEvents) {
            for (const L::SharedRegion& r : L::kSharedRegions)
                if (r.from < e.to && e.from < r.to) return false;
            for (const L::HostCopy& r : L::kHostCopies)
                if (r.copy < e.to && e.from < r.copy + (r.to - r.from)) return false;
        }
    for (const L::ListMark& r : L::kListMarks)
        if (r.from >= r.to || !in_a_region(r.from, r.to)) return false;
    for (const L::WorldDomain& r : L::kWorldDomains)
        if (r.from >= r.to) return false;
    for (const L::OwnBytes& r : L::kClientOwn)
        if (r.from >= r.to) return false;
    if (kGameBuild != 201)
        for (const L::OwnBits& r : L::kClientOwnBits)
            if (!r.bits || r.bits == 0xff || !in_a_region(r.at, r.at + 1)) return false;
    return true;
}
static_assert(tables_fit(), "a table of shared bytes in core/pkp_layout.h has an empty row, an overlap, a row outside the shared regions, or shares what a game event brings");
// Every number was read in the 3.0.0 game. One wrong start or end shares or saves the wrong bytes, so a 3.0.0 build takes no other set: prove a
// changed row in both games, then put its hash here (the error names both).
constexpr uint64_t kProvenHash = kGameBuild == 201 ? tables_hash() : 0xc97fca14d7aaa0a2ull;
static_assert(tables_hash() == kProvenHash, "a table of shared bytes differs from the set proven for game 3.0.0");

}  // namespace

void log_tables(const char* side) {
    NXLOG_I(kTag, "%s: tables of shared bytes %016llx (%zu regions, %zu host copies, %zu domains, %zu own, %zu marks)", side,
            static_cast<unsigned long long>(tables_hash()), std::size(L::kSharedRegions), std::size(L::kHostCopies), std::size(L::kWorldDomains),
            std::size(L::kClientOwn), std::size(L::kListMarks));
    if constexpr (kGameBuild != 201)
        for (const L::NotShared& n : L::kNotSharedYet)
            NXLOG_W(kTag, "%s: not shared yet on this game version: %s (save root + 0x%x..0x%x)", side, n.name, n.from, n.to);
}

const char* name_at(uint32_t at) {
    for (const L::WorldDomain& d : L::kWorldDomains)
        if (at >= d.from && at < d.to) return d.name;
    return nullptr;
}

uint8_t client_own(uint32_t at) { return L::client_own_bits(at); }

uint64_t hash_world(uint64_t h, uint32_t at, const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; ++i) {   // FNV-1a folds byte by byte: the pieces hash as the server's bytes do
        const uint8_t own = client_own(at + static_cast<uint32_t>(i));
        if (own == 0xff) continue;
        const uint8_t world = p[i] & static_cast<uint8_t>(~own);
        h = proto::fnv1a_step(h, &world, 1);
    }
    return h;
}

size_t copy_world(uint8_t* dst, const uint8_t* src, uint32_t at, size_t n) {
    size_t changed = 0;
    for (size_t i = 0; i < n; ++i) {
        if (dst[i] == src[i]) continue;
        const uint8_t own = client_own(at + static_cast<uint32_t>(i));
        const uint8_t now = static_cast<uint8_t>((dst[i] & own) | (src[i] & ~own));
        if (dst[i] == now) continue;
        dst[i] = now;
        ++changed;
    }
    return changed;
}

std::vector<uint64_t> digests(uint64_t root) {
    std::vector<uint64_t> v;
    v.reserve(std::size(L::kWorldDomains));
    for (const L::WorldDomain& d : L::kWorldDomains) {
        if (!root || !guest::ok(root + d.to - 1, 1)) {
            v.push_back(0);
            continue;
        }
        const std::string_view bytes(reinterpret_cast<const char*>(root + d.from), d.to - d.from);
        v.push_back(static_cast<uint64_t>(std::hash<std::string_view>{}(bytes)));
    }
    return v;
}

void Ticker::tick(uint64_t root, double now_s, const char* why) {
    if (!root) return;
    if (!why && !last_.empty() && now_s - last_s_ < kTickSeconds) return;
    const std::vector<uint64_t> now = digests(root);
    const bool first = last_.empty();
    std::string line;
    char t[96];
    for (size_t i = 0; i < now.size(); ++i) {
        if (!first && !why && now[i] == last_[i]) continue;
        std::snprintf(t, sizeof t, "%s%s %016llx", line.empty() ? "" : ", ", L::kWorldDomains[i].name, static_cast<unsigned long long>(now[i]));
        line += t;
    }
    last_s_ = now_s;
    last_ = now;
    if (line.empty()) return;
    NXLOG_I(kTag, "domains (%s, %s): %s", side_, why ? why : (first ? "first" : "changed"), line.c_str());
}

}  // namespace nxrt::games::pkp::world::domains
