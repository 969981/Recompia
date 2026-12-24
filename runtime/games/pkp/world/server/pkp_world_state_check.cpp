// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the report-only disagreement alarm (pkp_world_state_check.h). This file reads the game and writes the log, nothing else.
#include "world/server/pkp_world_state_check.h"

#include <algorithm>
#include <array>
#include <bit>
#include <mutex>

#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_regions.h"
#include "world/shared/pkp_world_cells.h"
#include "world/shared/pkp_world_ledger.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_state_units.h"
#include "world/shared/pkp_world_trip.h"

namespace nxrt::games::pkp::world::server::state_check {
namespace {

using proto::kTag;
namespace su = state_units;
using su::Domain;

struct Totals {
    uint64_t compared = 0, superseded = 0, unreadable = 0;
    uint16_t differing = 0;   // in the last check that covered the domain, all its parts together
    uint32_t last = 0;        // that check
    bool said = false;        // a domain nobody sends: its one line is out
};
struct Player {
    std::string who;
    std::array<Totals, su::kDomains> totals{};
    uint64_t reports = 0, other_stage = 0, alarms = 0, settled = 0, left_out = 0;
    unsigned lines = 0;
    double window_s = 0, status_s = 0;
};
struct Report {
    unsigned slot;
    std::string who;
    proto::StateReport report;
};

// The check being read, over as many frames as it takes.
enum class Step { Idle, Ground, Saved };
struct Running {
    Step step = Step::Idle;
    proto::StateCheck part;          // what is read and not sent yet
    std::vector<uint16_t> columns;
    size_t column = 0, last = 0;     // the ground: the next column, and the end
    uint32_t y = 0;
    size_t group = 0;                // the saved records: the next group
};

uint64_t g_base = 0;
// game thread
Running g_run;
double g_longest_ms = 0;   // the longest slice so far
double g_last_s = 0;
uint32_t g_id = 0;
size_t g_column = 0, g_columns = 0, g_hot_blocks = 0;
unsigned g_round = 0;
std::array<Player, players::kSlots> g_players;
// shared (g_mu)
std::mutex g_mu;
std::vector<Out> g_out;
std::vector<Report> g_in;
std::array<bool, players::kSlots> g_left{};

// The server's side of one group, for this player, as it is now.
bool read(unsigned slot, uint8_t domain, uint32_t key, uint16_t left_out, std::vector<uint8_t>* out) {
    bag::Contents own;
    switch (static_cast<Domain>(domain)) {
        case Domain::Fields:
        case Domain::HostCopy: return su::fields(g_base, key, left_out, out);
        case Domain::Cells: return su::cell_layer(g_base, key, out);
        case Domain::Parts: return su::parts(g_base, key, out);
        case Domain::Drops: return su::drops(g_base, out);
        case Domain::Residents: return su::residents(g_base, false, out);
        case Domain::ResidentIds: return su::residents(g_base, true, out);
        case Domain::Bag:
            if (!actions::bag_of(slot, &own)) return false;
            su::bag(own.slots, out);
            return true;
        case Domain::Money:
            if (!actions::bag_of(slot, &own)) return false;
            su::money(own.money, out);
            return true;
        case Domain::kEnd: break;
    }
    return false;
}

void add(std::vector<proto::CheckUnit>* units, unsigned slot, Domain d, uint32_t key, uint16_t left_out = 0) {
    static std::vector<uint8_t> buf;   // game thread
    const auto domain = static_cast<uint8_t>(d);
    if (read(slot, domain, key, left_out, &buf)) units->push_back({domain, key, left_out, su::hash(buf)});
}

std::vector<unsigned> seated() {
    std::vector<unsigned> v;
    bag::Contents own;
    for (unsigned slot = 1; slot < players::kSlots; ++slot)
        if (actions::bag_of(slot, &own)) v.push_back(slot);
    return v;
}

// One part of the running check, to every player. own: with each player's bag and money.
void send_part(proto::StateCheck part, bool own) {
    for (const unsigned slot : seated()) {
        Out o;
        o.slot = slot;
        o.check = part;
        if (own) {
            add(&o.check.units, slot, Domain::Bag, 0);
            add(&o.check.units, slot, Domain::Money, 0);
        }
        std::lock_guard<std::mutex> lk(g_mu);
        g_out.push_back(std::move(o));
    }
}

void begin_check() {
    Running& r = g_run;
    r = {};
    r.part.id = ++g_id;
    r.part.stage = static_cast<uint8_t>(trip::stage(g_base));
    cells::loaded_columns(cells::world(g_base), &r.columns);
    g_columns = r.columns.size();
    if (g_round == kRounds) {
        g_round = 0;
        g_column += kColumns;
    }
    if (g_column >= r.columns.size()) g_column = 0;
    ++g_round;
    r.column = g_column;
    r.last = std::min(g_column + kColumns, r.columns.size());
    r.step = Step::Ground;
}

// The ground until `until`: a layer of a column at a time, then the column's parts. The rest of what has no revision goes with the last one.
void ground_slice(double until) {
    Running& r = g_run;
    while (r.column < r.last) {
        if (r.y <= cells::kMaxY) add(&r.part.units, 0, Domain::Cells, su::cell_key(r.columns[r.column], r.y++));
        else {
            add(&r.part.units, 0, Domain::Parts, r.columns[r.column++]);
            r.y = 0;
        }
        if (qpc::seconds() >= until) return;
    }
    for (const Domain d : {Domain::Drops, Domain::Residents, Domain::ResidentIds}) add(&r.part.units, 0, d, 0);
    send_part(std::move(r.part), true);
    r.part = {};
    r.part.id = g_id;
    r.part.stage = static_cast<uint8_t>(trip::stage(g_base));
    r.step = g_id % 2 == 0 ? Step::Saved : Step::Idle;
}

// The saved records until `until`, on a frame that scanned: what is read here and `seq` belong together.
bool saved_slice(double until) {
    Running& r = g_run;
    std::vector<regions::Group> groups;
    if (!regions::groups(su::kFieldGroup, &groups, &r.part.field_seq)) return false;
    if (!r.group) g_hot_blocks = 0;
    while (r.group < groups.size()) {
        const regions::Group& g = groups[r.group++];
        g_hot_blocks += static_cast<size_t>(std::popcount(g.hot));
        add(&r.part.units, 0, Domain::Fields, g.at, g.hot);
        if (su::has_host_copy(g.at)) add(&r.part.units, 0, Domain::HostCopy, g.at, g.hot);
        if (qpc::seconds() >= until) break;
    }
    send_part(r.part, false);
    r.part.units.clear();
    if (r.group >= groups.size()) r.step = Step::Idle;
    return true;
}

void status(unsigned slot, const char* why) {
    Player& p = g_players[slot];
    if (!p.reports) return;
    for (size_t d = 1; d < su::kDomains; ++d) {
        Totals& t = p.totals[d];
        const su::DomainInfo& i = *su::info(static_cast<uint8_t>(d));
        if (i.not_replicated) {
            if (!t.said && t.compared)
                NXLOG_W(kTag, "state-not-compared slot=%u player='%s' %s: NOT REPLICATED to the client (%s). No lasting difference seen so far", slot,
                        p.who.c_str(), i.name, i.not_replicated);
            t.said |= t.compared != 0;
            continue;
        }
        if (!t.compared) {
            NXLOG_I(kTag, "state-status slot=%u (%s) %s: NOT COMPARED yet (unreadable=%llu superseded=%llu)", slot, why, i.name,
                    static_cast<unsigned long long>(t.unreadable), static_cast<unsigned long long>(t.superseded));
            continue;
        }
        NXLOG_I(kTag, "state-status slot=%u (%s) %s: groups compared=%llu differing-in-last-check=%u not-compared: unreadable=%llu superseded=%llu", slot,
                why, i.name, static_cast<unsigned long long>(t.compared), t.differing, static_cast<unsigned long long>(t.unreadable),
                static_cast<unsigned long long>(t.superseded));
    }
    NXLOG_I(kTag, "state-status slot=%u player='%s' (%s) reports=%llu in-another-area=%llu alarms=%llu settled-before-the-report=%llu alarm-lines-left-out=%llu; "
                  "%zu blocks of saved records left out as counters, %zu ground columns loaded, %u checked at a time, longest slice %.1f ms",
            slot, p.who.c_str(), why, static_cast<unsigned long long>(p.reports), static_cast<unsigned long long>(p.other_stage),
            static_cast<unsigned long long>(p.alarms), static_cast<unsigned long long>(p.settled), static_cast<unsigned long long>(p.left_out),
            g_hot_blocks, g_columns, kColumns, g_longest_ms);
}

void difference(unsigned slot, Player& p, const proto::CheckDiff& d, uint32_t id, bool* any) {
    const su::DomainInfo* i = su::info(d.domain);
    std::vector<uint8_t> mine;
    if (!i || !read(slot, d.domain, d.key, d.left_out, &mine)) return;
    Totals& t = p.totals[d.domain];
    size_t n = 0;
    const std::string first = su::describe(d.domain, d.key, mine, d.bytes, 4, &n);
    if (i->not_replicated) {
        if (t.said || !n) return;
        t.said = true;
        NXLOG_W(kTag, "state-not-compared slot=%u player='%s' %s: NOT REPLICATED to the client (%s). %u groups differ, for example: %s", slot, p.who.c_str(),
                i->name, i->not_replicated, t.differing, first.c_str());
        return;
    }
    if (!n) {
        ++p.settled;   // the server moved on to the client's value while the report travelled
        return;
    }
    ++p.alarms;
    if (p.lines >= kAlarmLines) {
        ++p.left_out;
        return;
    }
    ++p.lines;
    *any = true;
    NXLOG_W(kTag, "state-alarm slot=%u player='%s' domain='%s' group=0x%x check=%u different-for=%u checks entries=%zu: %s%s", slot, p.who.c_str(), i->name,
            d.key, id, d.checks, n, first.c_str(), n > 4 ? "; ..." : "");
}

void handle(const Report& r) {
    Player& p = g_players[r.slot];
    const double now = qpc::seconds();
    if (!p.reports++) {
        p.who = r.who;
        p.window_s = p.status_s = now;
        for (const su::NotCompared& n : su::kNotCompared)
            NXLOG_I(kTag, "state-not-compared slot=%u player='%s' %s: NOT COMPARED (%s)", r.slot, r.who.c_str(), n.name, n.why);
    }
    if (r.report.other_stage) ++p.other_stage;
    if (now - p.window_s >= kStatusSeconds) {
        p.window_s = now;
        p.lines = 0;
    }
    for (const proto::CheckCount& c : r.report.counts) {
        if (!su::info(c.domain)) continue;
        Totals& t = p.totals[c.domain];
        t.compared += c.compared;
        t.superseded += c.superseded;
        t.unreadable += c.unreadable;
        if (!c.compared) continue;
        t.differing = static_cast<uint16_t>(t.last == r.report.id ? t.differing + c.differing : c.differing);
        t.last = r.report.id;
    }
    bool any = false;
    for (const proto::CheckDiff& d : r.report.diffs) difference(r.slot, p, d, r.report.id, &any);
    if (any) {
        for (const unsigned from : {r.slot, 0u})   // slot 0: what the server's game sent to everyone
            for (const std::string& line : ledger::tail(from, 12)) NXLOG_I(kTag, "state-alarm-ledger check=%u %s", r.report.id, line.c_str());
    }
    if (now - p.status_s >= kStatusSeconds) {
        p.status_s = now;
        status(r.slot, "periodic");
    }
}

}  // namespace

void start(uint64_t base) {
    g_base = base;
    g_last_s = 0;
    g_run = {};
    g_column = 0;
    g_round = 0;
    NXLOG_I(kTag, "state-check: on, report only: every %.0f s, saved records every second time", kCheckSeconds);
}

void stop() {
    for (unsigned slot = 1; slot < g_players.size(); ++slot) {
        status(slot, "server stopping");
        g_players[slot] = {};
    }
    g_base = 0;
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.clear();
    g_in.clear();
}

void game_frame(bool stage_up) {
    if (!g_base) return;
    std::vector<Report> in;
    std::array<bool, players::kSlots> left{};
    {
        std::lock_guard<std::mutex> lk(g_mu);
        in.swap(g_in);
        left.swap(g_left);
    }
    if (stage_up)
        for (const Report& r : in) handle(r);
    for (unsigned slot = 1; slot < left.size(); ++slot) {
        if (!left[slot]) continue;
        status(slot, "player left");
        g_players[slot] = {};
    }
    if (!stage_up || (g_run.step != Step::Idle && g_run.part.stage != static_cast<uint8_t>(trip::stage(g_base)))) {
        g_run = {};   // the area went away under it
        return;
    }
    const double now = qpc::seconds();
    if (g_run.step == Step::Idle) {
        if (now - g_last_s < kCheckSeconds || seated().empty()) return;
        g_last_s = now;
        begin_check();
    }
    if (g_run.step == Step::Ground) ground_slice(now + kSliceSeconds);
    else if (!saved_slice(now + kSliceSeconds)) return;
    const double ms = (qpc::seconds() - now) * 1000.0;
    if (ms > g_longest_ms * 1.5)
        NXLOG_I(kTag, "state-check: longest slice so far %.1f ms (check %u, limit %.1f ms)", ms, g_id, kSliceSeconds * 1000.0);
    g_longest_ms = std::max(g_longest_ms, ms);
}

std::vector<Out> take() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<Out> v;
    v.swap(g_out);
    return v;
}

void on_report(unsigned slot, const std::string& who, proto::StateReport report) {
    if (slot < 1 || slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_in.size() < 16) g_in.push_back({slot, who, std::move(report)});
}

void unseat(unsigned slot) {
    if (slot >= players::kSlots) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_left[slot] = true;
}

}  // namespace nxrt::games::pkp::world::server::state_check
