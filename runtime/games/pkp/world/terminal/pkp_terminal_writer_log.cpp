// SPDX-License-Identifier: GPL-3.0-or-later
// Log only: the game's own cell writers on the visitor (pkp_terminal_writer_log.h).
#include "world/terminal/pkp_terminal_writer_log.h"

#include <array>
#include <map>
#include <tuple>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "world/shared/pkp_world_trace.h"

extern "C" bool pkp_terminal_applying();

namespace nxrt::games::pkp::world::terminal::writer_log {
namespace {

namespace L = layout;

uint64_t g_base = 0;

// What the game's role questions read.
struct Role {
    unsigned session = 0xff, own_bag = 0xff, ready = 0xff, gate = 0xff;
    uint32_t phase = 0xffffffffu;
};

unsigned byte_at(uint64_t at) { return guest::ok(at, 1) ? guest::rd<uint8_t>(at) : 0xffu; }

Role role() {
    Role r;
    if (const uint64_t gm = guest::deref(g_base + L::kGameState)) {
        r.session = byte_at(gm + L::kStateSession);
        r.own_bag = byte_at(gm + L::kStateOwnBag);
        r.ready = byte_at(gm + L::kStateStageReady);
    }
    if (const uint64_t net = guest::deref(guest::deref(g_base + L::kOwnMemberIndexRef))) r.gate = byte_at(net + L::kSendGateFlag);
    if (const uint64_t island = guest::deref(guest::deref(g_base + L::kIslandRoot))) guest::read(island + L::kIslandPhase, r.phase);
    return r;
}

// The writer's own questions, in its order. flags: the block edit's descriptor flags, 0 for a part. Null: it would ask the host.
const char* applies_here(const Role& r, unsigned flags) {
    if (!r.ready) return "stage not ready";
    if (r.phase >= 3 && r.phase <= 14) return "island loading";
    if (!(r.session & L::kSessionOnline) || (r.own_bag & 1)) return "not online";
    if ((flags & 0x50) == 0x40 || (flags & 0x2000)) return "edit marked local";
    if (r.session & L::kSessionHost) return "host";
    if (!(r.session & L::kSessionVisitor)) return "no visitor";
    if ((r.gate & 1) && !(flags & 0x1000)) return "send gate raised";
    return nullptr;
}

// Every kind of line a few times, then at each doubling: a held ability cannot flood the log.
bool due(uint64_t n) { return n <= 3 || !(n & (n - 1)); }

void write(const ::Ctx* c, const char* writer, unsigned flags, bool admitted, int x, int y, int z, unsigned wanted) {
    const Role r = role();
    const char* here = applies_here(r, flags);
    static std::map<std::tuple<const char*, uint64_t, unsigned, const char*, bool>, uint64_t> counts;
    const uint64_t caller = c->x[30] - g_base;
    const uint64_t n = ++counts[{writer, caller, flags, here, admitted}];
    if (!due(n)) return;
    trace::activity(trace::client,
                    "cell writer %s caller=+%llx flags=%04x: the game would %s%s%s; ours: %s; number %llu "
                    "(cell %d,%d,%d wanted=%u session=%02x own_bag=%02x ready=%u phase=%u gate=%02x)",
                    writer, static_cast<unsigned long long>(caller), flags, here ? "apply it here: " : "ask the host", here ? here : "",
                    (flags & 6) == 6 ? ", and may reshape neighbours first" : "", admitted ? "in a scope" : "no swing scope",
                    static_cast<unsigned long long>(n), x, y, z, wanted, r.session, r.own_bag, r.ready, r.phase, r.gate);
}

}  // namespace

void install(uint64_t base) { g_base = base; }

void block(const ::Ctx* c, bool admitted) {
    if (!g_base || pkp_terminal_applying()) return;
    const uint64_t edit = c->x[6];
    const bool readable = guest::ok(edit, L::kEditDescriptorSize);
    unsigned flags = readable ? guest::rd<uint16_t>(edit + L::kEditDescriptorFlags) : 0;
    if constexpr (kGameBuild >= 300)   // bits 12 to 15 have a word of their own there
        flags = (flags & 0xfffu) | (readable ? (guest::rd<uint16_t>(edit + L::kEditDescriptorFlagsHigh) & 0xfu) << 12 : 0u);
    write(c, "block", flags, admitted, int32_t(c->x[1]), int32_t(c->x[2]), int32_t(c->x[3]), uint32_t(c->x[4]));
}

void part_add(const ::Ctx* c) {
    if (!g_base || pkp_terminal_applying()) return;
    const uint64_t rec = c->x[1];
    if (!guest::ok(rec, 8)) return;
    write(c, "part add", 0, false, guest::rd<int16_t>(rec + 2), guest::rd<int16_t>(rec + 4), guest::rd<int16_t>(rec + 6),
          guest::rd<uint16_t>(rec));
}

bool asks_host() { return g_base && !applies_here(role(), 0); }

void forced(Forced where, bool native) {
    static constexpr const char* kNames[] = {"block online", "block visitor", "part removal", "activation"};
    static std::array<std::array<uint64_t, 2>, 4> counts{};
    auto& at = counts[static_cast<size_t>(where)];
    if (!due(++at[native])) return;
    const Role r = role();
    trace::activity(trace::client, "forced role %s: the game's own answer %s (same %llu times, different %llu times; session=%02x own_bag=%02x gate=%02x)",
                    kNames[static_cast<size_t>(where)], native ? "is the same" : "DIFFERS", static_cast<unsigned long long>(at[1]),
                    static_cast<unsigned long long>(at[0]), r.session, r.own_bag, r.gate);
}

}  // namespace nxrt::games::pkp::world::terminal::writer_log
