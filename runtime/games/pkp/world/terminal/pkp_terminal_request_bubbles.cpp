// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: the bubble a creature shows for its request (pkp_terminal_request_bubbles.h).
#include "world/terminal/pkp_terminal_request_bubbles.h"

#include <array>
#include <map>
#include <set>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::terminal::request_bubbles {
namespace {

namespace L = layout;
using proto::kTag;

constexpr uint8_t kOffered = 2, kTaken = 3, kFulfilled = 4;
using States = std::array<uint8_t, L::kUniqueRequestCount + 1>;

// Game thread.
uint64_t g_base = 0;
bool g_known = false;
States g_states{};

bool read_states(States* out) {
    const uint64_t root = guest::deref(g_base + L::kSaveRoot), at = root + L::kSaveUniqueRequests;
    if (!root || !guest::ok(at, out->size() * 4)) return false;
    for (size_t id = 1; id < out->size(); ++id) (*out)[id] = guest::rd<uint8_t>(at + id * 4);
    return true;
}

// Where the creature with this number keeps its talk and request parts, or 0 when it is not here.
uint64_t parts(::Ctx* c, uint16_t actor_id) {
    const uint64_t a = actor_id ? residents::actor_by_id(g_base, actor_id) : 0;
    if (!a) return 0;
    const uint64_t vt = guest::rd<uint64_t>(a);
    if (!(guest::call(c, guest::rd<uint64_t>(vt + L::kActorIsResident), a) & 1)) return 0;
    return guest::call(c, guest::rd<uint64_t>(vt + L::kFollowPart), a);
}

// The request the creature has open: a taken one before an offered one, as the game offers none while another is open. 0: none.
uint8_t open_request(uint64_t manager, uint16_t actor_id, const States& now) {
    uint8_t offered = 0;
    for (size_t id = 1; id < now.size(); ++id) {
        if (guest::rd<uint16_t>(manager + id * L::kUniqueSlotSize) != actor_id) continue;
        if (now[id] == kTaken || now[id] == kFulfilled) return static_cast<uint8_t>(id);
        if (now[id] == kOffered && !offered) offered = static_cast<uint8_t>(id);
    }
    return offered;
}

uint16_t scene(uint64_t part) { return guest::rd<uint16_t>(part + L::kTalkBubbleScene); }

// The game's offer step only changes the bubble of a request that has a second one, which most do not: it expects the one the start of the
// offer put there. That start also moves the record and tells the game's lists, which is the server's part, so here only its bubble.
void show_offer(::Ctx* c, uint64_t part, uint8_t id) {
    if (!L::kBubbleShow) return;
    const uint64_t tables = guest::deref(g_base + L::kTables), root = guest::deref(g_base + L::kSaveRoot);
    const uint64_t none = guest::deref(g_base + L::kNoCreature);
    const uint64_t row = tables ? guest::table_lookup<2>(c, guest::rd<uint64_t>(tables + L::kUniqueRows), id) : 0;
    const uint64_t data = row ? guest::rd<uint64_t>(row + L::kUniqueRowData) : 0;
    if (!data || !root || !none) return;
    const auto valid = [](uint16_t s) { return s && s <= L::kTalkSceneMax; };
    uint16_t offer = guest::rd<uint16_t>(data + L::kUniqueRowOffer);
    const uint16_t other = guest::rd<uint16_t>(data + L::kUniqueRowOtherOffer);
    if (valid(other) && (guest::rd<uint8_t>(root + L::kSaveUniqueRequests + id * 4u + 3) & L::kUniqueOtherOffer)) offer = other;
    if (!valid(offer)) return;
    const uint64_t sp = guest::scratch(c), about = sp + 0x10;
    guest::wr<uint16_t>(about, guest::rd<uint16_t>(none));
    guest::call_n<6>(c, g_base + L::kBubbleShow, {part, offer, 0, L::kBubbleKindRequest, about, 0}, sp);
}

// The creature's bubble as its requests' records say now.
void refresh(::Ctx* c, uint64_t manager, uint16_t actor_id, const States& now) {
    const uint64_t own = parts(c, actor_id), part = own + L::kTalkPart;
    if (!own) {
        NXLOG_I(kTag, "request bubbles: creature 0x%x is not here: it gets its bubble when it is made", actor_id);
        return;
    }
    const uint16_t was = scene(part);
    guest::call(c, g_base + L::kBubbleClear, part, L::kBubbleKindRequest);
    // a request can put a bubble over a second creature too
    unsigned others = 0;
    std::map<uint32_t, uint16_t> here;
    residents::present(g_base, &here);
    for (const auto& [chara, id] : here) {
        const uint64_t at = id == actor_id ? 0 : parts(c, id), other = at + L::kTalkPart;
        if (!at || guest::rd<uint32_t>(other + L::kTalkBubbleKind) != L::kBubbleKindRequest ||
            guest::rd<uint16_t>(other + L::kTalkBubbleOwner) != actor_id)
            continue;
        guest::call(c, g_base + L::kBubbleClear, other, L::kBubbleKindRequest);
        ++others;
    }
    const uint8_t open = open_request(manager, actor_id, now), had = guest::rd<uint8_t>(own + L::kRequestPartId);
    *reinterpret_cast<uint8_t*>(own + L::kRequestPartId) = open;   // the offer step shows nothing for a creature without one
    if (open) guest::call(c, g_base + (now[open] == kOffered ? L::kRequestOfferBubble : L::kRequestTakenBubble), manager, manager + open * L::kUniqueSlotSize);
    if (open && now[open] == kOffered && !scene(part)) show_offer(c, part, open);
    NXLOG_I(kTag, "request bubbles: creature 0x%x: open request %u -> %u, scene %u -> %u, %u others cleared", actor_id, had, open, was, scene(part), others);
}

}  // namespace

void start(uint64_t base) {
    stop();
    g_base = base;
}

void stop() {
    g_base = 0;
    g_known = false;
}

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base || !L::kBubbleClear) return;
    States now{};
    if (!read_states(&now)) {
        g_known = false;
        return;
    }
    const States before = g_states;
    const bool compare = g_known && stage_up;   // while no world is up, only what the records say is kept
    g_states = now;
    g_known = true;
    if (!compare || now == before) return;
    const uint64_t manager = guest::deref(g_base + L::kUniqueManager);
    if (!manager || !guest::ok(manager, now.size() * L::kUniqueSlotSize)) return;
    std::set<uint16_t> creatures;   // each once, after all changes are known: one creature can have several requests
    for (size_t id = 1; id < now.size(); ++id) {
        if (now[id] == before[id]) continue;
        const uint16_t actor_id = guest::rd<uint16_t>(manager + id * L::kUniqueSlotSize);
        const bool here = actor_id && residents::actor_by_id(g_base, actor_id);
        NXLOG_I(kTag, "request bubbles: request %zu: %u -> %u, creature 0x%x%s", id, before[id], now[id], actor_id, here ? "" : " (none here)");
        if (here) creatures.insert(actor_id);
    }
    for (const uint16_t actor_id : creatures) refresh(c, manager, actor_id, now);
}

}  // namespace nxrt::games::pkp::world::terminal::request_bubbles
