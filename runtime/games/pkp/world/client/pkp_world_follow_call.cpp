// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the player's own follow call (pkp_world_follow_call.h).
#include "world/client/pkp_world_follow_call.h"

#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::client::follow_call {
namespace {

using proto::kTag;
namespace L = layout;

uint64_t g_base = 0;
std::mutex g_mu;
std::vector<proto::Intent> g_out;
uint32_t g_seq = 0;
uint64_t g_sent = 0, g_other = 0, g_not_resident = 0;

// Entry kFollowCall(w0 lane, x1 &u16 creature id, w2, w3).
int on_call(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    const uint64_t from = c->x[30] - g_base;
    const uint16_t id = guest::ok(c->x[1], 2) ? guest::rd<uint16_t>(c->x[1]) : 0;
    if (from != L::kFollowCallFromPlayer) {
        if (++g_other <= 20 || g_other % 100 == 0)
            NXLOG_I(kTag, "follow call: 0x404e34(lane %llu, creature 0x%x) from main+0x%llx (not the player's call): let through (%llu)", c->x[0] & 0xff,
                    id, static_cast<unsigned long long>(from), static_cast<unsigned long long>(g_other));
        return 0;
    }
    const uint32_t chara = residents::chara_of(g_base, residents::actor_by_id(g_base, id));
    if (chara >= L::kCharaCount) {
        if (++g_not_resident <= 20 || g_not_resident % 100 == 0)
            NXLOG_I(kTag, "follow call: the player's call at creature 0x%x (lane %llu): not a resident here: cut, nothing sent (%llu)", id, c->x[0] & 0xff,
                    static_cast<unsigned long long>(g_not_resident));
    } else {
        proto::Intent in;
        in.type = proto::IntentType::Follow;
        in.chara = static_cast<uint16_t>(chara);
        in.actor = id;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            in.seq = kSeqBase + ++g_seq;
            g_out.push_back(in);
        }
        ++g_sent;
        NXLOG_I(kTag, "follow call: the player's call at resident %u (creature 0x%x, lane %llu, %llu %llu): sent as follow intent %u, not invited here (%llu)",
                chara, id, c->x[0] & 0xff, c->x[2] & 1, c->x[3] & 1, in.seq, static_cast<unsigned long long>(g_sent));
    }
    c->x[0] = 0;
    return 1;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    g_sent = g_other = g_not_resident = 0;
    hooks.add_entry(base + L::kFollowCall, &on_call);
    NXLOG_I(kTag, "follow call: the player's follow call 0x%llx becomes a follow intent (the server keeps the party)",
            static_cast<unsigned long long>(L::kFollowCall));
}

void remove() {
    NXLOG_I(kTag, "follow call: off (%llu sent, %llu other callers let through, %llu not residents)", static_cast<unsigned long long>(g_sent),
            static_cast<unsigned long long>(g_other), static_cast<unsigned long long>(g_not_resident));
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.clear();
    g_base = 0;
}

std::vector<proto::Intent> take() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<proto::Intent> v;
    v.swap(g_out);
    return v;
}

}  // namespace nxrt::games::pkp::world::client::follow_call
