// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: what the creatures offer at their stands (pkp_terminal_stands.h).
#include "world/terminal/pkp_terminal_stands.h"

#include <map>
#include <mutex>
#include <set>

#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_residents.h"
#include "world/shared/pkp_world_stands.h"

namespace nxrt::games::pkp::world::terminal::stands {
namespace {

namespace L = layout;
namespace ws = world::stands;
using proto::kTag;

struct Shown {
    uint64_t actor = 0;   // the creature that was told
    ws::Record record;
    int goods = -2;       // laid out here, for the log
    int tells = 0;        // how often its stand was told without taking the creature
};

constexpr int kTellFrames = 600;

uint64_t g_base = 0;
std::mutex g_mu;
std::map<uint16_t, ws::Record> g_wanted;   // what the server said last
// Game thread.
std::map<uint16_t, Shown> g_shown;
std::set<uint16_t> g_absent;   // wanted, but the creature is not here yet

void close(::Ctx* c, uint16_t id, const Shown& s) {
    const uint64_t actor = residents::actor_by_id(g_base, id);
    ws::Record r = s.record;
    r.open = false;
    if (actor && actor == s.actor) ws::apply(c, g_base, actor, r);
    else ws::leave(c, g_base, id, r);
    NXLOG_I(kTag, "stand: creature 0x%x (here: %d) is no longer at its stand, %s", id, actor ? 1 : 0, ws::text(r).c_str());
}

void show(::Ctx* c, uint16_t id, const ws::Record& want) {
    const uint64_t actor = residents::actor_by_id(g_base, id);
    if (!actor) {   // it comes with the server's next record of the creature itself
        if (g_absent.insert(id).second) NXLOG_I(kTag, "stand: creature 0x%x is not here yet, its stand waits", id);
        return;
    }
    g_absent.erase(id);
    Shown& s = g_shown[id];
    if (s.actor == actor && ws::only_sold(s.record, want)) {
        if (!(s.record == want)) ws::apply_wares(c, g_base, actor, want);
    } else {
        if (s.actor) close(c, id, s);   // the reader tells a stand only when the creature was at none before
        ws::apply(c, g_base, actor, want);
        s.goods = -2;
    }
    s.actor = actor;
    s.record = want;
    uint16_t owner = 0;
    const int goods = ws::laid_out(c, g_base, want, &owner);
    if (goods < 0 || owner == id) s.tells = 0;
    else if (s.tells < kTellFrames) {   // the stand came later than the creature, or was made anew
        if (!s.tells) NXLOG_I(kTag, "stand: the stand of creature 0x%x belongs to creature 0x%x, telling it", id, owner);
        ws::tell(c, g_base, actor);
        if (++s.tells == kTellFrames) NXLOG_W(kTag, "stand: the stand of creature 0x%x did not take it in %d frames, given up", id, kTellFrames);
    }
    if (goods == s.goods) return;
    s.goods = goods;
    NXLOG_I(kTag, "stand: creature 0x%x, %s; %d goods laid out here for creature 0x%x; %s", id, ws::text(want).c_str(), goods, owner,
            residents::worn_text(g_base, actor).c_str());
}

}  // namespace

void start(uint64_t base) {
    stop();
    g_base = base;
}

void stop() {
    g_base = 0;
    g_shown.clear();
    g_absent.clear();
    std::lock_guard<std::mutex> lk(g_mu);
    g_wanted.clear();
}

void on_incoming(const proto::GameEvent& msg) {
    ws::Record r;
    if (!ws::parse(msg.data, &r)) {
        NXLOG_W(kTag, "stand: a record of %zu bytes for creature 0x%x is not one this client knows", msg.data.size(), msg.row);
        return;
    }
    NXLOG_I(kTag, "stand: from the server, creature 0x%x, %s", msg.row, msg.row ? ws::text(r).c_str() : "start over");
    std::lock_guard<std::mutex> lk(g_mu);
    if (!msg.row) g_wanted.clear();
    else if (r.open) g_wanted[msg.row] = std::move(r);
    else g_wanted.erase(msg.row);
}

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base) return;
    if (!stage_up) {   // the creatures and the stands went with the area
        g_shown.clear();
        g_absent.clear();
        return;
    }
    std::map<uint16_t, ws::Record> wanted;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        wanted = g_wanted;
    }
    for (auto it = g_shown.begin(); it != g_shown.end();) {
        if (wanted.count(it->first)) {
            ++it;
            continue;
        }
        close(c, it->first, it->second);
        it = g_shown.erase(it);
    }
    for (const auto& [id, r] : wanted) show(c, id, r);
}

}  // namespace nxrt::games::pkp::world::terminal::stands
