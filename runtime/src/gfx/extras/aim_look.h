// SPDX-License-Identifier: GPL-3.0-or-later
// How building with the controllers looks (nxrt/vr.h Aim), as plain arithmetic: which boxes are drawn and how they move between two answers of
// the game (Marks), and where the dot on the target is for a hand as it is now (spot). No Vulkan, no OpenXR.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

#include "nxrt/vr.h"

namespace nxrt::extras::aim {

// How large all of it is, in one place. These are the player's room and eyes, not the world: they stay the same when a block is a centimetre there.
namespace size {
constexpr float kLine = .002f;       // half a line's width, a tangent
constexpr float kDot = .017f, kMenuDot = .026f, kMenuDotDown = .018f;   // a share of how far away it is
constexpr float kBeam = .012f;       // metres, like all below
constexpr float kCube = .045f, kCubeAhead = .07f, kCubeUp = .055f, kFlyMost = .25f, kCubeQuiet = .6f;   // the thing in the hand: its side, its place before and above the controller, its largest while it comes, its share while the hand does not point
constexpr float kCubeLag = .05f;     // the thing in the hand comes after it by this much at most
constexpr float kLabel = .035f, kWordFor = 1.5f;   // a word above the dot: its height for each metre it is away; seconds
}  // namespace size

struct Box { float lo[3] = {}, hi[3] = {}; };
inline bool filled(const float lo[3], const float hi[3]) { return hi[0] > lo[0] && hi[1] > lo[1] && hi[2] > lo[2]; }
inline bool same(const Box& a, const Box& b) { return !std::memcmp(&a, &b, sizeof a); }
inline Box grown(const Box& b, float by) {   // by: a share of its size on every side
    Box o;
    for (int i = 0; i < 3; ++i) { const float d = (b.hi[i] - b.lo[i]) * by; o.lo[i] = b.lo[i] - d, o.hi[i] = b.hi[i] + d; }
    return o;
}

enum Kind : int { Line, Dashed, Fill, Hatched, Solid, Arrow };   // from Fill on: the faces towards the eye; Solid: through everything, the pin; Arrow: so too, on one face, along its first side
struct Mark { Box box; float ink[4]; int kind; };  // ink: colour and how much of it

// The pointer's white and blue (VrActivity.drawPointer), and red for what cannot be; that is also dashed and hatched, not the colour alone.
constexpr float kWhite[3] = {1, 1, 1}, kGrey[3] = {.78f, .8f, .84f}, kBlue[3] = {.18f, .61f, 1}, kSky[3] = {.62f, .84f, 1}, kNo[3] = {1, .27f, .2f};

class Marks {
public:
    static constexpr int kMost = 14;
    Mark list[kMost] = {};
    int count = 0;

    const float* own[2] = {};   // the colour of what each hand holds, nullptr: not known

    // What each hand meets now (nullptr: nothing). presses: vr::presses, Y and A. True: the boxes are not where they were at the last call.
    bool step(const vr::Aim* const (&aim)[2], float dt, uint32_t x = 0, uint32_t a = 0) {
        for (int b = 0; b < 2; ++b) {   // the button went down: the answer is seen now, the game's comes with one of its next pictures
            if (const uint32_t n = b ? a : x; n == std::exchange(press_[b], n)) continue;
            const auto can = [&](int h) { return aim[h] && aim[h]->in_reach && (b ? aim[h]->can_put : aim[h]->can_take); };
            const int h = can(1) ? 1 : 0;
            if (!can(h)) continue;
            const vr::Aim& t = *aim[h];
            hands_[h].pulse = {b ? Box{{t.put_lo[0], t.put_lo[1], t.put_lo[2]}, {t.put_hi[0], t.put_hi[1], t.put_hi[2]}} : Box{{t.lo[0], t.lo[1], t.lo[2]}, {t.hi[0], t.hi[1], t.hi[2]}}, 0, b == 1};
            hands_[h].early = .8f;
        }
        Mark was[kMost];
        const int n = count;
        std::copy(list, list + kMost, was);
        count = 0;
        for (int h = 0; h < 2; ++h) hand(hands_[h], aim[h], own[h], dt);
        if (count != n) return true;
        for (int i = 0; i < n; ++i)
            if (!same(list[i].box, was[i].box) || list[i].kind != was[i].kind || !std::equal(list[i].ink, list[i].ink + 4, was[i].ink)) return true;
        return false;
    }

private:
    // A box on its way from one cell to the next: there in about a tenth of a second, and fading in or out where it stands.
    struct Glide {
        Box now, to;
        float on = 0;
        void step(const float* lo, const float* hi, float dt) {   // nullptr: gone
            if (lo) {
                std::copy(lo, lo + 3, to.lo), std::copy(hi, hi + 3, to.hi);
                float far_off = 0;
                for (int i = 0; i < 3; ++i) far_off = std::max({far_off, std::fabs(to.lo[i] - now.lo[i]), std::fabs(to.hi[i] - now.hi[i])});
                if (far_off > 250.f) on = 0;   // world units: further than a glide looks right
                if (on > 0 && far_off > .3f) {
                    const float k = 1 - std::exp(-dt / .028f);
                    for (int i = 0; i < 3; ++i) now.lo[i] += (to.lo[i] - now.lo[i]) * k, now.hi[i] += (to.hi[i] - now.hi[i]) * k;
                } else now = to;
            }
            on = std::clamp(on + (lo ? dt / .09f : -dt / .12f), 0.f, 1.f);
        }
    };
    struct Pulse { Box box; float t = 1; bool put = false, no = false; };
    struct Hand {
        Glide target, place;
        vr::Aim last;      // its newest answer that was there: what fades out keeps its look
        Pulse pulse;
        bool known = false;
        float early = 0;   // the press was already answered: the game's word for it moves nothing again
    } hands_[2];
    uint32_t press_[2] = {};

