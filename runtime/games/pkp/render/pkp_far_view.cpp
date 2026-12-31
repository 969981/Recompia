// SPDX-License-Identifier: GPL-3.0-or-later
// See pkp_far_view.h. Addresses are main 3.0.0's. What decides how much of the world is there, all of it read in the game's code:
//
//  Ground   0x18e900 (a job per 32 x 32 column of cells, each frame) gives a column one of the 160 render slots while its distance from the
//           player, in columns, is at most ceil(range / 32 blocks) + 1; range is the float at world + 0x6c05074 (and + 0x70), set once with
//           the stage from [[tuning] + 0x28] + 0x14. The middle is the player's position, not the camera. Nothing else limits the ground but
//           the frustum and the occluders.
//  Objects  a placed object lives in a pool of 10000 records while it is nearer to the camera than its type's distance (0x5947a0): the floats at
//           types + 0x2c by type, times three factors at + 0x2f0c (falls to 0.05 when the pool runs full), + 0x2f10 and + 0x2f14. The object's
//           own update 0x9b2140 then compares the same distance again (s8 = squared, at the hook), chooses the simple model past s10, and
//           tests the frustum and the occluders.
//  Occluders one switch, the byte at [occluders] + 0xa8105, for the ground's and the objects' tests.
//           The camera's far plane is at 180 blocks.
//  Detail   past 100 blocks a column of the ground is drawn in flat colours (0x196980).
//  Fog      the height fog hides everything from about 100 blocks on; one pass, gfx_tuning.h (pkp_quality.cpp).
//
// The ground's detail and the objects' distances are measured from the eye in the view block, the picture and what is inside of it from the
// matrices the camera handed over before. So between that and the next frame the view block can hold an eye nearer to the piece (`near`, off).
#include "render/pkp_far_view.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_settings.h"
#include "nxrt/config.h"
#include "nxrt/gfx_tuning.h"
#include "nxrt/hooks.h"
#include "nxrt/log.h"
#include "nxrt/vr.h"

