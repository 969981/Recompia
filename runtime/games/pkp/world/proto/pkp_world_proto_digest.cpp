// SPDX-License-Identifier: GPL-3.0-or-later
// World server protocol: drift detection & resync (H13 / P8, PLAN 6.5).
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::proto {
namespace {

constexpr size_t kMaxHotMask = 4096;
constexpr size_t kMaxEntries = 64;
constexpr size_t kMaxPayload = 4 * 1024 * 1024;

bool finish(const Reader& r, const char* what, std::string* why) {
    if (r.done()) return true;
    *why = std::string(what) + (r.ok ? " has bytes after its end" : " is cut short");
    return false;
}

}  // namespace

const char* domain_name(DigestDomain d) {
    switch (d) {
        case DigestDomain::SharedRegions: return "shared-regions";
        case DigestDomain::WorldCells: return "world-cells";
        case DigestDomain::PlayerData: return "player-data";
        case DigestDomain::EntityState: return "entity-state";
    }
    return "?";
}

const char* resync_name(ResyncType t) {
    switch (t) {
        case ResyncType::Request: return "request";
        case ResyncType::Snapshot: return "snapshot";
        case ResyncType::FullRequest: return "full-request";
    }
    return "?";
}

std::vector<uint8_t> encode(const DigestCheck& d) {
    Writer w;
    w.u32(d.digest_seq).u32(d.field_seq).u32(d.cell_seq).u32(d.record_ver).u32(d.entity_seq);
    w.u16(static_cast<uint16_t>(d.hot_mask.size()));
    if (!d.hot_mask.empty()) w.bytes(d.hot_mask.data(), d.hot_mask.size());
    w.u8(static_cast<uint8_t>(d.entries.size()));
    for (const DigestEntry& e : d.entries) {
        w.u8(static_cast<uint8_t>(e.domain)).u16(e.sub).u64(e.hash);
    }
    return w.b;
}

bool decode(const uint8_t* body, size_t n, DigestCheck* d, std::string* why) {
    Reader r(body, n);
    *d = DigestCheck{};
    d->digest_seq = r.u32();
    d->field_seq = r.u32();
    d->cell_seq = r.u32();
    d->record_ver = r.u32();
    d->entity_seq = r.u32();
    const uint16_t hm = r.u16();
    if (!r.ok || hm > kMaxHotMask || !r.need(hm)) {
        *why = "DigestCheck hot_mask out of range";
        return false;
    }
    d->hot_mask.resize(hm);
    if (hm) r.bytes(d->hot_mask.data(), hm);
    const uint8_t cnt = r.u8();
    if (!r.ok || cnt > kMaxEntries) {
        *why = "DigestCheck entry count out of range";
        return false;
    }
    d->entries.resize(cnt);
    for (DigestEntry& e : d->entries) {
        const uint8_t dom = r.u8();
        if (dom < 1 || dom > 4) {
            *why = "DigestCheck unknown domain " + std::to_string(dom);
            return false;
        }
        e.domain = static_cast<DigestDomain>(dom);
        e.sub = r.u16();
        e.hash = r.u64();
    }
    return finish(r, "DigestCheck", why);
}

std::vector<uint8_t> encode(const DigestResync& m) {
    Writer w;
    w.u8(static_cast<uint8_t>(m.type)).u8(static_cast<uint8_t>(m.domain)).u16(m.sub);
    w.u32(m.digest_seq).u64(m.client_hash).u64(m.server_hash).str(m.detail);
    w.u32(static_cast<uint32_t>(m.payload.size()));
    if (!m.payload.empty()) w.bytes(m.payload.data(), m.payload.size());
    w.u16(static_cast<uint16_t>(m.extra.size()));
    if (!m.extra.empty()) w.bytes(m.extra.data(), m.extra.size());
    return w.b;
}

bool decode(const uint8_t* body, size_t n, DigestResync* m, std::string* why) {
    Reader r(body, n);
    *m = DigestResync{};
    const uint8_t ty = r.u8();
    const uint8_t dom = r.u8();
    if (ty < 1 || ty > 3) {
        *why = "DigestResync unknown type " + std::to_string(ty);
        return false;
    }
    if (dom < 1 || dom > 4) {
        *why = "DigestResync unknown domain " + std::to_string(dom);
        return false;
    }
    m->type = static_cast<ResyncType>(ty);
    m->domain = static_cast<DigestDomain>(dom);
    m->sub = r.u16();
    m->digest_seq = r.u32();
    m->client_hash = r.u64();
    m->server_hash = r.u64();
    m->detail = r.str();
    const uint32_t plen = r.u32();
    if (!r.ok || plen > kMaxPayload || !r.need(plen)) {
        *why = "DigestResync payload out of range";
        return false;
    }
    m->payload.resize(plen);
    if (plen) r.bytes(m->payload.data(), plen);
    const uint16_t elen = r.u16();
    if (!r.ok || elen > kMaxHotMask || !r.need(elen)) {
        *why = "DigestResync extra out of range";
        return false;
    }
    m->extra.resize(elen);
    if (elen) r.bytes(m->extra.data(), elen);
    return finish(r, "DigestResync", why);
}

}  // namespace nxrt::games::pkp::world::proto
