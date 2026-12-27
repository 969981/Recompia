// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the log of the game's timed events (pkp_world_campaigns.h).
#include "world/server/pkp_world_campaigns.h"

#include <array>
#include <cmath>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_tables.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::server::campaigns {
namespace {

namespace L = layout;
using proto::kTag;

// What the log line of an event says. A change of it is worth a new line; where the visitor walks is not.
struct State {
    bool runs = false, made = false, parked = false, hidden = false, area_open = false, here = false, spot = false;
    uint8_t center = 0;   // 0 none, 1 there, 2 finished
    uint8_t history = 0, history_area = 0, mode = 0;
    bool operator==(const State&) const = default;
};
constexpr uint32_t kRows = 16;
static_assert(L::kCampaignRows <= kRows);
std::array<State, kRows> g_last;
uint32_t g_date = 0, g_lines = 0;
bool g_all = true;

uint8_t center(::Ctx* c, uint64_t base, uint64_t sp) {
    const uint64_t list = guest::deref(base + L::kRoomManager);
    const uint64_t building = list ? guest::call_n<1>(c, base + L::kCampaignCenter, {list}, sp) : 0;
    if (!building) return 0;
    const auto asks = [&](uint64_t entry) { return (guest::call_n<1>(c, guest::rd<uint64_t>(guest::deref(building) + entry), {building}, sp) & 1) != 0; };
    return asks(L::kCampaignCenterDone) && asks(L::kCampaignCenterReady) ? 2 : 1;
}

const char* why(const State& s) {
    if (!s.made) return !s.area_open ? "not made: events have no visitor in this area, or the area is not open yet"
                      : !s.here     ? "not made: the creature lives in another area"
                                    : "not made, and the area and the creature do not stop it";
    if (s.hidden) return s.center == 2 ? "kept out of sight, though the Pokemon Center is finished" : "kept out of sight: this area has no finished Pokemon Center";
    if (s.parked) return s.spot ? "waits off the map, nothing keeps it there" : "waits off the map: the game finds no spot for it here";
    return "is out";
}

}  // namespace

void area_changed() { g_all = true; }

void game_second(::Ctx* c, uint64_t base) {
    if constexpr (L::kCampaignRows == 0) return;
    const uint64_t manager = guest::deref(base + L::kCampaignManager), root = guest::deref(base + L::kSaveRoot), gs = guest::deref(base + L::kGameState);
    if (!manager || !root || !gs) return;
    const uint32_t date = guest::rd<uint32_t>(root + L::kWorldDate);
    const uint32_t active = guest::rd<uint16_t>(manager + L::kCampaignActive);
    const uint8_t area = guest::rd<uint8_t>(gs + L::kStateStage);
    const bool all = g_all || date != g_date;
    // A campaign can release the counter without an area change.
    {
        static bool last_skip = false, last_open = false;
        static uint32_t last_look = 0;
        const uint32_t look = guest::rd<uint8_t>(manager + L::kCampaignLook);
        const uint64_t sp = guest::scratch(c, 0x400);
        const bool skip_search = guest::call_n<1>(c, base + L::kCampaignSkipCenterSearch, {manager}, sp) & 1;
        const bool indoor_open = guest::call_n<4>(c, base + L::kCampaignAreaOpen, {manager, area, 0, 1}, sp) & 1;
        if (all || skip_search != last_skip || indoor_open != last_open || look != last_look)
            NXLOG_I(kTag, "events: area %u, active 0x%x, shop skip Center search %d, indoor area open %d, Center looks like event %u",
                    area, active, skip_search, indoor_open, look);
        last_look = look;
        last_skip = skip_search;
        last_open = indoor_open;
    }
    g_all = false;
    g_date = date;
    if (all)
        NXLOG_I(kTag, "events: area %u, date %u-%02u-%02u: the game's running events are 0x%x (bit = row of its table)", area, date & 0xffff,
                date >> 16 & 0xff, date >> 24, active);
    for (uint32_t row = 1; row < L::kCampaignRows; ++row) {
        State s;
        s.runs = active >> row & 1;
        const uint64_t found = s.runs ? tables::row(c, base, L::kCampaignTable, row) : 0, entry = found ? guest::deref(found + 8) : 0;
        const uint16_t creature = entry ? guest::rd<uint16_t>(entry + L::kCampaignCreature) : 0;
        const uint32_t chara = creature + L::kCampaignChara;
        const uint64_t sp = guest::scratch(c, 0x400), out = sp + 0x200;
        float pos[3] = {};
        if (creature && chara < L::kCharaCount) {
            const uint64_t history = root + L::kSaveCampaignHistory + row * L::kCampaignHistorySize;
            s.history = guest::rd<uint8_t>(history);
            s.history_area = guest::rd<uint8_t>(history + L::kCampaignHistoryArea);
            s.mode = guest::rd<uint8_t>(root + L::kAiState + chara * L::kAiStateSize + L::kAiStateMode);
            s.area_open = guest::call_n<4>(c, base + L::kCampaignAreaOpen, {manager, area, 0, 0}, sp) & 1;
            guest::wr<uint8_t>(out, 0);
            s.here = guest::call_n<3>(c, base + L::kCampaignCreatureHere, {chara, area, out}, sp) & 1;
            s.hidden = guest::call_n<1>(c, base + L::kCampaignHidden, {0}, sp) & 1;
            s.center = center(c, base, sp);
            for (uint64_t at = 0; at < 0x20; at += 8) guest::wr<uint64_t>(out + at, 0);
            s.spot = guest::call_n<3>(c, base + L::kCampaignSpot, {0, out, out + 0x10}, sp) & 1;
            if (const uint64_t actor = residents::actor_of(base, chara)) {
                s.made = true;
                for (unsigned i = 0; i < 3; ++i) pos[i] = guest::rd<float>(actor + L::kPosition + 4 * i);
                s.parked = std::fabs(pos[0] - 96850.f) < 1.f && std::fabs(pos[2] - 96850.f) < 1.f;
            }
        }
        const State was = g_last[row];
        g_last[row] = s;
        if (s == was && !(all && s.runs)) continue;
        if (!all && ++g_lines > 200 && g_lines % 50) continue;   // every area start and new date is logged
        if (!s.runs) {
            NXLOG_I(kTag, "events: event %u is over", row);
        } else if (!creature) {
            NXLOG_I(kTag, "events: event %u runs; it has no visitor", row);
        } else {
            NXLOG_I(kTag, "events: event %u runs from %u-%02u %02u:%02u to %u-%02u %02u:%02u: its visitor, creature %u, %s. At %.0f %.0f %.0f, met %d "
                          "(record 0x%x, area %u), what it does %u, Pokemon Center %s, area open %d, may be here %d, has a spot %d",
                    row, guest::rd<uint8_t>(entry + L::kCampaignStartMonth), guest::rd<uint8_t>(entry + L::kCampaignStartDay),
                    guest::rd<uint8_t>(entry + L::kCampaignStartHour), guest::rd<uint8_t>(entry + L::kCampaignStartMinute),
                    guest::rd<uint8_t>(entry + L::kCampaignEndMonth), guest::rd<uint8_t>(entry + L::kCampaignEndDay),
                    guest::rd<uint8_t>(entry + L::kCampaignEndHour), guest::rd<uint8_t>(entry + L::kCampaignEndMinute), creature, why(s), pos[0], pos[1],
                    pos[2], s.history & 1, s.history, s.history_area, s.mode, s.center == 2 ? "finished" : s.center ? "not finished" : "none", s.area_open,
                    s.here, s.spot);
        }
    }
}

}  // namespace nxrt::games::pkp::world::server::campaigns
