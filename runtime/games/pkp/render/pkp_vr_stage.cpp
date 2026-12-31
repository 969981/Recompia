// SPDX-License-Identifier: GPL-3.0-or-later
// The Stage view's place (pkp_vr_stage.h). The character should be about 1.2 metres before the player's seat and 0.5 below their
// eyes. The player changes it: the camera stick to a side is the next seat round the character (one for each push; held, the seat goes on round them), up and down raises and lowers it
// for as long as it is held (vr::Rise, which also takes the seat along with a character who comes to stand higher), both sticks tapped is the seat behind them; both grips drag it (nxrt/vr_room.h), and what they changed (distance, height, scale)
// is kept for the next places until the view is put back to its start. The character stays where they are in the view across such a change.
// By itself it changes only when the character was lost to it for a while (vr::Lost: past an edge of the view, low ones too, far off, or behind
// something solid), all seen from where the head was when the player sat down there: what the head does moves the view one to one and never the
// seat. The rim comes in before it, as a sign. The next seat then faces the way the stick already walks, put ahead of the walk, where it will
// see them longest, with a free line to them (the game's own sphere test); it faces another way only when that is not free. What is around goes
// dark for the jump. Who falls is watched from where the player sits; who glides or flies is followed softly, over what stands between.
//
// Walking: the game turns the left stick by the follow camera's yaw (3.0.0: 0xae746c rotates it by 0x866b0's answer, the float at camera
// + 0xa4, forward = (sin, cos) of it), and aims by the same camera. So that yaw is set to what the player sees as away from them (vr::Walk).
#include "render/pkp_vr_stage.h"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>
#include <vector>

#include "core/pkp_cells.h"
#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "input/pkp_aim.h"
#include "nxrt/config.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "nxrt/vr_room.h"
#include "render/pkp_vr_follow.h"
#include "../../../src/os/xr_controls.h"

namespace nxrt::games::pkp::vr_stage {
bool clear(const Game& g, const float a[3], const float b[3]) {
    const float d[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]};
    const int n = std::clamp(static_cast<int>(std::hypot(d[0], d[1], d[2]) / 70.f), 4, 24);   // a block is 100 wide
    for (int i = 0; i < n; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(n);
        const float p[3] = {a[0] + d[0] * t, a[1] + d[1] * t, a[2] + d[2] * t};
        if (g.blocked(g.c, p[0], p[1], p[2], 1.f)) return false;
    }
    return true;
}

