// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: the player's own strafe camera (pkp_terminal_camera.h).
#include "world/terminal/pkp_terminal_camera.h"

#include <optional>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_players.h"
#include "world/terminal/pkp_terminal_own_file.h"

namespace nxrt::games::pkp::world::terminal::camera {
namespace {

namespace L = layout;
using proto::kTag;

constexpr const char* kKey = "strafe_camera";
constexpr uint64_t kSwitchDeadlineNs = 5'000'000'000ull;   // the game refuses its switch while something else holds the camera
constexpr uint64_t kCloseNs = 3'000'000'000ull;            // longer than any of the game's own moves of the camera
constexpr uint64_t kCloseAgainNs = 30'000'000'000ull;

// Game thread.
uint64_t g_base = 0;
bool g_kept = false;                 // the choice on this PC; off while the player never made one, as in a new game
std::optional<bool> g_on;            // the save's bit while a world is up, once it is this player's
uint64_t g_up_ns = 0;                // when the world came up
uint64_t g_close_ns = 0, g_close_logged_ns = 0;
int g_preset = -1;
uint32_t g_follows = ~0u, g_follow_logs = 0;   // which camera is in use and what keeps the follow camera from following
uint32_t g_presets = 0;

const char* word(bool on) { return on ? "on" : "off"; }

uint64_t manager() { return guest::deref(guest::deref(g_base + L::kGotCameraMgr)); }

// One line with all that decides the distance.
void log_state(const char* what, uint64_t cm, uint64_t cam) {
    const auto f = [cam](uint64_t off) { return static_cast<double>(guest::rd<float>(cam + off)); };
    const auto b = [cam](uint64_t off) { return static_cast<unsigned>(guest::rd<uint8_t>(cam + off)); };
    NXLOG_I(kTag, "camera: %s: in use %d, distance %.2f, wanted %.2f, base %.2f, preset %u before %u kept %u, holds %u %u moving %u, set by hand %u, late step %u, locks %u %u, strafe %s", what,
            static_cast<int>(static_cast<int8_t>(guest::rd<uint8_t>(cm + L::kCamMgrActive))), f(L::kCamOffDist), f(L::kCamOffDistTgt), f(L::kCamOffDistBase),
            b(L::kCamOffPresetNow), b(L::kCamOffPresetLast), b(L::kCamOffPresetSaved), b(L::kCamOffHold), b(L::kCamOffHold + 1), b(L::kCamOffHoldMove),
            b(L::kCamOffManual), b(L::kCamOffLate), b(L::kCamOffLock), b(L::kCamOffLock + 1), g_on ? word(*g_on) : "not settled");
}

void watch(uint64_t cm, uint64_t cam, uint64_t now) {
    // After the credits the camera stayed where the last scene had it (#1660): every change of who owns the view.
    if (L::kCamOffLock) {
        const uint32_t follows = guest::rd<uint8_t>(cm + L::kCamMgrActive) | uint32_t{guest::rd<uint8_t>(cam + L::kCamOffLate)} << 8 |
                                 uint32_t{guest::rd<uint8_t>(cam + L::kCamOffLock)} << 16 | uint32_t{guest::rd<uint8_t>(cam + L::kCamOffLock + 1)} << 24;
        if (follows != g_follows) {
            g_follows = follows;
            if (++g_follow_logs <= 200 || g_follow_logs % 50 == 0) log_state("another camera or lock", cm, cam);
        }
    }
    if (const int preset = guest::rd<uint8_t>(cam + L::kCamOffPresetNow); preset != g_preset) {
        g_preset = preset;
        if (++g_presets <= 40 || g_presets % 25 == 0) log_state("another preset", cm, cam);
    }
    const float dist = guest::rd<float>(cam + L::kCamOffDist), wanted = guest::rd<float>(cam + L::kCamOffDistTgt), base = guest::rd<float>(cam + L::kCamOffDistBase);
    const bool close = guest::rd<uint8_t>(cm + L::kCamMgrActive) == 0 && (dist < wanted * 0.9f || dist < base * 0.75f);
    if (!close) {
        if (g_close_ns && g_close_logged_ns > g_close_ns) log_state("back at its distance", cm, cam);
        g_close_ns = 0;
        return;
    }
    if (!g_close_ns) g_close_ns = now;
    if (now - g_close_ns < kCloseNs || (g_close_logged_ns && now - g_close_logged_ns < kCloseAgainNs)) return;
    g_close_logged_ns = now;
    log_state("closer than its distance for seconds", cm, cam);
}

}  // namespace

void start(uint64_t base) {
    g_base = L::kStrafeBit ? base : 0;
    g_on.reset();
    g_up_ns = 0;
    const std::optional<std::string> line = own_file::get(kKey);
    g_kept = line && *line == "1";
}

void stop() { g_base = 0; }

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base) return;
    const uint64_t root = stage_up ? guest::deref(g_base + L::kSaveRoot) : 0, cm = root ? manager() : 0;
    const uint64_t cam = cm + L::kCamMgrFollow0;
    uint8_t flags = 0;
    if (!cm || !guest::ok(cm + L::kCamMgrActive, 1) || !guest::ok(cam, L::kCamOffHoldMove + 1) || !players::in_slot(g_base, 0) ||
        !guest::read(root + L::kStrafeWord, flags)) {
        g_on.reset();
        g_up_ns = g_close_ns = 0;
        g_preset = -1;
        g_follows = ~0u;
        return;
    }
    const uint64_t now = qpc::now_ns();
    bool on = (flags & L::kStrafeBit) != 0;
    if (!g_on) {   // a world came up, with the bit of the server's save
        if (!g_up_ns) {
            g_up_ns = now;
            NXLOG_I(kTag, "camera: the world came with the strafe camera %s, this player's own choice is %s", word(on), word(g_kept));
        }
        if (on != g_kept) {
            guest::call(c, g_base + L::kStrafeSwitch, cam, g_kept, 0);
            on = guest::read(root + L::kStrafeWord, flags) && (flags & L::kStrafeBit);
            if (on != g_kept && now - g_up_ns < kSwitchDeadlineNs) return;   // the next frame asks again
        }
        g_on = on;
        log_state(on == g_kept ? "world up" : "world up, THE GAME DID NOT TAKE THE PLAYER'S CHOICE", cm, cam);
    } else if (on != *g_on) {
        g_on = g_kept = on;
        const bool kept = own_file::set({{kKey, on ? "1" : "0"}});
        NXLOG_I(kTag, "camera: this player's game put the strafe camera %s, %s on this PC", word(on), kept ? "kept" : "NOT kept");
    }
    watch(cm, cam, now);
}

}  // namespace nxrt::games::pkp::world::terminal::camera