    void add(const Box& b, const float* c, float a, Kind kind) {
        if (a <= .01f || count == kMost) return;
        for (int i = 0; i < count; ++i) if (list[i].kind == kind && same(list[i].box, b)) return;   // both hands at one block
        list[count++] = {b, {c[0], c[1], c[2], a}, kind};
    }

    void hand(Hand& h, const vr::Aim* a, const float* own, float dt) {
        h.early = std::max(h.early - dt, 0.f);
        if (a) {
            const bool told = h.early > 0;
            if (h.known && a->put != h.last.put) { if (!told) h.pulse = {h.place.to, 0, true}; h.place.on = 0, h.early = 0; }   // where it was going when it went: the block is there now
            else if (h.known && a->took != h.last.took) { if (!told) h.pulse = {h.target.to, 0, false}; h.early = 0; }
            else if (h.known && a->refused != h.last.refused) h.pulse = {filled(a->put_lo, a->put_hi) ? Box{{a->put_lo[0], a->put_lo[1], a->put_lo[2]}, {a->put_hi[0], a->put_hi[1], a->put_hi[2]}} : Box{{a->lo[0], a->lo[1], a->lo[2]}, {a->hi[0], a->hi[1], a->hi[2]}}, 0, false, true}, h.early = 0;
            h.last = *a, h.known = true;
        }
        const bool aimed = a && filled(a->lo, a->hi), held = a && filled(a->put_lo, a->put_hi);
        h.target.step(aimed ? a->lo : nullptr, aimed ? a->hi : nullptr, dt);
        h.place.step(held ? a->put_lo : nullptr, held ? a->put_hi : nullptr, dt);
        const vr::Aim& l = h.last;
        float body[3], edge[3];   // the preview: in the block's own colour, its lines a light one of it
        for (int i = 0; i < 3; ++i) body[i] = own ? own[i] : kBlue[i], edge[i] = own ? own[i] * .3f + .7f : kSky[i];
        const auto pop = [](const Glide& g) { return grown(g.now, .005f + (1 - g.on) * .07f); };   // in from a little outside, never on the block's own faces
        if (h.target.on > 0) {
            const bool take = l.can_take && l.in_reach;
            const float quiet = 1 - .6f * h.place.on;   // beside a held block the one it goes against stays in the background
            if (take) add(pop(h.target), kBlue, .16f * h.target.on * (1 - h.place.on), Fill);
            add(pop(h.target), take ? kWhite : kGrey, (take ? 1.f : l.in_reach ? .75f : .45f) * h.target.on * quiet, l.in_reach ? Line : Dashed);
        }
        if (h.place.on > 0) {
            const bool put = l.can_put && l.in_reach;
            add(pop(h.place), put ? body : kNo, (put ? own ? .68f : .5f : .45f) * h.place.on, put ? Fill : Hatched);
            add(pop(h.place), put ? edge : kNo, h.place.on, put ? Line : Dashed);
        }
        if (h.pulse.t < 1) {
            h.pulse.t = std::min(h.pulse.t + dt / (h.pulse.no ? .4f : .26f), 1.f);
            const float left = 1 - h.pulse.t;
            if (!filled(h.pulse.box.lo, h.pulse.box.hi)) return;
            if (h.pulse.no) {   // refused: it stays where it is and flashes red once, a little outside the box that is drawn there anyway
                add(grown(h.pulse.box, .02f), kNo, .7f * left, Fill);
                add(grown(h.pulse.box, .02f), kNo, std::min(2 * left, 1.f), Line);
            } else if (h.pulse.put) {   // the thing stands there at once, until the game's picture has it
                add(grown(h.pulse.box, .006f), body, .95f * std::min(3 * left, 1.f), Fill);
                add(grown(h.pulse.box, .006f + .1f * (1 - left * left)), edge, left, Line);
            } else {
                add(grown(h.pulse.box, .006f), kWhite, .4f * left * left, Fill);
                add(grown(h.pulse.box, .22f * (1 - left * left)), kWhite, left, Line);
            }
        }
    }
};

// What the eyes show now: the picture's camera (world units), and how it is brought in front of them.
struct Seen {
    bool there = false, inside = false;
    vr::Stage stage;                                   // inside
    double pos[3] = {}, right[3] = {}, up[3] = {}, fwd[3] = {}, tan[2] = {1, 1};
    vr::Screen screen = {3.2f, 1.8f, 2.2f};            // the big screen as it stands
    float focus = 0, depth = 1, shift[2] = {};         // on the screen: nearness of its plane, [vr] depth, what both eyes are moved by (sizes of the screen)
};

void seen(const Seen& s);   // the eyes' thread says so (aim_draw.cpp, with the next)
Seen seen();                // any thread

// The dot on the target for a hand's ray as it is now, not as it was when the game answered: on the same face of the same box, between that
// box's borders. In the room, metres; on the big screen where both eyes see the block, behind or before the screen. False: no such ray.
// uv, screen: where the ray meets the big screen (0..1, y down), and that place in the room.
inline bool spot(const Seen& s, const vr::Aim& a, const float from[3], const float dir[3], const float head[3], const float uv[2], const float screen[3], float out[3]) {
    if (!s.there || a.kind == vr::Aim::Kind::None) return false;
    double o[3], d[3];
    if (s.inside) {
        float f[3], t[3];
        s.stage.turn(from, f), s.stage.turn(dir, t);
        for (int i = 0; i < 3; ++i) o[i] = s.stage.at[i] + f[i] * s.stage.units, d[i] = t[i];
    } else {
        const double x = (2.0 * uv[0] - 1) * s.tan[0], y = (1 - 2.0 * uv[1]) * s.tan[1];
        for (int i = 0; i < 3; ++i) o[i] = s.pos[i], d[i] = s.fwd[i] + s.right[i] * x + s.up[i] * y;
    }
    const bool box = filled(a.lo, a.hi);
    int face = a.kind == vr::Aim::Kind::Ground ? 1 : -1;
    if (box) {
        float least = 1e9f;
        for (int i = 0; i < 3; ++i)
            if (const float by = std::min(std::fabs(a.at[i] - a.lo[i]), std::fabs(a.at[i] - a.hi[i])); by < least) least = by, face = i;
    }
    double p[3] = {a.at[0], a.at[1], a.at[2]};
    if (face >= 0 && std::fabs(d[face]) > 1e-4) {
        const double t = (a.at[face] - o[face]) / d[face];
        for (int i = 0; i < 3 && t > 0; ++i) {
            const double lo = box ? a.lo[i] : a.at[i] - 100.0, hi = box ? a.hi[i] : a.at[i] + 100.0;
            p[i] = i == face ? a.at[i] : std::clamp(o[i] + d[i] * t, lo, hi);
        }
    }
    if (s.inside) {
        double v[3];
        for (int i = 0; i < 3; ++i) v[i] = (p[i] - s.stage.at[i]) / s.stage.units;
        const vr::Stage& g = s.stage;
        out[0] = static_cast<float>(-g.fz * v[0] + g.fx * v[2]), out[1] = static_cast<float>(v[1]), out[2] = static_cast<float>(-g.fx * v[0] - g.fz * v[2]);
        return true;
    }
    double x = 0, y = 0, z = 0;
    for (int i = 0; i < 3; ++i) x += (p[i] - s.pos[i]) * s.right[i], y += (p[i] - s.pos[i]) * s.up[i], z += (p[i] - s.pos[i]) * s.fwd[i];
    if (z < 10) return false;
    // stereo_shaders: an eye e beside the middle sees it at its place in the picture + e * (1 - w), so both see one thing this far along the way
    const double w = s.focus > 0 ? 1000 / z / s.focus : 1, far_off = 1 / std::max(1 - s.depth * (1 - w), .1);
    const float at[3] = {static_cast<float>((x / z / s.tan[0] / 2 + .5 + s.shift[0] * (1 - w) - uv[0]) * s.screen.w),
                         static_cast<float>((uv[1] - .5 + y / z / s.tan[1] / 2 - s.shift[1] * (1 - w)) * s.screen.h), 0};
    for (int i = 0; i < 3; ++i) out[i] = head[i] + static_cast<float>(far_off) * (screen[i] + at[i] - head[i]);
    return true;
}

}  // namespace nxrt::extras::aim
