// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: small states of the world as the game's own events (pkp_world_state_events.h).
#include "world/shared/pkp_world_state_events.h"

#include <iterator>

#include "core/pkp_guest.h"
#include "world/shared/pkp_world_game_event.h"

namespace nxrt::games::pkp::world::state_events {
namespace {

namespace L = layout;

struct Kind {
    uint8_t event;
    const char* name;
    uint64_t root, owner;    // *(main + root) + owner is the functions' first argument
    uint64_t write, read;    // write 0: the game has no function for it, see write_event
    uint8_t parts = 1;       // every part the game's writer knows. The host raises them one by one; here all go out together
    bool takes_row = true;
    uint8_t shown = 0xff;    // bytes for the log
};
// The kinds with one row first, then the polished objects.
constexpr Kind kKinds[] = {
    {L::kGameEventCampaigns, "running events", L::kCampaignManager, 0, L::kCampaignsWrite, L::kCampaignsRead, 7},
    {L::kGameEventOffering, "offering of the day", L::kSaveRoot, 0, 0, L::kOfferingRead},   // the reader finds the byte itself
    {L::kGameEventHoneyItems, "honey", L::kFieldMgr, L::kHoneyItems, L::kHoneyItemsWrite, L::kHoneyItemsRead},
    {L::kGameEventPartyTime, "party time", L::kFieldMgr, L::kPartyTime, L::kPartyTimeWrite, L::kPartyTimeRead},
    {L::kGameEventBrightness, "brightness", L::kFieldMgr, L::kBrightness, L::kBrightnessWrite, L::kBrightnessRead},
    {L::kGameEventHumidity, "humidity", L::kFieldMgr, L::kHumidity, L::kHumidityWrite, L::kHumidityRead},
    {L::kGameEventHome, "players' home", L::kSaveRoot, 0, L::kHomeEventWrite, L::kHomeEventRead},   // the functions find the save themselves
    {L::kGameEventHomeComfort, "comfort of the players' home", L::kFieldMgr, L::kHomeComfort, L::kHomeComfortWrite, L::kHomeComfortRead, 1, false,
     L::kHomeComfortShown},
    {L::kGameEventPolished, "polished object", L::kFieldMgr, L::kPolished, L::kPolishedWrite, L::kPolishedRead},
};
static_assert(std::size(kKinds) == kSingles + 1);

const Kind* kind(uint8_t event) {
    for (const Kind& k : kKinds)
        if (k.event == event) return L::kStateRows ? &k : nullptr;
    return nullptr;
}

uint64_t owner(uint64_t base, const Kind& k) {
    const uint64_t root = guest::deref(base + k.root);
    return root ? root + k.owner : 0;
}

}  // namespace

uint32_t rows(uint8_t event) { return !kind(event) ? 0 : event == L::kGameEventPolished ? L::kPolishedRows : L::kStateRows; }

const char* name(uint8_t event) {
    const Kind* k = kind(event);
    return k ? k->name : "?";
}

std::pair<uint8_t, uint16_t> at(uint32_t i) {
    return i < kSingles ? std::pair{kKinds[i].event, uint16_t{0}} : std::pair{L::kGameEventPolished, static_cast<uint16_t>(i - kSingles)};
}

uint32_t index(uint8_t event, uint32_t row) {
    const Kind* k = kind(event);
    return k ? static_cast<uint32_t>(k - kKinds) + row : 0;
}

bool write_event(::Ctx* c, uint64_t base, uint8_t event, uint16_t row, std::vector<uint8_t>* out) {
    const Kind* k = kind(event);
    const uint64_t list = k && row < rows(event) ? owner(base, *k) : 0;
    if (!list) return false;
    if (k->write) return game_event::write(c, base, {{k->write, list, k->takes_row}}, row, k->parts, out);
    // The offering's writer is a few lines inside the game's event switch and cannot be called: it sends this byte.
    if (!guest::ok(list + L::kSaveOffering, 1)) return false;
    out->assign(1, guest::rd<uint8_t>(list + L::kSaveOffering));
    return true;
}

bool read_event(::Ctx* c, uint64_t base, uint8_t event, uint16_t row, const std::vector<uint8_t>& bytes) {
    const Kind* k = kind(event);
    const uint64_t list = k && row < rows(event) ? owner(base, *k) : 0;
    return list && game_event::read(c, base, {{k->read, list, k->takes_row}}, row, k->parts, bytes);
}

std::string text(uint8_t event, const std::vector<uint8_t>& bytes) {
    const Kind* k = kind(event);
    constexpr char kHex[] = "0123456789abcdef";
    std::string s;
    size_t left = k ? k->shown : 0;
    for (const uint8_t b : bytes) {
        if (!left--) break;
        if (!s.empty()) s += ' ';
        s += kHex[b >> 4];
        s += kHex[b & 15];
    }
    return s;
}

}  // namespace nxrt::games::pkp::world::state_events
