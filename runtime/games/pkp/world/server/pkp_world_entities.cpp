// SPDX-License-Identifier: GPL-3.0-or-later
// World server: what the server's stage looks like to a client (pkp_world_entities.h).
#include "world/server/pkp_world_entities.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/server/pkp_world_bodies.h"
#include "world/server/pkp_world_campaigns.h"
#include "world/server/pkp_world_event_lane.h"
#include "world/server/pkp_world_talks.h"
#include "world/shared/pkp_world_anim.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_residents.h"
#include "world/shared/pkp_world_shop_log.h"

namespace nxrt::games::pkp::world::server::entities {
namespace {

using proto::kTag;
namespace L = layout;
using Key = uint32_t;   // kind << 16 | key

struct Seen {
    float pos[3] = {};
    uint16_t actor_id = 0;
    bool walking = false;
    uint16_t action = 0;
    proto::Carried carried;
    proto::Held held;
    uint8_t photo_pose = 0;
    uint16_t photo_partner = 0;
    uint8_t work_pose = 0;
    proto::TalkOffers offers;
    bool talks = false, motion_hidden = false;   // the last logged state of a creature in a talk
    bool loaded = false;                         // movement/model loaded on the server
    uint16_t talk_motion = 0;
    std::vector<uint8_t> look;   // H12: detect look changes on reused slot 0
};

uint64_t g_base = 0;
std::array<std::atomic<bool>, players::kSlots> g_seated{};
std::mutex g_rep_mu;
std::array<proto::Anim, players::kSlots> g_rep{};   // g_rep_mu: each seated player's own animation state (report())
std::array<bool, players::kSlots> g_rep_air{};      // g_rep_mu
std::array<uint64_t, players::kSlots> g_rep_form_ns{};     // g_rep_mu: when g_rep's form was first reported
std::array<uint16_t, players::kSlots> g_rep_prev_form{};   // g_rep_mu: the form before g_rep's (0 before the first report)
// game thread
uint64_t g_res_base_rows = 0, g_res_other_rows = 0, g_res_none_rows = 0, g_res_motion_rows = 0;   // per 10 s log window
std::map<Key, Seen> g_seen;
double g_next_s = 0, g_last_s = 0, g_time_s = 0, g_log_s = 0;
uint32_t g_seq = 0;
uint64_t g_samples = 0, g_spawns = 0, g_despawns = 0, g_skipped = 0, g_walk_changes = 0;
bool g_up = false;
uint16_t g_talk_actor = 0;   // the creature the running talk is with (its actor id), 0 none; read once per sample
// shared (g_mu)
std::mutex g_mu;
Out g_out;
std::map<Key, proto::EntitySpawn> g_alive;
proto::WorldTime g_time;
bool g_have_time = false;
struct Day {
    uint32_t days = 0;
    uint16_t growth = 0;
    uint32_t card = 0;
    shop_log::Lineup shop;
};
Day g_day;   // game thread; kept over a change of area, whose arrival can change the day too
bool g_have_day = false;

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
Key key_of(proto::EntityKind k, uint16_t key) { return (static_cast<uint32_t>(k) << 16) | key; }

uint64_t root() {
    const uint64_t r = guest::deref(g_base + L::kSaveRoot);
    return guest::ok(r, L::kCharaStatus + L::kCharaStatusStride * L::kCharaCount) ? r : 0;
}

std::string hex(const std::vector<uint8_t>& b) {
    std::string s;
    char t[4];
    for (uint8_t v : b) {
        std::snprintf(t, sizeof t, "%02x", v);
        s += t;
    }
    return s;
}

void row(::Ctx* c, std::vector<proto::EntityRow>* rows, std::map<Key, bool>* now, proto::EntityKind kind, uint16_t key, uint64_t actor, double dt,
         std::vector<proto::EntitySpawn>* spawns) {
    proto::EntityRow e;
    e.kind = kind;
    e.key = key;
    std::memcpy(e.pos, reinterpret_cast<const void*>(actor + L::kPosition), 12);
    e.heading = guest::rd<float>(actor + L::kHeading);
    e.flags = proto::kEntityVisible;
    if (kind == proto::EntityKind::Player) {   // its own client's state: the server body has no input, and acting scopes run game code on it
        std::lock_guard<std::mutex> lk(g_rep_mu);
        e.anim = g_rep[key];
        if (g_rep_air[key]) e.flags |= proto::kEntityAirborne;
    } else {
        e.anim = anim::read(c, g_base, actor, false);
        e.activity = residents::activity(g_base, key);
        // Only the server runs the resident's hidden wait and a talk's script, whose motions hide and show the creature. The other
        // reasons (distance, model availability) are local.
        if constexpr (L::kBodyFades != 0) {
            if (guest::rd<uint32_t>(actor + L::kBodyFades) & (1u << L::kResidentWaitFade)) e.flags &= ~proto::kEntityVisible;
            if (guest::rd<uint32_t>(actor + L::kBodyFades) & (1u << L::kActorTimerFade)) e.flags |= proto::kEntityMotionHidden;
        }
        if (g_talk_actor && guest::rd<uint16_t>(actor + L::kPlayerActorId) == g_talk_actor) e.flags |= proto::kEntityTalks;
        if (const uint64_t at = residents::photo_pose(c, actor)) {
            e.photo_pose = guest::rd<uint8_t>(at);
            if (const uint64_t with = e.photo_pose ? residents::photo_partner(at) : 0) e.photo_partner = guest::rd<uint16_t>(with);
        }
        if (const uint64_t at = residents::work_pose(c, actor)) e.work_pose = guest::rd<uint8_t>(at);
        if (const uint64_t part = residents::talk_part(c, actor)) e.offers = residents::offers(part);
        (anim::is_base(e.anim.action) ? g_res_base_rows : e.anim.action ? g_res_other_rows : g_res_none_rows) += 1;
        g_res_motion_rows += e.anim.motion != 0;
    }
    const auto player_look = [&] {
        return key == 0 ? bodies::visitor_look(key) : players::look(g_base, actor);
    };
    const Key k = key_of(kind, key);
    auto it = g_seen.find(k);
    if (it == g_seen.end()) {
        proto::EntitySpawn s;
        s.kind = kind;
        s.key = key;
        s.actor_id = guest::rd<uint16_t>(actor + L::kPlayerActorId);
        s.look = kind == proto::EntityKind::Player ? player_look() : residents::record(g_base, key);
        ++g_spawns;
        if (g_spawns <= 80 || kind == proto::EntityKind::Player)
            NXLOG_I(kTag, "entities: spawn %s %u (actor id 0x%04x) at %.1f %.1f %.1f%s%s", proto::kind_name(kind), key, s.actor_id, e.pos[0], e.pos[1],
                    e.pos[2], s.look.empty() ? "" : ", look ", hex(s.look).c_str());
        spawns->push_back(s);
        Seen n;
        std::memcpy(n.pos, e.pos, 12);
        n.actor_id = s.actor_id;
        if (kind == proto::EntityKind::Player) n.look = s.look;
        it = g_seen.emplace(k, n).first;
    } else {
        if (kind == proto::EntityKind::Player) {
            const std::vector<uint8_t> cur_look = player_look();
            if (cur_look.size() == L::kLookBytes && cur_look != it->second.look) {
                proto::EntitySpawn s;
                s.kind = kind;
                s.key = key;
                s.actor_id = guest::rd<uint16_t>(actor + L::kPlayerActorId);
                s.look = cur_look;
                it->second.look = cur_look;
                it->second.actor_id = s.actor_id;
                spawns->push_back(s);
                // #1275 (the squished body after a printer talk): the look is the server body's, which acting scopes run game code on;
                // the reported form and the body's own form name which one changed it
                NXLOG_I(kTag, "entities: re-spawn player %u (actor id 0x%04x) after look change: %s (body form %u, wanted %u; its client "
                              "reports form %u; action %u)",
                        key, s.actor_id, hex(s.look).c_str(), guest::rd<uint16_t>(actor + L::kPlayerForm),
                        guest::rd<uint16_t>(actor + L::kPlayerWantedForm), e.anim.form, anim::action(actor));
            }
        } else if (const uint16_t id = guest::rd<uint16_t>(actor + L::kPlayerActorId); id != it->second.actor_id) {
            // It left and came back between two samples: the players' games make it again under its new number.
            NXLOG_I(kTag, "entities: creature %u has a new number 0x%04x -> 0x%04x", key, it->second.actor_id, id);
            it->second.actor_id = id;
            proto::EntitySpawn s;
            s.kind = kind;
            s.key = key;
            s.actor_id = id;
            s.look = residents::record(g_base, key);
            spawns->push_back(std::move(s));
        }
        const float dx = e.pos[0] - it->second.pos[0], dz = e.pos[2] - it->second.pos[2];
        const bool walking = dt > 0 && std::sqrt(dx * dx + dz * dz) / dt > kWalkUnitsPerS;
        if (walking != it->second.walking) ++g_walk_changes;
        it->second.walking = walking;
        std::memcpy(it->second.pos, e.pos, 12);
    }
    if (kind == proto::EntityKind::Resident) {
        Seen& prev = it->second;
        if (e.anim.carried != prev.carried || (anim::gathering(e.anim.action) && prev.action != e.anim.action)) {
            NXLOG_I(kTag, "entities: resident %u at %.0f %.0f %.0f action %u motion %u carrying block %u object %u item %u", key,
                    e.pos[0], e.pos[1], e.pos[2], e.anim.action, e.anim.motion, e.anim.carried.block, e.anim.carried.part, e.anim.carried.item);
        }
        if (!(e.anim.held == prev.held)) {
            static uint32_t held_changes = 0;
            if (++held_changes <= 200 || held_changes % 50 == 0)
                NXLOG_I(kTag, "entities: resident %u holds kind %u slot %u id %u (action %u, motion %u, change #%u)",
                        key, e.anim.held.kind, e.anim.held.slot, e.anim.held.id, e.anim.action, e.anim.motion, held_changes);
            prev.held = e.anim.held;
        }
        prev.action = e.anim.action;
        prev.carried = e.anim.carried;
        // #1270: what the talk's script does with the creature here, next to the players' "remote anim" lines.
        const bool talks = (e.flags & proto::kEntityTalks) != 0, hidden = (e.flags & proto::kEntityMotionHidden) != 0;
        if (talks != prev.talks || (talks && (hidden != prev.motion_hidden || e.anim.motion != prev.talk_motion))) {
            static uint32_t changes = 0;   // game thread
            if (++changes <= 400 || changes % 50 == 0)
                NXLOG_I(kTag, "entities: creature %u (0x%04x) in a talk %u: motion %u -> %u, hidden by a motion %u -> %u (change #%u)", key,
                        prev.actor_id, unsigned(talks), prev.talk_motion, e.anim.motion, unsigned(prev.motion_hidden), unsigned(hidden), changes);
            prev.talks = talks;
            prev.motion_hidden = hidden;
            prev.talk_motion = e.anim.motion;
        }
        bool loaded_now = false;
        (void)anim::motion_index(c, g_base, actor, &loaded_now);
        if (loaded_now && !prev.loaded && e.anim.motion && !e.anim.face) {
            static uint32_t zero_face_loads = 0;
            if (++zero_face_loads <= 100 || zero_face_loads % 50 == 0)
                NXLOG_I(kTag, "entities: resident %u loaded with motion %u action %u face 0 (diag #%u)",
                        key, e.anim.motion, e.anim.action, zero_face_loads);
        }
        prev.loaded = loaded_now;
    }
    if (e.photo_pose != it->second.photo_pose || e.photo_partner != it->second.photo_partner) {
        static uint32_t changes = 0;   // game thread
        if (++changes <= 200 || changes % 50 == 0)
            NXLOG_I(kTag, "entities: creature %u photo pose %u -> %u, with 0x%04x (change #%u)", key, it->second.photo_pose, e.photo_pose,
                    e.photo_partner, changes);
        it->second.photo_pose = e.photo_pose;
        it->second.photo_partner = e.photo_partner;
    }
    if (e.work_pose != it->second.work_pose) {
        static uint32_t changes = 0;   // game thread
        if (++changes <= 200 || changes % 50 == 0)
            NXLOG_I(kTag, "entities: creature %u at its machine: %u -> %u (change #%u)", key, it->second.work_pose, e.work_pose, changes);
        it->second.work_pose = e.work_pose;
    }
    if (!(e.offers == it->second.offers)) {
        static uint32_t changes = 0;   // game thread
        if (++changes <= 300 || changes % 50 == 0)
            NXLOG_I(kTag, "entities: creature %u (0x%04x) offers the talks [%s] -> [%s] (change #%u)", key, it->second.actor_id,
                    residents::offers_text(it->second.offers).c_str(), residents::offers_text(e.offers).c_str(), changes);
        it->second.offers = e.offers;
    }
    e.motion = it->second.walking ? proto::Motion::Walk : proto::Motion::Idle;
    (*now)[k] = true;
    rows->push_back(e);
}

void sample(::Ctx* c, double t) {
    const uint64_t m = players::manager(g_base);
    if (!m) return;
    const double dt = g_last_s > 0 ? t - g_last_s : 0;
    g_last_s = t;
    const uint64_t lane = talks::busy() ? event_lane::runner(g_base).at : 0;
    g_talk_actor = lane ? guest::rd<uint16_t>(lane + L::kRunnerSubject) : 0;
    std::vector<proto::EntityRow> rows;
    std::vector<proto::EntitySpawn> spawns;
    std::vector<proto::EntityDespawn> despawns;
    std::map<Key, bool> now;
    for (uint64_t i = 0; i < L::kManagerKind2Count; ++i) {
        const uint64_t a = guest::deref(m + L::kManagerKind2 + 8 * i);
        if (!guest::ok(a, L::kResidentChara + 4)) continue;
        const uint32_t chara = guest::rd<uint32_t>(a + L::kResidentChara);
        if (chara >= L::kCharaCount) {
            ++g_skipped;
            continue;
        }
        row(c, &rows, &now, proto::EntityKind::Resident, static_cast<uint16_t>(chara), a, dt, &spawns);
    }
    for (unsigned s = 0; s < players::kSlots; ++s) {
        if (!g_seated[s].load(std::memory_order_acquire) || !bodies::ready(s)) continue;
        const uint64_t ch = players::in_slot(g_base, s);
        if (ch) row(c, &rows, &now, proto::EntityKind::Player, static_cast<uint16_t>(s), ch, dt, &spawns);
    }
    for (auto it = g_seen.begin(); it != g_seen.end();) {
        if (now.count(it->first)) {
            ++it;
            continue;
        }
        proto::EntityDespawn d;
        d.kind = static_cast<proto::EntityKind>(it->first >> 16);
        d.key = static_cast<uint16_t>(it->first & 0xffff);
        ++g_despawns;
        NXLOG_I(kTag, "entities: despawn %s %u (actor id 0x%04x)", proto::kind_name(d.kind), d.key, it->second.actor_id);
        despawns.push_back(d);
        it = g_seen.erase(it);
    }
    ++g_samples;
    std::lock_guard<std::mutex> lk(g_mu);
    for (const proto::EntitySpawn& s : spawns) {
        g_alive[key_of(s.kind, s.key)] = s;
        g_out.spawns.push_back(s);
    }
    for (const proto::EntityDespawn& d : despawns) {
        g_alive.erase(key_of(d.kind, d.key));
        g_out.despawns.push_back(d);
    }
    g_out.state.seq = ++g_seq;
    g_out.state.tick = static_cast<uint32_t>(g_samples);
    g_out.state.rows = std::move(rows);
    g_out.have_state = true;
}

// The game changes the day here and nowhere else: the date at midnight, everything daily (requests, shop, stamp card) at 05:00.
void log_day_change(uint64_t root, const proto::WorldTime& t) {
    const uint16_t growth = guest::rd<uint16_t>(root + L::kGrowthDays);
    const uint32_t card = guest::rd<uint32_t>(root + L::kStampCurrent);
    if (g_have_day && (t.days != g_day.days || growth != g_day.growth))
        NXLOG_I(kTag, "entities: the day changed: date %u-%02u-%02u %02d:%02d, day %u -> %u, 05:00 changes %u -> %u, stamp card %08x -> %08x",
                t.year, t.month, t.day, static_cast<int>(t.daytime) / 3600, static_cast<int>(t.daytime) / 60 % 60, g_day.days, t.days,
                g_day.growth, growth, g_day.card, card);
    shop_log::Lineup shop;
    if (shop.read(g_base, root) && (!g_have_day || growth != g_day.growth || t.days != g_day.days || shop != g_day.shop))
        shop.log("server", t.days);
    g_day = {t.days, growth, card, shop};
    g_have_day = true;
}

void sample_time() {
    const uint64_t r = root();
    if (!r) return;
    proto::WorldTime t;
    t.daytime = guest::rd<float>(r + L::kDaytime);
    t.days = guest::rd<uint32_t>(r + L::kElapsedDays);
    t.weather = guest::rd<uint8_t>(r + L::kWeatherId);
    t.year = guest::rd<uint16_t>(r + L::kWorldDate);
    t.month = guest::rd<uint8_t>(r + L::kWorldDate + 2);
    t.day = guest::rd<uint8_t>(r + L::kWorldDate + 3);
    log_day_change(r, t);
    std::lock_guard<std::mutex> lk(g_mu);
    const bool changed = !g_have_time || static_cast<int>(t.daytime) != static_cast<int>(g_time.daytime) || t.days != g_time.days ||
                         t.day != g_time.day || t.month != g_time.month || t.year != g_time.year || t.weather != g_time.weather;
    if (!changed) return;
    if (g_have_time && t.weather != g_time.weather) NXLOG_I(kTag, "entities: weather %u -> %u", g_time.weather, t.weather);
    g_time = t;
    g_have_time = true;
    g_out.time = t;
    g_out.time_changed = true;
}

}  // namespace

void start(uint64_t base) {
    g_base = base;
    g_seen.clear();
    g_up = false;
    g_seq = 0;
    g_samples = g_spawns = g_despawns = g_skipped = g_walk_changes = 0;
    for (auto& s : g_seated) s = false;
    std::lock_guard<std::mutex> lk(g_mu);
    g_out = {};
    g_alive.clear();
    g_have_time = false;
    g_have_day = false;
}

void stop() { g_base = 0; }

void seat(unsigned pm_slot, bool seated) {
    if (pm_slot >= players::kSlots) return;
    g_seated[pm_slot].store(seated, std::memory_order_release);
    std::lock_guard<std::mutex> lk(g_rep_mu);
    g_rep[pm_slot] = proto::Anim{};
    g_rep_prev_form[pm_slot] = 0;
    g_rep_form_ns[pm_slot] = 0;
    g_rep_air[pm_slot] = false;
}

void game_frame(::Ctx* c, bool up) {
    if (!g_base) return;
    const double t = now_s();
    if (up != g_up) {
        g_up = up;
        campaigns::area_changed();
        NXLOG_I(kTag, "entities: stage %s; %zu entities known", up ? "up: sampling starts" : "down: every entity despawns", g_seen.size());
        if (!up) {   // an area load: everything the clients know goes
            std::lock_guard<std::mutex> lk(g_mu);
            for (const auto& [k, s] : g_seen) g_out.despawns.push_back({static_cast<proto::EntityKind>(k >> 16), static_cast<uint16_t>(k & 0xffff)});
            g_alive.clear();
            g_seen.clear();
            g_last_s = 0;
        }
    }
    if (!up) return;
    if (t >= g_next_s) {
        g_next_s = std::max(g_next_s + 1.0 / kSampleHz, t - 1.0 / kSampleHz);   // kSampleHz on average at any frame rate (30 fps gave 15/s)
        sample(c, t);
    }
    if (t >= g_time_s) {
        g_time_s = t + 1.0;
        sample_time();
        campaigns::game_second(c, g_base);
    }
    if (t - g_log_s >= 10.0) {
        g_log_s = t;
        size_t walking = 0;
        for (const auto& [k, s] : g_seen) walking += s.walking;
        NXLOG_I(kTag, "entities: %llu samples, %zu alive (%zu walking), %llu spawns, %llu despawns, %llu walk/idle changes, %llu kind-2 actors "
                      "with no CharacterStatus index skipped; daytime %.1f",
                static_cast<unsigned long long>(g_samples), g_seen.size(), walking, static_cast<unsigned long long>(g_spawns),
                static_cast<unsigned long long>(g_despawns), static_cast<unsigned long long>(g_walk_changes), static_cast<unsigned long long>(g_skipped),
                g_have_time ? g_time.daytime : -1.f);
        NXLOG_I(kTag, "entities: resident rows in the last 10 s: base locomotion %llu, other actions %llu, no action %llu, with a motion index %llu",
                static_cast<unsigned long long>(g_res_base_rows), static_cast<unsigned long long>(g_res_other_rows),
                static_cast<unsigned long long>(g_res_none_rows), static_cast<unsigned long long>(g_res_motion_rows));
        g_res_base_rows = g_res_other_rows = g_res_none_rows = g_res_motion_rows = 0;
        std::lock_guard<std::mutex> lk(g_rep_mu);
        for (unsigned s = 0; s < players::kSlots; ++s)
            if (g_seated[s].load(std::memory_order_acquire))
                NXLOG_I(kTag, "entities: player %u reports form %u, motion %u, action %u%s", s, g_rep[s].form, g_rep[s].motion, g_rep[s].action,
                        g_rep_air[s] ? ", in the air" : "");
    }
}

void report(unsigned pm_slot, const proto::Anim& a, bool airborne) {
    if (pm_slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_rep_mu);
    if (a.form != g_rep[pm_slot].form) {
        NXLOG_I(kTag, "entities: player %u's form %u -> %u (its client's own player)", pm_slot, g_rep[pm_slot].form, a.form);
        g_rep_prev_form[pm_slot] = g_rep[pm_slot].form;
        g_rep_form_ns[pm_slot] = qpc::now_ns();
    }
    g_rep[pm_slot] = a;
    g_rep_air[pm_slot] = airborne;
}

ReportedForms reported_forms(unsigned pm_slot) {
    if (pm_slot >= players::kSlots) return {};
    std::lock_guard<std::mutex> lk(g_rep_mu);
    return {g_rep[pm_slot].form, g_rep_prev_form[pm_slot], g_rep_form_ns[pm_slot]};
}

proto::Anim reported(unsigned pm_slot) {
    if (pm_slot >= players::kSlots) return {};
    std::lock_guard<std::mutex> lk(g_rep_mu);
    return g_rep[pm_slot];
}

bool take(Out* out) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_out.have_state && !g_out.time_changed && g_out.spawns.empty() && g_out.despawns.empty()) return false;
    *out = std::move(g_out);
    g_out = {};
    return true;
}

void current(std::vector<proto::EntitySpawn>* spawns, proto::WorldTime* time, bool* have_time) {
    std::lock_guard<std::mutex> lk(g_mu);
    spawns->clear();
    for (const auto& [k, s] : g_alive) spawns->push_back(s);
    *time = g_time;
    *have_time = g_have_time;
}

}  // namespace nxrt::games::pkp::world::server::entities
