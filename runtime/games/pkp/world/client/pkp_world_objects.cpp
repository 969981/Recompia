// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the world objects the player presses (pkp_world_objects.h).
#include "world/client/pkp_world_objects.h"

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::client::objects {
namespace {

using proto::kTag;
namespace L = layout;

uint64_t g_base = 0;
uint64_t g_obj = 0, g_obj_vt = 0;   // the PC object last pressed (game thread)
int g_watch = 0;                    // frames left to watch its open
uint64_t g_presses = 0;

uint8_t pass_busy() {
    const uint64_t cmh = guest::deref(g_base + L::kCharaManagerRoot);
    const uint64_t a = cmh + L::kCharaManagerOffset + L::kComfortPassBusy;
    return cmh && guest::ok(a, 1) ? guest::rd<uint8_t>(a) : 0xff;
}

// The player's call of an object's interaction handler (x0 the object, w1 kind 4 = press): logged; a PC is watched until it opens.
int on_press(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    const uint64_t obj = c->x[0];
    const uint64_t vt = guest::ok(obj, 8) ? guest::rd<uint64_t>(obj) : 0;
    const uint64_t handler = vt && guest::ok(vt + L::kObjectPressSlot, 8) ? guest::rd<uint64_t>(vt + L::kObjectPressSlot) : 0;
    ++g_presses;
    NXLOG_I(kTag, "objects: press %llu: object 0x%llx (vtable main+0x%llx, handler main+0x%llx, kind %llu); comfort pass busy %u",
            static_cast<unsigned long long>(g_presses), static_cast<unsigned long long>(obj), static_cast<unsigned long long>(vt ? vt - g_base : 0),
            static_cast<unsigned long long>(handler ? handler - g_base : 0), static_cast<unsigned long long>(c->x[1] & 0xff), pass_busy());
    if (vt == g_base + L::kPcClass) {
        g_obj = obj;
        g_obj_vt = vt;
        g_watch = kWatchFrames;
    }
    return 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    g_obj = g_obj_vt = 0;
    g_watch = 0;
    g_presses = 0;
    hooks.add_mid(base + L::kObjectPressCall, &on_press);
    NXLOG_I(kTag, "objects: the presses on world objects are logged (a PC's open is watched for %d frames)", kWatchFrames);
}

void remove() { g_base = 0; }

void game_frame(bool up) {
    if (!g_base || !up || g_watch <= 0) return;
    if (!guest::ok(g_obj, L::kPcMenuOpen + 1) || guest::rd<uint64_t>(g_obj) != g_obj_vt) {
        g_watch = 0;
        return;
    }
    const uint8_t pending = guest::rd<uint8_t>(g_obj + L::kPcPending), open = guest::rd<uint8_t>(g_obj + L::kPcMenuOpen);
    --g_watch;
    if (open) {
        NXLOG_I(kTag, "objects: the PC 0x%llx opened its menu (%d frames after the press)", static_cast<unsigned long long>(g_obj), kWatchFrames - g_watch);
        g_watch = 0;
    } else if (!pending) {
        NXLOG_I(kTag, "objects: the PC 0x%llx dropped its press without a menu", static_cast<unsigned long long>(g_obj));
        g_watch = 0;
    } else if (g_watch == 0) {
        NXLOG_W(kTag, "objects: the PC 0x%llx still waits to open %d frames after the press (pending %u, timer %.3f, comfort pass busy %u)",
                static_cast<unsigned long long>(g_obj), kWatchFrames, pending, static_cast<double>(guest::rd<float>(g_obj + L::kPcTimer)), pass_busy());
    }
}

}  // namespace nxrt::games::pkp::world::client::objects
