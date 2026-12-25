// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: the world programs' start-up hook census (pkp_hook_census.h).
#include "core/pkp_hook_census.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "core/pkp_port.h"
#include "nxrt/hooks.h"
#include "nxrt/log.h"

namespace nxrt::games::pkp {
namespace {

constexpr const char* kTag = "pkp";
constexpr size_t kNamedGaps = kGameBuild == 201 ? 16 : 1000;   // unhandled declared sites named; the rest are counted
constexpr size_t kNamesPerLine = 40;

// The sites the lift was made from: generated at configure time from the version's site list (CMakeLists.txt). The trailing zero keeps
// the array valid when the file is empty; it is not a site.
constexpr HookSet::Place kSites[] = {
#include "pkp_hook_sites.inc"
    {HookKind::Entry, 0}};

std::vector<uint64_t> declared_sites(HookKind kind) {
    std::vector<uint64_t> v;
    for (const HookSet::Place& p : kSites)
        if (p.addr && p.kind == kind) v.push_back(p.addr);
    std::sort(v.begin(), v.end());
    v.erase(std::unique(v.begin(), v.end()), v.end());
    return v;
}

// Hooks at a place the lift has no site for, which never run: a place that moved in another version of the game, or one not known there.
void log_lost_hooks(const char* program, const HookSet* sets, size_t count) {
    static constexpr const char* kKinds[] = {"inline", "mid", "entry"};
    size_t places = 0, lost = 0, unknown = 0;
    for (HookKind kind : {HookKind::Inline, HookKind::Mid, HookKind::Entry}) {
        const std::vector<uint64_t> sites = declared_sites(kind);
        for (size_t i = 0; i < count; ++i) {
            for (const HookSet::Place& p : sets[i].places()) {
                if (p.kind != kind) continue;
                ++places;
                if (std::binary_search(sites.begin(), sites.end(), p.addr)) continue;
                ++lost;
                if (!(p.addr & 0xffffffffu)) ++unknown;   // an address V300 leaves at 0
                else NXLOG_W(kTag, "hook census (%s): a hook of kind %s at 0x%llx has no site in the lift, so it never runs", program,
                             kKinds[static_cast<size_t>(kind)], static_cast<unsigned long long>(p.addr));
            }
        }
    }
    NXLOG_I(kTag, "hook census (%s): %zu hooks, %zu without a site in the lift, %zu of these at a place not known in this version", program,
            places, lost, unknown);
}

}  // namespace

void log_hook_census(const char* program, const HookSet* sets, size_t count) {
    const std::vector<uint64_t> sites = declared_sites(HookKind::Entry);
    size_t replacements = 0, problems = 0;
    for (size_t i = 0; i < count; ++i) {
        for (const auto& rep : sets[i].replacements()) {
            ++replacements;
            const bool has_site = std::binary_search(sites.begin(), sites.end(), rep->addr);
            const size_t handlers = hook_count_at(HookKind::Entry, rep->addr);
            if (has_site && handlers == 1) continue;
            ++problems;
            NXLOG_E(kTag, "hook census (%s): replacement %s at 0x%llx %s%s(%zu entry handlers there)", program, rep->owner,
                    static_cast<unsigned long long>(rep->addr), has_site ? "" : "has no entry site in the lift, so it never runs ",
                    handlers == 1 ? "" : "is not the only handler ", handlers);
        }
    }
    size_t unhandled = 0;
    std::string named;
    for (uint64_t a : sites) {
        if (hook_count_at(HookKind::Entry, a) != 0) continue;
        if (unhandled++ < kNamedGaps) {
            char buf[24];
            snprintf(buf, sizeof buf, " 0x%llx", static_cast<unsigned long long>(a));
            named += buf;
            if (unhandled % kNamesPerLine == 0) {
                NXLOG_I(kTag, "hook census (%s): no handler:%s", program, named.c_str());
                named.clear();
            }
        }
    }
    NXLOG_I(kTag, "hook census (%s): %zu replacements, %zu with a problem; %zu of %zu declared entry sites have no handler at install:%s%s",
            program, replacements, problems, unhandled, sites.size(), named.c_str(), unhandled > kNamedGaps ? " ..." : "");
    log_lost_hooks(program, sets, count);
    log_port_state(program);
}

}  // namespace nxrt::games::pkp
