// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: who is connected, in the game's own records (pkp_terminal_roster.h).
#include "world/terminal/pkp_terminal_roster.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_port.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"
#include "world/terminal/pkp_terminal_tunnel_session.h"

namespace nxrt::games::pkp::world::terminal::roster {
namespace {

namespace L = layout;
using proto::kTag;

uint64_t g_base = 0;
std::mutex g_mu;
proto::Roster g_list;
std::atomic<size_t> g_players{0};   // rows of g_list
size_t g_shown = SIZE_MAX; // game thread: connected players and rows of the player list last time, for the log
uint64_t g_kept = 0;

static_assert(proto::kMaxRosterName + 1 == L::kMemberNameBytes);

// Game thread. The records of seats without a player are emptied, so a name never outlives its player. Only identity fields change, leaving the host add-on bits intact.
void write_records(const proto::Roster& list) {
    const uint64_t root = guest::deref(g_base + L::kSaveRoot), table = root + L::kMemberTable;
    if (!root || !guest::ok(table, L::kMemberCount * L::kMemberSize)) return;
    uint32_t lang = 0;
    guest::read(guest::deref(g_base + L::kLanguage), lang);
    for (uint32_t m = 0; m < L::kMemberCount; ++m) {
        const auto it = std::find_if(list.players.begin(), list.players.end(), [m](const proto::Roster::Player& p) { return p.member == m; });
        const proto::Roster::Player p = it == list.players.end() ? proto::Roster::Player{} : *it;
        const uint64_t rec = table + uint64_t{m} * L::kMemberSize;
        char name[L::kMemberNameBytes] = {};
        std::memcpy(name, p.name.data(), std::min(p.name.size(), sizeof name - 1));
        std::memcpy(reinterpret_cast<void*>(rec + L::kMemberUserId), p.uid, sizeof p.uid);
        std::memcpy(reinterpret_cast<void*>(rec + L::kMemberName), name, sizeof name);
        guest::wr<uint32_t>(rec + L::kMemberName + L::kMemberNameLang, lang);
        guest::wr<uint8_t>(rec + L::kMemberSex, p.sex);
    }
}

// for_each_member(manager, function): each callback that only reads the records is run for every connected player, this one included.
int on_walk(::Ctx* c, uint64_t, void*) {
    if (!tunnel_session::active()) return 0;
    const uint64_t self = guest::deref(c->x[1] + L::kCallbackSelf), run = guest::deref(guest::deref(self) + L::kCallbackRun);
    const uint64_t at = run - g_base;
    c->x[0] = 0;
    if (!self || (at != L::kMemberRowCallback && at != L::kMemberNameCallback && at != L::kMemberSexCallback)) return 1;
    proto::Roster list;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        list = g_list;
    }
    write_records(list);   // each time: loading an area may have replaced the records since the last walk
    const uint64_t sp = guest::scratch(c), member = sp + 0x10, connected = sp + 0x11, skip = sp + 0x12, stop = sp + 0x13;
    if (!guest::ok(member, 4)) return 1;
    // A row takes another player's name and sex from the game's lookups by user id, which ask for a running session before they walk here.
    const bool listing = at == L::kMemberRowCallback;
    size_t rows = 0;
    for (const proto::Roster::Player& p : list.players) {
        if (p.member >= L::kMemberCount) continue;
        guest::wr<uint8_t>(member, p.member);
        guest::wr<uint8_t>(connected, 1);
        guest::wr<uint8_t>(skip, 0);
        guest::wr<uint8_t>(stop, 0);
        if (listing) {
            const tunnel_session::MemberLookup lookup;
            guest::call(c, run, self, member, connected, skip, stop, sp);
        } else {
            guest::call(c, run, self, member, connected, skip, stop, sp);
        }
        ++rows;
        if (guest::rd<uint8_t>(stop)) break;
    }
    if (listing) {
        const uint64_t count = guest::deref(self + L::kRowCallbackList) + L::kRowListCount;
        const uint64_t kept = guest::ok(count, 8) ? guest::rd<uint64_t>(count) : 0;
        if (g_shown != rows || g_kept != kept)
            NXLOG_I(kTag, "roster: the game's player list has %llu rows for %zu connected players%s", static_cast<unsigned long long>(kept), rows,
                    kept < rows ? ": the game left somebody out" : "");
        g_shown = rows;
        g_kept = kept;
    }
    return 1;
}

// Whether more than one player is online: it decides which of the daily challenges count. The server answers its own game the same way.
int on_several_players(::Ctx* c, uint64_t, void*) {
    static std::atomic<int> last{-1};
    if (!tunnel_session::active()) return 0;
    const int players = static_cast<int>(g_players.load(std::memory_order_relaxed));
    if (last.exchange(players, std::memory_order_relaxed) != players)
        NXLOG_I(kTag, "challenges: %d players online: the daily challenges for %s count", players, players > 1 ? "several players" : "one player");
    c->x[0] = players > 1 ? 1 : 0;
    return 1;
}

// Matches the player-list row callback's inline test: at least one byte in range (b0 skin 1..30, b1 hair colour 1..50, b2 hair 1..30, b3 hat 1..100).
bool valid_picture(uint32_t pic) {
    const uint8_t b0 = static_cast<uint8_t>(pic);
    const uint8_t b1 = static_cast<uint8_t>(pic >> 8);
    const uint8_t b2 = static_cast<uint8_t>(pic >> 16);
    const uint8_t b3 = static_cast<uint8_t>(pic >> 24);
    return (b0 >= 1 && b0 <= 30) || (b1 >= 1 && b1 <= 50) || (b2 >= 1 && b2 <= 30) || (b3 >= 1 && b3 <= 100);
}

// The 4-byte portrait icon the player's own game packed from its look (0 / invalid: first one so the player list never drops a player).
int on_picture(::Ctx* c, uint64_t, void*) {
    if (!tunnel_session::active()) return 0;
    const uint8_t member = static_cast<uint8_t>(c->x[0]);
    uint32_t pic = 0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (const proto::Roster::Player& p : g_list.players) {
            if (p.member == member) {
                pic = p.picture;
                break;
            }
        }
    }
    c->x[0] = valid_picture(pic) ? pic : L::kMemberPictureFirst;
    return 1;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    hooks.add_entry(base + L::kNetSessionGuard63c, &on_several_players);
    if (!ported(Part::Travel) || !L::kNetForEachMember) return;
    hooks.add_entry(base + L::kNetForEachMember, &on_walk);
    hooks.add_entry(base + L::kMemberPicture, &on_picture);
}

void stop() {
    std::lock_guard<std::mutex> lk(g_mu);
    g_list = {};
    g_players.store(0, std::memory_order_relaxed);
    g_shown = SIZE_MAX;
}

bool name_and_sex(uint8_t member, std::string& name, uint8_t& sex) {
    std::lock_guard<std::mutex> lk(g_mu);
    for (const auto& p : g_list.players) {
        if (p.member != member || p.name.empty()) continue;
        name = p.name;
        sex = p.sex;
        return true;
    }
    return false;
}

void on_incoming(proto::Roster msg) {
    std::string names;
    for (const proto::Roster::Player& p : msg.players) {
        char pic[16];
        std::snprintf(pic, sizeof pic, "0x%08x", p.picture);
        names += (names.empty() ? "" : ", ") + p.name + " (seat " + std::to_string(p.member) + ", pic " + pic + ")";
    }
    NXLOG_I(kTag, "roster: connected: %s", names.empty() ? "nobody" : names.c_str());
    std::lock_guard<std::mutex> lk(g_mu);
    g_list = std::move(msg);
    g_players.store(g_list.players.size(), std::memory_order_relaxed);
}

}  // namespace nxrt::games::pkp::world::terminal::roster
