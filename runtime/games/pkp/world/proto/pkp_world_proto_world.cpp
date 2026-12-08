// SPDX-License-Identifier: GPL-3.0-or-later
// World server protocol: intents, cell deltas, the player's bag record and the ground item look (pkp_world_proto.h, P4).
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::proto {
namespace {

constexpr size_t kCellRowBytes = 9;
constexpr size_t kBagSlotBytes = 5;
constexpr size_t kItemLookBytes = 17;

bool finish(const Reader& r, const char* what, std::string* why) {
    if (r.done()) return true;
    *why = std::string(what) + (r.ok ? " has bytes after its end" : " is cut short");
    return false;
}

void put_bag(Writer& w, const std::vector<BagSlot>& bag) {
    w.u8(static_cast<uint8_t>(bag.size()));
    for (const BagSlot& s : bag) w.u32(s.item).u8(s.count);
}

bool get_bag(Reader& r, std::vector<BagSlot>* bag) {
    const size_t k = r.u8();
    if (!r.ok || !r.need(k * kBagSlotBytes)) return false;
    bag->assign(k, BagSlot{});
    for (BagSlot& s : *bag) {
        s.item = r.u32();
        s.count = r.u8();
    }
    return true;
}

}  // namespace

const char* intent_name(IntentType t) {
    switch (t) {
        case IntentType::Break: return "break";
        case IntentType::Place: return "place";
        case IntentType::Pickup: return "pickup";
        case IntentType::Drop: return "drop";
        case IntentType::BagOrder: return "bag-order";
    }
    return "?";
}

std::vector<uint8_t> encode(const Intent& i) {
    Writer w;
    w.u32(i.seq).u8(static_cast<uint8_t>(i.type));
    switch (i.type) {
        case IntentType::Break:
            for (uint64_t v : i.regs) w.u64(v);
            for (uint64_t v : i.stack) w.u64(v);
            break;
        case IntentType::Place:
            for (int16_t v : i.cell) w.u16(static_cast<uint16_t>(v));
            w.u16(i.block).u8(i.upper).u8(i.flag).bytes(i.desc, sizeof i.desc).u32(i.item);
            break;
        case IntentType::Pickup: w.u16(i.net).u32(i.item); break;
        case IntentType::Drop: w.u8(i.bar).u32(i.item).u8(i.count); break;
        case IntentType::BagOrder: put_bag(w, i.bag); break;
    }
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, Intent* i, std::string* why) {
    Reader r(body, n);
    i->seq = r.u32();
    const uint8_t t = r.u8();
    i->type = static_cast<IntentType>(t);
    switch (i->type) {
        case IntentType::Break:
            for (uint64_t& v : i->regs) v = r.u64();
            for (uint64_t& v : i->stack) v = r.u64();
            break;
        case IntentType::Place:
            for (int16_t& v : i->cell) v = static_cast<int16_t>(r.u16());
            i->block = r.u16();
            i->upper = r.u8();
            i->flag = r.u8();
            r.bytes(i->desc, sizeof i->desc);
            i->item = r.u32();
            break;
        case IntentType::Pickup:
            i->net = r.u16();
            i->item = r.u32();
            break;
        case IntentType::Drop:
            i->bar = r.u8();
            i->item = r.u32();
            i->count = r.u8();
            break;
        case IntentType::BagOrder:
            if (!get_bag(r, &i->bag)) {
                *why = "a bag-order intent cut short";
                return false;
            }
            break;
        default:
            *why = "unknown intent type " + std::to_string(t);
            return false;
    }
    return finish(r, "an intent", why);
}

std::vector<uint8_t> encode(const CellDelta& d) {
    Writer w;
    w.u16(static_cast<uint16_t>(d.rows.size()));
    for (const CellRow& c : d.rows)
        w.u16(static_cast<uint16_t>(c.x)).u16(static_cast<uint16_t>(c.y)).u16(static_cast<uint16_t>(c.z)).u16(c.cell).u8(c.b2);
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, CellDelta* d, std::string* why) {
    Reader r(body, n);
    const size_t k = r.u16();
    if (!r.ok || !r.need(k * kCellRowBytes)) {
        *why = "a cell delta cut short";
        return false;
    }
    d->rows.assign(k, CellRow{});
    for (CellRow& c : d->rows) {
        c.x = static_cast<int16_t>(r.u16());
        c.y = static_cast<int16_t>(r.u16());
        c.z = static_cast<int16_t>(r.u16());
        c.cell = r.u16();
        c.b2 = r.u8();
    }
    return finish(r, "a cell delta", why);
}

std::vector<uint8_t> encode(const PlayerRecord& p) {
    Writer w;
    w.u32(p.money);
    put_bag(w, p.bag);
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, PlayerRecord* p, std::string* why) {
    Reader r(body, n);
    p->money = r.u32();
    if (!get_bag(r, &p->bag)) {
        *why = "a player record cut short";
        return false;
    }
    return finish(r, "a player record", why);
}

std::vector<uint8_t> encode_look(const ItemLook& l) {
    Writer w;
    w.u32(l.item).u8(l.count).f32(l.pos[0]).f32(l.pos[1]).f32(l.pos[2]);
    return std::move(w.b);
}

bool decode_look(const std::vector<uint8_t>& b, ItemLook* l) {
    if (b.size() != kItemLookBytes) return false;
    Reader r(b.data(), b.size());
    l->item = r.u32();
    l->count = r.u8();
    for (float& f : l->pos) f = r.f32();
    return r.done();
}

}  // namespace nxrt::games::pkp::world::proto
