// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: the start-up report of the parts not ported yet (pkp_port.h).
#include "core/pkp_port.h"

#include <iterator>

#include "nxrt/log.h"

namespace nxrt::games::pkp {
namespace {

constexpr const char* kTag = "pkp";
constexpr const char* kNames[] = {"base", "items", "talks", "follow", "abilities", "travel", "shop", "quests", "buildings", "habitats", "weather"};
static_assert(std::size(kNames) == static_cast<size_t>(Part::Count));

// The values without a checked 3.0.0 value, by the part that uses them first. A value without a name of its own is given as file:line.
struct Open {
    Part part;
    int values;
    const char* names;
};
constexpr Open kOpen[] = {
#include "core/pkp_port_open.inc"
};

}  // namespace

void log_port_state(const char* program) {
    if constexpr (kGameBuild == 201) return;
    int off = 0;
    for (size_t i = 0; i < std::size(kNames); ++i) {
        const Part p = static_cast<Part>(i);
        int open = 0;
        for (const Open& o : kOpen)
            if (o.part == p) open += o.values;
        if (!ported(p)) ++off;
        NXLOG_I(kTag, "port to game build %d (%s): part %s is %s, %d values not checked yet", kGameBuild, program, kNames[i],
                ported(p) ? "ON" : "OFF", open);
        for (const Open& o : kOpen)
            if (o.part == p) NXLOG_I(kTag, "port: %s, not checked: %s", kNames[i], o.names);
    }
    NXLOG_I(kTag, "port to game build %d (%s): %d of %zu parts are off", kGameBuild, program, off, std::size(kNames));
}

}  // namespace nxrt::games::pkp