namespace {
using guest::rd;
using guest::wr;

constexpr const char* kTag = "vrstage";
constexpr uint64_t kYaw = 0xa4;   // follow camera: its yaw (0 to 2 pi)
constexpr float kNear = 0.35f;                    // share of the distance: a next place does not let the character come nearer soon
constexpr float kAsideMost = 0.35f; // radians beside the middle of the view a character stays across a change
constexpr float kTurnStep = 0.785f;               // radians to the next seat round the character: eight of them; and by itself the view turns no further where that is free
constexpr double kPush = 0.3;                      // seconds between two changes the player asks for
constexpr double kFlies = 1.0;                     // seconds off the ground that are more than a jump
constexpr double kFall = 1.5;                      // seconds a fall is watched at most before the seat comes after them
constexpr float kWalked = 30.f;                    // world units the character went since they were last well in sight
constexpr float kAside = 0.35f;                    // radians: a head turned further than that has its own way ahead (a chair that turned)
constexpr float kGlideFrom = 0.9f, kGlideTo = 0.1f;   // metres off the best place where the seat starts to follow who glides or flies, and where it stops
constexpr float kTau = 6.2831853f;
// the game hides the character when its follow camera is this close to their head (s32 in *kGotVisCfg's table): pressed against a wall while
// the player sits elsewhere, it would leave an empty stage
constexpr uint64_t kNearTable = 0x40, kNearCfg = V300(0x6b0ull, 0ull);

// The character is to be ahead of the player: 35 degrees beside that is lost already, not 57, and by itself the view turns
// 45 degrees at most where that is free
constexpr float kLostAside = 0.61f;

float wrap(float a) { return std::remainder(a, kTau); }

enum class Ask { None, Turn, Behind, Home };   // Home: behind them, with the size and distance of the start

struct State {
    vr::Wish wish;                                               // what the player likes
    float units = 0;                                             // world units in a metre, the player's too
    vr::Room before;                                             // the room as it was before the grips took hold of it
    vr::Lost lost;
    vr::Rise rise;
    float lever = 0;                                             // the camera stick up and down
    float around = 0, round = 0;                                 // and to a side; how fast the seat goes round them, radians a second
    double around_since = 0;
    float stood = 0;                                             // the character's height when they last stood
    bool grounded = false, at_end = false;                       // at_end: the stick was told that it goes no further
    float steep = 0;                                             // radians this seat looks down at the start
    float at[3] = {}, vel[3] = {};                               // the character, and their walk in world units per second
    vr::Walk walk;                                               // the follow camera's yaw as it was set
    float front = 0;                                             // the way ahead for the player: radians to the right of the room's own
    os::xr::Push push;                                           // the camera stick
    Ask ask = Ask::None;                                         // the jump the player wants
    int turn = 0;                                                // with Ask::Turn: 1 to the right
    bool open = false;                                           // the next place is not one at a wall
    float fine[3] = {};                                          // the character when they were last well in sight
    float rest[3] = {};                                          // the head as the player sat down there, or let go of the grips
    uint32_t in_room = 0;                                        // vr::Pose::room
    double last = 0, jumped = 0, seen = 0, looked = 0;           // looked: for what is between
    double off_ground = 0;                                       // since when, 0: they stand
    double fell = 0;                                             // since when they fall fast, 0: they do not
    bool grabbed = false, clear = true;                          // clear: nothing solid was between at the last look
    float glide[3] = {};                                         // the seat's own way, world units per second
    float lift = 0;                                              // metres the seat is higher now, to look over something
    bool air = false;                                            // they glide or fly
    bool covered = false;                                        // the picture itself has something before their head (vr::who_covered)
    double solid = 0;                                            // since when the player's head is in something, 0: it is not
    struct Way { float at[3], yaw, down; double until; } bad[24] = {};   // there they were covered in the picture, seen along yaw, so far down
    int bads = 0, trials = 0;                                    // trials: how often this seat may still be left at once
    struct { float yaw = 0, aside = 0; vr::Wish wish; int turn = 0; bool afresh = false; const char* why = ""; } asked;   // what pick() was asked for it
    bool afresh = false;                                         // the next place may be on any side of them alike
    bool strict = false;                                         // the next place is none of those
    float sat[3] = {};                                           // the character when the player last had their seat set
    bool by_hand = false;                                        // the grips put the seat here: it is not left while the character stands
    int points = -1;                                             // how many of the 9 points round their head are covered; -1: not in the picture
    double abyss = 0;                                            // since when they fall with nothing below them, 0: they do not
    int solid_ways = 0, covered_ways = 0;                        // the last search: places with something solid in the way, and ones the picture had them covered from
    float start[3] = {};                                         // the head in the world as the grips closed
    bool follows = false;                                        // [vr] camera_follows
    vr::OnRequest request;
    int arrives = 0;                                             // on request: how often a place the player did not choose (a door, a load) is still looked for again while the character is not seen from it
    double tried = 0;
    float flown = 0;                                             // metres the character may be away before it is far: a height the player flew to is theirs
    bool flew = false, trip = false;                             // flew: this hold was a flight; trip: it ended where the character is not to be seen
    int shut = 0;                                                // vr::fly_shut
    float moved[2] = {};                                         // metres further away and higher than the stick asked for, for room round the head
};
State s;
int32_t g_near_was = 0;    // the game's own distance while ours is there
int g_since = 0;           // game frames since the last update

vr::Stage seat(const float eye[3], float yaw, const vr::Pose& head) {   // the player's room so that their head is at `eye` and their way ahead is `yaw`
    vr::Stage f;
    float h[3];
    f.fx = std::sin(yaw + s.front), f.fz = std::cos(yaw + s.front), f.units = s.units;
    f.turn(head.pos, h);
    for (int i = 0; i < 3; ++i) f.at[i] = eye[i] - h[i] * f.units;
    return f;
}

// How many seconds, 4 at most, a character who goes on walking like this stays well in sight of someone at `eye` facing `yaw`.
float stays(const Game& g, const float eye[3], float yaw, const vr::Wish& w) {
    if (s.air) {   // the seat goes along with them: the next second, a quarter at a time
        for (int t = 1; t <= 4; ++t) {
            float e[3], p[3];
            for (int i = 0; i < 3; ++i) e[i] = eye[i] + s.vel[i] * 0.25f * static_cast<float>(t), p[i] = s.at[i] + s.vel[i] * 0.25f * static_cast<float>(t);
            if (g.blocked && !clear(g, e, p)) return static_cast<float>(t - 1);
        }
        return 4;
    }
    if (std::hypot(s.vel[0], s.vel[2]) < 60.f) return 4;
    for (int t = 1; t <= 4; ++t) {
        const float p[3] = {s.at[0] + s.vel[0] * static_cast<float>(t), s.at[1], s.at[2] + s.vel[2] * static_cast<float>(t)}, dx = p[0] - eye[0], dz = p[2] - eye[2], dist = std::hypot(dx, dz) / s.units;
        if (dist < kNear * w.dist || vr::lost(dist, wrap(std::atan2(dx, dz) - yaw), (eye[1] - p[1]) / s.units, true, w.dist, 0, kLostAside) != vr::Lost::Seen || (g.blocked && !clear(g, eye, p))) return static_cast<float>(t - 1);
    }
    return 4;
}

// A new place is taken with at most 3 of the 9 points round the character's head covered, steeper ones are tried as well, one that shows
// their legs and has nothing near before the eyes comes first, and while they are covered the search goes on

// The trees within `reach` world units of the character: the game's sphere test knows the blocks, not what stands on them.
// ponytail: fruit trees, all as wide as the one measured, and whatever fills three cells or more above each other (a pine), taken as wide as one
std::vector<vr::Column> trees(const Game& g, float reach) {
    constexpr float kCell = 100, kOrigin = 102400;   // pkp_cells.h
    constexpr float kLow = 100, kHigh = 500, kWide = 180;   // from the ground up, and round the trunk: a crown is 115 to 336 and 158, and a seat right over one is behind it at the first lean back
    std::vector<vr::Column> out;
    const uint64_t objects = guest::deref(g.base + layout::kPlacedObjects);
    if (!objects) return out;
    const auto cell = [](float v, float from) { return static_cast<int>(std::floor((v + from) / kCell)); };
    const int n = std::min(static_cast<int>((reach + kWide) / kCell) + 1, 16), cx = cell(s.at[0], kOrigin), cy = cell(s.at[1], 0), cz = cell(s.at[2], kOrigin);
    for (int z = cz - n; z <= cz + n; ++z) for (int x = cx - n; x <= cx + n; ++x) for (int y = cy - 4; y <= cy + 5; ++y) {
        if (cells::block(g.base, x, y, z) < layout::kObjectBlockFirst) continue;
        const float mx = (static_cast<float>(x) + 0.5f) * kCell - kOrigin, mz = (static_cast<float>(z) + 0.5f) * kCell - kOrigin, ground = static_cast<float>(y) * kCell;
        const bool here = std::hypot(mx - s.at[0], mz - s.at[2]) <= kWide;   // one they stand under is in the way from everywhere
        if (!here && cells::block(g.base, x, y - 1, z) < layout::kObjectBlockFirst) {
            int tall = 1;
            while (tall < 8 && cells::block(g.base, x, y + tall, z) >= layout::kObjectBlockFirst) ++tall;
            if (tall >= 3) {
                out.push_back({mx, mz, ground, ground + static_cast<float>(tall) * kCell, 120});
                continue;
            }
        }
        const uint64_t o = guest::call(g.c, g.base + layout::kPlacedObjectAt, objects, static_cast<uint64_t>(x), static_cast<uint64_t>(y), static_cast<uint64_t>(z), 0, guest::scratch(g.c, 0x400));
        const uint64_t vt = guest::ok(o, 8) ? rd<uint64_t>(o) : 0;
        if (!guest::ok(vt, layout::kObjectHitSlot + 8) || rd<uint64_t>(vt + layout::kObjectHitSlot) != g.base + layout::kFruitTreeHit) continue;
        if (!here) out.push_back({mx, mz, ground + kLow, ground + kHigh, kWide});
    }
    return out;
}

// Something fills a cell of the world less than `by` world units from `eye`: ground, a block, a stone, a placed thing.
bool filled_near(const Game& g, const float eye[3], float by) {
    constexpr float kCell = 100, kOrigin[3] = {102400, 0, 102400};   // pkp_cells.h
    int lo[3], hi[3];
    for (int i = 0; i < 3; ++i) lo[i] = static_cast<int>(std::floor((eye[i] - by + kOrigin[i]) / kCell)), hi[i] = static_cast<int>(std::floor((eye[i] + by + kOrigin[i]) / kCell));
    for (int y = lo[1]; y <= hi[1]; ++y) for (int z = lo[2]; z <= hi[2]; ++z) for (int x = lo[0]; x <= hi[0]; ++x) {
        const int c[3] = {x, y, z};
        float d = 0;
        for (int i = 0; i < 3; ++i) {
            const float from = static_cast<float>(c[i]) * kCell - kOrigin[i], off = std::max({from - eye[i], eye[i] - from - kCell, 0.f});
            d += off * off;
        }
        if (d < by * by && cells::block(g.base, x, y, z) != 0) return true;
    }
    return false;
}

// What fills a cell within half a metre of one eye, inside the view along `yaw`: 1 the left, 2 the right, 3 both. It would stand in that eye alone or be too near for two.
int near_eyes(const Game& g, const float eye[3], float yaw, float units) {
    int out = 0;
    for (int e = 0; e < 2; ++e) {
        const float by = (e ? 0.032f : -0.032f) * units, at[3] = {eye[0] - std::cos(yaw) * by, eye[1], eye[2] + std::sin(yaw) * by};
        for (const float side : {-0.7f, -0.35f, 0.f, 0.35f, 0.7f}) for (const float up : {-0.5f, -0.1f, 0.3f}) for (const float far_off : {0.15f, 0.3f, 0.5f}) {
            const float k = far_off * units, x = at[0] + std::sin(yaw + side) * std::cos(up) * k, y = at[1] + std::sin(up) * k, z = at[2] + std::cos(yaw + side) * std::cos(up) * k;
            const int c[3] = {static_cast<int>(std::floor((x + 102400) / 100)), static_cast<int>(std::floor(y / 100)), static_cast<int>(std::floor((z + 102400) / 100))};
            if (cells::block(g.base, c[0], c[1], c[2]) != 0) out |= 1 << e;
        }
    }
    return out;
}

// From about here, looked at along `yaw` and no more steeply, the character was behind something a moment ago.
bool was_covered(float yaw, float down) {
    return std::any_of(std::begin(s.bad), std::end(s.bad), [&](const State::Way& b) { return s.last < b.until && std::fabs(wrap(yaw - b.yaw)) < 0.3f && down < b.down + 0.3f && std::hypot(s.at[0] - b.at[0], s.at[1] - b.at[1], s.at[2] - b.at[2]) < 150; });
}

// Nothing to land on within 30 blocks.
bool over_nothing(const Game& g, const float p[3]) {
    const int x = static_cast<int>(std::floor((p[0] + 102400) / 100)), y = static_cast<int>(std::floor(p[1] / 100)), z = static_cast<int>(std::floor((p[2] + 102400) / 100));
    for (int i = 0; i <= 30 && y - i >= 0; ++i) if (cells::block(g.base, x, y - i, z) != 0) return false;
    return true;
}

// They are in a house (a block over them or right beside that, 8 up at most) and `eye` is above a roof: blocks over their head with air below.
bool on_roof(const Game& g, const float eye[3]) {
    const auto cell = [](const float p[3], int i) { return static_cast<int>(std::floor((p[i] + (i == 1 ? 0.f : 102400.f)) / 100)); };
    const auto solid = [&](int x, int y, int z) { const int id = cells::block(g.base, x, y, z); return id != 0 && id < layout::kObjectBlockFirst; };
    const int x = cell(s.at, 0), head = cell(s.at, 1), z = cell(s.at, 2);
    bool in = false;
    for (int i = 0; i < 9 && !in; ++i) for (int y = 1; y <= 8 && !in; ++y) in = solid(x + i % 3 - 1, head + y, z + i / 3 - 1);
    if (!in) return false;
    bool roof = false;
    for (int y = cell(eye, 1); y >= head; --y) {
        const bool here = solid(cell(eye, 0), y, cell(eye, 2));
        if (roof && !here) return true;
        roof |= here && y > head;
    }
    return false;
}

// The head there is inside the ground, a block or a wall, as it is drawn.
// ponytail: a thing that stands on the ground counts by the game's own test alone, so not a tree's crown
bool in_solid(const Game& g, const float p[3]) {
    const int c[3] = {static_cast<int>(std::floor((p[0] + 102400) / 100)), static_cast<int>(std::floor(p[1] / 100)), static_cast<int>(std::floor((p[2] + 102400) / 100))}, id = cells::block(g.base, c[0], c[1], c[2]);
    return (id && id < layout::kObjectBlockFirst) || (g.blocked && g.blocked(g.c, p[0], p[1], p[2], 1.f));
}

// The nearest free place to `eye`, first one that sees the character; straight up if there is none.
void way_out(const Game& g, const float eye[3], float yaw, float out[3]) {
    constexpr float kWays[][3] = {{0, 1, 0}, {0, 0, -1}, {1, 0, 0}, {-1, 0, 0}, {0, 0.7f, -0.7f}, {0.7f, 0.7f, 0}, {-0.7f, 0.7f, 0}, {0, 0.7f, 0.7f}};   // right, up, towards them
    const float f = std::sin(yaw), n = std::cos(yaw);
    for (const bool sees : {true, false})
        for (float by = 0.1f; by < 1.6f; by += 0.1f)
            for (const auto& w : kWays) {
                const float k = by * s.units, p[3] = {eye[0] + (f * w[2] - n * w[0]) * k, eye[1] + w[1] * k, eye[2] + (n * w[2] + f * w[0]) * k};
                if (in_solid(g, p) || filled_near(g, p, 0.12f * s.units) || (sees && g.blocked && !clear(g, p, s.at))) continue;
                std::copy(p, p + 3, out);
                return;
            }
    std::copy(eye, eye + 3, out);
    for (int i = 0; i < 60 && in_solid(g, out); ++i) out[1] += 100;
}

// The next place: where the character is seen and stays in sight longest, looked at along `yaw` or not far from it, `aside` radians to the
// right of the middle of the view. False: none is, and it is the game's own camera's.
bool choose(const Game& g, const float eye_look[8], float yaw, const vr::Wish& w, float aside, const vr::Pose& head, vr::Stage& out) {
    const float d = w.dist * s.units, speed = std::hypot(s.vel[0], s.vel[2]);
    const float kKeep = s.afresh ? 0.4f : 2.f;   // what a radian off the way asked for costs, in seconds of sight
    const float behind = s.turn ? 2.f : 7.f;   // what a tree in the way costs: the eight seats of the stick keep their order, a place we pick goes round it
    // Nothing within kRoom metres of the head where a place is ours to pick. What lies there low at a side is only half as far
    // along the view: too near for two eyes to meet on. A push of the stick asks for one place: there only the distance and the height give way, by the least that helps.
    const float kRoom = std::min(0.6f, 0.8f * std::max(w.height, 0.3f));   // the ground they stand on is not too near
    constexpr float kTight = 1.5f;   // kTight: what less costs, more than one step round and less than two
    const float free = kRoom * s.units, room = s.turn == 0 ? free : 0.f;
    std::fill(s.moved, s.moved + 2, 0.f), s.solid_ways = s.covered_ways = 0;
    const auto wood = trees(g, 1.1f * d + free);
    constexpr float none = -20.f;
    float best = none, there[3] = {}, along_yaw = 0;   // the best place yet, and the way it looks at them
    constexpr float kTurns[] = {0, 0.45f, -0.45f, 0.9f, -0.9f, 1.4f, -1.4f, 2.1f, -2.1f, 3.14f};
    constexpr float kTries[][2] = {{1, 0}, {0.75f, 0.1f}, {0.95f, 0.35f}, {0.65f, 0.6f}, {0.45f, 0.75f}, {1, -0.2f}};   // shares of the distance: away, higher
    const int tries = s.strict ? 5 : 4;   // the last looks right down on them, below what one sees looking ahead: only when they were covered elsewhere
    const float legs[3] = {s.at[0], s.at[1] - 80, s.at[2]};
    for (float turn : kTurns) {
        if (best >= 4 - kKeep * std::fabs(turn)) break;   // nothing further round can be better
        if (turn * static_cast<float>(s.turn) > 0 || (s.turn && turn > 3)) continue;   // a push of the stick: never back against it when the place it asks for is taken
        float tight = -1;   // not looked yet
        for (int k = 0; k < tries; ++k) {
            const auto& t = kTries[k];
            // the place goes ahead of the walk: a little when they walk away, more to a side, most when they come nearer
            const float a = yaw + turn, along = speed > 60.f ? (s.vel[0] * std::sin(a) + s.vel[2] * std::cos(a)) / speed : 0.f;
            const float ahead = speed > 60.f ? std::min(1.5f, (0.3f + 0.3f * (1 - std::fabs(along)) + 0.6f * std::max(-along, 0.f)) * d / speed) : 0.f;
            const float eye[3] = {s.at[0] + s.vel[0] * ahead - std::sin(a) * d * t[0], s.at[1] + w.height * s.units + d * t[1],
                                                  s.at[2] + s.vel[2] * ahead - std::cos(a) * d * t[0]};
            const bool bad = was_covered(a, std::atan2(eye[1] - s.at[1], d * t[0]));
            if (bad && (s.strict || s.turn)) {
                ++s.covered_ways;
                continue;
            }
            if (g.blocked && !clear(g, eye, s.at)) {
                ++s.solid_ways;
                continue;
            }
            if (s.open && filled_near(g, eye, kRoom * s.units)) continue;
            if (s.turn == 0 && on_roof(g, eye)) continue;
            // at full distance and as high as asked: nearer or over it they would be past the lower edge of the view, and the first lean back ends in the crown
            const float full[3] = {eye[0] - std::sin(a) * d * (1 - t[0]), s.at[1] + w.height * s.units, eye[2] - std::cos(a) * d * (1 - t[0])};
            const bool hides = std::any_of(wood.begin(), wood.end(), [&](const vr::Column& c) { return c.on(full, s.at); });
            if (tight < 0) tight = room > 0 && (filled_near(g, full, room) || std::any_of(wood.begin(), wood.end(), [&](const vr::Column& c) { return c.close(full, room); })) ? kTight : 0.f;
            float dim = 0;
            if (s.turn == 0) {
                const float look[3] = {eye[0] + std::sin(a - aside) * 0.3f * s.units, eye[1], eye[2] + std::cos(a - aside) * 0.3f * s.units};
                dim = (g.blocked && !clear(g, eye, legs) ? 3.f : 0.f) + (filled_near(g, look, 0.3f * s.units) ? 3.f : 0.f);
            }
            const float score = stays(g, eye, a - aside, w) - (hides ? behind : 0.f) - (bad ? 7.f : 0.f) - tight - kKeep * std::fabs(turn) - 0.2f * static_cast<float>(k) - (k > 3 ? 3.f : 0.f) - dim;
            if (score > best) best = score, along_yaw = a, std::copy(eye, eye + 3, there), out = seat(eye, a - aside, head);
        }
    }
    if (best > none) {
        const auto close = [&](const float e[3]) { return filled_near(g, e, free) || std::any_of(wood.begin(), wood.end(), [&](const vr::Column& c) { return c.close(e, free); }); };
        if (s.turn && close(there)) {
            constexpr float kWays[][2] = {{0, 1}, {1, 0}, {-1, 0}, {0.7f, 0.7f}, {-0.7f, 0.7f}};   // away, up
            const float far_off = std::hypot(s.at[0] - there[0], s.at[2] - there[2]) / s.units, up = (there[1] - s.at[1]) / s.units;
            for (int i = 0; i < 20; ++i) {   // 15 cm at a time, 60 at most; none helps: the place as asked
                const float by = 0.15f * static_cast<float>(i / 5 + 1), more = kWays[i % 5][0] * by, higher = kWays[i % 5][1] * by;
                const float eye[3] = {there[0] - std::sin(along_yaw) * more * s.units, there[1] + higher * s.units, there[2] - std::cos(along_yaw) * more * s.units};
                if (far_off + more < 0.6f * s.wish.dist || vr::lost(far_off + more, 0, up + higher, true, s.wish.dist) != vr::Lost::Seen) continue;
                if (close(eye) || (g.blocked && !clear(g, eye, s.at))) continue;
                if (std::any_of(wood.begin(), wood.end(), [&](const vr::Column& c) { return c.on(eye, s.at); })) continue;   // also one that was beside the line before: from further back it is across it
                s.moved[0] = more, s.moved[1] = higher, out = seat(eye, along_yaw - aside, head);
                NXLOG_I(kTag, "room for the head: %.2f m further away, %.2f m higher than asked", static_cast<double>(more), static_cast<double>(higher));
                break;
            }
        }
        return true;
    }
    out = seat(eye_look, std::atan2(eye_look[4] - eye_look[0], eye_look[6] - eye_look[2]), head);
    return false;
}

// The next place, not at a wall where another is free. None is: false with `stays` (the seat is best left where it is), else one at a wall.
// A push of the stick asks for one place and gets it.
bool pick(const Game& g, const float eye_look[8], float yaw, const vr::Wish& w, float aside, const vr::Pose& head, vr::Stage& out, bool stays) {
    s.asked = {yaw, aside, w, s.turn, s.afresh, s.asked.why};
    s.strict |= stays;
    s.open = s.turn == 0;
    const bool found = choose(g, eye_look, yaw, w, aside, head, out);
    const bool done = !std::exchange(s.open, false) || found || stays, second = done ? found : choose(g, eye_look, yaw, w, aside, head, out);
    s.strict = false;
    return second;
}

void own_near(uint64_t base, bool ours) {
    if (!kNearCfg || ours == (g_near_was != 0)) return;
    const uint64_t cfg = guest::deref(guest::deref(base + layout::kGotVisCfg)), table = cfg && guest::ok(cfg + kNearTable, 8) ? rd<uint64_t>(cfg + kNearTable) : 0;
    if (!table || !guest::ok(table + kNearCfg, 4)) return;
    const int32_t now = rd<int32_t>(table + kNearCfg);
    if (ours && (now <= 1 || now > 10000)) return;   // not what we think it is
    wr<int32_t>(table + kNearCfg, ours ? 1 : g_near_was);
    g_near_was = ours ? now : 0;
    NXLOG_I(kTag, "the distance that hides the character: %d", ours ? 1 : rd<int32_t>(table + kNearCfg));
}

void sit(const Game& g, const vr::Stage& f, const vr::Pose& head, vr::Stage& stage, double now, bool own, const char* why) {
    const uint32_t id = stage.id + 1;
    float h[3], eye[3];
    f.turn(head.pos, h);
    for (int i = 0; i < 3; ++i) eye[i] = f.at[i] + h[i] * f.units;
    stage = vr::under(f, vr::room());
    stage.id = id, stage.movable = true;
    // The picture's depth says whether something is before the character's head, what is no block too. It counts as hidden, and
    // a new place where it is so is left for the next one while it is still dark, twice at most
    s.trials = 4, stage.trial = true, s.covered = s.afresh = s.by_hand = false, s.points = -1, s.solid = 0, s.asked.why = why, s.trip = false, s.flown = 0;
    s.steep = std::atan2(eye[1] - s.at[1], std::hypot(s.at[0] - eye[0], s.at[2] - eye[2]));
    s.lost.moved(now, own);
    s.jumped = s.looked = now, s.turn = 0, s.ask = Ask::None, s.fell = 0, s.clear = true;
    std::copy(s.at, s.at + 3, s.fine), std::copy(s.at, s.at + 3, s.sat), std::copy(head.pos, head.pos + 3, s.rest);
    std::fill(s.glide, s.glide + 3, 0.f), s.air = false, s.lift = 0;
    s.stood = s.at[1], s.rise.sit((eye[1] - s.at[1]) / f.units);
    constexpr const char* kNearEye[] = {"", ", something near the left eye", ", something near the right eye", ", something near both eyes"};
    NXLOG_I(kTag, "place %u (%s): facing %.2f, %.0f units in a metre, wants %.2f m away, %.2f m up%s", id, why, static_cast<double>(std::atan2(f.fx, f.fz)),
            static_cast<double>(f.units), static_cast<double>(s.wish.dist), static_cast<double>(s.wish.height), kNearEye[near_eyes(g, eye, std::atan2(f.fx, f.fz), f.units)]);
}

// Up, until nothing stands between, and down again once a lower seat sees them too.
void lift(const Game& g, const float eye[3], float units, float dt) {
    if (!g.blocked) return;
    const float low[3] = {eye[0], eye[1] - 0.4f * units, eye[2]};
    if (!clear(g, eye, s.at)) s.lift = std::min(s.lift + 2.5f * dt, 0.9f * s.wish.dist);
    else if (s.lift > 0 && clear(g, low, s.at)) s.lift = std::max(s.lift - 0.7f * dt, 0.f);
}

// The seat goes along with a character who glides or flies, for as long as they do, never turning, with the view narrowed as much as it moves:
// they would be out of sight before the next jump is due.
void glide(const Game& g, const float eye[3], const vr::Stage& f, double now, float dt, vr::Stage& stage) {
    const bool flies = (s.off_ground > 0 && now - s.off_ground > kFlies) || (!s.grounded && std::fabs(s.vel[1]) > 0.35f * f.units), falls = s.fell > 0;
    const float a = std::atan2(f.fx, f.fz) - s.front;
    const auto off_place = [&](float d, float out[3]) {
        out[0] = s.at[0] - std::sin(a) * d - eye[0], out[1] = s.at[1] + (s.wish.height + s.lift) * f.units - eye[1], out[2] = s.at[2] - std::cos(a) * d - eye[2];
        return std::hypot(out[0], out[1], out[2]);
    };
    float off[3];
    if (s.abyss > 0) return s.air = false, std::fill(s.glide, s.glide + 3, 0.f), std::fill(stage.vel, stage.vel + 3, 0.f), stage.rush = 0, s.rise.stop();
    if (vr::grabbing()) s.air = false;
    else if (!s.air) s.air = (s.follows || !s.by_hand) && flies && !falls && off_place(s.wish.dist * f.units, off) > kGlideFrom * f.units;   // more than a hop or some stairs
    if (s.air) {
        lift(g, eye, f.units, dt);
        const float len = off_place(s.wish.dist * f.units, off), ease = std::min(1.f, dt / 0.1f);
        for (int i = 0; i < 3; ++i) s.glide[i] += (s.vel[i] + 2.f * off[i] - s.glide[i]) * ease, stage.at[i] += s.glide[i] * dt, stage.vel[i] = s.glide[i];
        s.air = !falls && (flies || len > 2 * kGlideTo * f.units);
        stage.rush = std::clamp(std::hypot(s.glide[0], s.glide[1], s.glide[2]) / (1.5f * f.units), 0.f, 1.f);
        s.rise.sit((eye[1] - s.at[1]) / f.units);   // where it is when they land
        return;
    }
    s.lift = 0, std::fill(s.glide, s.glide + 3, 0.f), stage.rush = 0, std::fill(stage.vel, stage.vel + 3, 0.f);
    if (vr::grabbing() || falls) return s.rise.stop();
    const float below = (eye[1] - s.stood) / f.units, dist = std::hypot(s.at[0] - eye[0], s.at[2] - eye[2]) / f.units;
    if (!s.follows && s.by_hand && s.lever == 0) s.rise.sit(below);   // a view the player placed stays
    float up = s.rise.step(below, dist, std::hypot(s.vel[0], s.vel[2]) > 60.f, s.lever, dt);
    const bool solid = up != 0 && g.blocked && g.blocked(g.c, eye[0], eye[1] + std::copysign(0.15f * f.units, up), eye[2], 1.f);   // a roof, the ground
    if (solid) s.rise.stop(), up = 0;
    if (s.lever != 0 && (solid || s.rise.ends) && !std::exchange(s.at_end, true)) ++vr::did.refused;
    if (s.lever == 0) s.at_end = false;
    else s.wish.height = s.rise.level, s.moved[1] = 0;   // for the next places too
    stage.at[1] += up * f.units, stage.vel[1] = s.rise.speed * f.units;
    stage.rush = std::clamp(0.7f * std::fabs(s.rise.speed), 0.f, 0.6f);
}

// The camera stick held to a side: after its one step the seat goes round the character for as long as it is held.
void go_round(const Game& g, const float eye[3], double now, float dt, vr::Stage& stage) {
    constexpr double kHeld = 0.5;
    constexpr float kMost = 1.05f, kEase = 0.2f;   // 60 degrees a second
    float want = !vr::holding() && !s.trials && now - s.around_since > kHeld ? -kMost * s.around : 0.f;
    s.round += (want - s.round) * std::min(1.f, dt / kEase);
    if (want == 0 && std::fabs(s.round) < 0.02f) { s.round = 0; return; }
    const float by = s.round * dt, c = std::cos(by), n = std::sin(by);
    const auto turned = [&](const float p[3], float out[3]) {
        const float x = p[0] - s.at[0], z = p[2] - s.at[2];
        out[0] = s.at[0] + x * c + z * n, out[1] = p[1], out[2] = s.at[2] + z * c - x * n;
    };
    float next[3];
    turned(eye, next);
    if (in_solid(g, next)) {
        if (std::exchange(s.round, 0.f) != 0) ++vr::did.refused;
        return;
    }
    vr::Stage f = vr::with(stage, vr::room());
    const float at[3] = {f.at[0], f.at[1], f.at[2]}, x = f.fx;
    turned(at, f.at);
    f.fx = x * c + f.fz * n, f.fz = f.fz * c - x * n;
    const vr::Stage b = vr::under(f, vr::room());
    std::copy(b.at, b.at + 3, stage.at), stage.fx = b.fx, stage.fz = b.fz;
    stage.rush = std::max(stage.rush, 0.6f * std::fabs(s.round) / kMost);
    s.lost.wait(now + 1);
}

// A push of the camera stick turns the view about the character, as far away and as high as it is. Where the head would be in
// something, or they would be covered, one step further. False: every place is taken.
bool pivot(const Game& g, const float eye[3], const vr::Stage& f, float down, vr::Stage& out) {
    bool found = false;
    for (int k = 1; k <= 4; ++k) {
        const float by = -static_cast<float>(s.turn * k) * kTurnStep, c = std::cos(by), n = std::sin(by);
        const auto turned = [&](const float p[3], float to[3]) {
            const float x = p[0] - s.at[0], z = p[2] - s.at[2];
            to[0] = s.at[0] + x * c + z * n, to[1] = p[1], to[2] = s.at[2] + z * c - x * n;
        };
        float next[3];
        turned(eye, next);
        if (in_solid(g, next)) continue;
        const bool sees = (!g.blocked || clear(g, next, s.at)) && !was_covered(std::atan2(s.at[0] - next[0], s.at[2] - next[2]), down);
        if (found && !sees) continue;
        found = true, out = f;
        turned(f.at, out.at), out.fx = f.fx * c + f.fz * n, out.fz = f.fz * c - f.fx * n;
        if (sees) break;
    }
    return found;
}

// A step of the camera stick turns the player where they are.
void turn_here(const vr::Pose& head, int steps, vr::Stage& stage) {
    const float by = static_cast<float>(std::clamp<int64_t>(config_get_int("vr", "snap_turn", 30), 0, 90)) * kTau / 360.f * static_cast<float>(steps);
    const vr::Room room = vr::room();   // read once: the display's thread moves it meanwhile
    vr::Stage f = vr::with(stage, room);
    float a[3], b[3];
    f.turn(head.pos, a);
    const float yaw = std::atan2(f.fx, f.fz) - by;
    f.fx = std::sin(yaw), f.fz = std::cos(yaw);
    f.turn(head.pos, b);
    for (int i = 0; i < 3; ++i) f.at[i] += (a[i] - b[i]) * f.units;
    const vr::Stage to = vr::under(f, room);
    std::copy(to.at, to.at + 3, stage.at), stage.fx = to.fx, stage.fz = to.fz, ++stage.cut;
}

// Where a flight may not go on: something solid, or too far from the character. Beyond about 60 blocks things are no longer drawn and nobody is out there; a world's floor of clouds is not far below.
// ponytail: one line from the head each way, so a thin post beside it is not felt; more lines if somebody flies into those
void fences(const Game& g, const float own[3], const vr::Stage& f) {
    constexpr float kFar = 6000, kHigh = 4000, kDeep = 1000, kLow = 200;   // world units, 100 to a block; kLow: over the character, from there down only where there is ground below: the sea is none
    float ask[3], w[3];
    for (int i = 0; i < 3; ++i) ask[i] = vr::fly_way[i].load(std::memory_order_relaxed);
    f.turn(ask, w);
    const bool in = (ask[0] == 0 && ask[1] == 0 && ask[2] == 0) || !g.blocked || g.blocked(g.c, own[0], own[1], own[2], 1.f) || in_solid(g, own);   // nobody flies: nothing is asked; out of something every way is free
    const auto meets = [&](float x, float y, float z) {
        const float v = std::hypot(x, y, z), k = v > 0 ? (0.35f + 0.1f * v) / v * f.units : 0.f, to[3] = {own[0] + x * k, own[1] + y * k, own[2] + z * k};   // metres kept free, and what a game frame flies
        return v > 0 && !in && !clear(g, own, to);
    };
    const float dx = own[0] - s.at[0], up = own[1] - s.at[1], dz = own[2] - s.at[2], under[3] = {own[0], own[1] - kDeep, own[2]};
    const int shut = (meets(w[0], 0, w[2]) || (std::hypot(dx, dz) > kFar && dx * w[0] + dz * w[2] > 0) ? 1 : 0) | (meets(0, w[1], 0) || (up > kHigh && w[1] > 0) || (up + 0.1f * w[1] * f.units < kLow && w[1] < 0 && (up < -kDeep || !g.blocked || clear(g, own, under))) ? 2 : 0);
    if (shut & ~std::exchange(s.shut, shut)) ++vr::did.refused;
    vr::fly_shut.store(shut, std::memory_order_relaxed);
}

const char* name(Ask a) {
    constexpr const char* kNames[] = {"", "to the side", "behind them", "as at the start"};
    return kNames[static_cast<int>(a)];
}
}  // namespace

