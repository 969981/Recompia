// SPDX-License-Identifier: GPL-3.0-or-later
// The headset's views that go with the character (pkp_vr_follow.h). The follow camera's own eye is not used: it bobs, tilts and is pushed in
// by walls. The room is put from the character's position, always upright, and is turned only by the player.
//
// First: the room's resting head is at the character's eyes (kEyes of the body's height, which its vtable slot kBodyHeight answers for the
// form it has now); a jump, a fall and a new block under the feet are followed slowly (nxrt/vr_first.h). Third: behind and above the character, following softly; when something solid is between them a steeper place is taken
// (kSlopes), and only when none is free one nearer to the character, in a cut, never by a ride through the wall. The body is always shown,
// somebody else in whom the camera would stand is not, nor who covers the character (veil). A menu changes nothing: it opens over the world as it stands.
//
// Turning: the right stick's x is taken from the game where its follow camera has just read it (kCamStick, only while the player may turn
// the camera), its y a little later (kCamStickY), and turns the room: in steps ([vr] snap_turn degrees, one for each push), or smoothly at [vr] turn_speed degrees a second when snap_turn is 0.
// Up and down is nearer and farther in Third. Both sticks tapped: behind the character; in First the way they face is straight ahead.
// Walking: the game walks along its follow camera's yaw, so that yaw is written after every view: where the player looks in First, away from
// the camera in Third. Camera aim gets the head's ray in First (aim::set_pointer), unless a hand builds.
//
// The player's own body is hidden in First with the game's own reason for it, "too close to the camera of view 0": bit 0 at body +
// kHideReasons (kActorFadeSet(body, kind, on); kind 1 is view 1's). Everything drawn for the body follows it within 0.25 s, in that view only:
// what it wears, holds and is disguised as too. The game sets it anew in every frame from how near the camera is to the head, so on 3.0.0 that
// distance (kNearCfg) is made endless meanwhile and the game goes on hiding it by itself. The follow camera's update does not run in cutscenes
// and photo mode, so game_frame takes both back as soon as First was not placed for a few frames.
#include "render/pkp_vr_follow.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <iterator>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "input/pkp_aim.h"
#include "input/pkp_play_internal.h"
#include "input/pkp_vr_build.h"
#include "nxrt/config.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "nxrt/vr_first.h"
#include "nxrt/vr_room.h"
#include "ui/pkp_screens.h"
#include "../../../src/os/xr_controls.h"

