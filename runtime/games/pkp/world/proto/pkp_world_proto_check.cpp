// SPDX-License-Identifier: GPL-3.0-or-later
// World server protocol: the report-only state check (pkp_world_proto.h).
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::proto {

std::vector<uint8_t> encode(const StateCheck& c) {
    Writer w;
    w.u32(c.id).u32(c.field_seq).u8(c.stage).u16(static_cast<uint16_t>(c.units.size()));
    for (const CheckUnit& u : c.units) w.u8(u.domain).u32(u.key).u16(u.left_out).u32(u.hash);
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, StateCheck* c, std::string* why) {
    Reader r(body, n);
    c->id = r.u32();
    c->field_seq = r.u32();
    c->stage = r.u8();
    const size_t units = r.u16();
    if (!r.ok || units > kMaxCheckUnits) {
        *why = "state check cut short or with too many groups";
        return false;
    }
    c->units.reserve(units);
    for (size_t i = 0; i < units && r.ok; ++i) {
        CheckUnit u;
        u.domain = r.u8();
        u.key = r.u32();
        u.left_out = r.u16();
        u.hash = r.u32();
        c->units.push_back(u);
    }
    if (!r.done()) {
        *why = "state check of the wrong length";
        return false;
    }
    return true;
}

std::vector<uint8_t> encode(const StateReport& p) {
    Writer w;
    w.u32(p.id).u8(p.other_stage ? 1 : 0).u8(static_cast<uint8_t>(p.counts.size()));
    for (const CheckCount& c : p.counts) w.u8(c.domain).u16(c.compared).u16(c.differing).u16(c.superseded).u16(c.unreadable);
    w.u8(static_cast<uint8_t>(p.diffs.size()));
    for (const CheckDiff& d : p.diffs) {
        w.u8(d.domain).u32(d.key).u16(d.left_out).u16(d.checks).u32(static_cast<uint32_t>(d.bytes.size()));
        w.bytes(d.bytes.data(), d.bytes.size());
    }
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, StateReport* p, std::string* why) {
    Reader r(body, n);
    p->id = r.u32();
    p->other_stage = r.u8() != 0;
    const size_t counts = r.u8();
    for (size_t i = 0; i < counts && r.ok; ++i) {
        CheckCount c;
        c.domain = r.u8();
        c.compared = r.u16();
        c.differing = r.u16();
        c.superseded = r.u16();
        c.unreadable = r.u16();
        p->counts.push_back(c);
    }
    const size_t diffs = r.u8();
    for (size_t i = 0; i < diffs && r.ok; ++i) {
        CheckDiff d;
        d.domain = r.u8();
        d.key = r.u32();
        d.left_out = r.u16();
        d.checks = r.u16();
        const size_t len = r.u32();
        if (!r.ok || len > kMaxCheckBytes || !r.need(len)) {
            *why = "state report cut short or with too many bytes";
            return false;
        }
        d.bytes.resize(len);
        if (len) r.bytes(d.bytes.data(), len);
        p->diffs.push_back(std::move(d));
    }
    if (!r.done()) {
        *why = "state report of the wrong length";
        return false;
    }
    return true;
}

}  // namespace nxrt::games::pkp::world::proto
