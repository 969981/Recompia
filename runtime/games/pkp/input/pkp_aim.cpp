// SPDX-License-Identifier: GPL-3.0-or-later
// Camera aim: the highlighted cell or area of an ability or tool is aimed where the camera looks, not where the character faces.
// [pkp] camera_aim (on by default; 0 turns it off).
//
// The game's command target query 0x71002e19a0 (x1 = the character; every ability, tool and item preview and action asks it which
// cells are in front) reads the character's heading through the character's virtual +0x18 (the call returns at 0x71002e1a14 with s0 =
// the heading, radians, atan2(x, z) like player + 0x2404) and picks the forward cells from it. The mid hook at 0x71002e1a14, for the
// local player while the embedded follow camera is the active one, replaces s0 by the follow camera's yaw: atan2 of the horizontal part
// of (look-at + 0x50 - eye + 0x60). Nothing else changes: the character does not turn, the shapes, validity and the breaking and placing
// are the game's, and so is the reach without camera_aim_reach (below).
//
// The swing tools (the command-less actions 881..885: Rock Smash, Cut and their upgrades) do not ask that query. Their area is the
// attack's hit shape placed by the character's transform (virtual +0x38; +0x64 = the heading): the preview in 0x7100721e40 (ldr s9,
// [x0, #0x64] at 0x71007220d8; x22 = the character) and the live hit in 0x71006d9b40 (ldr s8, [x0, #0x64] at 0x71006d9d6c; x19 = the
// character), both feeding the shape constructor 0x71009db4c. Two more mid hooks right after those loads replace that heading by the
// same camera yaw, so the game still builds its own shape, reach and damage, only turned to the camera.
//
// The row (cell y) is chosen by the shared helper 0x71006f77b0 (called by the query, the swing shapes 0x7100721e40 / 0x71006d9b40 and
// the placement collectors): it reads the active camera's pitch (follow camera + 0xb0, negated, wrapped to +-pi/2) and sorts it into
// rows by five tuning angles (tuning1 + 0x414..0x424, degrees: up extreme, +2, +1, 0 lower bound, down extreme), giving the row offset
// -1 / 0 / +1 / +2 from the character's feet row, or the cell under the character for the down extreme. The mid hook at 0x71006f7918,
// right after the wrap (s5 = pitch; s4, s2, s1, s3, s0 = the five angles), walks the cell grid along the camera ray (eye + 0x60 ->
// look-at + 0x50); the first solid cell near the character gives the row, and s5 becomes the middle of the angle band
// that selects it (within 1 + camera_aim_reach cells, below). With no solid cell near, or a row out of the bands' range, the game's own
// band stays. The game keeps its shapes and validity.
//
// A floor cell the ray hits beside the character also gives the heading (the direction to that cell), so looking down picks that cell.
// When an ability's action really starts (0x710027e5d8 in StartAction, right before it records the action id: w28 = id, x19 = the
// action component) the character snaps to the same heading (its copy, the movement controller's and, in the save-data mode, the save's: not in co-op, whose lift reads the character's copy), so the animation plays toward the target. It does not turn otherwise.
//
// The aim is held for the action (#535): the view it was taken from (the camera ray's origin and direction) is kept at that start and every
// hook below reads the kept one while the action runs (the action component's id, layout::kActionId, still that ability's). The swing
// tools' live hit is built mid-animation (0x71006d9b40), and any query a command tool makes after its start reads the aim again, so with
// the live camera a turn after the press moved the hit to another cell. When the action ends (its id goes to 0, or another action starts) the live camera aims again.
//
// Reach, [pkp] camera_aim_reach (extra cells, default 0 = the game's own range). The game targets the forward cell next to the
// character: the query 0x71002e19a0 starts from the character's cell plus one cardinal step (kept at [x29 - 0xb8] x, y and
// [x29 - 0xb4] z) and the swing shapes sit about one cell ahead. With extra reach the ray accepts solid cells up to 1 + extra cells
// from the character's column (cells past the old two-cell box only in front of the character). When the first solid cell is outside
// the character's column, within 1 + extra cells (so one cell out without extra reach: the game's own cardinal step missed diagonal hits)
// and in a row the row hook can select, three more mid hooks move only the column to it: the query's start cell at
// 0x71002e1de8 (right after the game's own mouse-mode start cell, the only other writer; not for the nearby-object interaction
// 0x71002f7340, whose A-button target keeps the forward cell), the swing preview's shape position at 0x71007226bc (right before
// 0x710009db4c, x29 - 0x60) and the live hit's at 0x71006da610 (x29 - 0x80, tool path only: w22 set, x27 = the character). The shape
// moves by whole cells, so its size, rotation, row and in-cell offset stay the game's; the row, validity, breaking and placing too.
// The range holds up and down too (the owner's call: camera aim overrides the game's row limit): a hit past the bands the game can
// select, within 1 + extra rows (never fewer than the game's own), gets band 0 and its row moved in: the query's start row
// ([x29 - 0xb6]) and the swing shape's height (rows_down / rows_up / past_bands). The other row helper callers (the placement
// collectors and previews) have no row to move: past the bands they keep the game's band (band 0 there was the feet row, #663).
// Placing takes the cell in front of the hit, not the hit (#663: a held item went into the wall, or through a slot into the wall
// behind it): the query's callers that place (placing_query; the game's own screen-ray branches of the same callers take the cell
// beside the hit, player + 0x5a26) get the column of the empty cell the ray crossed last before the hit, within 1 + extra cells; the
// break collector and the tools keep the hit's.
// With no such hit, the query's start cell stays the game's (already a step along the camera's yaw, above). The swing shapes' position
// does not come from that heading: the live hit takes the character's stored attack position (+0x35c0), which lies in front of where the
// character faces, i.e. where it walks. So the two position hooks, with or without extra reach, turn that position around the character
// to the camera's yaw, keeping its distance (turn_shape): the selection follows the camera, never the walking direction.
//
// With the over-the-shoulder camera (pkp_shoulder_camera.cpp) the view is moved off the follow camera by an offset (pkp_view_offset.h): the
// ray of the row and reach hooks starts at the eye plus that offset, parallel to the camera's own, so it still goes through the crosshair.
// The yaw uses only the direction, which the offset does not change.
//
// [pkp] camera_aim_debug draws the ray, its cells and these hooks' choices over the picture (pkp_aim_debug.h); the hooks report to it only
// while it is on.
//
// The game's own Joy-Con 2 mouse mode (character + 0xaa81, the Mouse mode key: pkp_mouse_mode.cpp) aims with its pointer: while it is on,
// every hook here leaves the game alone (follow_camera answers 0).
#include "input/pkp_aim.h"
#include "input/pkp_aim_debug.h"
#include "core/pkp_cells.h"
#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_settings.h"
#include "core/pkp_tables.h"
#include "core/pkp_view_offset.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <mutex>

