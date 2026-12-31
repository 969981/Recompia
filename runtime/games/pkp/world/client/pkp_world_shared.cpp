// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the world's shared game data and the player's own on this client (pkp_world_shared.h).
#include "world/client/pkp_world_shared.h"

#include <algorithm>
#include <cstring>
#include <deque>
#include <mutex>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/client/pkp_world_own_player.h"
#include "world/client/pkp_world_worn.h"
#include "world/shared/pkp_world_domains.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::client::shared {
namespace {

using proto::kTag;
namespace L = layout;

uint64_t g_base = 0;
WriteObserver g_write_observer = nullptr;
SaveWriter g_save_writer = nullptr;
std::mutex g_mu;
std::deque<std::pair<uint64_t, proto::FieldDelta>> g_fields_in;   // with their place among the server's messages
std::optional<uint16_t> g_rejected_pp;   // do not replay a failed value on later PlayerData updates
std::optional<uint16_t> g_pending_pp;   // wait for the terminal's own body to be remade and placed
std::vector<uint8_t> g_pending_meal;    // the stored meal block of a join or travel: written with the points
// game thread
bool g_was_up = false;
uint32_t g_last_field_seq = 0;
uint64_t g_deltas = 0, g_runs = 0, g_bytes = 0, g_refused = 0, g_waits = 0;

bool in_shared(uint32_t at, size_t n) {
    for (const L::SharedRegion& r : L::kSharedRegions)
        if (at >= r.from && at + n <= r.to) return true;
    return false;
}

void write_root(uint64_t root, uint32_t off, const void* data, size_t n) {
    if (g_save_writer && g_save_writer(root, off, data, n)) return;
    std::memcpy(reinterpret_cast<void*>(root + off), data, n);
}

// The shared bytes at save root + [at, at + n) again where a visitor's game reads its host's.
void write_host_copy(uint64_t root, uint32_t at, const uint8_t* data, size_t n) {
    const uint32_t end = at + static_cast<uint32_t>(n);
    for (const L::HostCopy& h : L::kHostCopies) {   // a run can reach past either end of a copied record
        const uint32_t from = std::max(at, h.from), to = std::min(end, h.to);
        if (from >= to) continue;
        write_root(root, h.copy + (from - h.from), data + (from - at), to - from);
        if (h.from == L::kCraftWorkOwn) {
            static uint64_t changes = 0;
            if (++changes <= 12 || changes % 300 == 0) {
                const uint32_t row = (from - h.from) / h.row;
                const uint64_t job = root + h.copy + row * h.row;
                NXLOG_I(kTag, "shared: material job %u, recipe %u, %.2f s left, made %u of %u (change %llu)", row,
                        unsigned(guest::rd<uint16_t>(job + L::kCraftWorkRecipe)), double(guest::rd<float>(job + L::kCraftWorkTimer)),
                        unsigned(guest::rd<uint8_t>(job + L::kCraftWorkMade)), unsigned(guest::rd<uint8_t>(job + L::kCraftWorkCount)),
                        static_cast<unsigned long long>(changes));
            }
        }
    }
}

void fill_host_copies(uint64_t root) {
    for (const L::HostCopy& h : L::kHostCopies) {
        const auto* own = reinterpret_cast<const uint8_t*>(root + h.from);
        const bool same = std::memcmp(own, reinterpret_cast<const void*>(root + h.copy), h.to - h.from) == 0;
        if (!same) write_root(root, h.copy, own, h.to - h.from);
        NXLOG_I(kTag, "shared: the world is up: %s (%u bytes) %s where this visitor's game reads the host's", h.name, h.to - h.from,
                same ? "already stands" : "written");
    }
}

// Refresh the creature whose accessory hangs on kStoryHatBit only when that bit changes.
void draw_story_hat(::Ctx* c, uint64_t root, uint32_t at, size_t n, uint8_t was) {
    if constexpr (L::kStoryFlags != 0) {
        if (at >= L::kStoryFlagsEnd || at + n <= L::kStoryFlags) return;
        const uint8_t now = guest::rd<uint8_t>(root + L::kStoryFlags);
        if (((was ^ now) & L::kStoryHatBit) == 0) {
            NXLOG_I(kTag, "shared: story flags 0x%x -> 0x%x (hat bit unchanged)", was, now);
            return;
        }
        const residents::LooksRefresh r = residents::refresh_looks(c, g_base, L::kStoryHatCreature, L::kStoryHatCreature + 1);
        if (r.count)
            NXLOG_I(kTag, "shared: story flags 0x%x -> 0x%x: refreshed %zu creature(s) (slot 0 attached 0x%x, pending 0x%x, remove %u)", was, now,
                    r.count, r.attached, r.pending, r.remove);
        else
            NXLOG_I(kTag, "shared: story flags 0x%x -> 0x%x: 0 creatures standing here", was, now);
    }
}

// The object the story lets players move with Strength (L::kEffectMovable), for the log: its part, then the rules for turning it and putting it down.
uint32_t story_movable(uint64_t root) { return guest::rd<uint32_t>(root + L::kSaveEffectRecord + L::kEffectMovable); }

// The game updates the active Stage 1 play-area row (+kStoryLeash +kLeashRow) only on stage load and in the server-only quest
// tick. Recompute it on clients when the world comes up or when quest history arrives over FieldDelta so lifting the early-story
// boundary unlocks prompts and edits without a stage reload.
void refresh_play_area(::Ctx* c) {
    if (!c || !g_base || !L::kStoryLeash || !L::kStoryPlayAreaRow || !L::kStoryPlayAreaOn) return;
    const uint64_t gm = guest::deref(g_base + L::kGameState);
    const uint64_t gate = gm && guest::ok(gm + L::kGmStoryGateOff, 8) ? guest::rd<uint64_t>(gm + L::kGmStoryGateOff) : 0;
    const uint64_t row_addr = gate + L::kStoryLeash + L::kLeashRow;
    const uint64_t on_addr = gate + L::kStoryLeash + L::kLeashOn;
    if (!gate || !guest::ok(row_addr, 1) || !guest::ok(on_addr, 1)) return;
    const uint8_t was_row = guest::rd<uint8_t>(row_addr), was_on = guest::rd<uint8_t>(on_addr);
    const uint8_t now_row = static_cast<uint8_t>(guest::call(c, g_base + L::kStoryPlayAreaRow, 0) & 0xffu);
    const uint8_t now_on = static_cast<uint8_t>(guest::call(c, g_base + L::kStoryPlayAreaOn, 0) & 1u);
    if (now_row == was_row && now_on == was_on) return;
    guest::wr<uint8_t>(row_addr, now_row);
    guest::wr<uint8_t>(on_addr, now_on);
    NXLOG_I(kTag, "shared: play area row %u->%u, leash %u->%u", unsigned(was_row), unsigned(now_row), unsigned(was_on), unsigned(now_on));
}

std::string movable_text(uint32_t v) {
    char t[64];
    std::snprintf(t, sizeof t, "part %u (0 = none), rules %u %u", v & 0xffff, v >> 16 & 0xff, v >> 24);
    return t;
}

// The counts of today's challenges a run moves, for the log; before the run is written.
std::string daily_counts(uint64_t root, const proto::FieldRun& r) {
    std::string out;
    if (!L::kDailyProgress) return out;
    const uint32_t end = r.at + static_cast<uint32_t>(r.bytes.size());
    for (uint32_t i = 0; i < L::kDailyCount; ++i) {
        const uint32_t at = L::kDailyProgress + i * L::kDailySize;
        const uint32_t from = std::max(at, r.at), to = std::min(at + L::kDailySize, end);
        if (from >= to) continue;
        uint16_t was[L::kDailySize / 2], now[L::kDailySize / 2];   // count, challenge, unused
        std::memcpy(was, reinterpret_cast<const void*>(root + at), sizeof was);
        std::memcpy(now, was, sizeof now);
        std::memcpy(reinterpret_cast<uint8_t*>(now) + (from - at), r.bytes.data() + (from - r.at), to - from);
        if (was[0] == now[0] && was[1] == now[1]) continue;
        out += (out.empty() ? "" : ", ") + std::to_string(now[1]) + " at " + std::to_string(now[0]);
    }
    return out;
}

void apply_fields(::Ctx* c, uint64_t root, const proto::FieldDelta& d) {
    size_t bytes = 0, bad = 0;
    std::string chal, daily;
    char t[48];
    const uint32_t movable_was = story_movable(root);
    bool story_touched = false;
    for (const proto::FieldRun& r : d.runs) {
        if (!in_shared(r.at, r.bytes.size())) {
            ++bad;
            if (++g_refused <= 10)
                NXLOG_W(kTag, "shared: field delta %u: a run at save root + 0x%x (%zu bytes) outside the shared regions: not written", d.seq, r.at,
                        r.bytes.size());
            continue;
        }
        // the challenge states it moves (the test logs read them)
        const uint32_t from = L::kSaveChallenges + L::kChallengeSize, to = L::kSaveChallenges + (L::kChallengeMax + 1) * L::kChallengeSize;
        if (r.at < to && r.at + r.bytes.size() > from) {
            for (uint32_t id = 1; id <= L::kChallengeMax; ++id) {
                const uint32_t o = L::kSaveChallenges + id * L::kChallengeSize;
                if (o < r.at || o >= r.at + r.bytes.size()) continue;
                const uint8_t was = guest::rd<uint8_t>(root + o), now = r.bytes[o - r.at];
                if (was == now) continue;
                std::snprintf(t, sizeof t, "%s%u: %u -> %u", chal.empty() ? "" : ", ", id, was, now);
                chal += t;
            }
        }
        if (const std::string moved = daily_counts(root, r); !moved.empty()) daily += (daily.empty() ? "" : ", ") + moved;
        const uint8_t story_was = (L::kStoryFlags != 0 && r.at < L::kStoryFlagsEnd && r.at + r.bytes.size() > L::kStoryFlags)
                                      ? guest::rd<uint8_t>(root + L::kStoryFlags)
                                      : 0;
        bool env_up = false;
        uint32_t env_stage = 0;
        uint8_t env_was = 0, env_now = 0;
        if (!(d.flags & proto::kFieldCatchUp) && L::kEnvLevelNotice != 0) {
            const uint32_t lvl_from = static_cast<uint32_t>(L::kSaveAreaLevel + 1);
            const uint32_t lvl_to = static_cast<uint32_t>(L::kSaveAreaLevel + L::kAreaStages);
            if (r.at < lvl_to && r.at + r.bytes.size() > lvl_from) {
                for (uint32_t st = 1; st < L::kAreaStages; ++st) {
                    const uint32_t o = static_cast<uint32_t>(L::kSaveAreaLevel + st);
                    if (o < r.at || o >= r.at + r.bytes.size()) continue;
                    const uint8_t was = guest::rd<uint8_t>(root + o), now = r.bytes[o - r.at];
                    if (was >= 1 && was <= 10 && now > was) { env_up = true; env_stage = st; env_was = was; env_now = now; }
                }
            }
            if (!env_up && L::kSaveCloudLevel >= r.at && L::kSaveCloudLevel < r.at + r.bytes.size()) {
                const uint8_t was = guest::rd<uint8_t>(root + L::kSaveCloudLevel), now = r.bytes[L::kSaveCloudLevel - r.at];
                if (was >= 1 && was <= 10 && now > was) { env_up = true; env_stage = L::kCloudStage; env_was = was; env_now = now; }
            }
        }
        // a player's own bytes (the camera) are never the world's: a run over them would snap this client's camera to the server's
        if (g_save_writer) {
            std::vector<uint8_t> buf(r.bytes.size());
            std::memcpy(buf.data(), reinterpret_cast<const void*>(root + r.at), r.bytes.size());
            domains::copy_world(buf.data(), r.bytes.data(), r.at, r.bytes.size());
            write_root(root, r.at, buf.data(), buf.size());
        } else {
            domains::copy_world(reinterpret_cast<uint8_t*>(root + r.at), r.bytes.data(), r.at, r.bytes.size());
        }
        write_host_copy(root, r.at, r.bytes.data(), r.bytes.size());
        if (g_write_observer) g_write_observer(r.at, r.bytes.size());
        worn::written(r.at, r.bytes.size(), (d.flags & proto::kFieldCatchUp) != 0);
        draw_story_hat(c, root, r.at, r.bytes.size(), story_was);
        if (env_up) {
            NXLOG_I(kTag, "shared: environment level increased on stage %u (%u -> %u); showing notice", env_stage, env_was, env_now);
            guest::call(c, g_base + L::kEnvLevelNotice, 0, L::kEnvLevelNoticeId);
        }
        if (r.at < L::kSaveStoryLines && r.at + r.bytes.size() > L::kSaveStory) story_touched = true;
        bytes += r.bytes.size();
    }
    ++g_deltas;
    g_last_field_seq = d.seq;
    if (story_touched) refresh_play_area(c);
    if (const uint32_t now = story_movable(root); L::kStoryFlags != 0 && now != movable_was)
        NXLOG_I(kTag, "shared: the story lets players move %s, before %s", movable_text(now).c_str(), movable_text(movable_was).c_str());
    g_runs += d.runs.size();
    g_bytes += bytes;
    // A live delta comes every scan with changes: logged when it is a catch-up, changes a challenge or a daily count or refuses a run, else the first 20 and every 100th.
    if ((d.flags & proto::kFieldCatchUp) || bad || !chal.empty() || !daily.empty() || g_deltas <= 20 || g_deltas % 100 == 0)
    NXLOG_I(kTag, "shared: field %s %u written: %zu runs, %zu bytes%s%s%s%s%s", (d.flags & proto::kFieldCatchUp) ? "catch-up" : "delta",
            d.seq, d.runs.size(), bytes, bad ? " (some runs refused)" : "", chal.empty() ? "" : "; challenge states ", chal.c_str(),
            daily.empty() ? "" : "; daily challenges ", daily.c_str());
}

}  // namespace