void walk_way(uint64_t camera, float yaw) {
    if (yaw = wrap(yaw); yaw < 0) yaw += kTau;
    wr<float>(camera + kYaw, yaw);
}

void update(const Game& g, uint64_t camera, const float eye_look[8], const vr::Pose& head, bool entered, vr::Stage& stage) {
    constexpr float own_units = 10000.f / 12;   // a block is 12 cm large at the start
    constexpr vr::Wish own_wish = {1.5f, 0.6f};
    if (s.units == 0) {
        s.units = own_units, s.wish = own_wish;
        if (const auto kept = static_cast<float>(config_get_int("vr", "stage_units", 0)); kept >= vr::Grab::kLeastUnits && kept <= vr::Grab::kMostUnits) {   // vr::keep_size
            const float dist = std::clamp(static_cast<float>(config_get_int("vr", "stage_dist_cm", 150)) / 100, 0.8f, 4.5f);
            s.units = kept, s.wish = {dist, std::clamp(static_cast<float>(config_get_int("vr", "stage_height_cm", 60)) / 100, -0.3f, 0.6f * dist)};
        }
    }
    g_since = 0;
    own_near(g.base, true);
    const double now = static_cast<double>(qpc::now_ns()) * 1e-9, dt = std::clamp(now - s.last, 1e-3, 0.1);
    if (now - s.last > 0.3) s.lost.wait(now + 1);   // a scene of the game's own, a load: nobody looked
    s.last = now;
    bool far_jump = entered;
    for (int i = 0; i < 3; ++i) {
        const float step = eye_look[4 + i] - s.at[i];
        far_jump |= std::fabs(step) > 600.f;   // a teleport, another area
        s.vel[i] = far_jump ? 0.f : s.vel[i] + (step / static_cast<float>(dt) - s.vel[i]) * static_cast<float>(std::min(1.0, dt / 0.3));
        s.at[i] = eye_look[4 + i];
    }
    const float look = std::atan2(head.right[2], head.right[0]);   // look: the head's yaw, right is positive
    const uint64_t body = aim::player();
    const float heading = body && guest::ok(body + layout::kHeading, 4) ? rd<float>(body + layout::kHeading) : s.walk.yaw;
    const auto face_front = [&] { s.front = std::fabs(look) > kAside ? look : 0.f; };
    // [vr] camera_follows: 1 the seat goes after a character who is lost to sight, every time; 0 (as set) once in a visit, then only when asked
    s.follows = config_get_int("vr", "camera_follows", 0) == 1;
    if (entered) s.request = {};
    bool away = false;
    if (entered) s.push = {}, s.ask = Ask::None, s.fell = 0, face_front(), vr::behind_asked = false, vr::take_home();
    if (float x, y; vr_follow::stick(x, y)) {
        using os::xr::Push;
        const int push = s.push.step(x, y);
        s.lever = std::fabs(y) > 0.35f && std::fabs(y) > 1.3f * std::fabs(x) ? std::copysign((std::fabs(y) - 0.35f) / 0.65f, y) : 0.f;
        s.around = std::fabs(x) > 0.35f && std::fabs(x) > 1.3f * std::fabs(y) ? std::copysign((std::fabs(x) - 0.35f) / 0.65f, x) : 0.f;
        if (push == Push::Left || push == Push::Right) s.ask = Ask::Turn, s.turn = push;
    }
    else s.lever = s.around = 0;
    if (s.around == 0) s.around_since = now;
    if (vr::behind_asked.exchange(false)) s.ask = Ask::Behind;
    if (vr::take_home()) s.ask = Ask::Home;
    const bool fast = s.vel[1] < -1.2f * s.units;
    if (!fast) s.fell = 0;
    else if (s.fell == 0) s.fell = now;
    const uint64_t frame = body && guest::ok(body + layout::kPlayerBody, 8) ? rd<uint64_t>(body + layout::kPlayerBody) : 0;
    const uint16_t flags = guest::ok(frame, layout::kBodyFlags + 2) ? rd<uint16_t>(frame + layout::kBodyFlags) : 0;
    const bool air = flags & layout::kBodyAirborne;
    s.grounded = flags & 0x2;
    if (!air || far_jump) s.stood = s.at[1];
    if (!air) s.off_ground = 0;
    else if (s.off_ground == 0) s.off_ground = now;

    // Who falls off the world is put back by the game. The seat stays where it is until then
    if (s.abyss == 0 && s.off_ground > 0 && now - s.off_ground > 0.2 && s.vel[1] < -0.5f * s.units && over_nothing(g, s.at)) {
        s.abyss = now;
        NXLOG_I(kTag, "they fall with nothing below: place %u waits for them", stage.id);
    } else if (s.abyss > 0 && !far_jump && (!air || now - s.abyss > 8)) s.abyss = 0;

    bool asked = far_jump;   // the player, or the game, moved the view: the walk goes by the new one at once
    const bool fell = s.abyss > 0;
    const auto as_before = [&] {   // back from a fall, and in view from the seat that waited
        if (std::exchange(s.abyss, 0.) == 0 || entered) return false;
        const vr::Stage old = vr::with(stage, vr::room());
        float r[3], e[3];
        old.turn(s.rest, r);
        for (int i = 0; i < 3; ++i) e[i] = old.at[i] + r[i] * old.units;
        const float x = s.at[0] - e[0], z = s.at[2] - e[2];
        if (vr::lost(std::hypot(x, z) / old.units, wrap(std::atan2(x, z) - std::atan2(old.fx, old.fz) + s.front), (e[1] - s.at[1]) / old.units, !g.blocked || clear(g, e, s.at), s.wish.dist, s.steep, kLostAside) != vr::Lost::Seen) return false;
        const vr::Wish w = s.wish;
        s.asked = {std::atan2(old.fx, old.fz) - s.front, 0, w};
        sit(g, old, head, stage, now, false, "back from a fall");
        return true;
    };
    if (far_jump && as_before()) {
    } else if (far_jump) {
        vr::Stage f;
        // After a door or a teleport every side counts alike, first the one they look to: it is open more often than their back
        s.afresh = !entered && !fell, s.turn = 0;
        pick(g, eye_look, entered ? std::atan2(eye_look[4] - eye_look[0], eye_look[6] - eye_look[2]) : s.afresh ? wrap(heading + kTau / 2) : std::atan2(stage.fx, stage.fz) + vr::room().yaw - s.front, s.wish, 0, head, f, false);
        sit(g, f, head, stage, now, false, entered ? "view on" : "far away"), s.arrives = 4, s.tried = now;
    } else if (head.room != s.in_room) {   // the headset's own recentre: the same view, straight ahead in the new room
        s.front = 0;
        const bool home = s.ask == Ask::Home;   // the player held the button for it
        if (home) s.wish = own_wish, s.units = own_units, vr::keep_size(0, 0, 0);
        vr::Stage f;
        pick(g, eye_look, home ? heading : s.walk.yaw, s.wish, 0, head, f, false);
        sit(g, f, head, stage, now, false, "recentred"), s.arrives = 4, s.tried = now, asked = true;
    }
    s.in_room = head.room;
    // the character from the seat, that is from the head at rest there: metres away and below, radians to a side. line: from the head as it is
    vr::Stage f;
    float eye[3], own[3], dx, dz, dist, below, ahead, side, line;
    const auto measure = [&] {
        f = vr::with(stage, vr::room());
        float h[3], r[3];
        f.turn(head.pos, h), f.turn(s.rest, r);
        for (int i = 0; i < 3; ++i) own[i] = f.at[i] + h[i] * f.units, eye[i] = f.at[i] + r[i] * f.units;
        dx = s.at[0] - eye[0], dz = s.at[2] - eye[2], dist = std::hypot(dx, dz) / f.units, below = (eye[1] - s.at[1]) / f.units;
        ahead = std::atan2(f.fx, f.fz) - s.front, side = wrap(std::atan2(dx, dz) - ahead);
        const float ox = s.at[0] - own[0], oz = s.at[2] - own[2];
        line = std::hypot(ox, oz) > 0.3f * f.units ? std::atan2(ox, oz) : s.walk.yaw;
    };
    measure();
    if (const int steps = vr::fly_turns.exchange(0); steps && !far_jump) turn_here(head, steps, stage), measure();
    fences(g, own, f);
    float stick[2];
    const bool walks = vr_follow::walk_stick(stick);

    using Lost = vr::Lost;
    Lost::How how = Lost::Seen;
    if (vr::grabbing()) {
        if (!s.grabbed) {
            const vr::Stage old = vr::with(stage, s.before);
            float r[3];
            old.turn(head.pos, r), s.flew = false;
            for (int i = 0; i < 3; ++i) s.start[i] = old.at[i] + r[i] * old.units;
        }
        s.flew |= vr::flying.load(std::memory_order_relaxed);
        s.grabbed = asked = true, s.ask = Ask::None;
        std::copy(head.pos, head.pos + 3, s.rest);
    } else {
        if (s.grabbed) {
            s.grabbed = false;
            const vr::Stage old = vr::with(stage, s.before);   // the same head and character, had the hands not moved anything
            float r[3];
            old.turn(s.rest, r);
            for (int i = 0; i < 3; ++i) r[i] = ((s.flew ? s.start[i] : old.at[i] + r[i] * old.units) - s.at[i]) / old.units;
            // A flight says what the player likes only where a seat could be; a look at the world from high up is not the next house's seat
            const auto ends = [&](float wish) { return vr::lost(dist, side, below, !g.blocked || clear(g, eye, s.at), wish, std::atan2(below, dist), kLostAside); };
            s.trip = s.flew && ends(1e3f) != Lost::Seen, s.flown = s.flew && !s.trip ? 0.6f * dist : 0.f;
            if (!s.flew || ends(s.wish.dist) == Lost::Seen) s.wish = vr::kept(s.wish, {std::hypot(r[0], r[2]), r[1]}, {dist, below}, old.units / f.units);
            s.units = f.units;
            std::fill(s.moved, s.moved + 2, 0.f);
            s.steep = std::atan2(below, dist), std::copy(s.at, s.at + 3, s.fine), std::copy(s.at, s.at + 3, s.sat), s.lost.moved(now, false), s.rise.sit((eye[1] - s.stood) / f.units);   // it stays as they left it
            vr::keep_size(s.units, s.wish.dist, s.wish.height), s.by_hand = s.request.spent = true, s.arrives = 0;
            NXLOG_I(kTag, "the grips: the character from %.2f m away, %.2f m below to %.2f, %.2f; kept for the next places %.2f m away, %.2f m up, %.0f units in a metre", static_cast<double>(std::hypot(r[0], r[2])),
                    static_cast<double>(r[1]), static_cast<double>(dist), static_cast<double>(below), static_cast<double>(s.wish.dist), static_cast<double>(s.wish.height), static_cast<double>(s.units));
        }
        s.before = vr::room();
        // how it is now
        if (now - s.looked > (s.air ? 0.05 : 0.1)) s.looked = now, s.clear = !g.blocked || clear(g, eye, s.at);
        how = vr::lost(dist, side, below, s.clear && !s.covered, std::max(s.wish.dist, s.flown), s.steep, kLostAside);
        if (how == Lost::Seen) s.trip = false;
        if (s.abyss > 0) how = Lost::Seen;
        if (how == Lost::Seen) std::copy(s.at, s.at + 3, s.fine);
        const auto looked_at = [&] {   // the head turned to them: near the middle of the view after all
            float to[3], fwd[3];
            for (int i = 0; i < 3; ++i) to[i] = s.at[i] - own[i];
            f.turn(head.fwd, fwd);
            return to[0] * fwd[0] + to[1] * fwd[1] + to[2] * fwd[2] > 0.94f * std::hypot(to[0], to[1], to[2]);   // 20 degrees
        };
        if (const uint64_t said = vr::who_covered.load(std::memory_order_relaxed); said >> 8 == stage.id && (said & 0xff) && stage.who_known && s.abyss == 0) {
            s.points = static_cast<int>(said & 0xff) - 1;
            s.covered = (said & 0xff) >= (s.trials ? vr::kCoveredNew : vr::kCovered);
            if (s.covered && (s.trials || how == Lost::Seen)) s.bad[s.bads++ % std::size(s.bad)] = {{s.at[0], s.at[1], s.at[2]}, ahead + side, std::atan2(below, dist), now + 60};
            if (!s.covered) s.trials = 0, stage.trial = false;
            else if (s.trials) {   // still dark: the next one, as it was asked for
                const int left = s.trials - 1;
                const auto again = s.asked;
                vr::Stage next;
                s.turn = again.turn, s.afresh = again.afresh, s.strict = true;
                if (left && pick(g, eye_look, again.yaw, again.wish, again.aside, head, next, false)) {
                    vr::stage_leave(stage.id);
                    NXLOG_I(kTag, "leaves place %u at once: the picture has something before them", stage.id);
                    sit(g, next, head, stage, now, false, again.why), measure();
                    s.trials = left, stage.trial = left > 0;
                } else s.trials = 0, stage.trial = s.afresh = s.strict = false, s.turn = 0;
            }
        } else {
            if (said >> 8 == stage.id) s.points = -1;
            if (s.trials && now - s.jumped > 0.6) s.trials = 0, stage.trial = false;
        }
        // A head inside something solid is moved out of it, to the nearest free place, whether the character walks or not
        if (s.looked == now) s.solid = s.abyss > 0 || !in_solid(g, eye) ? 0 : s.solid > 0 ? s.solid : now;
        if (s.solid > 0 && now - s.solid > 0.15 && now - s.jumped > 0.5) {
            float out[3], by[3];
            way_out(g, eye, ahead + side, out);
            for (int i = 0; i < 3; ++i) by[i] = out[i] - eye[i];
            vr::Stage next, free = seat(out, ahead, head);
            const float ox = s.at[0] - out[0], oz = s.at[2] - out[2];   // what they had set is gone when it was a long way, or they are not in view from there: then a place as any other
            const bool far_off = std::hypot(by[0], by[1], by[2]) > 0.8f * s.units || (g.blocked && !clear(g, out, s.at)) ||
                             vr::lost(std::hypot(ox, oz) / s.units, wrap(std::atan2(ox, oz) - ahead), (out[1] - s.at[1]) / s.units, true, s.wish.dist, s.steep, kLostAside) != Lost::Seen;
            s.turn = 0, s.asked = {ahead + side, 0, s.wish};
            if (far_off && pick(g, eye_look, ahead + side, s.wish, 0, head, next, true)) free = next;
            vr::stage_leave(stage.id);
            sit(g, free, head, stage, now, true, "out of something solid"), measure();
            NXLOG_I(kTag, "the head was in something: %.2f m away it is free", static_cast<double>(std::hypot(by[0], by[1], by[2]) / s.units));
            how = Lost::Seen;
        }
        // the picture's word comes some frames late, when they may stand already: then it counts from where they were as the seat was set
        const float* const from = s.covered ? s.sat : s.fine;
        const bool walked = std::hypot(s.at[0] - from[0], s.at[1] - from[1], s.at[2] - from[2]) > kWalked || (s.covered && !s.by_hand);
        const bool still = !walked || s.abyss > 0 || (s.fell > 0 && now - s.fell < kFall) || ((how == Lost::Low || how == Lost::Aside) && looked_at());

        const Ask ask = s.ask;
        // after a flight to where the character is not to be seen, the first steps of the walk or a talk bring the seat back to them at once
        const bool back_to = s.trip && s.abyss == 0 && (std::hypot(s.at[0] - s.sat[0], s.at[1] - s.sat[1], s.at[2] - s.sat[2]) > kWalked || vr::over.load(std::memory_order_relaxed) == vr::Over::Talk);
        if (back_to) s.trip = false;   // once: from then on as ever
        const bool may = s.follows || !s.request.spent;
        away = how != Lost::Seen && !((how == Lost::Low || how == Lost::Aside) && looked_at());
        const bool due = s.lost.step(still || !may ? Lost::Seen : how, now, s.follows ? 9 : vr::OnRequest::kWait) || (back_to && s.follows);
        if ((how == Lost::Seen && now - s.tried > 1) || ask != Ask::None) s.arrives = 0;
        const bool again = !s.follows && s.arrives > 0 && away && now - s.tried > 1 && s.fell == 0, own = ask == Ask::None && (due || again);
        if (again) --s.arrives, s.tried = now;
        if (own || (ask != Ask::None && now - s.jumped > kPush)) {
            constexpr const char* kLost[] = {"", "hidden", "far off", "past the side", "past the bottom"};
            const char* why = own ? kLost[how] : name(ask);
            const auto was = std::pair(s.units, s.front);
            const bool back = ask == Ask::Behind || ask == Ask::Home;
            vr::Wish w = s.wish, seen = w;   // seen: for this change
            float face = ahead + side, rim = kAsideMost, aside = std::clamp(side, -rim, rim);
            if (own) {
                if (how != Lost::Hidden) face = walks ? s.walk.yaw : line, aside = 0;   // up on the stick stays up, and the line of sight the same
                face = ahead + std::clamp(wrap(face - ahead), -kTurnStep, kTurnStep);
            } else if (ask == Ask::Turn) {
                face -= static_cast<float>(s.turn) * kTurnStep;
                seen.dist = std::clamp(dist - s.moved[0], 0.7f * w.dist, 1.3f * w.dist), seen.height = std::clamp(below - s.moved[1], 0.f, 0.6f * seen.dist);   // as it was asked for, or each turn would add its own
            } else {
                face = heading, aside = 0, face_front();
                if (ask == Ask::Home) seen = w = own_wish, s.units = own_units, vr::keep_size(0, 0, 0);
            }
            vr::Stage next;
            const auto moved = std::pair(s.moved[0], s.moved[1]);   // the present seat's
            const bool turns = ask == Ask::Turn;
            const bool found = turns ? pivot(g, eye, f, std::atan2(below, dist), next) : pick(g, eye_look, face, seen, aside, head, next, again || (own && how == Lost::Hidden));
            if (found || back || (own && !again && how != Lost::Hidden)) {
                vr::stage_leave(stage.id);   // goes dark while the pictures from the new place are on their way
                NXLOG_I(kTag, "leaves place %u, %s: %.2f m away, %.2f to the side, %.2f m below; %.1f ms to find the next", stage.id, why, static_cast<double>(dist), static_cast<double>(side), static_cast<double>(below),
                        static_cast<double>(qpc::now_ns()) * 1e-6 - now * 1e3);
                s.wish = w;
                const auto placed = std::tuple(s.by_hand, s.flown);
                sit(g, next, head, stage, now, own, why);
                if (turns) std::tie(s.by_hand, s.flown) = placed, s.trials = 0, stage.trial = false;   // the same view from another side, and no other place instead
                measure();
                how = Lost::Seen, away = false;
                if (own && !again && !s.follows) s.request = {}, s.request.spent = true, ++vr::did.returned;
                asked |= !own;
                if (!own && ask == Ask::Turn) ++vr::did.turned;
                else if (!own && ask == Ask::Behind) ++vr::did.behind;
            } else if (!own) {   // the seat stays, nothing goes dark
                std::tie(s.moved[0], s.moved[1]) = moved, std::tie(s.units, s.front) = was, s.ask = Ask::None, s.turn = 0;
                ++vr::did.refused;
                NXLOG_I(kTag, "%s: no free place", why);
            } else {
                std::tie(s.moved[0], s.moved[1]) = moved;
                s.lost.wait(now + 4);   // hidden from everywhere: a roof, a narrow way
                NXLOG_I(kTag, "%s: the seat stays, no better place: %d behind something solid, %d covered a moment ago", why, s.solid_ways, s.covered_ways);
            }
        }
    }
    if (vr::holding()) vr::held_away = dist, vr::held_size = own_units / f.units;

    vr::who_away.store(s.request.points(away, now) && !s.follows, std::memory_order_relaxed);
    if (how == Lost::Seen) s.seen = now;
    glide(g, eye, f, now, static_cast<float>(dt), stage);
    std::copy(s.at, s.at + 3, stage.who), stage.who_known = true;
    go_round(g, eye, now, static_cast<float>(dt), stage), asked |= s.round != 0;
    stage.rush = std::max(stage.rush, std::min(vr::fly_speed.load(std::memory_order_relaxed) / 1.5f, 1.f));
    stage.rush = std::max(stage.rush, 0.8f * s.lost.warn);
    vr_follow::veil(g.c, own);
    const float yaw = s.walk.step(walks, ahead, line, static_cast<float>(dt), asked);
    walk_way(camera, yaw);
}

void leave(uint64_t base) { vr::who_away = false, own_near(base, false); }

void game_frame(uint64_t base) {
    if (++g_since > 5) leave(base);
    if (vr::view() != vr::View::Stage) s.request = {}, s.arrives = 4, s.tried = static_cast<double>(qpc::now_ns()) * 1e-9;   // the next visit: its old seat, if they are seen from there within a second (a house has to open first)
}
}  // namespace nxrt::games::pkp::vr_stage
