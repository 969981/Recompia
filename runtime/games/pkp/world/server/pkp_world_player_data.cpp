// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the player slots and each player's ability points (pkp_world_player_data.h). One mutex guards everything (the game
// thread reads and writes it, the session layer seats players and takes what to send; both rarely).
#include "world/server/pkp_world_player_data.h"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_save_files.h"
#include "nxrt/file_write.h"
#include "nxrt/log.h"
#include "world/server/pkp_world_bodies.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::player_data {
namespace {

using proto::kTag;
constexpr const char* kHead = "recompia-world-player-data 2", *kOldHead = "recompia-world-player-data 1";

struct Data {
    std::optional<uint16_t> pp;   // empty: this player's game never had a balance yet
    std::optional<uint16_t> held_pp, saved_pp;   // the balance that belongs to the world save on disk: the only one in the file (hold, keep)
    std::vector<uint8_t> meal, held_meal, saved_meal;   // the meal block, the same three moments; empty: the player never reported one
};
struct Seat {
    std::string uuid, name, who;   // name: the join name (the game's m_PlayerName in the acting scope); who: the log label
    bool pp_seeded = false;        // true once stored/initial PP was queued for this seating
    bool send_pp = false;          // true only on join, travel resend, or refused-update correction
    bool sync_body_pp = false;     // true when the host body's PP mirror should be updated to match Data::pp
    bool send_meal = false;        // the stored meal block goes with the next points: on join and travel only, never with a correction
};

std::mutex g_mu;
std::map<std::string, Data> g_data;
std::array<Seat, players::kSlots> g_seats{};
bool g_dirty = false;
double g_flushed_s = 0, g_now_s = 0;
uint64_t g_writes = 0;

std::string path() { return save_files::u8(save_files::save_dir() / "world-server" / "player-data.txt"); }

std::string hex(const std::vector<uint8_t>& bytes) {
    std::string s;
    for (const uint8_t b : bytes) s += {"0123456789abcdef"[b >> 4], "0123456789abcdef"[b & 15]};
    return s;
}
// The meal block from its column; empty when the text is not one.
std::vector<uint8_t> meal_from(const std::string& text) {
    std::vector<uint8_t> bytes(proto::kMealBytes);
    if (text.size() != 2 * bytes.size()) return {};
    for (size_t i = 0; i < bytes.size(); ++i) {
        const auto [ptr, ec] = std::from_chars(text.data() + 2 * i, text.data() + 2 * i + 2, bytes[i], 16);
        if (ec != std::errc{} || ptr != text.data() + 2 * i + 2) return {};
    }
    return bytes;
}

void write_locked(double now_s, bool force, const char* why) {
    if (!g_dirty || (!force && now_s - g_flushed_s < kFlushSeconds)) return;
    std::ostringstream o;
    o << kHead << '\n';
    for (const auto& [uuid, d] : g_data)
        if (d.saved_pp) o << uuid << '\t' << *d.saved_pp << (d.saved_meal.empty() ? "" : "\t" + hex(d.saved_meal)) << '\n';
    std::string err;
    const std::string p = path();
    g_flushed_s = now_s;
    if (!write_file_atomic(p, o.str(), &err)) {
        NXLOG_W(kTag, "player data: could not write %s (%s): %s; tried again in %.0f s", p.c_str(), why, err.c_str(), kFlushSeconds);
        return;
    }
    g_dirty = false;
    ++g_writes;
    if (force || g_writes <= 3 || g_writes % 60 == 0)
        NXLOG_I(kTag, "player data: %zu players written to %s (%s; write %llu)", g_data.size(), p.c_str(), why,
                static_cast<unsigned long long>(g_writes));
}

}  // namespace