void start(uint64_t base) {
    g_base = base;
    worn::start(base);
    g_was_up = false;
    NXLOG_I(kTag, "shared: on (%zu shared regions, %zu of them also where a visitor's game reads its host's)", std::size(L::kSharedRegions), std::size(L::kHostCopies));
    domains::log_tables("shared");
}

void set_write_observer(WriteObserver fn) { g_write_observer = fn; }
void set_save_writer(SaveWriter fn) { g_save_writer = fn; }

void stop() {
    worn::stop();
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_base)
        NXLOG_I(kTag, "shared: off: %llu field deltas (%llu runs, %llu bytes) written, %llu runs refused", static_cast<unsigned long long>(g_deltas),
                static_cast<unsigned long long>(g_runs), static_cast<unsigned long long>(g_bytes), static_cast<unsigned long long>(g_refused));
    g_fields_in.clear();
    g_pending_pp.reset();
    g_rejected_pp.reset();
    g_pending_meal.clear();
    g_base = 0;
}

void on_fields(proto::FieldDelta d, uint64_t wire_seq) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_fields_in.emplace_back(wire_seq, std::move(d));
}

uint64_t peek_wire_seq() {
    if (!g_base || !g_was_up) return 0;
    std::lock_guard<std::mutex> lk(g_mu);
    return g_fields_in.empty() ? 0 : g_fields_in.front().first;
}