namespace nxrt::games::pkp::vr_follow {
namespace {

using guest::rd;
using guest::wr;

constexpr uint64_t kBodyHeight = 0x28;                          // body vtable +: () -> s0, its height now
constexpr uint64_t kHideReasons = V300(0x25c4ull, 0x241cull);   // body +: the reasons that hide it (kActorFadeSet's kinds, one bit each)
constexpr uint32_t kHideKind = 0;
constexpr uint64_t kNearTable = 0x40, kNearCfg = V300(0x6b0ull, 0ull);   // in *kGotVisCfg: a table, and in it the s32 distance to the head that counts as too close
constexpr float kEyes = 0.87f;                                  // of the height
constexpr float kLifeUnits = 100.f, kThirdUnits = 285.f;        // world units in a metre: a block is a metre in First, 35 cm in Third
constexpr float kFar = 540.f, kFarLeast = 296.f, kFarMost = 985.f;   // Third: from the character's eyes; as far as the stick goes, two steps each way
constexpr int kSteps = 8;                                       // the places tried between them and the character
constexpr float kNearest = 135.f, kSteepFrom = 270.f;           // never nearer than 47 cm, steep only from 95 cm
constexpr float kSlopes[] = {0.28f, 0.5f};                      // how steep, radians
constexpr float kLag = 200.f;                                   // the most it falls behind on one axis, also in a long fall
constexpr float kDrift = 90.f;                                  // the most it falls behind over the ground from kFar, less from nearer: 10 degrees
constexpr float kJump = 400.f;                                  // world units in one frame: a warp, not a walk
constexpr uint64_t kStickInput = V300(0x35fa768ull, 0x3483d40ull), kLeftStick = V300(0x2d0ull, 0x270ull);   // main +: -> -> the sticks; float x, y of player 0
constexpr uint64_t kLockedNs = 1'000'000'000, kFreeNs = 300'000'000, kOpenNs = 1'500'000'000, kBehindNs = 400'000'000;
constexpr float kPi = 3.14159265f;

struct State {
    uint64_t base = 0, last_ns = 0, free_ns = 0, busy_ns = 0, tight_ns = 0, seen_ns = 0;
    vr::View kind = vr::View::Screen;   // placed last; Screen: the next place starts anew
    vr::Stage stage;
    float room = 0;                     // the way the room faces, atan2(x, z); a turn to the right lowers it
    float ahead = 0;                    // Third: from the camera to the character
    float yaw_off = 0;                  // the follow camera's yaw - atan2 of the way it looks: 0 or pi
    float rest[3] = {}, last[3] = {}, focus[3] = {}, at[3] = {}, vel[3] = {};
    float height = 0, share = 1, far_off = kFar;
    vr::HeadRise rise;                      // First
    float way = 0;                      // the way the stick walked last
    uint32_t in_room = 0;               // vr::Pose::room
    int slope = 0;
    float stick = NAN, stick_y = 0;     // its x as the game read it; NAN: not since it was taken
    os::xr::Push push;
    bool pointer = false, busy = false;
    int since = 100;                    // game frames since the last place
    uint64_t hidden = 0;                // the body hidden by us
    int near_was = 0, near_now = 0;     // the game's own kNearCfg while ours (near_now) is there
    int again = 0;                      // times the game had taken our reason away
    uint64_t veiled[layout::kManagerKind2Count] = {};   // the others hidden by us, by their slot
    uint64_t veil_ns[layout::kManagerKind2Count] = {};  // since when that is to change
    int veils = 0, veil_age = 0;        // game frames since the last veil()
};
State g;

float wrap(float a) { return std::remainder(a, 2 * kPi); }

float body_height(::Ctx* c, uint64_t body) {
    const uint64_t vt = rd<uint64_t>(body), fn = guest::ok(vt + kBodyHeight, 8) ? rd<uint64_t>(vt + kBodyHeight) : 0;
    if (!fn) return 0;
    ::Ctx after;
    guest::call_nf<1, 0>(c, fn, {body}, {}, &after);
    return after.v[0].f[0];
}

void reason(::Ctx* c, uint64_t body, bool on) {
    if (!body || !guest::ok(body + kHideReasons, 1) || ((rd<uint8_t>(body + kHideReasons) >> kHideKind & 1) != 0) == on) return;
    guest::call_nf<3, 1>(c, g.base + layout::kActorFadeSet, {body, kHideKind, on}, {0.f});
    ++g.again;
}

// 0: the game's own back.
void near_distance(int32_t want) {
    if (!kNearCfg || want == g.near_now) return;
    const uint64_t cfg = guest::deref(guest::deref(g.base + layout::kGotVisCfg)), table = cfg && guest::ok(cfg + kNearTable, 8) ? rd<uint64_t>(cfg + kNearTable) : 0;
    if (!table || !guest::ok(table + kNearCfg, 4)) return;
    if (!g.near_now) {
        const int32_t own = rd<int32_t>(table + kNearCfg);
        if (own <= 1 || own > 10000) return;   // not what we think it is, or still the stage's
        g.near_was = own;
    }
    wr<int32_t>(table + kNearCfg, want ? want : g.near_was);
    g.near_now = want;
}

void hide(::Ctx* c, uint64_t body) {
    near_distance(100'000);
    if (g.hidden != body) {
        g.hidden = body, g.again = 0;
        NXLOG_I("pkp", "headset: the player's body hidden, the game's own distance %d", g.near_was);
    }
    reason(c, body, true);
}

void show(::Ctx* c, uint64_t body) {
    if (!g.hidden) return;
    if (g.hidden == body) reason(c, body, false);
    g.hidden = 0;
    NXLOG_I("pkp", "headset: the player's body shown, set %d times", g.again);
}

}  // namespace

// The tests for a free place know only blocks, so somebody else can stand where the player's eyes are, who would see them from inside.
// Whoever does is hidden like the own body in First.
void veil(::Ctx* c, const float* eye) {
    g.veil_age = 0;
    if (!eye && !g.veils) return;
    const uint64_t pm = guest::deref(g.base + layout::kPlayerManager), now = qpc::now_ns();
    const bool there = pm && guest::ok(pm + layout::kManagerKind2, 8 * layout::kManagerKind2Count);
    g.veils = 0;
    for (uint64_t i = 0; i < layout::kManagerKind2Count; ++i) {
        const uint64_t who = there ? rd<uint64_t>(pm + layout::kManagerKind2 + 8 * i) : 0;
        uint64_t& ours = g.veiled[i];
        if (ours != who) ours = 0;   // gone, and its reason with it
        if (!who || (!eye && !ours) || !guest::ok(who + layout::kPosition, 12)) continue;
        bool want = false;
        if (eye) {
            float at[3];
            std::memcpy(at, reinterpret_cast<const void*>(who + layout::kPosition), sizeof at);
            const float more = ours ? 25.f : 0.f, away = std::hypot(at[0] - eye[0], at[2] - eye[2]), up = eye[1] - at[1];
            if (away < 200.f && up > -30.f - more && up < 530.f) {
                float tall = body_height(c, who);
                if (!(tall > 20.f && tall < 500.f)) tall = 130.f;
                want = away < 30.f + 0.35f * tall + more && up < tall + 30.f + more;
            }
        }
        if (want == (ours != 0)) g.veil_ns[i] = now;
        else if (eye && !want && now - g.veil_ns[i] < 600'000'000u) want = true;
        if (want && !ours) g.again = 0;
        if (want != (ours != 0)) NXLOG_I("pkp", "headset: somebody the camera stands in %s, slot %d, set %d times", want ? "hidden" : "shown", static_cast<int>(i), g.again);
        if (want || ours) reason(c, who, want);
        ours = want ? who : 0, g.veils += want;
    }
}

namespace {

// The big screen's moments: the character without input for a while and no screen of the game's up (a scene). Menus and talks stay in the world.
bool busy(uint64_t body, uint64_t now) {
    const bool menu = screens::menu_up(g.base), locked = rd<uint8_t>(body + layout::kInputLock) & layout::kInputLockBit;
    if (!locked || menu) g.free_ns = now;
    if (now - g.free_ns > kLockedNs) g.busy_ns = now;
    const bool b = now - g.busy_ns < kFreeNs;
    if (b != g.busy) NXLOG_I("pkp", "headset: %s (menu %d, no input %d)", b ? "to the big screen" : "back into the world", menu, locked);
    return g.busy = b;
}

// What the stick turns the room by now, radians to the right; spin: the rate of a smooth turn; zoom: 1 farther, -1 nearer.
float turned(float dt, float* spin, int* zoom) {
    using os::xr::Push;
    float x = NAN, y = 0;
    stick(x, y);
    const float step = static_cast<float>(std::clamp<int64_t>(config_get_int("vr", "snap_turn", 30), 0, 90)) * kPi / 180.f;
    const int push = g.push.step(x, y);
    *spin = 0, *zoom = push == Push::Up ? -1 : push == Push::Down ? 1 : 0;
    if (step == 0) {
        if (!(std::fabs(x) >= 0.25f) || std::fabs(y) > std::fabs(x)) return 0;
        *spin = x * static_cast<float>(std::clamp<int64_t>(config_get_int("vr", "turn_speed", 90), 20, 360)) * kPi / 180.f;
        return *spin * dt;
    }
    if (push != Push::Left && push != Push::Right) return 0;
    ++vr::did.turned;
    return static_cast<float>(push) * step;
}

void behind(int slope, float share, float out[3]) {
    const float flat = g.far_off * share * std::cos(kSlopes[slope]);
    out[0] = g.focus[0] - std::sin(g.ahead) * flat, out[1] = g.focus[1] + g.far_off * share * std::sin(kSlopes[slope]), out[2] = g.focus[2] - std::cos(g.ahead) * flat;
}

// Third: the place behind the character to have now, slope and share. At once out of something solid, soon when something stands between, back
// to a better one after that has been free for a while.
void third_place(::Ctx* c, float w, Blocked blocked, uint64_t now, bool anew) {
    const auto free = [&](int slope) {   // of kSteps
        int n = 0;
        for (float at[3]; n < kSteps; ++n) {
            behind(slope, static_cast<float>(n + 1) / kSteps, at);
            if (blocked(c, at[0], at[1], at[2], w)) break;
        }
        return n;
    };
    int slope = 0, n = free(0);
    if (n < kSteps - 1)
        if (const int m = free(1); m > n + 1 && static_cast<float>(m) * g.far_off >= kSteepFrom * kSteps) n = m, slope = 1;
    const float share = std::max(static_cast<float>(n) / kSteps, kNearest / g.far_off);
    const bool same = slope == g.slope && share == g.share, better = slope < g.slope || (slope == g.slope && share > g.share);
    if (same || !better) g.tight_ns = now;
    float at[3];
    behind(g.slope, g.share, at);
    if (same) g.seen_ns = now;
    if (anew || (!same && ((better ? now - g.tight_ns > kOpenNs : now - g.seen_ns > kBehindNs) || blocked(c, at[0], at[1], at[2], w)))) {
        g.slope = slope, g.share = share, g.seen_ns = now;
        NXLOG_I("pkp", "headset: third person from %.2f m, %.2f steep", static_cast<double>(g.far_off * share / kThirdUnits), static_cast<double>(kSlopes[slope]));
    }
}

bool takes_stick(::Ctx* c) {   // the view is ours: the game's hidden camera stays where it is
    const vr::View v = vr::view();
    return (v == vr::View::Stage || ((v == vr::View::First || v == vr::View::Third) && g.kind == v)) && rd<uint8_t>(c->x[19] + play_detail::kCamPlayer) == 0;
}

// Its y goes on to the pitch of that camera, which could go under the character and fade them; where it is read there is no hook site in the game's
// code (recomp/games/pkp/main.sites). So the pitch is put back at the start of every update, before anything is made of it.
int hook_field(::Ctx* c, uint64_t, void*) {
    static float pitch = NAN;
    const uint64_t cam = c->x[19];
    if (!takes_stick(c)) {
        if (rd<uint8_t>(cam + play_detail::kCamPlayer) == 0) pitch = NAN;
        return 0;
    }
    if (std::isnan(pitch)) pitch = rd<float>(cam + play_detail::kCamPitch);
    wr<float>(cam + play_detail::kCamPitch, pitch), wr<float>(cam + play_detail::kCamTwinPitch, pitch), wr<float>(cam + play_detail::kCamPitchRate, 0);
    return 0;
}

int hook_stick(::Ctx* c, uint64_t, void*) {
    if (!takes_stick(c)) return 0;
    g.stick = c->v[0].f[0], g.stick_y = vr::look_y.load(std::memory_order_relaxed);
    c->v[0].f[0] = 0;
    return 0;
}

}  // namespace

bool stick(float& x, float& y) {
    if (std::isnan(g.stick)) return false;
    x = std::exchange(g.stick, NAN), y = g.stick_y;
    return true;
}

bool walk_stick(float out[2]) {
    const uint64_t slot = rd<uint64_t>(g.base + kStickInput), input = guest::ok(slot, 8) ? rd<uint64_t>(slot) : 0;
    out[0] = out[1] = 0;
    if (guest::ok(input + kLeftStick, 8)) out[0] = rd<float>(input + kLeftStick), out[1] = rd<float>(input + kLeftStick + 4);
    return out[0] * out[0] + out[1] * out[1] > 0.06f;
}

bool place(::Ctx* c, uint64_t cam, const float view[8], vr::View kind, const vr::Pose& head, Blocked blocked, vr::Stage& out) {
    const uint64_t now = qpc::now_ns(), body = aim::player();
    if (!body || !guest::ok(body + layout::kInputLock, 1) || busy(body, now)) {
        g.kind = vr::View::Screen;
        return false;
    }
    const bool first = kind == vr::View::First, late = now - g.last_ns > 500'000'000;
    const float dt = std::clamp(static_cast<float>(now - g.last_ns) * 1e-9f, 0.001f, 0.1f);
    const auto ease = [dt](float seconds) { return 1.f - std::exp(-dt / seconds); };
    float pos[3];
    std::memcpy(pos, reinterpret_cast<const void*>(body + layout::kPosition), sizeof pos);
    float tall = body_height(c, body);
    if (!(tall > 20.f && tall < 500.f)) tall = 130.f;
    // a long frame alone changes nothing for who leans or has turned; a load that took them elsewhere does
    const bool anew = g.kind != kind || (late && std::fabs(pos[0] - g.last[0]) + std::fabs(pos[1] + kEyes * tall - g.last[1]) + std::fabs(pos[2] - g.last[2]) > kJump);
    g.last_ns = now, g.kind = kind, g.since = 0;
    g.height = anew ? tall : g.height + (tall - g.height) * ease(0.15f);
    const float eyes[3] = {pos[0], pos[1] + kEyes * g.height, pos[2]}, look = std::atan2(head.right[2], head.right[0]);   // look: the head's yaw, right is positive

    vr::Stage& s = g.stage;
    s.units = first ? kLifeUnits : kThirdUnits;
    if (anew) {   // the player looks where the game's camera did
        g.ahead = std::atan2(view[4] - view[0], view[6] - view[2]);
        g.room = g.ahead + look;
        g.yaw_off = std::fabs(wrap(rd<float>(cam + play_detail::kCamYaw) - g.ahead)) > kPi / 2 ? kPi : 0.f;
        std::copy(head.pos, head.pos + 3, g.rest);
        g.push = {}, g.in_room = head.room;
        NXLOG_I("pkp", "headset: view %d, body %.0f high, yaw offset %.0f", static_cast<int>(kind), static_cast<double>(tall), static_cast<double>(g.yaw_off));
    }
    int zoom = 0;
    const float turn = anew ? 0.f : turned(dt, &s.spin, &zoom);
    if (anew) g.stick = NAN, s.spin = 0;
    const bool back = vr::behind_asked.exchange(false) && !anew && guest::ok(body + layout::kHeading, 4), steps = !first && zoom;
    const float far_off = steps ? vr::next_distance(g.far_off, kFarLeast, kFarMost, zoom) : g.far_off;
    const bool zoomed = far_off != g.far_off;
    if (steps) ++(zoomed ? vr::did.zoomed : vr::did.refused);
    g.far_off = far_off;
    const bool moved_room = std::exchange(g.in_room, head.room) != head.room;
    if (moved_room && !back) {   // the headset's own recentre: the same view, straight ahead in the new room
        g.room = wrap((first ? g.way : g.ahead) + look);
        std::copy(head.pos, head.pos + 3, g.rest);
    }
    if (back) {   // the player looks where the character does
        g.ahead = wrap(rd<float>(body + layout::kHeading)), g.room = wrap(g.ahead + look);
        std::copy(head.pos, head.pos + 3, g.rest);
        ++vr::did.behind;
        NXLOG_I("pkp", "headset: behind the character");
    }
    float off[3], w[3];
    for (int i = 0; i < 3; ++i) {
        off[i] = head.pos[i] - g.rest[i];   // all of it, however far: the head is the player's
    }
    s.fx = std::sin(g.room), s.fz = std::cos(g.room);
    s.turn(off, w);
    if (turn != 0) {
        g.room = wrap(g.room - turn), g.ahead = wrap(g.ahead - turn);
        s.fx = std::sin(g.room), s.fz = std::cos(g.room);
        if (first) {   // about the head, which stays where it is: the same place in the turned room
            off[0] = w[2] * s.fx - w[0] * s.fz, off[2] = -w[0] * s.fx - w[2] * s.fz;
            g.rest[0] = head.pos[0] - off[0], g.rest[2] = head.pos[2] - off[2];
        } else {
            s.turn(off, w);
        }
    }

    // the place the room follows, and how fast it moves
    float to[3];
    const bool jump = anew || std::fabs(eyes[0] - g.last[0]) + std::fabs(eyes[1] - g.last[1]) + std::fabs(eyes[2] - g.last[2]) > kJump;
    // How slowly First follows a jump
    const bool air = vr::body_air.load(std::memory_order_relaxed);
    float high = eyes[1];
    if (jump) g.rise = {};
    else if (first)
        high = g.rise.step(g.focus[1], eyes[1], pos[1], air, 0.3f, dt,
                           [&](float y) { return blocked(c, eyes[0], y, eyes[2], view[3]); });
    for (int i = 0; i < 3; ++i) {
        g.focus[i] = jump ? eyes[i] : std::clamp(g.focus[i] + (eyes[i] - g.focus[i]) * (first ? 1.f : ease(i == 1 ? 0.5f : 0.25f)), eyes[i] - kLag, eyes[i] + kLag);
        g.last[i] = eyes[i];
    }
    if (first) g.focus[1] = high;
    if (const float x = g.focus[0] - eyes[0], z = g.focus[2] - eyes[2], d = std::hypot(x, z), most = kDrift * g.share; !first && d > most)
        g.focus[0] = eyes[0] + x * most / d, g.focus[2] = eyes[2] + z * most / d;
    bool cut = jump;     // no speed from it
    bool blink = jump;   // and so far that it comes out of the dark
    if (first) std::copy(g.focus, g.focus + 3, to);
    else {
        float was[3];
        behind(g.slope, g.share, was);
        third_place(c, view[3], blocked, now, jump || zoomed || back);
        behind(g.slope, g.share, to);
        const float moved = std::hypot(to[0] - was[0], to[1] - was[1], to[2] - was[2]);
        cut |= moved > 1.f || (turn != 0 && s.spin == 0);
        blink |= moved > 0.5f * s.units || (turn != 0 && s.spin == 0) || zoomed;
    }
    cut |= back || moved_room, blink |= back || moved_room;
    s.cut += turn != 0 && s.spin == 0;
    float speed = 0;
    for (int i = 0; i < 3; ++i) {
        g.vel[i] = jump ? 0.f : cut || (!first && turn != 0) ? g.vel[i] : g.vel[i] + ((to[i] - g.at[i]) / dt - g.vel[i]) * ease(0.08f);
        g.at[i] = to[i];
        speed += g.vel[i] * g.vel[i];
    }
    speed = std::sqrt(speed) / s.units;
    s.rush = std::max(std::clamp((speed - 0.2f) / 1.2f, 0.f, 1.f), s.spin != 0 ? 1.f : 0.f);
    // In First the vignette is stronger than the player's own setting: 78 % walking, all of it running and in a jump
    s.strict = first;
    if (first) {
        const float set = static_cast<float>(std::clamp<int64_t>(config_get_int("vr", "vignette", 50), 0, 100)) / 100.f;
        const bool leaps = g.rise.slow && std::fabs(eyes[1] - g.focus[1]) > 15.f && vr::body.load(std::memory_order_relaxed) != vr::Body::Glide;
        s.rush = std::max(vr::closes(speed, set, leaps), s.spin != 0 ? vr::closes(3.f, set, false) : 0.f);
    }
    std::copy(g.vel, g.vel + 3, s.vel);

    // the head goes where the player has it, one to one, also into a wall: then the light goes down. A place that is close to something itself says nothing.
    const float leant = std::hypot(w[0], w[1], w[2]) * s.units;
    vr::head_in_solid = leant > 15.f && blocked(c, to[0] + w[0] * s.units, to[1] + w[1] * s.units, to[2] + w[2] * s.units, view[3]) && !blocked(c, to[0], to[1], to[2], view[3]);
    float room[3];
    s.turn(head.pos, room);
    for (int i = 0; i < 3; ++i) s.at[i] = to[i] + (w[i] - room[i]) * s.units;


    const float way = first ? g.room - look : g.ahead;
    g.way = way;
    // where the stick walks to; the game's own turn back behind the character stays off
    const float yaw = wrap(way + g.yaw_off), yaw2 = yaw < 0 ? yaw + 2 * kPi : yaw;
    wr<float>(cam + play_detail::kCamYaw, yaw2), wr<float>(cam + play_detail::kCamTwinYaw, yaw2);
    wr<uint32_t>(cam + play_detail::kCamIdle, 0), wr<uint8_t>(cam + play_detail::kCamManual, 1);
    if (first) hide(c, body), veil(c, nullptr);
    else {
        show(c, body), near_distance(1);   // the game would hide it for where its own camera is
        const float eye[3] = {to[0] + w[0] * s.units, to[1] + w[1] * s.units, to[2] + w[2] * s.units};
        veil(c, eye);
    }
    if (first) {
        float dir[3];
        s.turn(head.fwd, dir);
        const float eye[3] = {to[0] + w[0] * s.units, to[1] + w[1] * s.units, to[2] + w[2] * s.units};
        if (g.pointer = !vr_build_on(); g.pointer) aim::set_pointer(eye, dir);
    }
    s.id = out.id + (blink ? 1 : 0);   // a turn on the spot, a small step: no dark
    out = s;
    return true;
}

void install(const FeatureInstall& in) {
    if (!vr::headset()) return;
    g.base = in.base;
    in.hooks.add_mid(in.base + play_detail::kCamStick, &hook_stick);
    in.hooks.add_mid(in.base + play_detail::kCamField, &hook_field);
}

void game_frame(::Ctx* c) {
    if (g.since > 2 && !g.hidden && !g.pointer && !g.near_now && !g.veils) return;   // every device without a headset, every other view
    if (++g.since == 3) {   // a scene, photo mode, another view: the camera is the game's again
        g.kind = vr::View::Screen, vr::head_in_solid = false;
        if (const vr::View v = vr::view(); v == vr::View::First || v == vr::View::Third) vr::left();
    }
    const bool first = g.kind == vr::View::First;
    const uint64_t body = aim::player();
    if (first) hide(c, body);
    else if (g.kind != vr::View::Third) show(c, body), near_distance(0);
    if (g.veils && ++g.veil_age > 3) veil(c, nullptr);   // the view that asked for it is over
    if (g.pointer && !first) aim::clear_pointer(), g.pointer = false;
}

void remove() {
    near_distance(0);
    g = State{};
}

}  // namespace nxrt::games::pkp::vr_follow
