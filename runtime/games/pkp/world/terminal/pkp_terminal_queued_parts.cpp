// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: objects that Water Gun takes away or changes (pkp_terminal_queued_parts.h).
#include "world/terminal/pkp_terminal_queued_parts.h"

#include <algorithm>
#include <array>
#include <mutex>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"
#include "world/terminal/pkp_terminal_input.h"
#include "world/terminal/pkp_terminal_writer_log.h"

extern "C" bool pkp_terminal_applying();

namespace nxrt::games::pkp::world::terminal::queued_parts {
namespace {

namespace L = layout;
using proto::kTag;
using Cell = std::array<int16_t, 3>;

struct Entry {
    Cell cell{};
    uint16_t part = 0;
    uint64_t actor = 0, at_ns = 0;
    uint32_t cast = 0;
    bool spray = false;
};

// The writer call at hand.
struct Call {
    const ::Ctx* ctx = nullptr;
    Entry entry;
    bool sent = false;
    const char* why = nullptr;
};

constexpr uint64_t kKeepNs = 2'000'000'000ull;   // the game works its list off in the next step
constexpr size_t kMax = 64;                      // as many as the game's list holds

std::mutex g_mu;
std::vector<Entry> g_entries;
uint64_t g_base = 0;
thread_local Call g_call;

bool shown(uint64_t n) { return n <= 100 || n % 25 == 0; }

bool ours(const ::Ctx* c, uint64_t fp, uint64_t returns_to) {
    return g_call.ctx == c && guest::ok(fp, 16) && guest::deref(fp + 8) == g_base + returns_to;
}

bool send(const ::Ctx* c, uint64_t msg, bool replace) {
    const Entry& e = g_call.entry;
    g_call.sent = input::route_terrain(c, msg, e.cast, L::kWaterGunAbility, false, replace, !replace);
    if (!g_call.sent) g_call.why = "no route (tunnel or cast)";
    return true;
}

}  // namespace

void install(uint64_t base) { g_base = base; }

void note(uint64_t object, uint64_t actor, uint32_t cast, bool spray) {
    if (!guest::ok(object + L::kObjectPart, 8)) return;
    Entry e;
    e.part = guest::rd<uint16_t>(object + L::kObjectPart);
    for (size_t i = 0; i < e.cell.size(); ++i) e.cell[i] = guest::rd<int16_t>(object + L::kObjectCell + i * 2);
    e.actor = actor;
    e.cast = cast;
    e.spray = spray;
    e.at_ns = qpc::now_ns();
    std::lock_guard<std::mutex> lk(g_mu);
    size_t late = std::erase_if(g_entries, [&](const Entry& o) { return o.cell == e.cell || e.at_ns - o.at_ns > kKeepNs; });
    if (g_entries.size() >= kMax) {
        g_entries.erase(g_entries.begin());
        ++late;
    }
    g_entries.push_back(e);
    static uint64_t count = 0;
    if (const uint64_t n = ++count; shown(n) || late)
        NXLOG_I(kTag, "water gun: cast %u: the object 0x%x at (%d,%d,%d) asks to go or to change (time %llu)%s", cast, unsigned(e.part), e.cell[0],
                e.cell[1], e.cell[2], static_cast<unsigned long long>(n), late ? ", an older one was never carried out" : "");
}

bool online(const ::Ctx* c, uint64_t returns_to) {
    if (g_call.ctx != c || returns_to != g_base + L::kRemovePartsOnlineReturn) return false;
    writer_log::forced(writer_log::Forced::PartRemove, writer_log::asks_host());
    return true;
}

bool send_remove(const ::Ctx* c, uint64_t msg, uint64_t fp) {
    if (g_call.ctx != c) return false;
    if (!ours(c, fp, L::kQueuedRemoveReturn) || msg != fp - L::kRemovePartsMessage || !guest::ok(msg, L::kRemovePartsSize)) {
        g_call.why = "the remover's frame is not as expected";
        return true;
    }
    return send(c, msg, false);
}

bool send_replace(const ::Ctx* c, uint64_t msg) {
    if (g_call.ctx != c) return false;
    const uint64_t fp = c->x[29];
    if (!ours(c, fp, L::kQueuedReplaceReturn) || msg != fp - L::kReplacePartsFrameOffset || !guest::ok(msg, L::kReplacePartsSize)) {
        g_call.why = "the changer's frame is not as expected";
        return true;
    }
    return send(c, msg, true);
}

// The list's next entry goes to a part writer. True: water of the own player asked for it, and until pkp_queued_end the writer may ask the
// server in its name.
extern "C" bool pkp_queued_begin(const ::Ctx* c, uint64_t cell) {
    if (g_call.ctx || pkp_terminal_applying() || !guest::ok(cell, 6)) return false;
    Cell at;
    for (size_t i = 0; i < at.size(); ++i) at[i] = guest::rd<int16_t>(cell + i * 2);
    Entry e;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        const auto it = std::find_if(g_entries.begin(), g_entries.end(), [&](const Entry& o) { return o.cell == at; });
        if (it == g_entries.end()) return false;
        e = *it;
        g_entries.erase(it);
    }
    // The player may have picked another ability since, and water without a cast has no number left. Both get one for this one request.
    if (e.spray || input::water_cast(e.actor) != e.cast) {
        e.cast = input::begin_spray(e.actor);
        e.spray = e.cast != 0;
    }
    g_call = {c, e, false, e.cast ? "the game's writer did not come to its message" : "no number for the request"};
    return true;
}

extern "C" bool pkp_queued_part(const ::Ctx* c) { return g_call.ctx == c && g_call.entry.cast; }

extern "C" void pkp_queued_end(const ::Ctx* c, bool own) {
    if (!own || g_call.ctx != c) return;
    const Entry& e = g_call.entry;
    if (e.spray) input::end_spray();
    static uint64_t count = 0;
    if (const uint64_t n = ++count; shown(n) || !g_call.sent)
        NXLOG_I(kTag, "water gun: cast %u: object 0x%x at (%d,%d,%d) %s%s (time %llu)", e.cast, unsigned(e.part), e.cell[0], e.cell[1], e.cell[2],
                g_call.sent ? "asked the server" : "NOT ASKED FOR: ", g_call.sent ? "" : g_call.why, static_cast<unsigned long long>(n));
    g_call = {};
}

}  // namespace nxrt::games::pkp::world::terminal::queued_parts
