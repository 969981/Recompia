// SPDX-License-Identifier: GPL-3.0-or-later
// World server protocol: the name or look a player chose, and the character a player brings from the first online co-op
// (pkp_world_proto.h). Character = str name, str look (raw bytes). CarryOver = u8 found, then (found = Yes) str member, str name,
// str look, u32 money, kBagSlots x {u32 item word, u8 count}. CarryResult = u8 outcome, str name, u8 flags, u32 coins over, u8 locked.
#include <algorithm>

#include "core/pkp_layout.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::proto {

std::vector<uint8_t> encode(const Character& m) {
    Writer w;
    w.str(m.name).str(std::string(m.look.begin(), m.look.end())).u32(m.picture);
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, Character* m, std::string* why) {
    Reader r(body, n);
    m->name = r.str();
    const std::string look = r.str();
    m->look.assign(look.begin(), look.end());
    m->picture = r.u32();
    const bool sizes = m->name.size() <= kMaxNameBytes && (look.empty() || look.size() == layout::kLookBytes);
    if (r.done() && sizes && !(m->name.empty() && look.empty() && !m->picture)) return true;
    if (why) *why = "Character does not parse, is empty, or its name or look has a wrong length";
    return false;
}

bool valid_v2_id(const std::string& s) {
    const auto ok = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_'; };
    return !s.empty() && s.size() <= kMaxV2Id && std::all_of(s.begin(), s.end(), ok);
}

std::vector<uint8_t> encode(const CarryOver& m) {
    Writer w;
    w.u8(m.found);
    if (m.found != CarryOver::Yes) return std::move(w.b);
    w.str(m.member).str(m.name).str(std::string(m.look.begin(), m.look.end())).u32(m.money);
    for (size_t i = 0; i < kBagSlots; ++i) {
        const BagSlot s = i < m.bag.size() ? m.bag[i] : BagSlot{};
        w.u32(s.item).u8(s.count);
    }
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, CarryOver* m, std::string* why) {
    Reader r(body, n);
    const uint8_t found = r.u8();
    bool sizes = found <= CarryOver::Yes;
    m->found = static_cast<CarryOver::Found>(sizes ? found : 0);
    if (m->found == CarryOver::Yes) {
        m->member = r.str();
        m->name = r.str();
        const std::string look = r.str();
        m->look.assign(look.begin(), look.end());
        m->money = r.u32();
        m->bag.resize(kBagSlots);
        for (BagSlot& s : m->bag) {
            s.item = r.u32();
            s.count = r.u8();
        }
        sizes = valid_v2_id(m->member) && m->name.size() <= kMaxNameBytes && (look.empty() || look.size() == layout::kLookBytes) &&
                m->money <= layout::kMoneyMax;
    }
    if (r.done() && sizes) return true;
    if (why) *why = "CarryOver does not parse, or a part of it has a wrong length";
    return false;
}

std::vector<uint8_t> encode(const CarryResult& m) {
    Writer w;
    w.u8(m.outcome).str(m.name).u8(m.flags).u32(m.coins_over).u8(m.locked);
    return std::move(w.b);
}

bool decode(const uint8_t* body, size_t n, CarryResult* m, std::string* why) {
    Reader r(body, n);
    const uint8_t outcome = r.u8();
    m->outcome = static_cast<CarryResult::Outcome>(outcome);
    m->name = r.str();
    m->flags = r.u8();
    m->coins_over = r.u32();
    m->locked = r.u8();
    if (r.done() && outcome <= CarryResult::Failed) return true;
    if (why) *why = "CarryResult does not parse";
    return false;
}

}  // namespace nxrt::games::pkp::world::proto
