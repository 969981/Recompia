// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the client's half of the report-only disagreement alarm (pkp_world_state_check.h). Reads the game, writes nothing to it.
#include "world/client/pkp_world_state_check.h"

#include <array>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <utility>

#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "ui/pkp_screens.h"
#include "world/client/pkp_world_apply.h"
#include "world/client/pkp_world_shared.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_ledger.h"
#include "world/shared/pkp_world_state_units.h"
#include "world/shared/pkp_world_trip.h"

namespace nxrt::games::pkp::world::client::state_check {
namespace {

using proto::kTag;
namespace su = state_units;
using su::Domain;

struct Suspect {
    uint32_t last_check = 0;
    uint16_t checks = 0;
    double reported_s = -1e9;
};

uint64_t g_base = 0;
UnsentEdit g_unsent = nullptr;
// game thread
std::optional<proto::StateCheck> g_check;
size_t g_next = 0;
size_t g_bytes = 0;   // the client's bytes in this report so far
std::array<proto::CheckCount, su::kDomains> g_counts;
proto::StateReport g_report;
std::map<std::pair<uint8_t, uint32_t>, Suspect> g_suspects;
// shared (g_mu)
std::mutex g_mu;
std::deque<proto::StateCheck> g_pending;
std::vector<proto::StateReport> g_out;

bool read(const proto::CheckUnit& u, bool online_bag, std::vector<uint8_t>* out) {
    bag::Contents own;
    const auto domain = static_cast<Domain>(u.domain);
    if ((domain == Domain::Fields || domain == Domain::HostCopy) && g_unsent && g_unsent(u.key, su::kFieldGroup)) return false;
    switch (domain) {
        case Domain::Fields: return su::fields(g_base, u.key, u.left_out, out);
        case Domain::HostCopy: return su::host_copy(g_base, u.key, u.left_out, out);
        case Domain::Cells: return su::cell_layer(g_base, u.key, out);
        case Domain::Parts: return u.key < 4096 && su::parts(g_base, u.key, out);
        case Domain::Drops: return su::drops(g_base, out);
        case Domain::Residents: return su::residents(g_base, false, out);
        case Domain::ResidentIds: return su::residents(g_base, true, out);
        case Domain::Bag:   // while the bag screen is open, or a box edit is not answered, the player's moves in it are not the server's yet
            if (screens::plain_bag_open(g_base) || apply::online_bag_held() || !(online_bag ? bag::read_online(g_base, &own.slots) : bag::read(g_base, &own))) return false;
            su::bag(own.slots, out);
            return true;
        case Domain::Money:
            if (!bag::read(g_base, &own)) return false;
            su::money(own.money, out);
            return true;
        case Domain::kEnd: break;
    }
    return false;
}

// One group. Returns the bytes read.
size_t compare(const proto::CheckUnit& u, bool online_bag) {
    static std::vector<uint8_t> buf;   // game thread
    if (!su::info(u.domain)) return 0;
    proto::CheckCount& n = g_counts[u.domain];
    const auto domain = static_cast<Domain>(u.domain);
    if ((domain == Domain::Fields || domain == Domain::HostCopy) && shared::last_field_seq() > g_check->field_seq) {
        ++n.superseded;
        return 0;
    }
    if (!read(u, online_bag, &buf)) {
        ++n.unreadable;
        return 0;
    }
    ++n.compared;
    const std::pair<uint8_t, uint32_t> key{u.domain, u.key};
    if (su::hash(buf) == u.hash) {
        g_suspects.erase(key);
        return buf.size();
    }
    ++n.differing;
    Suspect& s = g_suspects[key];
    if (g_check->id - s.last_check > 4) s.checks = 0;   // not in a row: the ground came round again
    s.last_check = g_check->id;
    ++s.checks;
    const double now = qpc::seconds();
    if (s.checks < kPersist || now - s.reported_s < kRepeatSeconds) return buf.size();
    if (g_report.diffs.size() >= kReportGroups || g_bytes + buf.size() > kReportBytes) return buf.size();   // the next check brings it
    s.reported_s = now;
    g_bytes += buf.size();
    g_report.diffs.push_back({u.domain, u.key, u.left_out, s.checks, buf});
    return buf.size();
}

void finish(bool other_stage) {
    g_report.id = g_check->id;
    g_report.other_stage = other_stage;
    for (size_t d = 1; d < su::kDomains; ++d) {
        proto::CheckCount c = g_counts[d];
        c.domain = static_cast<uint8_t>(d);
        if (c.compared || c.superseded || c.unreadable) g_report.counts.push_back(c);
    }
    bool replicated = false;
    for (const proto::CheckDiff& d : g_report.diffs) {
        const su::DomainInfo& i = *su::info(d.domain);
        if (i.not_replicated) continue;   // the server says that once
        replicated = true;
        NXLOG_W(kTag, "state-alarm (client) domain='%s' group=0x%x check=%u different-for=%u checks: reported, the server's log has both values", i.name,
                d.key, g_check->id, d.checks);
    }
    if (replicated)
        for (const std::string& line : ledger::tail(0, 12)) NXLOG_I(kTag, "state-alarm-ledger check=%u %s", g_check->id, line.c_str());
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_out.push_back(std::move(g_report));
    }
    g_check.reset();
}

}  // namespace

void start(uint64_t base) { g_base = base; }
void set_unsent_edit(UnsentEdit fn) { g_unsent = fn; }

void stop() {
    g_base = 0;
    g_check.reset();
    g_suspects.clear();
    std::lock_guard<std::mutex> lk(g_mu);
    g_pending.clear();
    g_out.clear();
}

void on_check(proto::StateCheck check) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_pending.size() >= kWaiting) g_pending.pop_front();
    g_pending.push_back(std::move(check));
}

void game_frame(bool stage_up, bool online_bag) {
    if (!g_base) return;
    if (!stage_up) {   // travelling or loading: nothing seen so far counts any more
        g_check.reset();
        g_suspects.clear();
        return;
    }
    if (!g_check) {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_pending.empty()) return;
        g_check = std::move(g_pending.front());
        g_pending.pop_front();
        g_next = g_bytes = 0;
        g_counts = {};
        g_report = {};
        return;   // the deltas that came with it are applied at the next frame
    }
    if (trip::stage(g_base) != static_cast<int>(g_check->stage)) {
        g_suspects.clear();
        return finish(true);
    }
    const double began = qpc::seconds();
    for (size_t bytes = 0; g_next < g_check->units.size() && bytes < kFrameBytes && qpc::seconds() - began < kFrameSeconds; ++g_next) {
        const proto::CheckUnit& u = g_check->units[g_next];
        bytes += compare(u, online_bag);
        if (static_cast<Domain>(u.domain) == Domain::Parts) bytes += kFrameBytes / 4;   // walks a whole column
    }
    static double worst = 0;   // game thread
    if (const double ms = (qpc::seconds() - began) * 1000.0; ms > worst * 1.5) {
        worst = ms;
        NXLOG_I(kTag, "state-check (client): longest slice so far %.1f ms (check %u, limit %.1f ms)", ms, g_check->id, kFrameSeconds * 1000.0);
    }
    if (g_next == g_check->units.size()) finish(false);
}

std::vector<proto::StateReport> take() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<proto::StateReport> v;
    v.swap(g_out);
    return v;
}

}  // namespace nxrt::games::pkp::world::client::state_check