void load() {
    std::lock_guard<std::mutex> lk(g_mu);
    g_data.clear();
    g_dirty = false;
    const std::string p = path();
    std::ifstream f(save_files::from_u8(p));
    if (!f) {
        NXLOG_I(kTag, "player data: none at %s yet: every player starts with the game's own ability points", p.c_str());
        return;
    }
    std::string line;
    std::getline(f, line);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const bool old = line == kOldHead;
    if (line != kHead && !old) {
        NXLOG_W(kTag, "player data: %s starts with '%s', not '%s': not read (kept until the next write replaces it)", p.c_str(), line.c_str(), kHead);
        return;
    }
    size_t bad = 0, balances = 0, ignored = 0;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        std::vector<std::string> v;
        std::stringstream fields(line);
        for (std::string s; std::getline(fields, s, '\t');) v.push_back(std::move(s));
        if (v.size() < 2 || !proto::valid_uuid(v[0])) {
            if (++bad <= 5) NXLOG_W(kTag, "player data: a line of %s does not parse: '%.80s'", p.c_str(), line.c_str());
            continue;
        }
        const size_t at = old ? 4 : 1;   // the first format: uuid, claims, friendships, stamp card (from its second version on), ability points
        for (size_t k = 1; k < v.size() && k < at; ++k) ignored += v[k] != "-";
        Data& d = g_data[v[0]];
        if (v.size() <= at || v[at] == "-") continue;
        uint16_t pp = 0;
        const char* end = v[at].data() + v[at].size();
        const auto [ptr, ec] = std::from_chars(v[at].data(), end, pp);
        if (ec == std::errc{} && ptr == end) d.pp = d.saved_pp = pp, ++balances;
        else ++bad;
        if (!old && v.size() > 2 && (d.meal = d.saved_meal = meal_from(v[2])).empty()) ++bad;
    }
    g_dirty = old;   // written again in today's format
    NXLOG_I(kTag, "player data: %zu players from %s, %zu with ability points%s", g_data.size(), p.c_str(), balances, bad ? ", some lines skipped" : "");
    if (old) NXLOG_I(kTag, "player data: an older file: %zu per-player claim, friendship and stamp entries ignored, since progress is the world's", ignored);
}

void seat(unsigned slot, const std::string& uuid, const std::string& name_, const std::string& who_) {
    if (slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    const Data& d = g_data[uuid];
    g_seats[slot] = {uuid, name_, who_, d.pp.has_value(), d.pp.has_value(), d.pp.has_value(), !d.meal.empty()};
    NXLOG_I(kTag, "player data: %s seated in slot %u: ability points %s", who_.c_str(), slot, d.pp ? std::to_string(*d.pp).c_str() : "not recorded yet");
}

void unseat(unsigned slot) {
    if (slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_seats[slot] = {};
}

void rename(unsigned slot, const std::string& name_, const std::string& who_) {
    if (slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_seats[slot].uuid.empty()) return;
    g_seats[slot].name = name_;
    g_seats[slot].who = who_;
}

void resend(unsigned slot) {
    if (slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_seats[slot].uuid.empty() || !g_data[g_seats[slot].uuid].pp) return;
    g_seats[slot].send_pp = true;
    g_seats[slot].sync_body_pp = true;
    g_seats[slot].send_meal = !g_data[g_seats[slot].uuid].meal.empty();
}

void sync_pp(::Ctx* c, uint64_t base, bool up) {
    if (!up || !base) return;
    std::optional<uint16_t> initial_pp;
    if (layout::kAbilityTuningRoot) {
        const uint64_t tuning = guest::deref(guest::deref(base + layout::kAbilityTuningRoot));
        uint32_t initial = 0;
        if (tuning && guest::read(tuning + layout::kInitialPP, initial) && initial <= UINT16_MAX)
            initial_pp = static_cast<uint16_t>(initial);
    }
    for (unsigned slot = 0; slot < players::kSlots; ++slot) {
        std::optional<uint16_t> mirror_pp;
        std::string owner;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            Seat& s = g_seats[slot];
            if (s.uuid.empty()) continue;
            owner = s.uuid;
            Data& d = g_data[owner];
            if (!d.pp && initial_pp) {
                d.pp = *initial_pp;
                s.pp_seeded = true;
                s.send_pp = true;
                s.sync_body_pp = true;
                NXLOG_I(kTag, "player data: slot %u PP seeded=%u", slot, unsigned(*d.pp));
            } else if (d.pp && !s.pp_seeded) {
                s.pp_seeded = true;
                s.send_pp = true;
                s.sync_body_pp = true;
            }
            if (slot && s.sync_body_pp && d.pp) mirror_pp = *d.pp;
        }
        if (!mirror_pp) continue;
        const auto body = bodies::applied_body(slot, owner);
        if (!body || players::member_index(body->actor) != slot) continue;
        if (players::primary_pp(c, base, slot, body->actor, *mirror_pp)) {
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_seats[slot].uuid == owner && g_data[owner].pp == mirror_pp)
                g_seats[slot].sync_body_pp = false;
        }
    }
}

