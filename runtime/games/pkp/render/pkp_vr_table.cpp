// SPDX-License-Identifier: GPL-3.0-or-later
// The Table view's piece of the world (pkp_vr_table.h). [vr] table_blocks: how many blocks a side has, table_cm: how wide that is in the
// player's room.
//
// The model stands still in the room. When the character comes near its border the world under it slides on, in one move of a bit over a
// second, and then rests again: the player's room, which they see, does not move, so sliding does not make dizzy, and unlike a jump it shows
// where everything went. A teleport or another area does jump, out of the transparent. At rest the sides lie on the borders between blocks;
// from 64 blocks on, on those of the 32 x 32 columns the game draws its ground in, so that leaving out the columns outside is the whole cut.
// The foot lies under nearly everything of the piece, and the game's cells say where the sides cut through ground (vr::table_sides).
// Around the border the ground goes no higher than three blocks over the character's, so no side is a wall (vr_press.h).
#include "render/pkp_vr_table.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

#include "core/pkp_cells.h"
#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/config.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "nxrt/vr_press.h"
#include "nxrt/vr_room.h"
#include "render/pkp_vr_follow.h"

namespace nxrt::games::pkp::vr_table {
namespace {
using guest::rd;

constexpr const char* kTag = "vrtable";
constexpr float kBlock = 100.f;                  // world units
constexpr int kColumn = 32;                      // blocks
constexpr int kLeastDeep = 2, kMostDeep = 8;     // blocks from the character down to the foot
constexpr float kRim = 3 * kBlock, kClimbs = 3.5f * kBlock, kFalls = 5.5f * kBlock;   // the border over the ground the character stood on (vr_press.h), and how far they leave that before it follows
constexpr float kBorder = 0.7f, kRest = 0.3f;    // shares of half a side: where the character moves the piece on, and where they are then
constexpr int kSky = 128, kStands = 24;           // blocks: the world's height, room for what stands on the ground
constexpr double kSlide = 1.3, kClimbSeconds = 0.7;
constexpr float kHeight = 0.75f, kGap = 0.3f;    // metres: a table's height, from the player to the model's near side

struct State {
    float from[3] = {}, to[3] = {};              // the middle of the foot, sliding
    double since = -10, climbing = 0;
    bool placed = false;                         // the player's hands keep the place from then on, also through other views
    double last = 0;
    vr::Walk walk;
    vr::TableSides sides;
    float looked[2] = {};                        // where the character was when the place was last chosen or looked at
    float ground = 0;                            // where the character stood as the piece was chosen
    int side = 0;                                // looked at next
    bool changed = false;
    int row = 0, seen = 0, highest = kSky;       // look_at_top
    float over[2] = {};                          // the middle it looks around
};
State s;

int blocks() {
    static const int n = static_cast<int>(std::clamp<int64_t>(config_get_int("vr", "table_blocks", 64), 8, 200));
    return n;
}

int cell(float v) { return static_cast<int>(std::floor((v + 102400.f) / kBlock)); }   // of x or z (pkp_cells.h)

// How many columns around that middle have ground near the character's height; deep: how far under it, by blocks. near: how many of them are in the half on the
// player's side (away: the way from them over the model).
int land(uint64_t base, float x, float y, float z, const float away[2], int deep[kMostDeep + 1], int& close_by) {
    const float half = static_cast<float>(blocks()) * kBlock / 2;
    const int x0 = cell(x - half), z0 = cell(z - half), top = static_cast<int>(std::round(y / kBlock));
    int all = 0;
    close_by = 0;
    std::fill(deep, deep + kMostDeep + 1, 0);
    for (int i = 0; i < blocks() * blocks(); ++i)
        for (int d = 0; d < kMostDeep; ++d)
            if (cells::solid(base, x0 + i % blocks(), top - 1 - d, z0 + i / blocks())) {
                ++deep[d], ++all, close_by += (static_cast<float>(i % blocks()) + 0.5f) * kBlock * away[0] + (static_cast<float>(i / blocks()) + 0.5f) * kBlock * away[1] < half * (away[0] + away[1]);
                break;
            }
    return all;
}

struct Choice { float x, z; int all, front, deep[kMostDeep + 1]; int worth() const { return all + front; } };   // what is near the player counts twice

// Of whole columns the place nearest the character, which can be empty on the player's side at a shore, where they build. Half a column to a side is taken if it
// brings clearly more land, for each side anew: the ground is drawn by whole columns, four of them at the nearest place, six with one half step, nine with two.
Choice choose(uint64_t base, const float at[3], const float away[2]) {
    const float half = static_cast<float>(blocks()) * kBlock / 2, step = kColumn * kBlock;
    Choice best{std::round((at[0] - half) / step) * step + half, std::round((at[2] - half) / step) * step + half, 0, 0, {}};
    best.all = land(base, best.x, at[1], best.z, away, best.deep, best.front);
    const Choice first = best;
    float most = static_cast<float>(first.worth());
    for (int k = 0; k < 9; ++k) {
        const int i = k % 3 - 1, j = k / 3 - 1;
        Choice c{first.x + static_cast<float>(i) * step / 2, first.z + static_cast<float>(j) * step / 2, 0, 0, {}};
        if ((!i && !j) || std::max(std::fabs(at[0] - c.x), std::fabs(at[2] - c.z)) > 0.5f * half) continue;
        c.all = land(base, c.x, at[1], c.z, away, c.deep, c.front);
        if (const float worth = static_cast<float>(c.worth()) / (i && j ? 1.3225f : 1.15f); worth > most) most = worth, best = c;
    }
    NXLOG_I(kTag, "land in %d of %d columns, %d on the player's side; both together %d at the nearest place", best.all, blocks() * blocks(), best.front, first.worth());
    return best;
}

// The piece around (x, z) for a character at at.
void piece(uint64_t base, float x, float z, const float at[3], const float away[2], float out[3]) {
    s.ground = std::round(at[1] / kBlock) * kBlock;
    const float half = static_cast<float>(blocks()) * kBlock / 2;
    // the foot: one block under the lowest ground there, but for one column of twenty
    const int top = static_cast<int>(std::round(at[1] / kBlock));
    Choice c;
    if (blocks() < 2 * kColumn) {
        c.x = std::round((x - half) / kBlock) * kBlock + half, c.z = std::round((z - half) / kBlock) * kBlock + half;
        c.all = land(base, c.x, at[1], c.z, away, c.deep, c.front);
    } else c = choose(base, at, away);
    out[0] = c.x, out[2] = c.z, s.looked[0] = at[0], s.looked[1] = at[2];
    const int (&deep)[kMostDeep + 1] = c.deep, all = c.all;
    int foot = 0;
    for (int sum = deep[0]; foot < kMostDeep - 1 && sum < all * 19 / 20;) sum += deep[++foot];
    out[1] = static_cast<float>(top - std::max(foot + 1, kLeastDeep)) * kBlock;
}

// Where the sides cut through ground, one side a frame (building changes it too), all of them while the piece moves.
void look_at_sides(uint64_t base, const vr::Stage& at, bool all) {
    const int n = blocks(), y = static_cast<int>(std::floor(at.at[1] / kBlock + 0.5f)), most = std::clamp(static_cast<int>((s.ground + kRim) / kBlock) - y, 1, 128);
    for (int i = 0; i < (all ? 4 : 1); ++i, s.side = (s.side + 1) % 4) {
        uint32_t now[200][4] = {};
        const float inner = (s.side & 1 ? 1.f : -1.f) * (at.half - 0.5f * kBlock);
        for (int k = 0; k < n; ++k) {
            const float along = -at.half + (static_cast<float>(k) + 0.5f) * kBlock;
            const int cx = cell(at.at[0] + (s.side < 2 ? inner : along)), cz = cell(at.at[2] + (s.side < 2 ? along : inner));
            for (int up = 0; up < most; ++up)
                if (cells::solid(base, cx, y + up, cz)) now[k][up >> 5] |= 1u << (up & 31);
        }
        if (std::memcmp(now, s.sides.solid[s.side], sizeof now)) std::memcpy(s.sides.solid[s.side], now, sizeof now), s.changed = true;
    }
    if (std::exchange(s.changed, false)) vr::table_sides(s.sides);
}

// The highest block of the piece, a row a frame. Until a first pass is through, and while the piece moves, it is the world's top.
// ponytail: what stands on the ground (trees, houses) is not looked up, kStands blocks have to do for it.
float look_at_top(uint64_t base, bool moving, float character) {
    if (moving || s.over[0] != s.to[0] || s.over[1] != s.to[2]) s.over[0] = s.to[0], s.over[1] = s.to[2], s.row = s.seen = 0, s.highest = kSky;
    const int n = blocks(), x0 = cell(s.to[0] - 0.5f * static_cast<float>(n) * kBlock), z = cell(s.to[2] - 0.5f * static_cast<float>(n) * kBlock) + s.row;
    for (int i = 0; i < n; ++i)
        for (int y = kSky - 1; y >= s.seen; --y)
            if (cells::block(base, x0 + i, y, z)) { s.seen = y + 1; break; }
    s.highest = std::max(s.highest, s.seen);   // built higher: at once
    if (++s.row == n) s.highest = s.seen ? s.seen : kSky, s.row = s.seen = 0;
    return std::min(std::max(static_cast<float>(s.highest) * kBlock, character) + kStands * kBlock, kSky * kBlock);
}

void character(uint64_t base, const float eye_look[8], float out[3]) {
    const uint64_t m = guest::deref(base + layout::kPlayerManager), ch = m ? guest::deref(m + layout::kManagerPlayer) : 0;
    if (ch && guest::ok(ch + layout::kPosition, 12)) std::memcpy(out, reinterpret_cast<const void*>(ch + layout::kPosition), 12);
    else out[0] = eye_look[4], out[1] = eye_look[5] - kBlock, out[2] = eye_look[6];
}

// The automatic place, from which the player takes it to their real table (vr::place_table): in front of the player, a side facing them, level, at a table's height above the floor when the headset knows it.
void set_down(const vr::Pose& head, float width) {
    const float len = std::hypot(head.fwd[0], head.fwd[2]), fx = len > 0.05f ? head.fwd[0] / len : 0.f, fz = len > 0.05f ? head.fwd[2] / len : -1.f;
    const float away = kGap + width / 2;
    float floor = 0;
    const float y = vr::floor(floor) ? std::clamp(floor + kHeight, head.pos[1] - 1.0f, head.pos[1] - 0.25f) : head.pos[1] - 0.6f;
    const float at[3] = {head.pos[0] + fx * away, y, head.pos[2] + fz * away};
    vr::Room r;
    vr::Place::stand(r, at, fx, fz);
    vr::place_table(r, y);
    NXLOG_I(kTag, "set down %.2f m ahead, %.2f m below the eyes, floor %.2f", static_cast<double>(away), static_cast<double>(head.pos[1] - y), static_cast<double>(floor));
}
}  // namespace

void update(const vr_stage::Game& g, uint64_t camera, const float eye_look[8], const vr::Pose& head, bool entered, vr::Stage& stage) {
    static const float width = static_cast<float>(std::clamp<int64_t>(config_get_int("vr", "table_cm", 110), 20, 1000)) / 100.f;
    const double now = static_cast<double>(qpc::now_ns()) * 1e-9;
    const float half = static_cast<float>(blocks()) * kBlock / 2;
    float at[3];
    character(g.base, eye_look, at);

    const bool lost = vr::behind_asked.exchange(false) && !entered;   // both sticks tapped: the same as both grips
    vr::did.behind += lost;
    if (vr::take_home() || lost || !s.placed) set_down(head, width), s.placed = true;
    const float dx = at[0] - s.to[0], dz = at[2] - s.to[2], up = at[1] - s.to[1];
    float over[2];
    const auto away = [&]() -> const float* {   // as the player has turned the model
        const vr::Stage f = vr::with(stage, vr::room(stage));
        return over[0] = f.fx, over[1] = f.fz, over;
    };
    if (entered || std::max(std::fabs(dx), std::fabs(dz)) > 1.5f * half) {   // a jump
        if (entered) {   // the world's axis the game's camera looks along most goes away from the player
            const float fx = eye_look[4] - eye_look[0], fz = eye_look[6] - eye_look[2];
            const bool x = std::fabs(fx) > std::fabs(fz);
            stage.fx = x ? std::copysign(1.f, fx) : 0.f, stage.fz = x ? 0.f : std::copysign(1.f, fz);
        }
        piece(g.base, at[0], at[2], at, away(), s.to);
        std::copy(s.to, s.to + 3, s.from);
        s.since = now - kSlide, s.climbing = 0, ++stage.id;
        NXLOG_I(kTag, "%d x %d blocks around %.0f %.0f %.0f, %.2f m wide", blocks(), blocks(), static_cast<double>(s.to[0]), static_cast<double>(s.to[1]), static_cast<double>(s.to[2]),
                static_cast<double>(width));
    } else if (now - s.since > kSlide) {
        const float left = at[1] - s.ground;
        if (up > 0.5f * kBlock && left > -kFalls && left < kClimbs) s.climbing = now;
        const float rest = blocks() < 2 * kColumn ? kRest * half : 0.f;
        const bool x = std::fabs(dx) > kBorder * half, z = std::fabs(dz) > kBorder * half;
        // Who comes back to a place gets the piece they had there: looked at every eight blocks they walk, never while they stand, and only for a quarter more land, so it cannot go to and fro.
        bool better = false;
        if (blocks() >= 2 * kColumn && std::hypot(at[0] - s.looked[0], at[2] - s.looked[1]) > 8 * kBlock) {
            const Choice c = choose(g.base, at, away());
            Choice is{s.to[0], s.to[2], 0, 0, {}};
            is.all = land(g.base, is.x, at[1], is.z, away(), is.deep, is.front);
            better = (c.x != is.x || c.z != is.z) && c.worth() * 4 > is.worth() * 5;
            s.looked[0] = at[0], s.looked[1] = at[2];
        }
        if (x || z || better || now - s.climbing > kClimbSeconds) {
            std::copy(s.to, s.to + 3, s.from);
            piece(g.base, x ? at[0] + std::copysign(rest, dx) : s.to[0], z ? at[2] + std::copysign(rest, dz) : s.to[2], at, away(), s.to);
            s.since = s.climbing = now;
            NXLOG_I(kTag, "slides to %.0f %.0f %.0f", static_cast<double>(s.to[0]), static_cast<double>(s.to[1]), static_cast<double>(s.to[2]));
        }
    }
    const float t = static_cast<float>(std::clamp((now - s.since) / kSlide, 0.0, 1.0)), k = t * t * (3 - 2 * t);
    for (int i = 0; i < 3; ++i) stage.at[i] = s.from[i] + (s.to[i] - s.from[i]) * k;
    stage.units = 2 * half / width, stage.half = half, stage.block = kBlock, stage.movable = true;
    vr::set_press({s.to[0], s.to[2], half, s.ground + kRim - 15});   // at once: what comes to the border is on its way there
    look_at_sides(g.base, stage, t < 1 || entered);
    stage.top = look_at_top(g.base, t < 1 || entered, at[1]);
    stage.top = std::min(stage.top, std::max(s.ground + kRim + vr::Press::kSlope * half, at[1]) + 0.5f * kStands * kBlock);

    // Over the character while something hides them
    stage.who[0] = at[0], stage.who[1] = at[1] + 95, stage.who[2] = at[2], stage.who_known = true;

    // the stick: up is away from the player's eyes, over the model; right above it, the way they face
    const vr::Stage f = vr::with(stage, vr::room(stage));
    float h[3], way[3];
    f.turn(head.pos, h), f.turn(head.fwd, way);
    const float ex = at[0] - f.at[0] - h[0] * f.units, ez = at[2] - f.at[2] - h[2] * f.units;
    const bool above = std::hypot(ex, ez) < 0.2f * f.units;
    float stick[2];
    const float ahead = std::atan2(way[0], way[2]);
    vr_stage::walk_way(camera, s.walk.step(vr_follow::walk_stick(stick), ahead, above ? ahead : std::atan2(ex, ez), static_cast<float>(std::clamp(now - s.last, 1e-3, 0.1)), entered));
    s.last = now;

}

void aim(const vr::Stage& at, const float eye[3], vr::Stage& stage, float fwd[3], float up[3]) {
    const int was = std::exchange(stage.reach, 10);
    float c[8][3], d[3] = {};
    const float top = std::max(0.8f * stage.half, 10 * kBlock);   // what stands on the ground
    for (int k = 0; k < 8; ++k) {
        const float p[3] = {k & 1 ? stage.half : -stage.half, k & 2 ? top : 0.f, k & 4 ? stage.half : -stage.half};
        for (int i = 0; i < 3; ++i) c[k][i] = (stage.at[i] + p[i] - at.at[i]) / at.units - eye[i];
        const float len = std::max(std::hypot(c[k][0], c[k][1], c[k][2]), 0.01f);
        for (int i = 0; i < 3; ++i) d[i] += c[k][i] / len;
    }
    const float len = std::hypot(d[0], d[1], d[2]);
    if (len < 1.f) return;
    for (float& v : d) v /= len;
    float u[3] = {0, 1, 0};
    if (std::fabs(d[1]) > 0.95f) u[0] = at.fx, u[1] = 0, u[2] = at.fz;   // from right above
    float r[3] = {d[1] * u[2] - d[2] * u[1], d[2] * u[0] - d[0] * u[2], d[0] * u[1] - d[1] * u[0]};
    const float rl = std::hypot(r[0], r[1], r[2]);
    for (float& v : r) v /= rl;
    const float w[3] = {r[1] * d[2] - r[2] * d[1], r[2] * d[0] - r[0] * d[2], r[0] * d[1] - r[1] * d[0]};
    float most = 0;
    for (const auto& q : c) {
        const float z = q[0] * d[0] + q[1] * d[1] + q[2] * d[2];
        if (z < 0.05f) return;
        most = std::max({most, std::fabs(q[0] * r[0] + q[1] * r[1] + q[2] * r[2]) / z / vr::kViewTanX, std::fabs(q[0] * w[0] + q[1] * w[1] + q[2] * w[2]) / z / vr::kViewTanY});
    }
    // a little around it, for the head's way until the next picture; in steps, and smaller only when it fits well, so that it seldom changes
    int need = std::max(static_cast<int>(std::ceil((most + 0.05f) * 10)), vr::kLeastReach);
    if (need == was - 1 && (most + 0.09f) * 10 > static_cast<float>(need)) need = was;
    if (need > 10) return;
    stage.reach = need;
    std::copy(d, d + 3, fwd), std::copy(w, w + 3, up);
}
}  // namespace nxrt::games::pkp::vr_table
