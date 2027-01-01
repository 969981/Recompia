// SPDX-License-Identifier: GPL-3.0-or-later
// World server protocol: terminal client RawInput, Prompt, and Cue codecs (pkp_world_proto.h).
#include "world/proto/pkp_world_proto.h"

#include <cmath>

#include "world/shared/pkp_world_cells.h"

namespace nxrt::games::pkp::world::proto {
namespace {

bool fin3(const float v[3]) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }

bool valid(const RawInput& m) {
    if (!is_known(m.button)) return false;
    return !uses_ability_stream(m.button) || (m.epoch && m.seq);
}

}  // namespace

std::vector<uint8_t> encode(const AbilityStream& m) {
    if (!m.session || !m.snapshot_id || !m.epoch) return {};
    Writer w;
    w.u32(m.session).u32(m.snapshot_id).u64(m.epoch);
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, AbilityStream* m, std::string* why) {
    Reader r(body, n);
    AbilityStream stream{r.u32(), r.u32(), r.u64()};
    if (!r.done() || !stream.session || !stream.snapshot_id || !stream.epoch) {
        *why = "bad AbilityStream";
        return false;
    }
    *m = stream;
    return true;
}

std::vector<uint8_t> encode(const RawInput& m) {
    if (!valid(m)) return {};
    Writer w;
    w.u32(m.seq).u8(static_cast<uint8_t>(m.button)).u8(m.bar_slot).u16(m.arg);
    if (uses_ability_stream(m.button)) w.u64(m.epoch);
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, RawInput* m, std::string* why) {
    Reader r(body, n);
    m->seq = r.u32();
    m->button = static_cast<RawButton>(r.u8());
    m->bar_slot = r.u8();
    m->arg = r.u16();
    m->epoch = uses_ability_stream(m->button) ? r.u64() : 0;
    if (!is_known(m->button)) {
        *why = "unknown RawInput button " + std::to_string(static_cast<unsigned>(static_cast<uint8_t>(m->button))) + " seq " +
               std::to_string(m->seq) + " arg " + std::to_string(m->arg);
        return false;
    }
    if (!valid(*m) || !r.done()) {
        *why = "bad RawInput";
        return false;
    }
    return true;
}

std::vector<uint8_t> encode(const AbilityPP& m) {
    if (!m.seq) return {};
    Writer w;
    if (!m.meal.empty() && m.meal.size() != kMealBytes) return {};
    w.u32(m.seq).u32(static_cast<uint32_t>(m.pp)).u16(static_cast<uint16_t>(m.meal.size())).bytes(m.meal.data(), m.meal.size());
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, AbilityPP* m, std::string* why) {
    Reader r(body, n);
    AbilityPP out;
    out.seq = r.u32();
    out.pp = static_cast<int32_t>(r.u32());
    const size_t meal = r.u16();
    if (meal == kMealBytes) {
        out.meal.resize(meal);
        r.bytes(out.meal.data(), meal);
    }
    if (!r.done() || !out.seq || (meal && meal != kMealBytes)) {
        *why = "bad AbilityPP";
        return false;
    }
    *m = out;
    return true;
}

std::vector<uint8_t> encode(const AbilityCredit& m) {
    if (!m.seq || !m.move || m.write_count > 1) return {};
    Writer w;
    w.u32(m.seq).u8(m.move).u8(m.write_count);
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, AbilityCredit* m, std::string* why) {
    Reader r(body, n);
    AbilityCredit out;
    out.seq = r.u32();
    out.move = r.u8();
    out.write_count = r.u8();
    if (!r.done() || !out.seq || !out.move || out.write_count > 1) {
        *why = "bad AbilityCredit";
        return false;
    }
    *m = out;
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
    if (m.kind == CueKind::AbilitySync) {
        if (!m.epoch || !m.selection_seq) return {};
        w.u64(m.epoch).u32(m.selection_seq);
    }
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, Cue* m, std::string* why) {
    Reader r(body, n);
    m->kind = static_cast<CueKind>(r.u8());
    m->id = r.u16();
    m->actor_id = r.u16();
    for (float& f : m->at) f = r.f32();
    m->text = r.str();
    const bool sync = m->kind == CueKind::AbilitySync;
    m->epoch = sync ? r.u64() : 0;
    m->selection_seq = sync ? r.u32() : 0;
    if (!r.done() || !fin3(m->at) || (sync && (!m->epoch || !m->selection_seq))) {
        *why = "bad Cue";
        return false;
    }
    return true;
}

const char* raw_button_name(RawButton b) {
    switch (b) {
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
        case RawButton::Inhale: return "Inhale";
    }
    return "?";
}

}  // namespace nxrt::games::pkp::world::proto