namespace nxrt::games::pkp {
namespace {
constexpr const char* kTag = "far";
constexpr uint64_t kObjectSite = 0x9b25c0;    // mid: x20 the object, x0 the types, w1 its type, s8 its squared distance, s10 the simple model's
constexpr uint64_t kParamSite = 0x26bab98;    // mid: x9 the render parameters
constexpr uint64_t kCameraSite = 0x986a24;    // mid: x20 the scene's camera
constexpr uint64_t kJobsSite = 0x1284de0, kJobsCaller = 0xcf0794;   // entry: starts a pool's jobs; the return address of the start that matters
constexpr uint64_t kPlanes = 0x3732810, kMakePlanes = 0x1a19b08;   // main: -> the views' planes; x0 the planes, x1 a matrix, w2 reversed depth, w3 = 2
constexpr uint64_t kTypes = 0x35faa60, kOccluders = 0x35fa5d0;   // main: -> a pointer to the object's address
constexpr uint64_t kTypeFar = 0x2c, kFactorPool = 0x2f0c, kFactorA = 0x2f10;
constexpr uint32_t kTypeCount = 3000;
constexpr float kColumn = 3200.f;   // a side of the ground's columns, the first one starts at -102400
constexpr uint64_t kPlayer = 0x6c05050, kRange = 0x6c05070;
constexpr float kBelow = 100.f, kTop = 12800.f;   // the piece goes from a little under its foot to the top of the world
constexpr uint64_t kOccluderSwitch = 0xa8105;

uint64_t g_base = 0;
int64_t now_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

constexpr float kLeastFar = 3000;   // an object type the game shows less far than this is left out

std::atomic<int64_t> g_used{-1000000};
std::atomic<bool> g_on{false}, g_fresh{false};   // use() came since the last frame
std::atomic<bool> g_piece{false};    // the picture is of the piece: g_on stays on for a second more
std::atomic<float> g_mx{0}, g_my{0}, g_mz{0}, g_half{0}, g_reach{0};
float g_type_far[kTypeCount];        // the game's own distances
std::atomic<bool> g_have_types{false};
float g_type_reach = 0;              // what the table was written for, 0: the game's

uint64_t var(uint64_t got) { return guest::deref(guest::deref(g_base + got)); }

int hook_object(::Ctx* c, uint64_t, void*) {
    if (!g_on.load(std::memory_order_relaxed) || !g_piece.load(std::memory_order_relaxed) || !g_have_types.load(std::memory_order_acquire)) return 0;
    const uint64_t obj = c->x[20], types = c->x[0];
    const uint32_t type = c->x[1] & 0xffff;
    if (type >= kTypeCount) return 0;
    float& d2 = c->v[8].f32[0];
    const float half = g_half.load(std::memory_order_relaxed), reach = g_reach.load(std::memory_order_relaxed);
    const bool out = std::fabs(guest::rd<float>(obj + 0x40) - g_mx.load(std::memory_order_relaxed)) > half ||
                     std::fabs(guest::rd<float>(obj + 0x48) - g_mz.load(std::memory_order_relaxed)) > half;
    const bool little = g_type_far[type] < kLeastFar;
    if (out || little) {
        d2 = 1e12f;
        return 0;
    }
    // near enough by the game's rule, which has the factors in it: as far as the piece is from the camera, or the game's own distance if that is more
    const float n = 0.5f * std::max(reach, g_type_far[type]) * guest::rd<float>(types + kFactorPool) * guest::rd<float>(types + kFactorA);
    d2 = std::min(d2, n * n);
    c->v[10].f32[0] = 0.f;   // the simple model
    return 0;
}

template <class T> struct Held {   // a value of the game's, ours while the view is on
    uint64_t at = 0;
    T own{}, put{};
    bool have = false;
    void hold(uint64_t a, T v) {
        if (!a || !guest::ok(a, sizeof(T))) return;
        const T now = guest::rd<T>(a);   // what is there and not ours is the game's, also when it writes it again meanwhile (another area)
        if (!have || now != put) own = now;
        at = a;
        guest::wr<T>(a, put = v);
        have = true;
    }
    void back() {
        if (have && at && guest::ok(at, sizeof(T)) && guest::rd<T>(at) == put) guest::wr<T>(at, own);
        at = 0, have = false;
    }
};
Held<float> g_fade[2];
constexpr uint64_t kFade = 0xdb4;   // end, begin

int hook_params(::Ctx* c, uint64_t, void*) {
    const uint64_t p = c->x[9];
    const bool on = g_on.load(std::memory_order_relaxed);
    const float reach = g_reach.load(std::memory_order_relaxed);
    for (int i = 0; i < 2; ++i) {
        if (on) g_fade[i].hold(p + kFade + 4 * i, std::max(8000.f, i ? reach : 1.1f * reach));
        else g_fade[i].at = p + kFade + 4 * i, g_fade[i].back();
    }
    return 0;
}
// What the game sees through a view is what passes six planes it makes from the camera's matrix: every part of the ground and every object. The
// shadows' casters are chosen by a cylinder round the space between those planes. A camera that sees just the piece, from no side, drops all the
// rest from both; a whole column of the ground that only touches the piece goes too. The planes are made twice in a frame: right after the camera's
// place here, for the objects, and once more from the real camera before the ground and the casters are chosen (hook_jobs).
uint64_t piece_camera() {
    alignas(16) static float cam[0x180 / 4];   // the matrix is at 0x100, the byte at 0x158 (reversed depth) stays 0
    const float h = g_half.load() - 1.f, low = g_my.load() - kBelow, up = 0.5f * (kTop - low);
    const float mid[3] = {g_mx.load(), low + up, g_mz.load()}, scale[3] = {1.f / h, 1.f / up, 0.5f / h};
    float* m = cam + 0x40;   // m[4 i + r]: row r's factor for x, y, z, 1
    for (int r = 0; r < 3; ++r) m[4 * r + r] = scale[r], m[12 + r] = -mid[r] * scale[r];
    m[14] += 0.5f, m[15] = 1.f;   // the depth goes from 0 to 1
    return reinterpret_cast<uint64_t>(cam);
}
// The first jobs the game starts after it made the planes again, and before the ground and the casters are chosen.
int hook_jobs(::Ctx* c, uint64_t, void*) {
    if (c->x[30] != g_base + kJobsCaller || !g_on.load(std::memory_order_relaxed) || !g_piece.load(std::memory_order_relaxed)) return 0;
    if (const uint64_t m = guest::deref(g_base + kPlanes)) guest::call(c, g_base + kMakePlanes, m + 0x110, piece_camera() + 0x100, 0, 2);
    return 0;
}
int hook_camera(::Ctx* c, uint64_t, void*) {
    if (g_on.load(std::memory_order_relaxed) && g_piece.load(std::memory_order_relaxed) && guest::rd<uint8_t>(c->x[19] + 0x370) == 0) c->x[20] = piece_camera();   // read for the planes only, then it is the caller's again
    return 0;
}

// ---- the game thread, each frame ----
void types_for(float reach) {   // 0: the game's own table
    const uint64_t t = var(kTypes);
    if (!t || !guest::ok(t, kFactorA + 4)) return;
    if (!g_have_types.load()) {
        if (reach <= 0.f) return;
        std::memcpy(g_type_far, reinterpret_cast<const void*>(t + kTypeFar), sizeof g_type_far);
        g_have_types.store(true, std::memory_order_release);
    }
    if (std::fabs(reach - g_type_reach) <= 0.1f * g_type_reach) return;   // small steps of the head do not rewrite it
    g_type_reach = reach > 0.f ? reach * 1.1f : 0.f;
    for (uint32_t i = 0; i < kTypeCount; ++i) {
        const float own = g_type_far[i];
        guest::wr<float>(t + kTypeFar + 4 * i, reach > 0.f && own >= kLeastFar ? std::max(own, g_type_reach) : own);
    }
}

// The range with which the ground's columns round the player's are just those that hold the piece, or a few more: they are a disc of whole columns,
// n = range / 32 blocks rounded up + 1 wide from the middle. The rest has nothing to draw, in the picture and in the shadows.
float columns_range(uint64_t world) {
    const float half = g_half.load() - 1.f, mid[2] = {g_mx.load(), g_mz.load()};
    float far2 = 0;
    for (int i = 0; i < 2; ++i) {
        const auto column = [](float at) { return std::floor((at + 102400.f) / kColumn); };
        const float at = column(guest::rd<float>(world + kPlayer + 8 * i));
        const float d = std::max(std::fabs(column(mid[i] - half) - at), std::fabs(column(mid[i] + half) - at));
        far2 += d * d;
    }
    return kColumn * (std::clamp(std::ceil(std::sqrt(far2)), 1.f, 7.f) - 1.f);   // 7 columns: 160 slots
}
Held<float> g_range[2];
Held<uint8_t> g_occ;

// The ground's own haze: its shaders mix a violet into the colour with the distance from the eye, from 6000 on, all of it at 8000. The Table's eye is that
// far away, so the model's back rows had it. Here it starts behind everything. The game writes the values for
// every frame and right after that one function copies them for the shaders; it alone finds them through kHazeSlot, which leads it to our copy here.
constexpr uint64_t kHazeSlot = 0x361daa8, kHaze = 0x384b640;   // main: a pointer to kHaze, where the object's address is
struct Haze { uint8_t head[0x18]; float from, to; uint8_t rest[0x40]; } g_haze;
uint64_t g_haze_at = 0;   // &g_haze, what our slot leads to
bool g_haze_ours = false;
void haze(bool clear) {
    const uint64_t p = clear ? guest::deref(g_base + kHaze) : 0, slot = g_base + kHazeSlot, game = g_base + kHaze, ours = reinterpret_cast<uint64_t>(&g_haze_at);
    if (p && guest::ok(p, sizeof g_haze)) {
        Haze now;
        std::memcpy(&now, reinterpret_cast<const void*>(p), sizeof now);
        now.from = 900000.f, now.to = 910000.f;
        g_haze = now, g_haze_at = reinterpret_cast<uint64_t>(&g_haze);
        if (!g_haze_ours) g_haze_ours = guest::swap_slot(slot, game, ours);
    } else if (g_haze_ours) g_haze_ours = !guest::swap_slot(slot, ours, game);
}

void game_frame(::Ctx*) {
    if (!g_base) return;
    if (!g_fresh.exchange(false)) gfx::tuning().piece_on = g_piece = false;   // at once: another view's picture is whole
    const bool on = now_ms() - g_used.load() < 1000;
    const uint64_t world = guest::deref(g_base + layout::kWorld);
    if (on != g_on.load()) {
        g_on.store(on);
        NXLOG_I(kTag, "%s", on ? "on" : "off");
        if (!on) {
            types_for(0.f);
            for (auto& h : g_range) h.back();
            g_occ.back();
            haze(false);
            gfx::tuning().ufs_scale.store(static_cast<float>(settings::get_double(settings::Key::FogStrength)));
        }
    }
    if (on && world) {
        types_for(g_reach.load(std::memory_order_relaxed));
        for (int i = 0; i < 2; ++i) {
            const uint64_t at = world + kRange + 4 * i;
            if (!guest::ok(at, 4)) break;
            g_range[i].hold(at, columns_range(world));
        }
        if (const uint64_t m = var(kOccluders); m) g_occ.hold(m + kOccluderSwitch, 0);
        else g_occ.back();
        haze(vr::view() == vr::View::Table);
        gfx::tuning().ufs_scale.store(0.f);
    }
}

void install(const FeatureInstall& in) {
    if (kGameBuild != 300 || !config_get_bool("vr", "active", false)) return;   // the addresses above are 3.0.0's; no hook without a headset
    g_base = in.base;
    in.hooks.add_mid(in.base + kObjectSite, &hook_object);
    in.hooks.add_mid(in.base + kParamSite, &hook_params);
    in.hooks.add_mid(in.base + kCameraSite, &hook_camera);
    in.hooks.add_entry(in.base + kJobsSite, &hook_jobs);   // before the job pool's own, which ends the chain (pkp_game.cpp)
}
void remove() {
    if (g_base) haze(false);
    g_on = false, g_have_types = false, g_type_reach = 0, g_base = 0;
}
}  // namespace

namespace far_view {
void use(const float middle[3], float half, const float eye[3], float top) {
    g_mx = middle[0], g_my = middle[1], g_mz = middle[2], g_half = half;
    const float dx = std::fabs(eye[0] - middle[0]) + half, dy = eye[1] - middle[1], dz = std::fabs(eye[2] - middle[2]) + half;
    g_reach = std::sqrt(dx * dx + dy * dy + dz * dz);
    g_used = now_ms();
    gfx::Tuning& t = gfx::tuning();   // where the scene is drawn at all; two blocks more, for a step the picture is ahead of or behind
    const float from[3] = {middle[0] - half - 200.f, middle[1] - kBelow, middle[2] - half - 200.f}, to[3] = {middle[0] + half + 200.f, top > 0.f ? top : kTop, middle[2] + half + 200.f};
    for (int i = 0; i < 3; ++i) t.piece[i] = from[i], t.piece[3 + i] = to[i];
    t.piece_on = g_piece = true;
    g_fresh = true;
}

float far_plane() { return g_on.load(std::memory_order_relaxed) ? 1.05f * g_reach.load(std::memory_order_relaxed) : 0.f; }
}  // namespace far_view

const Feature kFarViewFeature = {.name = "far_view", .install = &install, .remove = &remove, .game_frame = &game_frame};

}  // namespace nxrt::games::pkp