#include "nxrt/hooks.h"
#include "nxrt/log.h"
#include "nxrt/memory.h"
#include "nxrt/qpc.h"
#include "nxrt/vr.h"

namespace nxrt::games::pkp {
namespace {

constexpr const char* kTag = "pkp";
constexpr uint64_t kHeadingRead = M(0x3101d4);      // mid: in the target query after the heading call (s0 = heading, kHeadingChar = character)
constexpr int kHeadingChar = V300(22, 28);          // the target query's character register at kHeadingRead (x22 on 3.0.0, x28 on 2.0.1a)
constexpr uint64_t kSwingPreview = M(0x7a6cbc);     // mid: in the swing preview shape after the heading load (s9 = heading, x22 = character)
constexpr uint64_t kSwingLive = M(0x75c4b0);        // mid: in the live hit shape after the heading load (s8 = heading, x19 = character)
constexpr uint64_t kPitchRead = M(0x77ab38);        // mid: in the row helper after the pitch wrap (s5 = pitch, x22 = character, w21 = extremes allowed)
using layout::kWorld;
using layout::kActionStart;
using layout::kActionOwner;
using layout::kAction;
using layout::kActionId;
using layout::kFirstAbility;
using layout::kLastAbility;
// character heading (layout::kHeading), save heading: both kPlayerMode and kPlayerModeByte 0 = the heading lives in the save data
using layout::kHeading;
using layout::kSaveRoot;
using layout::kSaveHeading;
using layout::kPlayerMode;
using layout::kPlayerModeByte;
constexpr uint64_t kMoveTable = M(0x36ee2a8);       // qword: + 0x58 + slot * 8 = the movement component of a local slot
using layout::kController;                       // movement component: the controller; + kControllerYaw its heading (what the model and attacks use)
constexpr uint64_t kControllerYaw = 0x64;
using layout::kPosition;
using layout::kPlayerManager;
constexpr uint64_t kCameraManager = M(0x36e3e90);   // qword: the camera manager
using layout::kManagerPlayer;
using layout::kMouseModeOn;
constexpr uint64_t kFollow = 0x10;               // camera manager + 0x10: the embedded follow camera of slot 0
constexpr uint64_t kActiveTable = V300(0xc98ull, 0xc58ull);        // + signed byte(manager + 0xcc8) * 8: the active camera pointer of slot 0
constexpr uint64_t kActiveIndex = V300(0xd08ull, 0xcc8ull);
constexpr uint64_t kLook = 0x50, kEye = 0x60;    // follow camera: look-at and eye (vec4)
constexpr uint64_t kSwingPreviewReturn = M(0x7a6fac), kSwingLiveReturn = M(0x75cb98);  // the row helper's return into the swing shapes
constexpr uint64_t kStepRows = V300(0x68b4ull, 0x5a84ull), kStepFlag = V300(0x68bcull, 0x5a8cull); // character: step count ahead (int) and its flag; the swing shapes raise by it
constexpr int kReach = 2;                          // cells from the character's column within which a hit is accepted without extra reach
constexpr uint64_t kQueryBase = M(0x3105f4);        // mid: in the target query after the start cell is final (kQueryChar = character, cell at x29 - 0xb8 / - 0xb4)
constexpr int kQueryChar = V300(26, 28);            // the target query's character register at kQueryBase (x26 on 3.0.0, x28 on 2.0.1a)
constexpr uint64_t kSwingPreviewPos = M(0x7a729c);  // mid: in the swing preview right before the shape constructor (x22 = character, position at x29 - 0x60)
constexpr uint64_t kSwingLivePos = M(0x75cd50);     // mid: in the live hit after the position is chosen (w22 = tool path, x27 = character, position at x29 - 0x80)
constexpr uint64_t kQueryRowReturn = M(0x310588);   // the row helper's return into the target query
constexpr uint64_t kInteractReturn = M(0x326588);   // the target query's return into the nearby-object interaction 0x2f7340
// The target query's returns into the callers that place: the placement collector 0x58aac0 (three calls), its validator 0x58b100 and
// the held item's target 0x40b9a0 (the preview cell; all three ask while a block is held), and the callers whose screen-ray branch
// takes the cell beside the hit (+0x5a26): 0x3e5c44, 0x598b14, 0x59bd4c, 0x5a0658.
constexpr uint64_t kPlacingReturns[] = {M(0x5f1f6c), M(0x5f1fc0), M(0x5f1ff4), M(0x5f3134), M(0x4538fc), M(0x429c94), M(0x600260), M(0x6033e0), M(0x607cf8)};
constexpr uint64_t kReachLogs = 8;               // reach column moves logged (on change)

using guest::rd;
using guest::wr;

// The camera an aim is taken from: the ray's origin (the follow camera's eye plus the view offset) and the camera's own look direction.
struct View {
    float eye[3] = {};
    float dir[3] = {};
};

// The aim of the ability action that started last (hook_action_start), held while that action runs.
struct Held {
    uint64_t ch = 0;   // 0: nothing held
    uint16_t action = 0;
    View view;
    bool exact = false;   // aim::set_cells had set these cells when it started
    int cells[2][3] = {};
    uint64_t since = 0;   // qpc::now_ns
    bool lasts = false;   // a swing: it goes on while its button is held
};
constexpr uint64_t kFirstBlowNs = 900'000'000;   // a swing's first blow goes where it was aimed; held longer it follows the cells that are set now

struct State {
    uint64_t base = 0;
    bool own_save = true;   // FeatureInstall::own_save
    bool camera = true;     // [pkp] camera_aim; off in a headset: the hooks answer for a hand's cells alone
    Held held;
    uint64_t logged = 0;
    uint64_t logged_pitch = 0;
    uint64_t logged_reach = 0;
    int extra = 0;     // [pkp] camera_aim_reach
    int reach = kReach;
};
State g;

// aim::set_pointer's ray (native touch: a finger on the world), taken in place of the follow camera's view while it is set. Written
// on the main thread, read by the hooks on the game thread.
// `on` is read first without the lock, so with native touch off (never set) the hooks take no lock.
// gen counts the rays set (a set_pointer with another ray, a clear_pointer): the row and reach hooks record what they found along the
// pointer's ray under the gen they read it with (record_pointer), and aim::pointer_target answers only for the current gen.
constexpr uint32_t kNoPointer = ~0u;   // the view a hook walked was not the pointer's
struct Pointer {
    std::mutex m;
    std::atomic<bool> on{false};
    View view;
    uint32_t gen = 0;
    uint32_t answer_gen = kNoPointer;   // the gen of the last answer; in: its first solid cell is within 1 + extra cells
    bool in = false;
    int cell[3] = {};
    bool exact = false;                 // set_cells: the target query's answer, [1] for a caller that places
    int cells[2][3] = {};
};
Pointer g_pointer;

// gen: the pointer's gen when v is the pointer's ray (left alone otherwise).
bool pointer_view(View& v, uint32_t* gen = nullptr) {
    if (!g_pointer.on.load(std::memory_order_acquire)) return false;
    std::lock_guard<std::mutex> lock(g_pointer.m);
    if (!g_pointer.on.load(std::memory_order_relaxed)) return false;
    v = g_pointer.view;
    if (gen) *gen = g_pointer.gen;
    return true;
}

std::atomic<uint64_t> g_stand_in{0};   // aim::stand_in

// aim::set_cells' cells while they are set.
bool live_cells(int out[2][3]) {
    if (!g_pointer.on.load(std::memory_order_acquire)) return false;
    std::lock_guard<std::mutex> lock(g_pointer.m);
    if (g_pointer.exact && out) std::memcpy(out, g_pointer.cells, sizeof g_pointer.cells);
    return g_pointer.exact && g_pointer.on.load(std::memory_order_relaxed);
}

uint16_t action_id(uint64_t ch) {
    const uint64_t act = rd<uint64_t>(ch + kAction);
    return act ? rd<uint16_t>(act + kActionId) : 0;
}

// The cells an aim answers with: those a running move began with (its blow lands later, when the hand has let go or the picture has moved
// on under it), else aim::set_cells' while they are set.
bool exact_cells(int out[2][3]) {
    if (g.held.ch && g.held.exact && action_id(g.held.ch) == g.held.action && (!g.held.lasts || qpc::now_ns() - g.held.since < kFirstBlowNs || !live_cells(nullptr))) {
        if (out) std::memcpy(out, g.held.cells, sizeof g.held.cells);
        return true;
    }
    return live_cells(out);
}

// Cells beyond the first that an aim may reach: [pkp] camera_aim_reach, or as far as the cells that were set.
int extra() { return exact_cells(nullptr) ? 40 : g.extra; }

// The follow camera of the local player's character ch while it is the active one, else 0.
uint64_t follow_camera(uint64_t ch) {
    const uint64_t mgr = rd<uint64_t>(g.base + kPlayerManager);
    if (!mgr || !ch || (ch != rd<uint64_t>(mgr + kManagerPlayer) && ch != g_stand_in)) return 0;
    if (!g.camera && !exact_cells(nullptr)) return 0;
    if (rd<uint8_t>(ch + kMouseModeOn)) return 0;   // the game's mouse mode aims with its pointer
    const uint64_t cm = rd<uint64_t>(g.base + kCameraManager);
    if (!cm || !mem::is_mapped(cm, kActiveIndex + 1)) return 0;
    const int8_t slot = rd<int8_t>(cm + kActiveIndex);
    if (slot < 0 || rd<uint64_t>(cm + kActiveTable + static_cast<uint64_t>(slot) * 8) != cm + kFollow) return 0;
    return cm + kFollow;
}

// The follow camera cam's view now. The crosshair is the view's centre: with the over-the-shoulder camera (pkp_view_offset.h) the view is
// moved off the follow camera's eye and look-at by an offset, so the ray starts there and runs parallel (zero offset: the camera's own eye).
// pgen: the pointer's gen when the view is the pointer's ray.
View live_view(uint64_t cam, uint32_t* pgen = nullptr) {
    if (View p; pointer_view(p, pgen)) return p;
    const view_offset::Offset vo = view_offset::get(0);   // the follow camera is the first player's
    const float fx = rd<float>(cam + kEye), fy = rd<float>(cam + kEye + 4), fz = rd<float>(cam + kEye + 8);
    View v;
    v.eye[0] = fx + vo.x, v.eye[1] = fy + vo.y, v.eye[2] = fz + vo.z;
    v.dir[0] = rd<float>(cam + kLook) - fx, v.dir[1] = rd<float>(cam + kLook + 4) - fy, v.dir[2] = rd<float>(cam + kLook + 8) - fz;
    return v;
}

// The view the local player's character ch aims with: the one held for the ability action it runs, else the follow camera's. False when
// ch is not the local player or the follow camera is not the active one. pgen: the pointer's gen when the view is the pointer's ray (not
// for the held aim of a running action).
bool aim_view(uint64_t ch, View& v, uint32_t* pgen = nullptr) {
    const uint64_t cam = follow_camera(ch);
    if (!cam) return false;
    if (g.held.ch) {
        if (g.held.ch == ch && action_id(ch) == g.held.action) {
            v = g.held.view;
            return true;
        }
        g.held = {};   // that action ended
    }
    v = live_view(cam, pgen);
    return true;
}

// True when cell (x, y, z) holds a block that is solid for the tool rays.
bool solid_cell(int x, int y, int z) { return cells::solid(g.base, x, y, z); }

int feet_row(uint64_t ch) { return static_cast<int>(std::floor((rd<float>(ch + kPosition + 4) + 0.2f) / 100.f)); }

// h: cells from the character's column. bx, bz, bh: the column of the cell the ray crossed right before the hit, the side of the hit it
// came from, and its h; bh -1 when that cell was not tested empty (skipped as far or behind).
struct RayHit { int x = 0, y = 0, z = 0, h = 0, bx = 0, bz = 0, bh = 0; };

// Walk the cell grid along view v's ray from the eye; the first solid cell within reach cells of the character's column is the hit.
// Cells before the ray gets near the character are skipped; past the kReach box only cells in front of the character count. record: the
// walk is reported to the debug view (not for the nearby-object interaction).
bool camera_ray(const View& v, uint64_t ch, RayHit& r, int reach, bool record = true) {
    if (int q[2][3]; exact_cells(q)) {   // aim::set_cells: whoever set them walked the ray
        const auto out = [&](const int* c) {
            return std::max(std::abs(c[0] - static_cast<int>(std::floor((rd<float>(ch + kPosition) + 102400.f) / 100.f))),
                            std::abs(c[2] - static_cast<int>(std::floor((rd<float>(ch + kPosition + 8) + 102400.f) / 100.f))));
        };
        r = {q[0][0], q[0][1], q[0][2], out(q[0]), q[1][0], q[1][2], out(q[1])};
        return true;
    }
    const float ex = v.eye[0], ey = v.eye[1], ez = v.eye[2];
    const float dx = v.dir[0], dy = v.dir[1], dz = v.dir[2];
    const float px = rd<float>(ch + kPosition), pz = rd<float>(ch + kPosition + 8);
    if (!(dx * dx + dz * dz > 1e-6f) || !std::isfinite(ey) || !std::isfinite(px) || !std::isfinite(pz)) return false;
    const int cx = static_cast<int>(std::floor((px + 102400.f) / 100.f)), cz = static_cast<int>(std::floor((pz + 102400.f) / 100.f));
    int x = static_cast<int>(std::floor((ex + 102400.f) / 100.f)), y = static_cast<int>(std::floor(ey / 100.f)),
        z = static_cast<int>(std::floor((ez + 102400.f) / 100.f));
    const int sx = dx > 0.f ? 1 : -1, sy = dy > 0.f ? 1 : -1, sz = dz > 0.f ? 1 : -1;
    const float inf = 1e30f;
    const float tdx = std::fabs(dx) > 1e-6f ? 100.f / std::fabs(dx) : inf, tdy = std::fabs(dy) > 1e-6f ? 100.f / std::fabs(dy) : inf,
                tdz = std::fabs(dz) > 1e-6f ? 100.f / std::fabs(dz) : inf;
    float tx = tdx < inf ? ((dx > 0.f ? static_cast<float>(x + 1) * 100.f - 102400.f - ex : ex - (static_cast<float>(x) * 100.f - 102400.f)) / std::fabs(dx)) : inf;
    float ty = tdy < inf ? ((dy > 0.f ? static_cast<float>(y + 1) * 100.f - ey : ey - static_cast<float>(y) * 100.f) / std::fabs(dy)) : inf;
    float tz = tdz < inf ? ((dz > 0.f ? static_cast<float>(z + 1) * 100.f - 102400.f - ez : ez - (static_cast<float>(z) * 100.f - 102400.f)) / std::fabs(dz)) : inf;
    const bool dbg = record && aim_debug::on();
    if (dbg) {
        const float o[3] = {ex, ey, ez}, d[3] = {dx, dy, dz}, p[3] = {px, rd<float>(ch + kPosition + 4), pz};
        aim_debug::ray_begin(o, d, p, feet_row(ch), reach);
    }
    using aim_debug::Step;
    bool close_by = false;
    int lx = 0, lz = 0, lh = -1;   // the last cell tested empty (lh -1: the cell before was not tested)
    for (int n = 0; n < 128; n++) {
        if (tx <= ty && tx <= tz) { x += sx; tx += tdx; }
        else if (ty <= tz) { y += sy; ty += tdy; }
        else { z += sz; tz += tdz; }
        const int h = std::max(std::abs(x - cx), std::abs(z - cz));
        if (h > reach) {
            if (close_by) break;
            if (dbg) aim_debug::ray_step(x, y, z, Step::Far);
            lh = -1;
            continue;
        }
        close_by = true;
        if (h > kReach && (static_cast<float>(x) * 100.f - 102350.f - px) * dx + (static_cast<float>(z) * 100.f - 102350.f - pz) * dz <= 0.f) {
            if (dbg) aim_debug::ray_step(x, y, z, Step::Behind);
            lh = -1;
            continue;
        }
        if (solid_cell(x, y, z)) {
            r = {x, y, z, h, lx, lz, lh};
            if (dbg) aim_debug::ray_hit(x, y, z, h);
            return true;
        }
        if (dbg) aim_debug::ray_step(x, y, z, Step::Tested);
        lx = x, lz = z, lh = h;
    }
    return false;
}

// A row or reach hook walked the pointer's ray (gen: as aim_view gave it, kNoPointer for another view): its answer for
// aim::pointer_target, kept only while that ray is still the pointer's.
void record_pointer(uint32_t gen, bool hit, const RayHit& r) {
    if (gen == kNoPointer) return;
    std::lock_guard<std::mutex> lock(g_pointer.m);
    if (gen != g_pointer.gen) return;
    g_pointer.answer_gen = gen;
    g_pointer.in = hit && r.h <= 1 + g.extra;
    g_pointer.cell[0] = r.x, g_pointer.cell[1] = r.y, g_pointer.cell[2] = r.z;
}

// View v's yaw for character ch; a floor cell the ray hits beside the character gives the direction to that cell instead.
bool view_yaw(const View& v, uint64_t ch, float& yaw, int reach, bool record) {
    const float dx = v.dir[0], dz = v.dir[2];
    if (!(dx * dx + dz * dz > 1e-6f)) return false;
    yaw = std::atan2(dx, dz);
    RayHit r;
    if (camera_ray(v, ch, r, reach, record) && r.h > 0 && r.y < feet_row(ch)) {
        yaw = std::atan2(static_cast<float>(r.x) * 100.f - 102350.f - rd<float>(ch + kPosition),
                         static_cast<float>(r.z) * 100.f - 102350.f - rd<float>(ch + kPosition + 8));
    }
    return std::isfinite(yaw);
}

// The aim's yaw for the local player's character ch, or false when ch is not the local player or the follow camera is not the active one.
bool camera_yaw(uint64_t ch, float& yaw, int reach, bool record = true) {
    View v;
    return aim_view(ch, v) && view_yaw(v, ch, yaw, reach, record);
}

void replace(::Ctx* c, unsigned reg, uint64_t ch, const char* what, int reach, bool record = true) {
    float yaw;
    if (!camera_yaw(ch, yaw, reach, record)) return;
    if (g.logged < 8) {
        g.logged++;
        NXLOG_I(kTag, "camera aim: %s heading %.3f -> camera yaw %.3f", what, static_cast<double>(c->v[reg].f[0]), static_cast<double>(yaw));
    }
    c->v[reg].f[0] = yaw;
}

// The target query whose frame pointer is fp was called by the nearby-object interaction: it keeps the old box (kReach).
bool interaction(uint64_t fp) { return rd<uint64_t>(fp + 8) - g.base == kInteractReturn; }

// The target query whose frame pointer is fp was called to place: it aims at the cell in front of the hit (kPlacingReturns).
bool placing_query(uint64_t fp) {
    const uint64_t ret = rd<uint64_t>(fp + 8) - g.base;
    return std::find(std::begin(kPlacingReturns), std::end(kPlacingReturns), ret) != std::end(kPlacingReturns);
}

int hook_heading(::Ctx* c, uint64_t, void*) {
    const bool ia = interaction(c->x[29]);
    replace(c, 0, c->x[kHeadingChar], "query", ia ? kReach : g.reach, !ia);
    return 0;
}
int hook_swing_preview(::Ctx* c, uint64_t, void*) { replace(c, 9, c->x[22], "swing preview", g.reach); return 0; }
int hook_swing_live(::Ctx* c, uint64_t, void*) { replace(c, 8, c->x[19], "swing hit", g.reach); return 0; }

// The row the swing shapes apply the band offset to: the feet row plus the step count when the step flag is set.
int swing_base_row(uint64_t ch) {
    const int steps = rd<uint8_t>(ch + kStepFlag) ? rd<int32_t>(ch + kStepRows) : 0;
    return feet_row(ch) + (steps >= -8 && steps <= 8 ? steps : 0);
}

// The camera ray's first solid cell outside the character's own column and within its range (1 + extra reach cells), in a row the row
// hook selects (lo..hi rows from base). One cell out counts too: the game's own pick is the character's cell plus a cardinal step of the
// heading, so a hit diagonal to the character (or at an angle that rounds to another side) was not the cell selected.
// placing: the column that counts is the one in front of the hit (r.bx, r.bz, r.bh), so a cell one out is reached through a slot too.
bool aim_hit(uint64_t ch, int base, int lo, int hi, RayHit& r, aim_debug::Use use, bool placing = false) {
    View v;
    uint32_t pgen = kNoPointer;
    const bool cam = aim_view(ch, v, &pgen);
    const bool hit = cam && camera_ray(v, ch, r, g.reach);
    record_pointer(pgen, hit, r);
    const int d = r.y - base;
    const int h = placing ? r.bh : r.h;
    const char* reject = !cam                ? "follow camera not active"
                         : !hit              ? "no hit"
                         : placing && h < 0  ? "placing: the cell in front of the hit was not tested"
                         : h < 1             ? (placing ? "placing: the cell in front of the hit is the own column" : "own column")
                         : h > 1 + extra()   ? "out of reach (1 + extra cells)"
                         : d < lo || d > hi  ? "row outside the hook's range"
                                             : nullptr;
    if (aim_debug::on()) aim_debug::pick(use, hit, r.x, r.y, r.z, r.h, d, reject);
    return !reject;
}

// Vertical reach: camera aim's range is the same up and down as sideways (1 + extra cells), never less than the game's own rows (the
// query's bands reach -1..+2 rows from the feet, a swing's shape -1..+3 from its base). A hit past the bands (and inside that range)
// gets band 0 (hook_pitch) and its row moved in by whole cells: the query's start row, the swing shape's height.
int rows_down() { return -(1 + extra()); }
int rows_up(bool swing) { return std::max(swing ? 3 : 2, 1 + extra()); }
bool past_bands(int d, bool swing) { return swing ? d < -1 || d > 3 : d < -1 || d > 2; }

// A column move, logged when it differs from the last one logged.
void log_reach(const char* what, int ox, int oz, const RayHit& r) {
    static const char* last_what = nullptr;
    static int last[3] = {};
    if (g.logged_reach >= kReachLogs || (what == last_what && r.x == last[0] && r.y == last[1] && r.z == last[2])) return;
    g.logged_reach++;
    last_what = what, last[0] = r.x, last[1] = r.y, last[2] = r.z;
    NXLOG_I(kTag, "camera aim: reach %s column %d,%d -> %d,%d (hit %d,%d,%d, %d cells out)", what, ox, oz, r.x, r.z, r.x, r.y, r.z, r.h);
}

// Target query: its start cell (the forward cell) moves to the column of the ray hit, or for a caller that places to the column in
// front of it; the row is still chosen after this (a hit past the bands: band 0 and the start row is the hit's). The nearby-object
// interaction keeps the game's forward cell.
int hook_query_base(::Ctx* c, uint64_t, void*) {
    const uint64_t ch = c->x[kQueryChar], fp = c->x[29];
    if (int q[2][3]; (placing_query(fp) ? live_cells(q) : exact_cells(q)) && (ch == aim::player() || ch == g_stand_in)) {
        // what the game itself does here with its mouse pointer's cell (0x3105c8): no step, no raise, no look at the row
        const int* cell = q[placing_query(fp)];
        for (int i = 0; i < 3; ++i) wr<int16_t>(fp - 0xb8 + 2 * static_cast<uint64_t>(i), static_cast<int16_t>(cell[i]));
        c->x[23] = c->x[25] = 0, c->x[24] = 3;
        wr<uint8_t>(fp - 0xd8, 0), wr<uint32_t>(c->x[31] + 0x8c, 0);
        return 0;
    }
    if (interaction(fp)) return 0;
    const int ox = rd<int16_t>(fp - 0xb8), oz = rd<int16_t>(fp - 0xb4);
    RayHit r;
    const int feet = feet_row(ch);
    const bool placing = placing_query(fp);
    const bool move = aim_hit(ch, feet, rows_down(), rows_up(false), r, aim_debug::Use::Query, placing);
    const int nx = placing ? r.bx : r.x, nz = placing ? r.bz : r.z;
    const int oy = rd<int16_t>(fp - 0xb6);
    const int ny = move && past_bands(r.y - feet, false) ? r.y : oy;
    if (aim_debug::on()) aim_debug::query_start(ox, oy, oz, move ? nx : ox, ny, move ? nz : oz);
    if (!move) return 0;
    if (ny != oy) wr<int16_t>(fp - 0xb6, static_cast<int16_t>(ny));
    wr<int16_t>(fp - 0xb8, static_cast<int16_t>(nx));
    wr<int16_t>(fp - 0xb4, static_cast<int16_t>(nz));
    log_reach("query", ox, oz, r);
    return 0;
}

// No ray hit to move to: the game's position (the character's stored one, +0x35c0, is placed in front of where the character faces, so
// while walking it is where the character walks) turned around the character to the camera's yaw, its distance kept. Without this the
// shape flipped between the aimed column and the walking direction each time a far hit came in and out of reach.
void turn_shape(uint64_t ch, uint64_t pos, float px, float pz) {
    View v;
    if (!aim_view(ch, v)) return;
    const float dx = v.dir[0], dz = v.dir[2];
    const float len = std::sqrt(dx * dx + dz * dz);
    const float cx = rd<float>(ch + kPosition), cz = rd<float>(ch + kPosition + 8);
    const float ox = px - cx, oz = pz - cz, dist = std::sqrt(ox * ox + oz * oz);
    if (!(len > 1e-3f) || !std::isfinite(cx) || !std::isfinite(cz) || !(dist > 1.f) || dist > 400.f) return;   // at the character, or not near it
    wr<float>(pos, cx + dx / len * dist);
    wr<float>(pos + 8, cz + dz / len * dist);
}

// Swing shape position (vec4 at pos): moved by whole cells into the column of the ray hit (and, past the bands, its height: the shape
// spans the band-0 row and the one above, moved to the hit's row and the one below), else turned to the camera.
void shift_shape(uint64_t ch, uint64_t pos, const char* what, aim_debug::Use use) {
    const float px = rd<float>(pos), pz = rd<float>(pos + 8);
    if (!std::isfinite(px) || !std::isfinite(pz)) return;
    const float before[3] = {px, rd<float>(pos + 4), pz};
    const char* how = "moved to the hit column";
    RayHit r;
    // the swing asks for the band below the hit row (hook_pitch), bands -1..+2
    const int base = swing_base_row(ch);
    if (!aim_hit(ch, base, rows_down(), rows_up(true), r, use)) {
        turn_shape(ch, pos, px, pz);
        how = "turned to the camera";
    } else if (past_bands(r.y - base, true)) {
        const int cx = static_cast<int>(std::floor((px + 102400.f) / 100.f)), cz = static_cast<int>(std::floor((pz + 102400.f) / 100.f));
        wr<float>(pos, px + static_cast<float>(r.x - cx) * 100.f);
        wr<float>(pos + 4, rd<float>(pos + 4) + static_cast<float>(r.y - 1 - base) * 100.f);
        wr<float>(pos + 8, pz + static_cast<float>(r.z - cz) * 100.f);
        how = "moved to the hit column and row";
        log_reach(what, cx, cz, r);
    } else if (const int cx = static_cast<int>(std::floor((px + 102400.f) / 100.f)), cz = static_cast<int>(std::floor((pz + 102400.f) / 100.f));
               cx == r.x && cz == r.z) {
        how = "already in the hit column";
    } else {
        wr<float>(pos, px + static_cast<float>(r.x - cx) * 100.f);
        wr<float>(pos + 8, pz + static_cast<float>(r.z - cz) * 100.f);
        log_reach(what, cx, cz, r);
    }
    if (aim_debug::on()) {
        const float after[3] = {rd<float>(pos), rd<float>(pos + 4), rd<float>(pos + 8)};
        aim_debug::swing_pos(use, before, after, how);
    }
}

int hook_swing_preview_pos(::Ctx* c, uint64_t, void*) {
    shift_shape(c->x[22], c->x[29] - 0x60, "swing preview", aim_debug::Use::SwingPreview);
    return 0;
}

int hook_swing_live_pos(::Ctx* c, uint64_t, void*) {
    const uint64_t ch = c->x[27];
    if ((c->x[22] & 0xff) == 0 || !ch) return 0;
    // the position is the character's stored one (+0x35c0, w = 1) or the transform's; the move to the hit column is the same for both
    shift_shape(ch, c->x[29] - 0x80, "swing hit", aim_debug::Use::SwingHit);
    return 0;
}

// The row helper sorted the camera pitch (s5) into a row band; replace it by the middle of the band whose row holds the cell the
// camera ray hits.
int hook_pitch(::Ctx* c, uint64_t, void*) {
    const uint64_t ch = c->x[22];
    View v;
    uint32_t pgen = kNoPointer;
    if (!aim_view(ch, v, &pgen)) return 0;
    const int row = feet_row(ch);
    // the row the game applies the band offset to: the feet row; the swing shapes add the step count when the step flag is set
    const uint64_t ret = rd<uint64_t>(c->x[29] + 8) - g.base;
    const bool swing = ret == kSwingPreviewReturn || ret == kSwingLiveReturn;
    const int base = swing ? swing_base_row(ch) : row;
    const bool ia = ret == kQueryRowReturn && interaction(rd<uint64_t>(c->x[29]));
    // band 0 past the bands only where a hook moves the row to the hit (hook_query_base, shift_shape); for the others band 0 is the
    // feet row (#663), so they keep the game's band
    const bool moves_row = swing || (ret == kQueryRowReturn && !ia);
    const aim_debug::Use use = ret == kQueryRowReturn ? aim_debug::Use::Query : ret == kSwingPreviewReturn ? aim_debug::Use::SwingPreview
                               : ret == kSwingLiveReturn ? aim_debug::Use::SwingHit : aim_debug::Use::Other;
    RayHit r;
    const bool hit = camera_ray(v, ch, r, ia ? kReach : g.reach, !ia);
    if (!ia) record_pointer(pgen, hit, r);   // the nearby-object interaction walks a shorter box: not the aim's answer
    const int d = r.y - base;
    // the cells out that hook_query_base judges the reach by: the cell in front of the hit for a query that places
    const int reach_h = ret == kQueryRowReturn && placing_query(rd<uint64_t>(c->x[29])) ? r.bh : r.h;
    // A swing's shape spans the band's row and the one above, and the game keeps only the upper one when it holds a block (0x7100409160):
    // ask for the row below the hit. The band of the lowest row keeps the floor in front when the row above it is empty.
    int band = swing ? std::max(d - 1, -1) : d;
    const float t0 = c->v[0].f[0], t1 = c->v[3].f[0], t2 = c->v[1].f[0], t3 = c->v[2].f[0], t4 = c->v[4].f[0];
    float pitch = NAN;                               // not finite: the game's own band stays
    const char* why = "row outside the bands: the game's band";
    if (!hit) why = "nothing near: the game's band";
    else if (r.h == 0 && r.y != row - 1) why = "own column above the floor: the game's band";
    else if (r.h == 0) pitch = t0 - 0.01f, band = aim_debug::kUnder, why = "down extreme: the cell under the character";
    else if (moves_row && reach_h >= 1 && reach_h <= 1 + extra() && past_bands(d, swing) && d >= rows_down() && d <= rows_up(swing))
        pitch = (t1 + t2) * 0.5f, band = 0, why = "past the bands: band 0, the row moved to the hit";
    else if (band == -1) pitch = (t0 + t1) * 0.5f, why = "band -1";
    else if (band == 0) pitch = (t1 + t2) * 0.5f, why = "band 0";
    else if (band == 1) pitch = (t2 + t3) * 0.5f, why = "band +1";
    else if (band == 2) pitch = t4 > t3 ? (t3 + t4) * 0.5f : t3, why = "band +2";
    if (!ia && aim_debug::on()) aim_debug::row(use, hit, base, d, band, why, c->v[5].f[0], pitch);
    if (!std::isfinite(pitch)) return 0;
    if (g.logged_pitch < 8) {
        g.logged_pitch++;
        NXLOG_I(kTag, "camera aim: row pitch %.3f -> %.3f (row %+d of base %d, hit %d,%d,%d, bands %.2f %.2f %.2f %.2f %.2f, extremes %u)",
                static_cast<double>(c->v[5].f[0]), static_cast<double>(pitch), d, base, r.x, r.y, r.z, static_cast<double>(t0), static_cast<double>(t1),
                static_cast<double>(t2), static_cast<double>(t3), static_cast<double>(t4), static_cast<unsigned>(c->x[21] & 0xffffffffu));
    }
    c->v[5].f[0] = pitch;
    return 0;
}

// After a power-up meal a move has actions of its own, named in the game's tables: the action the plain move has, else id itself.
uint32_t plain_action(::Ctx* c, uint32_t id) {
    static std::array<uint16_t, 1024> plain{};   // 0: not asked yet. Game thread
    if (!layout::kPowerUpTable || !layout::kMoveTable || id >= plain.size()) return id;
    if (plain[id]) return plain[id];
    const auto data = [&](uint64_t table, uint32_t row_id, size_t bytes) -> uint64_t {
        const uint64_t row = row_id ? tables::row(c, g.base, table, row_id) : 0, at = row && guest::ok(row + 8, 8) ? guest::rd<uint64_t>(row + 8) : 0;
        return guest::ok(at, bytes) ? at : 0;
    };
    for (uint32_t i = 1; i <= layout::kPowerUpRows; ++i) {
        const uint64_t up = data(layout::kPowerUpTable, i, 3);
        const uint64_t own = up ? data(layout::kMoveTable, guest::rd<uint8_t>(up + layout::kPowerUpOrdinary), layout::kMoveRowBytes) : 0;
        if (!own) continue;
        for (const uint64_t at : {layout::kPowerUpStrong, layout::kPowerUpStrongest})
            if (const uint64_t strong = data(layout::kMoveTable, guest::rd<uint8_t>(up + at), layout::kMoveRowBytes))
                for (const uint64_t a : layout::kMoveActions)
                    if (guest::rd<uint16_t>(strong + a) == id) return plain[id] = guest::rd<uint16_t>(own + layout::kMoveAction);
    }
    return plain[id] = static_cast<uint16_t>(id);
}

// An ability's action really starts: its aim is held until it ends (aim_view) and the character turns to it. The game stores the id at
// kActionId with the next instruction, so the held aim is taken from the live camera here, not through aim_view.
int hook_action_start(::Ctx* c, uint64_t, void*) {
    const uint32_t id = static_cast<uint32_t>(c->x[28]) & 0xffff;
    int q[2][3];
    const bool exact = live_cells(q);
    uint32_t plain = id;
    if (exact) plain = plain_action(c, id);
    if (plain < kFirstAbility || plain > kLastAbility) return 0;
    const uint64_t ch = rd<uint64_t>(c->x[19] + kActionOwner);
    if (!ch) return 0;
    const uint64_t cam = follow_camera(ch);
    if (!cam || !(g.camera || exact)) {
        if (!g.camera && ch == g.held.ch) g.held = {};   // a new action by a button: not at the cells the hand's last one began with
        return 0;
    }
    g.held = {ch, static_cast<uint16_t>(id), live_view(cam)};
    if (exact && ch == aim::player()) std::memcpy(g.held.cells, q, sizeof q), g.held.exact = true, g.held.since = qpc::now_ns(), g.held.lasts = plain >= layout::kBrickBreakAction;
    if (View p; pointer_view(p)) {   // native touch: the action is aimed by a finger (input/pkp_touch.cpp)
        RayHit r;
        if (camera_ray(p, ch, r, g.reach, false)) NXLOG_I(kTag, "camera aim: action %u starts aimed by the pointer at cell %d,%d,%d", id, r.x, r.y, r.z);
        else NXLOG_I(kTag, "camera aim: action %u starts aimed by the pointer, no cell within reach", id);
    }
    float yaw;
    if (!view_yaw(g.held.view, ch, yaw, g.reach, true)) return 0;
    std::memcpy(reinterpret_cast<void*>(ch + kHeading), &yaw, sizeof yaw);
    const uint64_t moves = rd<uint64_t>(g.base + kMoveTable);
    const uint64_t move = moves ? rd<uint64_t>(moves + 0x58) : 0;  // ponytail: slot 0, the only player with a follow camera here
    if (move) std::memcpy(reinterpret_cast<void*>(move + kController + kControllerYaw), &yaw, sizeof yaw);
    const uint64_t save = rd<uint64_t>(g.base + kSaveRoot);
    const bool alt = rd<uint32_t>(ch + kPlayerMode) == 0 && rd<uint8_t>(ch + kPlayerModeByte) == 0;
    if (alt && save && g.own_save) std::memcpy(reinterpret_cast<void*>(save + kSaveHeading), &yaw, sizeof yaw);
    return 0;
}

void install(const FeatureInstall& in) {
    const uint64_t base = in.base;
    g.base = base;
    g.own_save = in.own_save;
    g.camera = settings::get_bool(settings::Key::CameraAim);
    if (!g.camera) {
        NXLOG_I(kTag, "camera aim: off%s", vr::headset() ? ", but for what a hand points at" : "");
        if (!vr::headset()) return;
    }
    in.hooks.add_mid(base + kSwingPreview, &hook_swing_preview);
    in.hooks.add_mid(base + kSwingLive, &hook_swing_live);
    in.hooks.add_mid(base + kActionStart, &hook_action_start);
    g.extra = g.camera ? static_cast<int>(settings::get_int(settings::Key::CameraAimReach)) : 0;
    g.reach = std::max(kReach, 1 + g.extra);
    in.hooks.add_mid(base + kHeadingRead, &hook_heading);
    in.hooks.add_mid(base + kPitchRead, &hook_pitch);
    // the swing positions: the reach's column move, else turned to the camera (turn_shape), with or without extra reach
    in.hooks.add_mid(base + kSwingPreviewPos, &hook_swing_preview_pos);
    in.hooks.add_mid(base + kSwingLivePos, &hook_swing_live_pos);
    in.hooks.add_mid(base + kQueryBase, &hook_query_base);
    if (g.camera) NXLOG_I(kTag, "camera aim: on (hooks main+0x%llx, +0x%llx, +0x%llx, +0x%llx, +0x%llx), reach +%d cells",
            static_cast<unsigned long long>(kHeadingRead), static_cast<unsigned long long>(kSwingPreview),
            static_cast<unsigned long long>(kSwingLive), static_cast<unsigned long long>(kPitchRead),
            static_cast<unsigned long long>(kActionStart), g.extra);
}

}  // namespace

const Feature kAimFeature = {.name = "aim", .install = &install};

namespace aim {

void set_pointer(const float origin[3], const float dir[3]) {
    std::lock_guard<std::mutex> lock(g_pointer.m);
    // the same ray again (a still finger, set every main frame, faster than the game's ticks) keeps its gen: a new gen each frame left
    // no answer standing
    if (g_pointer.on.load(std::memory_order_relaxed) && std::memcmp(g_pointer.view.eye, origin, sizeof g_pointer.view.eye) == 0 &&
        std::memcmp(g_pointer.view.dir, dir, sizeof g_pointer.view.dir) == 0)
        return;
    std::memcpy(g_pointer.view.eye, origin, sizeof g_pointer.view.eye);
    std::memcpy(g_pointer.view.dir, dir, sizeof g_pointer.view.dir);
    g_pointer.exact = false;
    ++g_pointer.gen;
    g_pointer.on.store(true, std::memory_order_release);
}

void set_cells(const float origin[3], const float dir[3], const int hit[3], const int free[3]) {
    set_pointer(origin, dir);
    std::lock_guard<std::mutex> lock(g_pointer.m);
    std::copy(hit, hit + 3, g_pointer.cells[0]), std::copy(free, free + 3, g_pointer.cells[1]);
    g_pointer.exact = true;
}

void clear_pointer() {
    std::lock_guard<std::mutex> lock(g_pointer.m);
    ++g_pointer.gen;
    g_pointer.on.store(false, std::memory_order_release);
}

bool pointer_target(int cell[3]) {
    std::lock_guard<std::mutex> lock(g_pointer.m);
    if (!g_pointer.on.load(std::memory_order_relaxed) || g_pointer.answer_gen != g_pointer.gen || !g_pointer.in) return false;
    std::memcpy(cell, g_pointer.cell, sizeof g_pointer.cell);
    return true;
}

uint64_t player() {
    const uint64_t mgr = g.base ? guest::deref(g.base + kPlayerManager) : 0;
    return mgr ? guest::deref(mgr + kManagerPlayer) : 0;
}

void stand_in(uint64_t character) { g_stand_in = character; }
bool player_live() { return player() != 0; }

}  // namespace aim

}  // namespace nxrt::games::pkp
