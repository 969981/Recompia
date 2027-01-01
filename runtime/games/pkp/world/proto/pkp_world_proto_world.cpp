// SPDX-License-Identifier: GPL-3.0-or-later
// World server protocol: intents, cell deltas, the player's bag record and the ground item look (pkp_world_proto.h, P4).
#include "world/proto/pkp_world_proto.h"

#include <cmath>

namespace nxrt::games::pkp::world::proto {
namespace {

constexpr size_t kCellRowHead = 11;
constexpr size_t kBagSlotBytes = 5;
constexpr size_t kItemLookBytes = 34;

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
        case IntentType::AddPart: return "add-part";
        case IntentType::PickUpPart: return "pick-up-part";
        case IntentType::Talk: return "talk";
        case IntentType::Buy: return "buy";
        case IntentType::Claim: return "claim";
        case IntentType::Container: return "container";
        case IntentType::BreakPart: return "break-part";
        case IntentType::BreakDrop: return "break-drop";
        case IntentType::BuildKit: return "build-kit";
        case IntentType::Follow: return "follow";
        case IntentType::Craft: return "craft";
        case IntentType::Stamp: return "stamp";
        case IntentType::Mark: return "mark";
        case IntentType::TreeHit: return "tree-hit";
        case IntentType::StoryNotice: return "story-notice";
        case IntentType::DailyFind: return "daily-find";
        case IntentType::TakeOut: return "take-out";
        case IntentType::RotomCd: return "rotom-cd";
        case IntentType::StageClear: return "stage-clear";
        case IntentType::HabitatFound: return "habitat-found";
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
        case IntentType::BreakPart:
            for (uint64_t v : i.regs) w.u64(v);
            for (uint64_t v : i.stack) w.u64(v);
            w.u8(i.has_tool ? 1 : 0);
            if (i.has_tool) w.bytes(i.tool, sizeof i.tool);
            break;
        case IntentType::BreakDrop:
            for (uint64_t v : i.regs) w.u64(v);
            w.u64(i.stack[0]).bytes(i.slot, sizeof i.slot).f32(i.at[0]).f32(i.at[1]).f32(i.at[2]);
            break;
        case IntentType::Place:
            for (int16_t v : i.cell) w.u16(static_cast<uint16_t>(v));
            w.u16(i.block).u8(i.upper).u8(i.flag).bytes(i.desc, sizeof i.desc).u32(i.item);
            break;
        case IntentType::Pickup: w.u16(i.net).u32(i.item); break;
        case IntentType::Drop: w.u8(i.bar).u32(i.item).u8(i.count); break;
        case IntentType::BagOrder: put_bag(w, i.bag); break;
        case IntentType::AddPart:
            w.bytes(i.part_rec, sizeof i.part_rec).u8(i.has_desc ? 1 : 0);
            if (i.has_desc) w.bytes(i.part_desc, sizeof i.part_desc);
            w.u32(i.item);
            w.u8(static_cast<uint8_t>(i.removes.size() < kMaxRemoves ? i.removes.size() : kMaxRemoves));
            for (size_t k = 0; k < i.removes.size() && k < kMaxRemoves; ++k) {
                const PartRemove& m = i.removes[k];
                for (int16_t v : m.cell) w.u16(static_cast<uint16_t>(v));
                for (uint64_t v : m.regs) w.u64(v);
                w.bytes(m.stack, sizeof m.stack);
            }
            break;
        case IntentType::PickUpPart:
        case IntentType::TreeHit:
            for (int16_t v : i.cell) w.u16(static_cast<uint16_t>(v));
            w.u16(i.block);
            break;
        case IntentType::Talk:
            w.u16(i.chara).u16(i.actor).u8(i.bar).u8(i.count).u32(i.item).u16(i.search).u8(i.swap);
            if (i.swap)
                for (const uint32_t v : i.swap_items) w.u32(v);
            break;
        case IntentType::Buy:
        case IntentType::Claim:
        case IntentType::Craft:
        case IntentType::Stamp:
        case IntentType::Mark:
        case IntentType::HabitatFound:
        case IntentType::StoryNotice:
        case IntentType::DailyFind:
        case IntentType::TakeOut:
        case IntentType::RotomCd:
        case IntentType::StageClear:
            for (uint32_t v : i.menu) w.u32(v);
            break;
        case IntentType::Container: {
            for (uint32_t v : i.menu) w.u32(v);
            put_bag(w, i.bag);
            const size_t k = i.slots.size() < kMaxContainerSlots ? i.slots.size() : kMaxContainerSlots;
            w.u16(static_cast<uint16_t>(k));
            for (size_t s = 0; s < k; ++s) w.u32(i.slots[s].item).u8(i.slots[s].count);
            break;
        }
        case IntentType::Follow: w.u16(i.chara).u16(i.actor); break;
        case IntentType::BuildKit:
            for (int16_t v : i.cell) w.u16(static_cast<uint16_t>(v));
            w.u32(i.menu[0]);
            w.u8(i.bag.size() == kBagSlots ? 1 : 0);
            if (i.bag.size() == kBagSlots) put_bag(w, i.bag);
            break;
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
        case IntentType::BreakPart:
            for (uint64_t& v : i->regs) v = r.u64();
            for (uint64_t& v : i->stack) v = r.u64();
            i->has_tool = r.u8() != 0;
            if (i->has_tool) r.bytes(i->tool, sizeof i->tool);
            break;
        case IntentType::BreakDrop:
            for (uint64_t& v : i->regs) v = r.u64();
            i->stack[0] = r.u64();
            r.bytes(i->slot, sizeof i->slot);
            for (float& v : i->at) v = r.f32();
            if (r.ok && !(std::isfinite(i->at[0]) && std::isfinite(i->at[1]) && std::isfinite(i->at[2]))) {
                *why = "a break-drop intent with a position that is not a number";
                return false;
            }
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
        case IntentType::AddPart:
            r.bytes(i->part_rec, sizeof i->part_rec);
            i->has_desc = r.u8() != 0;
            if (i->has_desc) r.bytes(i->part_desc, sizeof i->part_desc);
            i->item = r.u32();
            i->removes.resize(r.u8());
            if (i->removes.size() > kMaxRemoves) {
                *why = "an add-part intent with " + std::to_string(i->removes.size()) + " part removes";
                return false;
            }
            for (PartRemove& m : i->removes) {
                for (int16_t& v : m.cell) v = static_cast<int16_t>(r.u16());
                for (uint64_t& v : m.regs) v = r.u64();
                r.bytes(m.stack, sizeof m.stack);
            }
            break;
        case IntentType::PickUpPart:
        case IntentType::TreeHit:
            for (int16_t& v : i->cell) v = static_cast<int16_t>(r.u16());
            i->block = r.u16();
            break;
        case IntentType::Talk:
            i->chara = r.u16();
            i->actor = r.u16();
            i->bar = r.u8();
            i->count = r.u8();
            i->item = r.u32();
            i->search = r.u16();
            i->swap = r.u8();
            if (i->swap)
                for (uint32_t& v : i->swap_items) v = r.u32();
            break;
        case IntentType::Buy:
        case IntentType::Claim:
        case IntentType::Craft:
        case IntentType::Stamp:
        case IntentType::Mark:
        case IntentType::HabitatFound:
        case IntentType::StoryNotice:
        case IntentType::DailyFind:
        case IntentType::TakeOut:
        case IntentType::RotomCd:
        case IntentType::StageClear:
            for (uint32_t& v : i->menu) v = r.u32();
            break;
        case IntentType::Container: {
            for (uint32_t& v : i->menu) v = r.u32();
            if (!get_bag(r, &i->bag)) {
                *why = "a container intent cut short (bag)";
                return false;
            }
            const size_t k = r.u16();
            if (k > kMaxContainerSlots || !r.need(k * kBagSlotBytes)) {
                *why = "a container intent with " + std::to_string(k) + " slots";
                return false;
            }
            i->slots.assign(k, BagSlot{});
            for (BagSlot& s : i->slots) {
                s.item = r.u32();
                s.count = r.u8();
            }
            break;
        }
        case IntentType::Follow:
            i->chara = r.u16();
            i->actor = r.u16();
            break;
        case IntentType::BuildKit:
            for (int16_t& v : i->cell) v = static_cast<int16_t>(r.u16());
            i->menu[0] = r.u32();
            if (r.u8() != 0) {
                if (!get_bag(r, &i->bag)) {
                    *why = "a build-kit intent cut short (bag)";
                    return false;
                }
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
    for (const CellRow& c : d.rows) {
        const size_t k = c.bytes.size() < 0xff ? c.bytes.size() : 0xff;
        w.u32(c.word).u32(c.revision).u8(c.flags).u8(static_cast<uint8_t>(k)).bytes(c.bytes.data(), k);
        const size_t o = c.object.size() <= 0xff ? c.object.size() : 0;
        w.u8(static_cast<uint8_t>(o)).bytes(c.object.data(), o);
    }
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, CellDelta* d, std::string* why) {
    Reader r(body, n);
    const size_t k = r.u16();
    if (!r.ok || !r.need(k * kCellRowHead)) {
        *why = "a cell delta cut short";
        return false;
    }
    d->rows.assign(k, CellRow{});
    for (CellRow& c : d->rows) {
        c.word = r.u32();
        c.revision = r.u32();
        c.flags = r.u8();
        const size_t len = r.u8();
        if (!r.need(len)) break;
        c.bytes.resize(len);
        r.bytes(c.bytes.data(), len);
        const size_t object = r.u8();
        if (!r.need(object)) break;
        c.object.resize(object);
        r.bytes(c.object.data(), object);
    }
    return finish(r, "a cell delta", why);
}

std::vector<uint8_t> encode(const Refusal& f) {
    Writer w;
    w.u32(f.seq).u8(static_cast<uint8_t>(f.type)).str(f.why);
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, Refusal* f, std::string* why) {
    Reader r(body, n);
    f->seq = r.u32();
    f->type = static_cast<IntentType>(r.u8());
    f->why = r.str();
    return finish(r, "a refusal", why);
}

std::vector<uint8_t> encode(const IntentAnswer& a) {
    Writer w;
    w.u32(a.seq).u8(static_cast<uint8_t>(a.type)).u8(a.ok ? 1 : 0).u32(a.value).str(a.why);
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, IntentAnswer* a, std::string* why) {
    Reader r(body, n);
    a->seq = r.u32();
    a->type = static_cast<IntentType>(r.u8());
    a->ok = r.u8() != 0;
    a->value = r.u32();
    a->why = r.str();
    return finish(r, "an intent's answer", why);
}

std::vector<uint8_t> encode(const PlayerRecord& p) {
    Writer w;
    w.u32(p.version).u32(p.money);
    put_bag(w, p.bag);
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, PlayerRecord* p, std::string* why) {
    Reader r(body, n);
    p->version = r.u32();
    p->money = r.u32();
    if (!get_bag(r, &p->bag)) {
        *why = "a player record cut short";
        return false;
    }
    return finish(r, "a player record", why);
}

std::vector<uint8_t> encode_look(const ItemLook& l) {
    Writer w;
    w.u32(l.item).u8(l.count).f32(l.pos[0]).f32(l.pos[1]).f32(l.pos[2]).u8(l.live ? 1 : 0);
    for (float v : l.fling) w.f32(l.live ? v : 0.0f);
    w.u32(l.serial);
    return std::move(w.b);
}

bool decode_look(const std::vector<uint8_t>& b, ItemLook* l) {
    if (b.size() != kItemLookBytes) return false;
    Reader r(b.data(), b.size());
    l->item = r.u32();
    l->count = r.u8();
    for (float& f : l->pos) {
        f = r.f32();
        if (!std::isfinite(f)) return false;
    }
    const uint8_t live = r.u8();
    if (live > 1) return false;
    l->live = live != 0;
    for (float& v : l->fling) {
        v = r.f32();
        if (!std::isfinite(v) || (!l->live && v != 0.0f)) return false;
    }
    l->serial = r.u32();
    return r.done();
}

}  // namespace nxrt::games::pkp::world::proto
