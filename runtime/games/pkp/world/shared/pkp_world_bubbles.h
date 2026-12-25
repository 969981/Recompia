// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: short overhead speech bubbles on creatures (the two set layers on a creature's kBubbleView). The server's game
// sets and clears them natively during AI and script steps; this packs both layers for the players, and each client applies them with
// the game's own setter (kBubbleSetFn) so the client's game resolves the line in its own language and filters by target_actor.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "world/shared/pkp_world_party.h"

struct Ctx;

namespace nxrt::games::pkp::world::bubbles {

inline constexpr uint32_t kLayers = 2;
inline constexpr size_t kLayerBytes = 12, kStateBytes = kLayers * kLayerBytes;

struct Layer {
    uint8_t flags = 0;         // masked to layout::kBubbleSetWireFlags (bit 0, 1, 3)
    uint16_t line = 0;         // 0 none, 1..1499 text line id, kBubblePicture icon
    uint8_t icon = 0;          // picture id when line == kBubblePicture
    uint8_t nature = 0;        // creature nature/variant
    uint8_t arg_type = 0xff;   // 0xff none; native arg kind (e.g. item or actor)
    uint32_t arg_val = 0;
    uint16_t target = 0;       // player actor id when only that player sees it; empty actor id for all near
    bool active() const { return line != 0 || icon != 0; }
    bool operator==(const Layer&) const = default;
};

struct State {
    Layer layer[kLayers];
    bool active() const { return layer[0].active() || layer[1].active(); }
    bool operator==(const State&) const = default;
};

inline std::vector<uint8_t> bytes(const State& s) {
    std::vector<uint8_t> b(kStateBytes);
    for (uint32_t i = 0; i < kLayers; ++i) {
        const Layer& l = s.layer[i];
        uint8_t* p = b.data() + i * kLayerBytes;
        p[0] = static_cast<uint8_t>(l.flags & layout::kBubbleSetWireFlags);
        p[1] = l.icon;
        p[2] = l.nature;
        p[3] = l.arg_type;
        std::memcpy(p + 4, &l.line, 2);
        std::memcpy(p + 6, &l.target, 2);
        std::memcpy(p + 8, &l.arg_val, 4);
    }
    return b;
}

inline bool parse(const std::vector<uint8_t>& b, State* out) {
    if (b.size() != kStateBytes) return false;
    State s;
    for (uint32_t i = 0; i < kLayers; ++i) {
        const uint8_t* p = b.data() + i * kLayerBytes;
        Layer& l = s.layer[i];
        l.flags = static_cast<uint8_t>(p[0] & layout::kBubbleSetWireFlags);
        l.icon = p[1];
        l.nature = p[2];
        l.arg_type = p[3];
        std::memcpy(&l.line, p + 4, 2);
        std::memcpy(&l.target, p + 6, 2);
        std::memcpy(&l.arg_val, p + 8, 4);
        if (!l.active()) l = Layer{};
    }
    *out = s;
    return true;
}

inline std::string text(const Layer& l) {
    if (!l.active()) return "clear";
    char buf[128];
    const bool targeted = party::names_actor(l.target);
    char who[24];
    if (targeted) std::snprintf(who, sizeof who, "0x%x", l.target);
    else std::snprintf(who, sizeof who, "all");
    if (l.line == layout::kBubblePicture)
        std::snprintf(buf, sizeof buf, "pic icon=%u nature=%u arg=(%u,0x%x) flags=0x%x for %s", l.icon, l.nature, l.arg_type, l.arg_val, l.flags, who);
    else
        std::snprintf(buf, sizeof buf, "line=%u nature=%u arg=(%u,0x%x) flags=0x%x for %s", l.line, l.nature, l.arg_type, l.arg_val, l.flags, who);
    return buf;
}

inline uint64_t view_of(::Ctx* c, uint64_t actor) {
    if (!actor || !layout::kBubbleView) return 0;
    const uint64_t vt = guest::rd<uint64_t>(actor);
    if (!guest::ok(vt, layout::kFollowPart + 8)) return 0;
    if (!(guest::call(c, guest::rd<uint64_t>(vt + layout::kActorIsResident), actor) & 1)) return 0;
    const uint64_t own = guest::call(c, guest::rd<uint64_t>(vt + layout::kFollowPart), actor);
    const uint64_t view = own + layout::kBubbleView;
    if (!own || !guest::ok(view, layout::kBubbleSet + kLayers * layout::kBubbleSetSize)) return 0;
    return view;
}

inline bool read(::Ctx* c, uint64_t actor, State* out) {
    const uint64_t view = view_of(c, actor);
    if (!view) return false;
    State s;
    for (uint32_t i = 0; i < kLayers; ++i) {
        const uint64_t e = view + layout::kBubbleSet + i * layout::kBubbleSetSize;
        Layer& l = s.layer[i];
        l.flags = static_cast<uint8_t>(guest::rd<uint8_t>(e + layout::kBubbleSetFlags) & layout::kBubbleSetWireFlags);
        l.line = guest::rd<uint16_t>(e + layout::kBubbleSetLine);
        l.icon = guest::rd<uint8_t>(e + layout::kBubbleSetIcon);
        l.nature = guest::rd<uint8_t>(e + layout::kBubbleSetNature);
        l.arg_type = guest::rd<uint8_t>(e + layout::kBubbleSetArgType);
        l.arg_val = guest::rd<uint32_t>(e + layout::kBubbleSetArgVal);
        l.target = guest::rd<uint16_t>(e + layout::kBubbleSetTarget);
        if (!l.active()) l = Layer{};
    }
    *out = s;
    return true;
}

// Visitor only. Runs the game's own bubble setter on one layer; on clear also sets the dismissed bit just as the game's own
// visitor reader does.
inline bool apply(::Ctx* c, uint64_t base, uint64_t actor, uint32_t layer_idx, const Layer& l) {
    if (!base || !layout::kBubbleSetFn || layer_idx >= kLayers) return false;
    const uint64_t view = view_of(c, actor);
    if (!view) return false;
    const uint64_t sp = guest::scratch(c, 0x100);
    if (!guest::ok(sp, 0x40)) return false;
    const bool active = l.active();
    const uint16_t target = active ? l.target : party::empty_id(base);
    guest::wr<uint8_t>(sp + 0, active ? static_cast<uint8_t>(l.flags & 0x01u) : 0u);
    guest::wr<uint8_t>(sp + 8, active ? static_cast<uint8_t>((l.flags >> 1) & 0x01u) : 0u);
    guest::wr<uint8_t>(sp + 16, active ? static_cast<uint8_t>((l.flags >> 3) & 0x01u) : 0u);
    guest::wr<uint16_t>(sp + 32, target);
    guest::wr<uint64_t>(sp + 24, sp + 32);
    guest::call_n<8>(c, base + layout::kBubbleSetFn,
                     {view, 0u, active ? l.line : 0u, active ? l.icon : 0u, active ? l.nature : 0u, layer_idx,
                      active ? l.arg_type : 0xffu, active ? l.arg_val : 0u},
                     sp);
    if (!active) {
        const uint64_t e = view + layout::kBubbleSet + layer_idx * layout::kBubbleSetSize + layout::kBubbleSetFlags;
        guest::wr<uint8_t>(e, static_cast<uint8_t>(guest::rd<uint8_t>(e) | layout::kBubbleSetDismissed));
    }
    return true;
}

}  // namespace nxrt::games::pkp::world::bubbles
