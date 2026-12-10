// SPDX-License-Identifier: GPL-3.0-or-later
// World server protocol: terminal client RawInput, Prompt, Cue, and Screen* codecs (pkp_world_proto.h).
#include "world/proto/pkp_world_proto.h"

#include <cmath>

namespace nxrt::games::pkp::world::proto {
namespace {

bool fin3(const float v[3]) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }

void write_entries(Writer& w, const std::vector<ScreenEntry>& v) {
    const uint16_t n = static_cast<uint16_t>(v.size() < 256 ? v.size() : 256);
    w.u16(n);
    for (uint16_t i = 0; i < n; ++i) {
        const ScreenEntry& e = v[i];
        w.u16(e.index).u32(e.item_id).u16(e.count).u32(e.extra).u8(e.flags).str(e.label);
    }
}

bool read_entries(Reader& r, std::vector<ScreenEntry>* out) {
    const uint16_t n = r.u16();
    if (!r.ok || n > 256) return false;
    out->clear();
    out->reserve(n);
    for (uint16_t i = 0; i < n; ++i) {
        ScreenEntry e;
        e.index = r.u16();
        e.item_id = r.u32();
        e.count = r.u16();
        e.extra = r.u32();
        e.flags = r.u8();
        e.label = r.str();
        if (!r.ok) return false;
        out->push_back(std::move(e));
    }
    return true;
}

}  // namespace

std::vector<uint8_t> encode(const RawInput& m) {
    Writer w;
    w.u32(m.seq).u8(static_cast<uint8_t>(m.button)).u8(m.bar_slot).u16(m.arg);
    for (float f : m.ray_origin) w.f32(f);
    for (float f : m.ray_dir) w.f32(f);
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, RawInput* m, std::string* why) {
    Reader r(body, n);
    m->seq = r.u32();
    m->button = static_cast<RawButton>(r.u8());
    m->bar_slot = r.u8();
    m->arg = r.u16();
    for (float& f : m->ray_origin) f = r.f32();
    for (float& f : m->ray_dir) f = r.f32();
    if (!r.done() || !fin3(m->ray_origin) || !fin3(m->ray_dir)) {
        *why = "bad RawInput";
        return false;
    }
    return true;
}

std::vector<uint8_t> encode(const Prompt& m) {
    Writer w;
    w.u8(static_cast<uint8_t>(m.target)).u8(m.button).u16(m.target_id);
    for (int32_t c : m.cell) w.u32(static_cast<uint32_t>(c));
    w.str(m.label);
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, Prompt* m, std::string* why) {
    Reader r(body, n);
    m->target = static_cast<PromptTarget>(r.u8());
    m->button = r.u8();
    m->target_id = r.u16();
    for (int32_t& c : m->cell) c = static_cast<int32_t>(r.u32());
    m->label = r.str();
    if (!r.done()) {
        *why = "bad Prompt";
        return false;
    }
    return true;
}

std::vector<uint8_t> encode(const Cue& m) {
    Writer w;
    w.u8(static_cast<uint8_t>(m.kind)).u16(m.id).u16(m.actor_id);
    for (float f : m.at) w.f32(f);
    w.str(m.text);
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, Cue* m, std::string* why) {
    Reader r(body, n);
    m->kind = static_cast<CueKind>(r.u8());
    m->id = r.u16();
    m->actor_id = r.u16();
    for (float& f : m->at) f = r.f32();
    m->text = r.str();
    if (!r.done() || !fin3(m->at)) {
        *why = "bad Cue";
        return false;
    }
    return true;
}

std::vector<uint8_t> encode(const ScreenState& m) {
    Writer w;
    w.u32(m.window_id).u32(m.rev).u8(static_cast<uint8_t>(m.kind)).u32(m.money).u32(m.flags).str(m.title);
    write_entries(w, m.primary);
    write_entries(w, m.secondary);
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, ScreenState* m, std::string* why) {
    Reader r(body, n);
    m->window_id = r.u32();
    m->rev = r.u32();
    m->kind = static_cast<ScreenKind>(r.u8());
    m->money = r.u32();
    m->flags = r.u32();
    m->title = r.str();
    if (!read_entries(r, &m->primary) || !read_entries(r, &m->secondary) || !r.done()) {
        *why = "bad ScreenState";
        return false;
    }
    return true;
}

std::vector<uint8_t> encode(const ScreenClose& m) {
    Writer w;
    w.u32(m.window_id).str(m.reason);
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, ScreenClose* m, std::string* why) {
    Reader r(body, n);
    m->window_id = r.u32();
    m->reason = r.str();
    if (!r.done()) {
        *why = "bad ScreenClose";
        return false;
    }
    return true;
}

std::vector<uint8_t> encode(const ScreenAction& m) {
    Writer w;
    w.u32(m.window_id).u32(m.rev).u8(static_cast<uint8_t>(m.op)).u16(m.slot_a).u16(m.slot_b).u16(m.count).str(m.text);
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, ScreenAction* m, std::string* why) {
    Reader r(body, n);
    m->window_id = r.u32();
    m->rev = r.u32();
    m->op = static_cast<ScreenOp>(r.u8());
    m->slot_a = r.u16();
    m->slot_b = r.u16();
    m->count = r.u16();
    m->text = r.str();
    if (!r.done()) {
        *why = "bad ScreenAction";
        return false;
    }
    return true;
}

const char* raw_button_name(RawButton b) {
    switch (b) {
        case RawButton::Primary: return "Primary";
        case RawButton::Secondary: return "Secondary";
        case RawButton::Interact: return "Interact";
        case RawButton::DPadUp: return "DPadUp";
        case RawButton::DPadDown: return "DPadDown";
        case RawButton::OpenBag: return "OpenBag";
        case RawButton::OpenCraft: return "OpenCraft";
        case RawButton::OpenShop: return "OpenShop";
        case RawButton::OpenClaims: return "OpenClaims";
        case RawButton::HotbarSlot: return "HotbarSlot";
        case RawButton::AbilityPrev: return "AbilityPrev";
        case RawButton::AbilityNext: return "AbilityNext";
    }
    return "?";
}

const char* screen_kind_name(ScreenKind k) {
    switch (k) {
        case ScreenKind::Bag: return "Bag";
        case ScreenKind::Container: return "Container";
        case ScreenKind::Shop: return "Shop";
        case ScreenKind::Storage: return "Storage";
        case ScreenKind::StampRally: return "StampRally";
        case ScreenKind::Appraisal: return "Appraisal";
        case ScreenKind::Craft: return "Craft";
        case ScreenKind::Challenges: return "Challenges";
        case ScreenKind::TextEntry: return "TextEntry";
    }
    return "?";
}

}  // namespace nxrt::games::pkp::world::proto