void step_one(::Ctx* c) {
    const uint64_t root = g_base ? guest::deref(g_base + L::kSaveRoot) : 0;
    proto::FieldDelta d;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_fields_in.empty()) return;
        d = std::move(g_fields_in.front().second);
        g_fields_in.pop_front();
    }
    if (root) apply_fields(c, root, d);
}

void on_player_data(proto::PlayerData p) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (p.pp != g_rejected_pp) g_rejected_pp.reset();
    g_pending_pp = g_rejected_pp ? std::nullopt : std::optional(p.pp);
    if (!p.meal.empty()) g_pending_meal = std::move(p.meal);
}

void on_travel() {
    std::lock_guard<std::mutex> lk(g_mu);
    g_pending_meal.clear();
    g_pending_pp.reset();
    g_rejected_pp.reset();
}

void game_frame(::Ctx* c, bool stage_up, int member, ApplyPP& apply_pp) {
    if (!g_base) return;
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    std::optional<uint16_t> pp;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!stage_up || !root) {   // the snapshot's world is not in yet: the deltas wait (they are absolute bytes, order kept)
            g_was_up = false;
            if (!g_fields_in.empty() && ++g_waits % 300 == 1) NXLOG_I(kTag, "shared: %zu field deltas wait for the world to come up", g_fields_in.size());
            return;
        }
        if (g_fields_in.empty()) pp = g_pending_pp;   // after the fields, as they may raise the most a player can have: next frame
    }
    if (!g_was_up) {
        fill_host_copies(root);
        worn::world_up();   // also for creatures made before their host's copy stood
        refresh_play_area(c);
        if (L::kStoryFlags != 0) NXLOG_I(kTag, "shared: the world is up: story flags are 0x%x", guest::rd<uint8_t>(root + L::kStoryFlags));
        if (L::kStoryFlags != 0) NXLOG_I(kTag, "shared: the world is up: the story lets players move %s", movable_text(story_movable(root)).c_str());
        if constexpr (kGameBuild >= 300) {
            const uint64_t town = guest::deref(g_base + L::kArrivalManager);
            if (guest::ok(town, L::kArrivalLargeTown + 1))
                NXLOG_I(kTag, "shared: the world is up: town resident limit is %s",
                        guest::rd<uint8_t>(town + L::kArrivalLargeTown) ? "larger (50)" : "smaller (25)");
        }
    }
    g_was_up = true;
    worn::game_frame();
    if (pp && member >= 0 && static_cast<unsigned>(member) < players::kSlots && own_player::placed()) {
        const auto own = players::in_slot(g_base, 0);
        if (!own || players::member_index(own) != static_cast<unsigned>(member)) return;
        std::vector<uint8_t> meal;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_pending_pp != pp) return;   // superseded or retired by travel meanwhile
            meal.swap(g_pending_meal);
        }
        // Before the points: the report of changes starts once they are applied, and takes this block as its baseline.
        if (meal.size() == L::kSkillMealBytes) {
            write_save(root, static_cast<uint32_t>(L::kSaveSkills + L::kSkillMeal), meal.data(), meal.size());
            NXLOG_I(kTag, "shared: own meal strength restored (%u on)", proto::meal_moves_on(meal));
        }
        const auto live = apply_pp(c, own, *pp);
        if (!live) return;   // no setter ran
        if (live != pp)
            NXLOG_E(kTag, "shared: own PP mismatch server=%u native=%u", unsigned(*pp), unsigned(*live));
        else
            NXLOG_I(kTag, "shared: own PP confirmed=%u", unsigned(*live));
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_pending_pp == pp) {
            if (live != pp) g_rejected_pp = pp;
            g_pending_pp.reset();
        }
    }
}

void write_save(uint64_t root, uint32_t off, const void* data, size_t n) { write_root(root, off, data, n); }

uint32_t last_field_seq() { return g_last_field_seq; }

}  // namespace nxrt::games::pkp::world::client::shared
