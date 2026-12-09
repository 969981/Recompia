// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the world-state domains (pkp_world_domains.h).
#include "world/shared/pkp_world_domains.h"

#include <cstdio>
#include <functional>
#include <string_view>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::domains {
namespace {

using proto::kTag;
namespace L = layout;

}  // namespace

const char* name_at(uint32_t at) {
    for (const L::WorldDomain& d : L::kWorldDomains)
        if (at >= d.from && at < d.to) return d.name;
    return nullptr;
}

bool client_own(uint32_t at) { return at >= L::kClientOwnFrom && at < L::kClientOwnTo; }

std::vector<uint64_t> digests(uint64_t root) {
    std::vector<uint64_t> v;
    v.reserve(std::size(L::kWorldDomains));
    for (const L::WorldDomain& d : L::kWorldDomains) {
        if (!root || !guest::ok(root + d.to - 1, 1)) {
            v.push_back(0);
            continue;
        }
        const std::string_view bytes(reinterpret_cast<const char*>(root + d.from), d.to - d.from);
        v.push_back(static_cast<uint64_t>(std::hash<std::string_view>{}(bytes)));
    }
    return v;
}

void Ticker::tick(uint64_t root, double now_s, const char* why) {
    if (!root) return;
    if (!why && !last_.empty() && now_s - last_s_ < kTickSeconds) return;
    const std::vector<uint64_t> now = digests(root);
    const bool first = last_.empty();
    std::string line;
    char t[96];
    for (size_t i = 0; i < now.size(); ++i) {
        if (!first && !why && now[i] == last_[i]) continue;
        std::snprintf(t, sizeof t, "%s%s %016llx", line.empty() ? "" : ", ", L::kWorldDomains[i].name, static_cast<unsigned long long>(now[i]));
        line += t;
    }
    last_s_ = now_s;
    last_ = now;
    if (line.empty()) return;
    NXLOG_I(kTag, "domains (%s, %s): %s", side_, why ? why : (first ? "first" : "changed"), line.c_str());
}

}  // namespace nxrt::games::pkp::world::domains
