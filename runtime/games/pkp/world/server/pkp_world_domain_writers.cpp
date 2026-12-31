// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the world-state domains' writers, logged (pkp_world_domain_writers.h).
#include "world/server/pkp_world_domain_writers.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>

#include "core/pkp_game_version.h"
#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_domains.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_residents.h"
#include "world/shared/pkp_world_trip.h"

namespace nxrt::games::pkp::world::server::domain_writers {
namespace {

using proto::kTag;
namespace L = layout;

uint64_t g_base = 0;
domains::Ticker g_ticker("server");
uint64_t g_recompute = 0, g_batch = 0, g_homes = 0, g_detects = 0, g_found = 0, g_scenes = 0, g_dex = 0, g_dex_scenes = 0, g_recipes = 0;
uint64_t g_comfort_placed = 0;

uint32_t g_dex_load = UINT32_MAX;

// Seconds after an area is up at which its creatures are counted: soon, and again once the first player's arrival has filled it.
constexpr double kTownLooks[] = {15.0, 120.0};
uint32_t g_town_load = UINT32_MAX;
size_t g_town_look = 0;
double g_town_since = 0;

bool due(uint64_t n) { return n <= kLogFirst || n % kLogEvery == 0; }
uint64_t root() { return guest::deref(g_base + L::kSaveRoot); }
unsigned long long from(::Ctx* c) { return static_cast<unsigned long long>(c->x[30] - g_base); }

int on_comfort_placed(::Ctx* c, uint64_t, void*) {
    if (due(++g_comfort_placed)) {
        int16_t cell[3] = {};
        const bool have_cell = c->x[2] && guest::ok(c->x[2], 6);
        if (have_cell) {
            cell[0] = guest::rd<int16_t>(c->x[2]);
            cell[1] = guest::rd<int16_t>(c->x[2] + 2);
            cell[2] = guest::rd<int16_t>(c->x[2] + 4);
        }
        const uint16_t who = c->x[4] && guest::ok(c->x[4], 2) ? guest::rd<uint16_t>(c->x[4]) : 0xffffu;
        const uint64_t gs = guest::deref(g_base + L::kGameState);
        const uint32_t kind = gs && guest::ok(gs + L::kStateWorldKind, 4) ? guest::rd<uint32_t>(gs + L::kStateWorldKind) : 0xffffffffu;
        NXLOG_I(kTag, "domains: comfort part placed: part=%u cell=(%d,%d,%d) placed=%u flag=%u actor=0x%04x world_kind=%u (from 0x%llx; run %llu)",
                unsigned(c->x[1] & 0xffffu), int(cell[0]), int(cell[1]), int(cell[2]), unsigned(c->x[3] & 1u), unsigned(c->x[5] & 1u),
                unsigned(who), kind, from(c), static_cast<unsigned long long>(g_comfort_placed));
    }
    return 0;
}

int on_recompute(::Ctx* c, uint64_t, void*) {
    if (due(++g_recompute))
        NXLOG_I(kTag, "domains: habitat / home recompute runs (from 0x%llx; run %llu, population batches so far %llu)", from(c),
                static_cast<unsigned long long>(g_recompute), static_cast<unsigned long long>(g_batch));
    return 0;
}

int on_batch(::Ctx*, uint64_t, void*) {
    ++g_batch;
    return 0;
}

int on_home(::Ctx* c, uint64_t, void*) {
    if (!due(++g_homes)) return 0;
    const uint32_t chara = static_cast<uint32_t>(c->x[0]);
    const uint64_t r = root();
    unsigned type = 0, house = 0, stage = 0;
    if (r && chara < L::kHomeCount) {
        const uint64_t rec = r + L::kSaveHome + uint64_t{chara} * L::kHomeSize;
        type = guest::rd<uint8_t>(rec + L::kHomeKind);
        house = guest::rd<uint16_t>(rec + L::kHomeHouse);
        stage = guest::rd<uint8_t>(rec + L::kHomeStage);
    }
    NXLOG_I(kTag, "domains: home of creature %u set: type %u, house %u, stage %u (was type %u, house %u, stage %u; from 0x%llx; write %llu)",
            chara, static_cast<unsigned>(c->x[1] & 0xff), static_cast<unsigned>(c->x[2] & 0xffff), static_cast<unsigned>(c->x[3] & 0xff), type,
            house, stage, from(c), static_cast<unsigned long long>(g_homes));
    return 0;
}

int on_detect(::Ctx* c, uint64_t, void*) {
    if (due(++g_detects))
        NXLOG_I(kTag, "domains: placed habitat %u detected (w1 %u; from 0x%llx; detection %llu)", static_cast<unsigned>(c->x[2] & 0xffff),
                static_cast<unsigned>(c->x[1] & 0xffff), from(c), static_cast<unsigned long long>(g_detects));
    return 0;
}

int on_found(::Ctx* c, uint64_t, void*) {
    if (!due(++g_found)) return 0;
    const uint32_t hab = static_cast<uint32_t>(c->x[0] & 0xffff);
    const uint64_t r = root();
    const int was = r && hab < L::kHabitatMax ? guest::rd<uint8_t>(r + L::kHabitatHistory + uint64_t{hab} * L::kHabitatHistorySize) : -1;
    NXLOG_I(kTag, "domains: habitat %u found (%s, history byte 0x%x; from 0x%llx; find %llu)", hab, was >= 0 && (was & 1) ? "known" : "new",
            was, from(c), static_cast<unsigned long long>(g_found));
    return 0;
}

int on_habitat_scene(::Ctx* c, uint64_t, void*) {
    if (due(++g_scenes))
        NXLOG_I(kTag, "domains: \"new habitat\" scene queued on the server (slot %u, habitat %u, placed %u, flag %u; from 0x%llx): each player's own "
                      "game shows its player's finds",
                static_cast<unsigned>(c->x[0] & 0xff), static_cast<unsigned>(c->x[1] & 0xffff), static_cast<unsigned>(c->x[2] & 0xffff),
                static_cast<unsigned>(c->x[3] & 0xff), from(c));
    return 0;
}

int on_dex(::Ctx* c, uint64_t, void* user) {
    if (due(++g_dex))
        NXLOG_I(kTag, "domains: dex bit %u of creature %u set (force %u, from 0x%llx; dex write %llu)",
                static_cast<unsigned>(reinterpret_cast<uintptr_t>(user)), static_cast<unsigned>(c->x[0] & 0xffff),
                static_cast<unsigned>(c->x[1] & 0xff), from(c), static_cast<unsigned long long>(g_dex));
    return 0;
}

int on_dex_scene(::Ctx* c, uint64_t, void*) {
    const uint16_t actor = guest::ok(c->x[1], 2) ? guest::rd<uint16_t>(c->x[1]) : 0;
    if (due(++g_dex_scenes))
        NXLOG_I(kTag, "domains: \"registered\" scene queued on the server (slot %u, actor 0x%x; from 0x%llx): no client plays it",
                static_cast<unsigned>(c->x[0] & 0xff), actor, from(c));
    return 0;
}

int on_recipe(::Ctx* c, uint64_t, void*) {
    if (!due(++g_recipes)) return 0;
    const uint32_t id = static_cast<uint32_t>(c->x[1] & 0xffff);
    const uint64_t r = root();
    const int flags = r && id <= L::kRecipeMax ? guest::rd<uint8_t>(r + L::kSaveRecipes + uint64_t{id} * L::kRecipeSize + L::kRecipeFlags) : -1;
    NXLOG_I(kTag, "domains: recipe %u learn (%s, quiet %u; player 0x%llx; from 0x%llx; learn %llu)", id,
            flags < 0 ? "id out of range" : (flags & L::kRecipeKnown) ? "known already" : "new", static_cast<unsigned>(c->x[2] & 0xff),
            static_cast<unsigned long long>(c->x[0]), from(c), static_cast<unsigned long long>(g_recipes));
    return 0;
}

void log_town(double after) {
    if constexpr (kGameBuild >= 300) {
        const uint64_t town = guest::deref(g_base + L::kArrivalManager), pm = players::manager(g_base), r = root();
        if (!pm || !r || !guest::ok(town, L::kArrivalLargeTown + 1)) return;
        unsigned all = 0, counted = 0;
        for (uint64_t i = 0; i < L::kManagerKind2Count; ++i) {
            const uint64_t a = guest::deref(pm + L::kManagerKind2 + 8 * i);
            if (!guest::ok(a, L::kActorOffEdgeFlags + 4)) continue;
            ++all;
            counted += (guest::rd<uint32_t>(a + L::kActorOffEdgeFlags) >> L::kCreatureCountsBit) & 1;
        }
        const int area = trip::stage(g_base);
        unsigned homes = 0;
        for (uint32_t i = 0; i < L::kHomeCount; ++i) {
            const uint64_t rec = r + L::kSaveHome + uint64_t{i} * L::kHomeSize;
            homes += guest::rd<uint8_t>(rec + L::kHomeKind) != 0 && guest::rd<uint8_t>(rec + L::kHomeStage) == area;
        }
        NXLOG_I(kTag, "domains: town size, area %d, %.0f s after it came up: the game chose the %s limit, the save alone %s; %u creatures here, "
                      "%u of them count for the limit; %u have their home in this area",
                area, after, guest::rd<uint8_t>(town + L::kArrivalLargeTown) ? "larger (50)" : "smaller (25)",
                (guest::rd<uint8_t>(r + L::kStoryFlagsEnd) & 1) ? "would give the larger" : "would not", all, counted, homes);
    }
}

void watch_town(double now_s) {
    if (g_town_load != trip::area_loads()) {
        g_town_load = trip::area_loads();
        g_town_look = 0;
        g_town_since = now_s;
    }
    if (g_town_look >= std::size(kTownLooks) || now_s - g_town_since < kTownLooks[g_town_look]) return;
    ++g_town_look;
    log_town(now_s - g_town_since);
}

// Worlds that lost a creature's befriended dex bit stay grey in the Pokedex because the game only sets bit 0 during the meet talk.
// Fill any missing bit 0 (and bit 1, seen, so the native bit0=>bit1 invariant holds) through the game's own setters (force=0 skips entries
// without a dex number, entries already set, and suppressed rows, and never raises a popup or stamp). Only off Cloud Island when an area is up.
// m_FriendOwn is indexed by chara = data_id + kSpawnCharaBias (4), whereas kCharaCreature (0x2ac7ec) takes data_id (1..1023).
void sync_befriended_dex(::Ctx* c) {
    if (!L::kCharaCreature || !L::kDexSetters[0] || !g_base) return;
    if (guest::call(c, g_base + L::kCloudIsland, 0) & 1) return;
    const uint64_t r = root();
    if (!r || !guest::ok(r + L::kFriendOwn, uint64_t{L::kFriendCount} * L::kFriendSize)) return;
    using UserId = std::array<uint64_t, 2>;
    const UserId null_id = guest::rd<UserId>(g_base + L::kNullUserId);
    std::array<bool, 1024> tried{};
    constexpr unsigned kSampleMax = 8;
    unsigned filled = 0;
    std::string sample;
    for (uint32_t data_id = 1; data_id < 1024 && data_id + L::kSpawnCharaBias < L::kFriendCount; ++data_id) {
        const uint32_t chara = data_id + L::kSpawnCharaBias;
        UserId parents{};
        if (!guest::read(r + L::kFriendOwn + uint64_t{chara} * L::kFriendSize + L::kFriendParents, parents) || parents == null_id) continue;
        const uint32_t creature = static_cast<uint32_t>(guest::call(c, g_base + L::kCharaCreature, data_id) & 0xffff);
        if (!creature || creature >= tried.size() || tried[creature]) continue;
        tried[creature] = true;
        const bool set = (guest::call(c, g_base + L::kDexSetters[0], creature, 0) & 1) != 0;
        if (!set) continue;
        if (L::kDexSetters[1]) guest::call(c, g_base + L::kDexSetters[1], creature, 0);
        if (filled < kSampleMax) {
            if (!sample.empty()) sample += ", ";
            char buf[16];
            std::snprintf(buf, sizeof buf, "%u", creature);
            sample += buf;
        }
        ++filled;
    }
    if (filled)
        NXLOG_I(kTag, "domains: dex: set the missing befriended bit for %u creatures (%s%s)", filled, sample.c_str(),
                filled > kSampleMax ? ", ..." : "");
}

// Clear bogus bit-0 (befriended) marks written by 0.28.9's off-by-4 sync_befriended_dex (#1709).
// Provably safe: every native caller of kDexSetters[0] (0x3f5614 and 0x4d2e28) sets bit 1 (seen) alongside bit 0, whereas 0.28.9 called
// only kDexSetters[0]. Thus (byte & 0x03) == 0x01 cannot come from native play. Runs right before sync_befriended_dex so any real friend
// that somehow lacked bit 1 is immediately restored with both bits. Preserves bit 3 (hinted) and leaves (byte & 0x03) == 0x03 untouched.
void clear_unseen_befriended_dex(::Ctx* c) {
    if (!L::kDexHistory || !g_base) return;
    if (guest::call(c, g_base + L::kCloudIsland, 0) & 1) return;
    const uint64_t r = root();
    if (!r || !guest::ok(r + L::kDexHistory, L::kDexHistoryCount)) return;
    constexpr unsigned kSampleMax = 8;
    unsigned cleared = 0;
    std::string sample;
    for (uint32_t dex = 1; dex < L::kDexHistoryCount; ++dex) {
        const uint64_t addr = r + L::kDexHistory + dex;
        const uint8_t b = guest::rd<uint8_t>(addr);
        if ((b & 0x03u) != 0x01u) continue;
        guest::wr<uint8_t>(addr, static_cast<uint8_t>(b & ~0x01u));
        if (cleared < kSampleMax) {
            if (!sample.empty()) sample += ", ";
            char buf[16];
            std::snprintf(buf, sizeof buf, "%u", dex);
            sample += buf;
        }
        ++cleared;
    }
    if (cleared)
        NXLOG_I(kTag, "domains: dex: cleared %u unseen befriended bit-0 marks from 0.28.9 (%s%s)", cleared, sample.c_str(),
                cleared > kSampleMax ? ", ..." : "");
}

// Worlds stuck before patch 173 have all 8 Eeveelutions befriended, save+0x75f7d0 cleared to 0, and finale 3975 (0xf87) never run
// (save+0x6ed4b9 bit 2 still 0). Restore save+0x75f7d0 to 0xf86 (3974, Sylveon) and queue it on live Eevee (chara 27) via the game's
// own kBubbleClear + kTalkBubbleAdd (callback 0x76 -> 0x4f91a0, kind 3), just like 0x51dc40 does. Talking to Eevee then runs 0x4f91a0
// (with patch 173), which queues finale 3975; completing 3975 runs 0x4f951c and sets 0x6ed4b9 bit 2 so nothing repeats.
void recover_eevee_friends(::Ctx* c) {
    if (!L::kEeveeFinaleFlag || !L::kEeveePendingTalk || !L::kBubbleClear || !L::kTalkBubbleAdd || !g_base) return;
    if (guest::call(c, g_base + L::kCloudIsland, 0) & 1) return;
    const uint64_t r = root();
    if (!r || !guest::ok(r + L::kFriendOwn, uint64_t{L::kFriendCount} * L::kFriendSize)) return;
    if (!guest::ok(r + L::kEeveeFinaleFlag, 1) || !guest::ok(r + L::kEeveePendingTalk, 2)) return;
    if ((guest::rd<uint8_t>(r + L::kEeveeFinaleFlag) & 0x04u) != 0) return;   // finale 3975 already completed (0x4f951c)
    if (guest::rd<uint16_t>(r + L::kEeveePendingTalk) != 0) return;          // a thank-you talk is already pending
    using UserId = std::array<uint64_t, 2>;
    const UserId null_id = guest::rd<UserId>(g_base + L::kNullUserId);
    constexpr uint32_t kEeveeChara = 27;                                      // data_id 23 + kSpawnCharaBias (4)
    constexpr uint32_t kEeveelutions[] = {79, 80, 81, 88, 89, 104, 105, 109}; // Vaporeon..Sylveon chara ids
    auto befriended = [&](uint32_t chara) {
        UserId parents{};
        return guest::read(r + L::kFriendOwn + uint64_t{chara} * L::kFriendSize + L::kFriendParents, parents) && parents != null_id;
    };
    if (!befriended(kEeveeChara)) return;
    for (uint32_t chara : kEeveelutions)
        if (!befriended(chara)) return;
    constexpr uint16_t kLastThanksTalk = 0x0f86u;   // 3974 (Sylveon), last of 0xf7f..0xf86
    constexpr uint16_t kFinaleTalk = 0x0f87u;       // 3975, queued by 0x4f91a0 at end of 3967..3974
    constexpr uint32_t kEeveeCallback = 0x76u;      // 118 -> 0x4f91a0
    constexpr uint32_t kEeveeBubbleKind = 3u;
    const uint64_t actor = residents::actor_of(g_base, kEeveeChara);
    const uint64_t part = actor ? residents::talk_part(c, actor) : 0;
    if (part && residents::offers_talk(part, kFinaleTalk)) return;            // 3975 already offered, wait for player
    guest::wr<uint16_t>(r + L::kEeveePendingTalk, kLastThanksTalk);
    bool queued_live = false;
    if (part) {
        guest::call(c, g_base + L::kBubbleClear, part, kEeveeBubbleKind);
        const uint64_t sp = guest::scratch(c), sender = sp + 0x10;
        guest::wr<uint16_t>(sender, 0xffffu);
        guest::call_n<7>(c, g_base + L::kTalkBubbleAdd, {part, kLastThanksTalk, kEeveeCallback, kEeveeBubbleKind, 0, sender, 0}, sp);
        queued_live = residents::offers_talk(part, kLastThanksTalk);
    }
    NXLOG_I(kTag, "domains: eevee: recovered stuck friends chain (all 8 befriended, finale unset, pending was 0): wrote 0x75f7d0=%u%s",
            unsigned(kLastThanksTalk), part ? (queued_live ? ", queued on live Eevee" : ", NOT taken by live Eevee") : " (Eevee not in area)");
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    g_ticker.reset();
    g_town_load = g_dex_load = UINT32_MAX;
    g_recompute = g_batch = g_homes = g_detects = g_found = g_scenes = g_dex = g_dex_scenes = g_recipes = 0;
    g_comfort_placed = 0;
    hooks.add_entry(base + L::kHabitatRecompute, &on_recompute);
    hooks.add_entry(base + L::kPopulationBatch, &on_batch);
    hooks.add_entry(base + L::kHomeWrite, &on_home);
    hooks.add_entry(base + L::kHabitatDetect, &on_detect);
    hooks.add_entry(base + L::kHabitatFound, &on_found);
    hooks.add_entry(base + L::kHabitatScene, &on_habitat_scene);
    for (uintptr_t i = 0; i < std::size(L::kDexSetters); ++i) hooks.add_entry(base + L::kDexSetters[i], &on_dex, reinterpret_cast<void*>(i));
    hooks.add_entry(base + L::kDexScene, &on_dex_scene);
    hooks.add_entry(base + L::kRecipeLearn, &on_recipe);
    if constexpr (L::kComfortPartPlaced != 0) hooks.add_entry(base + L::kComfortPartPlaced, &on_comfort_placed);
    NXLOG_I(kTag, "domains: log hooks on the habitat recompute, population batch, home writer, habitat detection / find / scene, the dex "
                  "setters and scene and the recipe learn; %zu world domains digested",
            std::size(L::kWorldDomains));
}

void stop() {
    if (!g_base) return;
    g_ticker.tick(root(), 0, "stop");
    NXLOG_I(kTag, "domains: stop: %llu habitat recomputes, %llu population batches, %llu home writes, %llu detections, %llu finds, %llu "
                  "habitat scenes, %llu dex writes, %llu dex scenes, %llu recipe learns",
            static_cast<unsigned long long>(g_recompute), static_cast<unsigned long long>(g_batch), static_cast<unsigned long long>(g_homes),
            static_cast<unsigned long long>(g_detects), static_cast<unsigned long long>(g_found), static_cast<unsigned long long>(g_scenes),
            static_cast<unsigned long long>(g_dex), static_cast<unsigned long long>(g_dex_scenes), static_cast<unsigned long long>(g_recipes));
    g_base = 0;
}

void game_frame(::Ctx* c, bool stage_up, double now_s) {
    if (!stage_up) g_town_since = now_s;
    if (!g_base || !stage_up) return;
    g_ticker.tick(root(), now_s);
    watch_town(now_s);
    if (g_dex_load != trip::area_loads()) {
        g_dex_load = trip::area_loads();
        clear_unseen_befriended_dex(c);
        sync_befriended_dex(c);
        recover_eevee_friends(c);
    }
}

}  // namespace nxrt::games::pkp::world::server::domain_writers