bool update_pp(unsigned slot, int32_t pp, std::string* why) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (slot >= players::kSlots || g_seats[slot].uuid.empty()) {
        if (why) *why = "slot not seated";
        return false;
    }
    Seat& s = g_seats[slot];
    Data& d = g_data[s.uuid];
    if (pp < 0 || pp > UINT16_MAX) {
        if (why) *why = "PP " + std::to_string(pp) + " cannot be stored";
        s.send_pp = d.pp.has_value();
        return false;
    }
    const uint16_t next = static_cast<uint16_t>(pp);
    if (d.pp != next) {
        d.pp = next;
        s.sync_body_pp = true;
    }
    return true;
}

void update_meal(unsigned slot, std::vector<uint8_t> meal) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (slot >= players::kSlots || g_seats[slot].uuid.empty() || meal.size() != proto::kMealBytes) return;
    Data& d = g_data[g_seats[slot].uuid];
    const unsigned had = proto::meal_moves_on(d.meal), has = proto::meal_moves_on(meal);
    if (had != has) NXLOG_I(kTag, "player data: slot %u meal strength kept (%u on)", slot, has);
    d.meal = std::move(meal);
}

void grant_pp(unsigned slot, uint32_t more) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (slot >= players::kSlots || g_seats[slot].uuid.empty()) return;
    Seat& s = g_seats[slot];
    std::optional<uint16_t>& pp = g_data[s.uuid].pp;
    if (!pp) return;   // no balance yet: the first one comes from the game
    pp = static_cast<uint16_t>(std::min<uint32_t>(*pp + more, UINT16_MAX));
    s.send_pp = s.sync_body_pp = true;
}

void hold() {
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto& [uuid, d] : g_data) d.held_pp = d.pp, d.held_meal = d.meal;
}

void keep(uint32_t save) {
    std::lock_guard<std::mutex> lk(g_mu);
    size_t changed = 0;
    for (auto& [uuid, d] : g_data) {
        if (!d.held_pp) continue;
        changed += d.saved_pp != d.held_pp || d.saved_meal != d.held_meal;
        d.saved_meal = std::move(d.held_meal);
        d.saved_pp = d.held_pp;
        d.held_pp.reset();
    }
    if (!changed) return;
    g_dirty = true;
    NXLOG_I(kTag, "player data: world save %u is on disk: %zu players' changed ability points of that moment go with it", save, changed);
}

void game_frame(double now_s) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_now_s = now_s;
    write_locked(now_s, false, "tried again");
}

std::optional<uint16_t> pp_for(const std::string& uuid) {
    std::lock_guard<std::mutex> lk(g_mu);
    const auto it = g_data.find(uuid);
    return it == g_data.end() ? std::nullopt : it->second.pp;
}

bool seated(unsigned slot) {
    std::lock_guard<std::mutex> lk(g_mu);
    return slot < players::kSlots && !g_seats[slot].uuid.empty();
}

std::string who(unsigned slot) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (slot >= players::kSlots) return "?";
    return g_seats[slot].who.empty() ? "slot " + std::to_string(slot) : g_seats[slot].who + " (slot " + std::to_string(slot) + ")";
}

std::string name(unsigned slot) {
    std::lock_guard<std::mutex> lk(g_mu);
    return slot < players::kSlots ? g_seats[slot].name : std::string();
}

std::string uuid(unsigned slot) {
    std::lock_guard<std::mutex> lk(g_mu);
    return slot < players::kSlots ? g_seats[slot].uuid : std::string();
}

std::vector<Send> take() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<Send> v;
    for (unsigned s = 0; s < players::kSlots; ++s) {
        Seat& seat = g_seats[s];
        if (seat.uuid.empty() || !seat.send_pp) continue;
        const auto& pp = g_data[seat.uuid].pp;
        if (!pp) continue;
        seat.send_pp = false;
        std::vector<uint8_t> meal;
        if (seat.send_meal) {
            meal = g_data[seat.uuid].meal;
            seat.send_meal = false;
            NXLOG_I(kTag, "player data: slot %u gets its meal's strength back (%u on)", s, proto::meal_moves_on(meal));
        }
        v.push_back({s, {*pp, std::move(meal)}});
    }
    return v;
}

void flush(double now_s, bool force, const char* why) {
    std::lock_guard<std::mutex> lk(g_mu);
    write_locked(now_s > 0 ? now_s : g_now_s, force, why);
}

}  // namespace nxrt::games::pkp::world::server::player_data
