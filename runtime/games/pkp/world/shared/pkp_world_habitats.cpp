// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: shaking grass, habitats, daily finds and buried items (pkp_world_habitats.h).
#include "world/shared/pkp_world_habitats.h"

#include <algorithm>
#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "world/shared/pkp_world_covers.h"
#include "world/shared/pkp_world_game_event.h"
#include "world/shared/pkp_world_shelves.h"
#include "world/shared/pkp_world_state_events.h"

namespace nxrt::games::pkp::world::habitats {
namespace {

namespace L = layout;

uint64_t arrivals(uint64_t base) { return L::kArrivalManager ? guest::deref(base + L::kArrivalManager) : 0; }
uint64_t manager(uint64_t base) { return L::kHabitatManager ? guest::deref(base + L::kHabitatManager) : 0; }
uint64_t finds(uint64_t base) {
    const uint64_t root = L::kColliderRoot ? guest::deref(base + L::kColliderRoot) : 0;
    return root ? root + L::kColliderTable : 0;
}
uint64_t buried(uint64_t base) {
    const uint64_t root = L::kBuriedRead ? guest::deref(base + L::kDigSpotRoot) : 0;
    return root ? root + L::kDigSpotManager : 0;
}
uint64_t room_manager(uint64_t base) { return L::kRoomEventRead ? guest::deref(base + L::kRoomManager) : 0; }
uint64_t contest(uint64_t base) {
    const uint64_t fm = L::kContestRead ? guest::deref(base + L::kFieldMgr) : 0;
    return fm ? fm + L::kContest : 0;
}
uint64_t trams(uint64_t base) {
    const uint64_t gs = L::kTramWrite ? guest::deref(base + L::kGameState) : 0;
    const uint64_t sub = gs ? guest::deref(gs + L::kTramGameStateOff) : 0;
    return sub ? sub + L::kTramMgrOff : 0;
}
uint64_t plants(uint64_t base) {
    const uint64_t env = L::kPlantRead ? guest::deref(base + L::kEnvironment) : 0;
    return env ? env + L::kPlantMgr : 0;
}
uint64_t placed(uint64_t base) {
    const uint64_t island = guest::deref(guest::deref(base + L::kIslandRoot));
    return island ? island + L::kPlacedHabitats : 0;
}

}  // namespace

uint32_t rows(uint8_t event) {
    return event == L::kGameEventArrival   ? L::kArrivalRows : event == L::kGameEventHabitat   ? L::kHabitatRows
         : event == L::kGameEventFind      ? L::kFindRows    : event == L::kGameEventBuried    ? L::kRelicCount
         : event == L::kGameEventCover     ? L::kCoverRows   : event == L::kGameEventRoom      ? L::kBuildingSaveCount
         : event == L::kGameEventShelf     ? L::kShelfRows   : event == L::kGameEventContest   ? L::kContestParts
         : event == L::kGameEventTram      ? L::kTramRows    : event == L::kGameEventPhotoSlot ? L::kPhotoSlotRows
         : event == L::kGameEventCenterLook ? L::kCenterLookRows
         : event == L::kGameEventPlant     ? L::kPlantRows   : state_events::rows(event);
}

const char* name(uint8_t event) {
    return event == L::kGameEventArrival   ? "shaking grass" : event == L::kGameEventHabitat   ? "habitat"
         : event == L::kGameEventFind      ? "daily find"    : event == L::kGameEventBuried    ? "buried item"
         : event == L::kGameEventCover     ? "rug or poster" : event == L::kGameEventRoom      ? "room of building"
         : event == L::kGameEventShelf     ? "thing in a shelf" : event == L::kGameEventContest ? "photo contest, part"
         : event == L::kGameEventTram      ? "handcar"       : event == L::kGameEventPhotoSlot ? "photo slot"
         : event == L::kGameEventCenterLook ? "look of the Pokemon Center"
         : event == L::kGameEventPlant     ? "planted seed"  : state_events::name(event);
}

bool ready(uint64_t base) { return base && arrivals(base) && manager(base) && placed(base); }

uint64_t find(uint64_t base, uint32_t row) {
    const uint64_t list = row < L::kFindRows ? finds(base) : 0;
    return list ? list + L::kFindFirst + uint64_t{row} * L::kFindSize : 0;
}

uint64_t find_save(uint64_t base, uint32_t row) {
    const uint64_t root = row < L::kFindRows ? guest::deref(base + L::kSaveRoot) : 0;
    if (!root) return 0;
    return root + (row < L::kFindFirstOfSecond ? L::kFindSaveFirst + uint64_t{row} * L::kFindSaveSize
                                               : L::kFindSaveSecond + uint64_t{row - L::kFindFirstOfSecond} * L::kFindSaveSize);
}

// The cell packed as the writer does it: 12 bits, 8 bits, 12 bits.
bool find_there(uint64_t base, uint32_t row) {
    const uint64_t a = find_save(base, row);
    return a && (guest::rd<uint16_t>(a) & 0xfff) && (guest::rd<uint16_t>(a + 2) & 0xff) && (guest::rd<uint16_t>(a + 4) & 0xfff);
}

uint32_t center_look(uint64_t base) {
    const uint64_t campaigns = L::kCampaignManager ? guest::deref(base + L::kCampaignManager) : 0;
    return campaigns ? guest::rd<uint8_t>(campaigns + L::kCampaignLook) : 0;
}

bool write_event(::Ctx* c, uint64_t base, uint8_t event, uint16_t row, uint8_t parts, std::vector<uint8_t>* out) {
    if (row >= rows(event) || !ready(base)) return false;
    if (state_events::rows(event)) return state_events::write_event(c, base, event, row, out);
    if (event == L::kGameEventCenterLook) {
        if (!guest::deref(base + L::kCampaignManager)) return false;
        out->assign(1, static_cast<uint8_t>(center_look(base)));
        return true;
    }
    if (event == L::kGameEventPhotoSlot) {
        const uint64_t root = guest::deref(base + L::kSaveRoot);
        const uint64_t src = root ? root + L::kPhotoSlots + L::kPhotoSlotInfoOff + uint64_t{row} * L::kPhotoSlotInfoSize : 0;
        if (!src || !guest::ok(src, L::kPhotoSlotInfoSize)) return false;
        out->resize(L::kPhotoSlotInfoSize);
        std::memcpy(out->data(), reinterpret_cast<const void*>(src), L::kPhotoSlotInfoSize);
        return true;
    }
    if (event == L::kGameEventCover) return covers::write_event(c, base, row, parts, out);
    if (event == L::kGameEventShelf) return shelves::write_event(c, base, row, parts, out);
    if (event == L::kGameEventContest)
        return contest(base) && game_event::write(c, base, {{L::kContestWrite, contest(base), false}}, 0, static_cast<uint8_t>(1u << row), out);
    if (event == L::kGameEventTram) return trams(base) && game_event::write(c, base, {{L::kTramWrite, trams(base)}}, row, parts, out);
    if (event == L::kGameEventPlant) return plants(base) && game_event::write(c, base, {{L::kPlantWrite, plants(base)}}, row, parts, out);
    if (event == L::kGameEventFind) return finds(base) && game_event::write(c, base, {{L::kFindWrite, finds(base)}}, row, parts, out);
    if (event == L::kGameEventBuried) return buried(base) && game_event::write(c, base, {{L::kBuriedWrite, buried(base)}}, row, parts, out);
    if (event == L::kGameEventRoom) return room_manager(base) && game_event::write(c, base, {{L::kRoomEventWrite, room_manager(base)}}, row, parts, out);
    if (event == L::kGameEventArrival) return game_event::write(c, base, {{L::kArrivalWrite, arrivals(base)}}, row, parts, out);
    return game_event::write(c, base, {{L::kPlacedHabitatWrite, placed(base)}, {L::kHabitatWrite, manager(base)}}, row, parts, out);
}

bool read_event(::Ctx* c, uint64_t base, uint8_t event, uint16_t row, uint8_t parts, const std::vector<uint8_t>& bytes) {
    if (row >= rows(event) || !ready(base)) return false;
    if (state_events::rows(event)) return state_events::read_event(c, base, event, row, bytes);
    if (event == L::kGameEventCenterLook) {
        const uint64_t campaigns = guest::deref(base + L::kCampaignManager), field = guest::deref(base + L::kFieldMgr);
        if (bytes.size() != 1 || !campaigns || !field) return false;
        guest::wr<uint8_t>(campaigns + L::kCampaignLook, bytes[0]);
        guest::call(c, base + L::kCenterDecorate, field + L::kWorldItemList);   // a Center made later asks for the look itself
        return true;
    }
    if (event == L::kGameEventPhotoSlot) {
        if (bytes.size() != L::kPhotoSlotInfoSize) return false;
        const uint64_t root = guest::deref(base + L::kSaveRoot);
        const uint64_t dst = root ? root + L::kPhotoSlots + L::kPhotoSlotInfoOff + uint64_t{row} * L::kPhotoSlotInfoSize : 0;
        if (!dst || !guest::ok(dst, L::kPhotoSlotInfoSize)) return false;
        if (std::memcmp(reinterpret_cast<const void*>(dst), bytes.data(), 24) != 0) {
            if (guest::ok(root + L::kPhotoSlots + L::kPhotoSlotValid + row, 1))
                guest::wr<uint8_t>(root + L::kPhotoSlots + L::kPhotoSlotValid + row, 0);
            if (const uint64_t rv = L::kRenderViewPhotoLoaded ? guest::deref(base + L::kRenderViewMgr) : 0;
                rv && guest::ok(rv + L::kRenderViewPhotoLoaded + row, 1))
                guest::wr<uint8_t>(rv + L::kRenderViewPhotoLoaded + row, 0);
        }
        std::memcpy(reinterpret_cast<void*>(dst), bytes.data(), L::kPhotoSlotInfoSize);
        return true;
    }
    if (event == L::kGameEventCover) return covers::read_event(c, base, row, parts, bytes);
    if (event == L::kGameEventShelf) return shelves::read_event(c, base, row, parts, bytes);
    if (event == L::kGameEventContest)
        return contest(base) && game_event::read(c, base, {{L::kContestRead, contest(base), false}}, 0, static_cast<uint8_t>(1u << row), bytes);
    if (event == L::kGameEventTram) return trams(base) && game_event::read(c, base, {{L::kTramRead, trams(base)}}, row, parts, bytes);
    if (event == L::kGameEventPlant) return plants(base) && game_event::read(c, base, {{L::kPlantRead, plants(base)}}, row, parts, bytes);
    if (event == L::kGameEventFind) return finds(base) && game_event::read(c, base, {{L::kFindRead, finds(base)}}, row, parts, bytes);
    if (event == L::kGameEventBuried) return buried(base) && game_event::read(c, base, {{L::kBuriedRead, buried(base)}}, row, parts, bytes);
    if (event == L::kGameEventRoom) return room_manager(base) && game_event::read(c, base, {{L::kRoomEventRead, room_manager(base)}}, row, parts, bytes);
    if (event == L::kGameEventArrival) return game_event::read(c, base, {{L::kArrivalRead, arrivals(base)}}, row, parts, bytes);
    return game_event::read(c, base, {{L::kPlacedHabitatRead, placed(base)}, {L::kHabitatRead, manager(base)}}, row, parts, bytes);
}

uint32_t rooms(uint64_t base) {
    const uint64_t list = room_manager(base);
    return list ? std::min(guest::rd<uint32_t>(list + L::kRoomList), L::kBuildingSaveCount) : 0;
}

Papers papers_here(uint64_t base) {
    Papers p;
    const uint64_t world = guest::deref(base + L::kWorld), root = guest::deref(base + L::kSaveRoot);
    const uint32_t room = world && root ? guest::rd<uint32_t>(world + L::kRoomInside) : 0;
    if (!room || room >= L::kHouseSaveCount) return p;
    p.room = room;
    for (uint32_t i = 0; i < L::kRoomPapers; ++i)
        p.on[i] = guest::rd<uint16_t>(root + L::kHouseSave + room * L::kHouseSaveSize + L::kHouseSavePapers + 2 * i);
    return p;
}

// The game's own reader of a house's record does the same for a visitor: it writes the record and the room.
bool show_papers(::Ctx* c, uint64_t base, const Papers& want, bool* changed) {
    *changed = false;
    if (!want.room) return true;
    const uint64_t list = guest::deref(base + L::kRoomManager), sp = guest::scratch(c, 0x200);
    const uint64_t room = list ? guest::call_n<2>(c, base + L::kRoomByNumber, {list, want.room}, sp) : 0;
    if (!room) return false;
    const uint64_t style = guest::rd<uint64_t>(guest::deref(room) + L::kRoomVtStyle);
    if (static_cast<int8_t>(guest::call_n<1>(c, style, {room}, sp)) <= 0) return true;
    for (uint32_t i = 0; i < L::kRoomPapers; ++i) *changed |= guest::rd<uint16_t>(room + L::kRoomPapersAt + 2 * i) != want.on[i];
    if (*changed) guest::call_n<1>(c, base + L::kRoomTakesPapers, {room}, sp);
    return true;
}

bool has_room(uint64_t base, uint32_t building) {
    const uint64_t list = room_manager(base);
    for (uint32_t i = 0, n = rooms(base); i < n; ++i) {
        const uint64_t room = guest::deref(list + L::kRoomList + 8 + 8 * uint64_t{i});
        if (room && guest::rd<uint8_t>(room + L::kRoomBuilding) == building) return true;
    }
    return false;
}

Arrival arrival(uint64_t base, uint32_t row) {
    Arrival a;
    const uint64_t root = guest::deref(base + L::kSaveRoot), list = arrivals(base);
    if (!root || !list || row >= L::kArrivalRows) return a;
    const uint64_t at = list + L::kArrivalFirst + uint64_t{row} * L::kArrivalSize;
    a.habitat = guest::rd<uint32_t>(at);
    a.creature = guest::rd<uint16_t>(at + L::kArrivalCreature);
    if (L::kArrivalAt)
        for (unsigned i = 0; i < 3; ++i) a.at[i] = guest::rd<float>(at + L::kArrivalAt + 4 * i);
    if (L::kArrivalMarkA) {
        a.marks[0] = guest::rd<uint8_t>(at + L::kArrivalMarkA);
        a.marks[1] = guest::rd<uint8_t>(at + L::kArrivalMarkB);
        a.marks[2] = guest::rd<uint8_t>(at + L::kArrivalMarkC);
    }
    if (a.habitat <= L::kHabitatRows)
        for (unsigned i = 0; i < 3; ++i)
            a.cell[i] = guest::rd<uint16_t>(root + L::kHabitatRecords + uint64_t{a.habitat} * L::kHabitatRecordSize + L::kHabitatRecordCell + 2 * i);
    return a;
}

Find daily_find(uint64_t base, uint32_t row) {
    Find f;
    const uint64_t at = find_save(base, row);
    if (!at) return f;
    for (unsigned i = 0; i < 3; ++i) f.cell[i] = guest::rd<uint16_t>(at + 2 * i);
    f.item = guest::rd<uint16_t>(at + 6);
    return f;
}

Buried buried_item(uint64_t base, uint32_t row) {
    Buried b;
    const uint64_t list = row < L::kRelicCount ? buried(base) : 0;
    if (!list) return b;
    const uint64_t at = list + uint64_t{row} * L::kRelicSize;
    b.there = guest::rd<uint8_t>(at + L::kRelicValid) != 0;
    b.glows = guest::rd<uint16_t>(at + L::kRelicGlow) < L::kGlowNone;
    b.relic = guest::rd<uint8_t>(at + L::kRelicRare) != 0;
    b.started = guest::rd<uint8_t>(at + L::kRelicStarted) != 0;
    for (unsigned i = 0; i < 3; ++i) b.cell[i] = guest::rd<uint16_t>(at + L::kRelicCell + 2 * i);
    return b;
}

uint32_t clear_found_spots(::Ctx* c, uint64_t base) {
    const uint64_t dug = buried(base), root = base ? guest::deref(base + L::kSaveRoot) : 0;
    if (!dug || !root || !L::kSpotFound || !L::kGlowKill) return 0;
    if (!guest::ok(dug + L::kSpots, uint64_t{L::kSpotCount} * L::kSpotSize) ||
        !guest::ok(root + L::kSpotFound, (L::kSpotCount >> 3) + 1))
        return 0;
    uint32_t cleared = 0;
    for (uint32_t id = 1; id <= L::kSpotCount; ++id) {
        const uint8_t bits = guest::rd<uint8_t>(root + L::kSpotFound + (id >> 3));
        if (!(bits & (1u << (id & 7)))) continue;
        const uint64_t at = dug + L::kSpots + uint64_t{id - 1} * L::kSpotSize;
        const uint8_t valid = guest::rd<uint8_t>(at + L::kSpotValid);
        const uint16_t handle = guest::rd<uint16_t>(at + L::kSpotGlow);
        if (!valid && handle >= L::kGlowNone) continue;
        guest::wr<uint16_t>(at, 0);
        if (handle < L::kGlowNone) {
            guest::call_nf<1, 1>(c, base + L::kGlowKill, {at + L::kSpotGlow}, {0.0f}, nullptr, guest::scratch(c, 0x200));
            guest::wr<uint16_t>(at + L::kSpotGlow, L::kGlowNone);
        }
        guest::wr<uint8_t>(at + L::kSpotStage, 0);
        guest::wr<uint16_t>(at + L::kSpotKey, 0);
        guest::wr<uint8_t>(at + L::kSpotValid, 0);
        cleared |= 1u << (id - 1);
    }
    return cleared;
}

std::vector<uint8_t> handcar_rows(uint64_t base) {
    const uint64_t rows = trams(base);
    const size_t size = L::kTramRows * L::kTramRowSize;
    if (!rows || !guest::ok(rows, size)) return {};
    const auto* const p = reinterpret_cast<const uint8_t*>(rows);
    return {p, p + size};
}

Summary summary(uint64_t base) {
    Summary s;
    const uint64_t root = guest::deref(base + L::kSaveRoot), list = arrivals(base);
    if (!root || !list) return s;
    uint32_t h = 2166136261u;
    const auto mix = [&h](uint32_t v) { h = (h ^ v) * 16777619u; };
    for (uint32_t n = 1; n <= L::kHabitatRows; ++n) {
        const uint64_t a = root + L::kHabitatRecords + uint64_t{n} * L::kHabitatRecordSize;
        const uint16_t id = guest::rd<uint16_t>(a + L::kHabitatRecordId);
        if (!id || id >= L::kHabitatMax) continue;
        ++s.habitats;
        mix(n);
        mix(id);
        for (unsigned i = 0; i < 3; ++i) mix(guest::rd<uint16_t>(a + L::kHabitatRecordCell + 2 * i));
    }
    for (uint32_t row = 0; row < L::kArrivalRows; ++row) {
        const uint16_t creature = guest::rd<uint16_t>(list + L::kArrivalFirst + uint64_t{row} * L::kArrivalSize + L::kArrivalCreature);
        if (!creature) continue;
        ++s.arrivals;
        mix(row);
        mix(creature);
    }
    for (uint32_t row = 0; row < L::kFindRows; ++row) {
        if (!find_there(base, row)) continue;
        const uint64_t a = find_save(base, row), f = find(base, row);
        ++s.finds;
        s.shown += f && guest::rd<uint16_t>(f + L::kFindShown);
        mix(row);
        for (unsigned i = 0; i < 3; ++i) mix(guest::rd<uint16_t>(a + 2 * i));
    }
    for (uint32_t row = 0; row < L::kRelicCount; ++row) {
        const Buried b = buried_item(base, row);
        s.buried += b.there;
        s.glowing += b.there && b.glows;
    }
    const uint64_t dug = buried(base), gm = guest::deref(base + L::kGameState);
    for (uint32_t i = 0; dug && gm && i < L::kSpotCount; ++i) {
        const uint64_t at = dug + L::kSpots + uint64_t{i} * L::kSpotSize;
        s.spots += guest::rd<uint8_t>(at + L::kSpotValid) && guest::rd<uint8_t>(at + L::kSpotStage) == guest::rd<uint8_t>(gm + L::kStateStage);
    }
    s.hash = h;
    return s;
}

}  // namespace nxrt::games::pkp::world::habitats
