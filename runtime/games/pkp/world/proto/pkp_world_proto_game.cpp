// SPDX-License-Identifier: GPL-3.0-or-later
// World server protocol: the shared game data's field deltas and the player's own data (pkp_world_proto.h, P6a).
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::proto {
namespace {

constexpr size_t kRunHead = 8;

bool finish(const Reader& r, const char* what, std::string* why) {
    if (r.done()) return true;
    *why = std::string(what) + (r.ok ? " has bytes after its end" : " is cut short");
    return false;
}

}  // namespace

std::vector<uint8_t> encode(const FieldDelta& d) {
    Writer w;
    w.u32(d.seq).u8(d.flags).u16(static_cast<uint16_t>(d.runs.size()));
    for (const FieldRun& r : d.runs) w.u32(r.at).u32(static_cast<uint32_t>(r.bytes.size())).bytes(r.bytes.data(), r.bytes.size());
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, FieldDelta* d, std::string* why) {
    Reader r(body, n);
    d->seq = r.u32();
    d->flags = r.u8();
    const size_t k = r.u16();
    if (!r.ok || !r.need(k * kRunHead)) {
        *why = "a field delta cut short";
        return false;
    }
    d->runs.assign(k, FieldRun{});
    for (FieldRun& f : d->runs) {
        f.at = r.u32();
        const size_t len = r.u32();
        if (!r.need(len)) break;
        f.bytes.resize(len);
        r.bytes(f.bytes.data(), len);
    }
    return finish(r, "a field delta", why);
}

std::vector<uint8_t> encode(const PlayerData& p) {
    Writer w;
    w.u16(p.pp).u16(static_cast<uint16_t>(p.meal.size())).bytes(p.meal.data(), p.meal.size());
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, PlayerData* p, std::string* why) {
    Reader r(body, n);
    p->pp = r.u16();
    const size_t meal = r.u16();
    p->meal.assign(meal == kMealBytes ? meal : 0, 0);
    r.bytes(p->meal.data(), p->meal.size());
    return finish(r, "player data", why);
}

}  // namespace nxrt::games::pkp::world::proto
