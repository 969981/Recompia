// SPDX-License-Identifier: GPL-3.0-or-later
// World server protocol: entity state, spawn and despawn, world time and the client's own position (pkp_world_proto.h).
#include "world/proto/pkp_world_proto.h"

#include <cmath>

namespace nxrt::games::pkp::world::proto {
namespace {

constexpr size_t kRowBytes = 42;   // without a Carried and without talks
constexpr size_t kMaxLook = 64;

void put(Writer& w, const Carried& c) {
    w.u16(c.block).u16(c.part).u16(c.item).u8(c.item_extra);
    for (const uint8_t v : c.view) w.u8(v);
}

void take(Reader& r, Carried* c) {
    c->block = r.u16();
    c->part = r.u16();
    c->item = r.u16();
    c->item_extra = r.u8();
    for (uint8_t& v : c->view) v = r.u8();
}

void put(Writer& w, const Held& h) {
    if (!h.any()) {
        w.u8(0xff);
        return;
    }
    w.u8(h.kind).u16(h.slot).u16(h.id);
    if (h.kind == 1)
        for (const uint8_t v : h.extra) w.u8(v);
}

void take(Reader& r, Held* h) {
    *h = {};
    h->kind = r.u8();
    if (h->kind > 2) return;
    h->slot = r.u16();
    h->id = r.u16();
    if (h->kind == 1)
        for (uint8_t& v : h->extra) v = r.u8();
}

bool known(uint8_t k) {
    return k == static_cast<uint8_t>(EntityKind::Player) || k == static_cast<uint8_t>(EntityKind::Resident) || k == static_cast<uint8_t>(EntityKind::Item);
}

bool finish(const Reader& r, const char* what, std::string* why) {
    if (r.done()) return true;
    *why = std::string(what) + (r.ok ? " has bytes after its end" : " is cut short");
    return false;
}

}  // namespace

const char* kind_name(EntityKind k) {
    switch (k) {
        case EntityKind::Player: return "player";
        case EntityKind::Resident: return "resident";
        case EntityKind::Item: return "item";
    }
    return "?";
}

std::vector<uint8_t> encode(const EntityState& s) {
    Writer w;
    w.u32(s.seq).u32(s.tick).u8(s.part).u8(s.parts).u8(static_cast<uint8_t>(s.rows.size()));
    for (const EntityRow& e : s.rows) {
        w.u8(static_cast<uint8_t>(e.kind)).u16(e.key).f32(e.pos[0]).f32(e.pos[1]).f32(e.pos[2]).f32(e.heading);
        const bool carries = e.anim.carried.any();
        const bool holds = e.anim.held.any();
        w.u8(static_cast<uint8_t>(e.motion)).u8(static_cast<uint8_t>((e.flags & ~(kEntityCarries | kEntityInWater | kEntityHolds)) |
                                                        (carries ? kEntityCarries : 0) | (e.anim.water ? kEntityInWater : 0) | (holds ? kEntityHolds : 0)));
        w.u16(e.anim.form).u16(e.anim.motion).u16(e.anim.action).u8(e.anim.face).u8(e.anim.face_holds).u8(e.anim.eye_mode).u8(e.anim.expr_id).u8(e.anim.expr_default).u8(e.anim.effect).u8(e.anim.effect_loop).u8(e.anim.effect_seq).u8(e.activity.kind).u8(e.activity.mode).u8(e.photo_pose).u16(e.photo_partner).u8(e.work_pose).u8(e.offers.n);
        for (uint8_t i = 0; i < e.offers.n; ++i) w.u16(e.offers.at[i].talk).u8(static_cast<uint8_t>(e.offers.at[i].kind));
        if (carries) put(w, e.anim.carried);
        if (holds) put(w, e.anim.held);
    }
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, EntityState* s, std::string* why) {
    Reader r(body, n);
    s->seq = r.u32();
    s->tick = r.u32();
    s->part = r.u8();
    s->parts = r.u8();
    const size_t rows = r.u8();
    if (!r.ok || !r.need(rows * kRowBytes)) {
        *why = "an entity state cut short";
        return false;
    }
    s->rows.clear();
    s->rows.reserve(rows);
    for (size_t i = 0; i < rows; ++i) {
        EntityRow e;
        const uint8_t k = r.u8();
        e.kind = static_cast<EntityKind>(k);
        e.key = r.u16();
        for (float& f : e.pos) f = r.f32();
        e.heading = r.f32();
        e.motion = static_cast<Motion>(r.u8());
        e.flags = r.u8();
        e.anim.form = r.u16();
        e.anim.motion = r.u16();
        e.anim.action = r.u16();
        e.anim.face = r.u8();
        e.anim.face_holds = r.u8();
        e.anim.eye_mode = r.u8();
        e.anim.expr_id = r.u8();
        e.anim.expr_default = r.u8();
        e.anim.effect = r.u8();
        e.anim.effect_loop = r.u8();
        e.anim.effect_seq = r.u8();
        e.activity.kind = r.u8();
        e.activity.mode = r.u8();
        e.photo_pose = r.u8();
        e.photo_partner = r.u16();
        e.work_pose = r.u8();
        const uint8_t offers = r.u8();
        if (offers > TalkOffers::kMax) {
            *why = "entity row " + std::to_string(i) + " offers " + std::to_string(offers) + " talks";
            return false;
        }
        for (uint8_t o = 0; o < offers; ++o) {
            const uint16_t talk = r.u16();
            e.offers.add({talk, static_cast<int8_t>(r.u8())});
        }
        e.anim.water = (e.flags & kEntityInWater) != 0;
        if (e.flags & kEntityCarries) take(r, &e.anim.carried);
        if (e.flags & kEntityHolds) take(r, &e.anim.held);
        if (!known(k) || !std::isfinite(e.pos[0]) || !std::isfinite(e.pos[1]) || !std::isfinite(e.pos[2]) || !std::isfinite(e.heading)) {
            *why = "entity row " + std::to_string(i) + " has kind " + std::to_string(k) + " or a position that is not a number";
            return false;
        }
        s->rows.push_back(e);
    }
    return finish(r, "an entity state", why);
}

std::vector<uint8_t> encode(const EntitySpawn& s) {
    Writer w;
    w.u8(static_cast<uint8_t>(s.kind)).u16(s.key).u16(s.actor_id).u8(static_cast<uint8_t>(s.look.size()));
    w.b.insert(w.b.end(), s.look.begin(), s.look.end());
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, EntitySpawn* s, std::string* why) {
    Reader r(body, n);
    const uint8_t k = r.u8();
    s->kind = static_cast<EntityKind>(k);
    s->key = r.u16();
    s->actor_id = r.u16();
    const size_t look = r.u8();
    if (!r.ok || look > kMaxLook || !r.need(look) || !known(k)) {
        *why = "an entity spawn that does not parse (kind " + std::to_string(k) + ")";
        return false;
    }
    s->look.assign(body + r.o, body + r.o + look);
    r.o += look;
    return finish(r, "an entity spawn", why);
}

std::vector<uint8_t> encode(const EntityDespawn& s) {
    Writer w;
    w.u8(static_cast<uint8_t>(s.kind)).u16(s.key).u8(s.taker);
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, EntityDespawn* s, std::string* why) {
    Reader r(body, n);
    const uint8_t k = r.u8();
    s->kind = static_cast<EntityKind>(k);
    s->key = r.u16();
    s->taker = r.u8();
    if (r.ok && !known(k)) {
        *why = "an entity despawn of kind " + std::to_string(k);
        return false;
    }
    return finish(r, "an entity despawn", why);
}

std::vector<uint8_t> encode(const WorldTime& t) {
    Writer w;
    w.f32(t.daytime).u32(t.days).u8(t.weather).u16(t.year).u8(t.month).u8(t.day);
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, WorldTime* t, std::string* why) {
    Reader r(body, n);
    t->daytime = r.f32();
    t->days = r.u32();
    t->weather = r.u8();
    t->year = r.u16();
    t->month = r.u8();
    t->day = r.u8();
    if (r.ok && !(t->daytime >= 0 && t->daytime < 86400.5f)) {
        *why = "a world time with daytime " + std::to_string(t->daytime);
        return false;
    }
    return finish(r, "a world time", why);
}

std::vector<uint8_t> encode(const Position& p) {
    Writer w;
    w.u32(p.seq).f32(p.pos[0]).f32(p.pos[1]).f32(p.pos[2]).f32(p.heading);
    const bool carries = p.anim.carried.any();
    w.u8(static_cast<uint8_t>((p.flags & ~(kPosCarries | kPosHolds)) | (carries ? kPosCarries : 0) | (p.hand_item ? kPosHolds : 0)));
    w.u16(p.anim.form).u16(p.anim.motion).u16(p.anim.action).u8(p.anim.face).u8(p.anim.face_holds).u8(p.anim.eye_mode).u8(p.anim.expr_id).u8(p.anim.expr_default).u8(p.anim.effect).u8(p.anim.effect_loop).u8(p.anim.effect_seq).u8(p.anim.water).u8(p.emote);
    put(w, p.anim.held);
    if (carries) put(w, p.anim.carried);
    if (p.hand_item) w.u16(p.hand_item);
    if (p.flags & kPosHasRay) {
        w.f32(p.cam_pos[0]).f32(p.cam_pos[1]).f32(p.cam_pos[2]);
        w.f32(p.cam_dir[0]).f32(p.cam_dir[1]).f32(p.cam_dir[2]);
    }
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, Position* p, std::string* why) {
    Reader r(body, n);
    p->seq = r.u32();
    for (float& f : p->pos) f = r.f32();
    p->heading = r.f32();
    p->flags = r.u8();
    p->anim.form = r.u16();
    p->anim.motion = r.u16();
    p->anim.action = r.u16();
    p->anim.face = r.u8();
    p->anim.face_holds = r.u8();
    p->anim.eye_mode = r.u8();
    p->anim.expr_id = r.u8();
    p->anim.expr_default = r.u8();
    p->anim.effect = r.u8();
    p->anim.effect_loop = r.u8();
    p->anim.effect_seq = r.u8();
    p->anim.water = r.u8();
    p->emote = r.u8();
    take(r, &p->anim.held);
    if (p->flags & kPosCarries) take(r, &p->anim.carried);
    if (p->flags & kPosHolds) p->hand_item = r.u16();
    if (p->flags & kPosHasRay) {
        for (float& f : p->cam_pos) f = r.f32();
        for (float& f : p->cam_dir) f = r.f32();
    }
    if (r.ok && !(std::isfinite(p->pos[0]) && std::isfinite(p->pos[1]) && std::isfinite(p->pos[2]) && std::isfinite(p->heading))) {
        *why = "a position that is not a number";
        return false;
    }
    return finish(r, "a position", why);
}

std::vector<uint8_t> encode(const Place& p) {
    Writer w;
    w.u8(p.has ? 1 : 0).f32(p.pos[0]).f32(p.pos[1]).f32(p.pos[2]).f32(p.heading);
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, Place* p, std::string* why) {
    Reader r(body, n);
    p->has = r.u8() != 0;
    for (float& f : p->pos) f = r.f32();
    p->heading = r.f32();
    if (r.ok && !(std::isfinite(p->pos[0]) && std::isfinite(p->pos[1]) && std::isfinite(p->pos[2]) && std::isfinite(p->heading))) {
        *why = "a place that is not a number";
        return false;
    }
    return finish(r, "a place", why);
}

}  // namespace nxrt::games::pkp::world::proto
