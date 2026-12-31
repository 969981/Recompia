// SPDX-License-Identifier: GPL-3.0-or-later
// The Stage and the Table view in the player's hands: what the controllers' grips did to the room (src/gfx/extras/vr_view.cpp keeps the one in force,
// games place the stage under it). Plain math, no state outside the objects.
#pragma once

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

#include "nxrt/vr.h"

namespace nxrt::vr {
// The player's room inside the stage's: turned about the vertical, scaled, moved. The horizon stays level whatever the hands do.
struct Room {
    float s = 1, yaw = 0, o[3] = {};
    void put(const float p[3], float out[3]) const {
        const float c = std::cos(yaw), n = std::sin(yaw), x = c * p[0] + n * p[2], z = c * p[2] - n * p[0];
        out[0] = s * x + o[0], out[1] = s * p[1] + o[1], out[2] = s * z + o[2];
    }
};

// A level pose: turned about the vertical, then moved.
struct Level {
    float yaw = 0, at[3] = {};
    Level operator*(const Level& b) const {
        const float c = std::cos(yaw), n = std::sin(yaw);
        return {yaw + b.yaw, {at[0] + c * b.at[0] + n * b.at[2], at[1] + b.at[1], at[2] + c * b.at[2] - n * b.at[0]}};
    }
    Level inverse() const {
        const float c = std::cos(yaw), n = std::sin(yaw);
        return {-yaw, {n * at[2] - c * at[0], -at[1], -n * at[0] - c * at[2]}};
    }
};

// Where the player's room is in the world: stage `b` with `r` on top.
inline Stage with(const Stage& b, const Room& r) {
    Stage f = b;
    const float c = std::cos(r.yaw), n = std::sin(r.yaw);
    float o[3];
    b.turn(r.o, o);
    for (int i = 0; i < 3; ++i) f.at[i] = b.at[i] + b.units * o[i];
    f.fx = b.fx * c + b.fz * n, f.fz = b.fz * c - b.fx * n;
    f.units = b.units * r.s;
    return f;
}

// The other way: the stage that with(.., r) makes `f` of.
inline Stage under(const Stage& f, const Room& r) {
    Stage b = f;
    const float c = std::cos(r.yaw), n = std::sin(r.yaw);
    b.fx = f.fx * c - f.fz * n, b.fz = f.fz * c + f.fx * n;
    b.units = f.units / r.s;
    float o[3];
    b.turn(r.o, o);
    for (int i = 0; i < 3; ++i) b.at[i] = f.at[i] - b.units * o[i];
    return b;
}

// Both grips together hold the room: it moves with the hands, turns with them and is scaled by them, and stays as it is let go. Both squeezed
// and nothing moved changes nothing. One grip alone is the controller's own button; so is a second one that closes late, and so are both while
// the player walks. Two hands never close at once: a press waits only while the other grip is on its way too, seen from how far that one is
// squeezed; the `slow` hand's button (a menu that would flash) always waits a moment.
// ponytail: a second hand that starts later than that has let the first one's button through; its press then ends at once.
struct Grab {
    static constexpr float kLeastUnits = 100, kMostUnits = 1500;   // world units in a metre: a block of 1 m to 6.7 cm
    // two sizes to click into, as large as life and the start's small world (blocks of 12 cm): the hands pass kIn (a natural logarithm) to either side without
    // moving it and have caught up again at kOut, so nothing ever jumps
    static constexpr float kMarks[] = {100, 10000.f / 12}, kIn = 0.07f, kOut = 0.2f;
    static float clicked(float units, bool back = false) {   // back: what the hands would have asked for to get this size
        for (const float mark : kMarks)
            if (const float x = std::log(units / mark), a = std::fabs(x); a < kOut)
                return mark * std::exp(std::copysign(back ? (a > 1e-3f ? kIn + a * (kOut - kIn) / kOut : 0.f) : std::max(a - kIn, 0.f) * kOut / (kOut - kIn), x));
        return units;
    }
    static constexpr double kTogether = 0.3, kWait = 0.15;
    static constexpr float kPress = 0.5f, kRelease = 0.35f, kRising = 0.08f, kStillMetres = 0.03f;
    static constexpr float kNotch = 0.05f, kNotchTurn = 0.1745f, kNotchScale = 0.0953f;   // 5 cm, 10 degrees, 10 percent
    enum class Done { None, Moved, Sized };
    float least = kLeastUnits, most = kMostUnits;   // the Table's are others
    Room room;
    bool tap[2] = {};                     // the controller's button now
    bool holds = false, still = true;     // both have the room; it has not moved yet
    bool patient = false;                 // every press waits kWait for the other grip
    double both_up = kWait;               // and so long while the other hand is up as high as this one, as it is before both close
    // for one step: both hands have closed on it; after a button had gone through, which is not meant; it went a notch further; what the hands had done as they let go
    bool grips = false, undo = false, notch = false;
    Done done = Done::None;

    void step(const Hands& h, bool on, float units, double now) {
        grips = undo = notch = false, done = Done::None;
        for (int i = 0; i < 2; ++i) {
            const bool was = closed_[i];
            owed_[i] = false;
            closed_[i] = on && h.squeeze[i] >= (was ? kRelease : kPress);
            if (closed_[i] && !was) since_[i] = now, button_[i] = false;
            if (!closed_[i]) owed_[i] = was && on && !button_[i] && !spent_[i], button_[i] = false;   // over before its wait was: a press all the same
            if (h.squeeze[i] < kRelease) spent_[i] = false;   // by the finger, not by `on`: a menu that flashes up in the middle of a pull makes no button of the hands that hold on
            slow_[i] += (h.squeeze[i] - slow_[i]) * static_cast<float>(std::clamp((now - last_) / 0.05, 0., 1.));   // where it was a moment ago
        }
        last_ = now;
        const bool both = closed_[0] && closed_[1] && h.tracked[0] && h.tracked[1];
        if (!holds && both && !h.walks && spent_[0] == spent_[1] && std::fabs(since_[0] - since_[1]) <= kTogether && now - std::max(since_[0], since_[1]) < kTogether) {
            holds = still = grips = true, sized_ = false, before_ = mark_ = room, undo = button_[0] || button_[1], asked_ = clicked(room.s * units, true) / (room.s * units), at_mark_ = true;
            for (int i = 0; i < 2; ++i) room.put(h.pos[i], anchor_[i]), std::copy(h.pos[i], h.pos[i] + 3, from_[i]), button_[i] = false, spent_[i] = true;
        } else if (holds && !both) {   // one is enough to let go; the other is no button until it opened too
            holds = false;
            if (!still) done = sized_ ? Done::Sized : Done::Moved;
            else room = before_;
        }
        for (int i = 0; i < 2; ++i) {
            const int o = 1 - i;
            const bool coming = !closed_[o] && h.tracked[0] && h.tracked[1] && h.squeeze[o] - slow_[o] > kRising;
            const bool up = h.tracked[0] && h.tracked[1] && std::fabs(h.pos[0][1] - h.pos[1][1]) < 0.25f;
            if (closed_[i] && !spent_[i] && !((coming || patient) && now - since_[i] < (coming && patient ? kTogether : patient && up ? both_up : kWait))) button_[i] = true;
            tap[i] = button_[i] || owed_[i];
        }
        if (holds) pull(h, units);
    }
    bool spent(int i) const { return spent_[i]; }

private:
    void pull(const Hands& h, float units) {
        for (int i = 0; i < 2; ++i)
            if (still && std::hypot(h.pos[i][0] - from_[i][0], h.pos[i][1] - from_[i][1], h.pos[i][2] - from_[i][2]) > kStillMetres) still = false;
        float v[3], g[3], mid[3], m[3];
        for (int i = 0; i < 3; ++i) v[i] = h.pos[1][i] - h.pos[0][i], g[i] = anchor_[1][i] - anchor_[0][i], mid[i] = (h.pos[0][i] + h.pos[1][i]) / 2;
        const float lv = std::hypot(v[0], v[1], v[2]), lg = std::hypot(g[0], g[1], g[2]);
        if (lv > 0.05f && lg > 1e-4f) room.s = std::clamp(clicked(lg / lv * asked_ * units), least, most) / units;
        const bool was_mark = std::exchange(at_mark_, std::any_of(std::begin(kMarks), std::end(kMarks), [&](float m) { return std::fabs(room.s * units / m - 1) < 1e-3f; }));
        if (std::hypot(v[0], v[2]) > 0.05f && std::hypot(g[0], g[2]) > 0.05f * room.s) room.yaw = std::remainder(std::atan2(g[0], g[2]) - std::atan2(v[0], v[2]), 6.2831853f);
        std::fill(room.o, room.o + 3, 0.f);
        room.put(mid, m);
        for (int i = 0; i < 3; ++i) room.o[i] = (anchor_[0][i] + anchor_[1][i]) / 2 - m[i];
        const auto turned = [&](const Room& r) { return std::fabs(std::remainder(room.yaw - r.yaw, 6.2831853f)) >= kNotchTurn || std::fabs(std::log(room.s / r.s)) >= kNotchScale; };
        sized_ |= turned(before_);
        float now[3], was[3];   // the hands' middle in the stage's room: that point stays, so what moves is measured with the old room
        room.put(mid, now), mark_.put(mid, was);
        if (still) mark_ = room;
        else if (turned(mark_) || std::hypot(now[0] - was[0], now[1] - was[1], now[2] - was[2]) >= kNotch * room.s) notch = true, mark_ = room;
        notch |= at_mark_ && !was_mark;
    }

    Room before_, mark_;   // as the hands closed; at the last notch
    float anchor_[2][3] = {}, from_[2][3] = {}, slow_[2] = {};   // the point of the stage's room each hand holds; where that hand was in the player's
    bool closed_[2] = {}, button_[2] = {}, spent_[2] = {}, owed_[2] = {}, sized_ = false, at_mark_ = false;   // spent: it held the room, no button until it opens
    float asked_ = 1;   // the size the hands had asked for as they closed, by the one there was
    double last_ = 0, since_[2] = {-1, -1};
};

// Flying in the Stage. While the walking hand's grip is held alone the sticks are the player's: the walking one goes over the ground the way the head looks,
// the camera one up and down (and turns, where that is smooth). Or the hand itself pulls the world along, one to one. A stick keeps the job it was pushed with until
// it was back at rest: who walks as the hand closes walks on, and what still flew as it opens is nobody's. Metres of the player's room, so a small world goes by faster.
struct Fly {
    static constexpr float kFull = 1.f, kMore = 2.f;         // metres a second, and what the trigger adds
    static constexpr float kPushed = 0.25f, kDead = 0.2f, kPull = 0.06f, kUpTo = 0.15f, kDown = 0.06f;   // sticks; metres until the hand pulls; seconds to speed up and to stop
    static constexpr double kGrace = 0.2;                    // seconds a stick may be ahead of the grip and still be meant for it
    FlyOut out;
    float way[3] = {}, speed = 0;                            // asked for; as it is

    void step(const FlyIn& in, int shut, Room& r, double now) {
        const float dt = static_cast<float>(std::clamp(now - last_, 0., 0.05));
        last_ = now;
        const float* stick[2] = {in.walk, in.look};
        for (int i = 0; i < 2; ++i) {
            const bool pushed = std::hypot(stick[i][0], stick[i][1]) > (job_[i] == Rest ? kPushed : kDead);
            if (!pushed) job_[i] = Rest;
            else if (job_[i] == Rest) job_[i] = in.closes ? Flies : Game, since_[i] = now;
            else if (job_[i] == Game && in.closes && !was_ && now - since_[i] < kGrace) job_[i] = Flies;
            else if (job_[i] == Flies && !in.closes) job_[i] = Nobody;
        }
        if (!in.closes || !was_) out.moved = by_stick_ = pulls_ = false;
        was_ = in.closes;
        out.walk = job_[0] == Rest ? in.closes : job_[0] != Game, out.look = job_[1] == Rest ? in.closes : job_[1] != Game;
        std::fill(way, way + 3, 0.f);
        float turn = 0;
        if (in.on) {
            const float top = kFull + kMore * std::clamp(in.more, 0.f, 1.f), s = std::sin(in.yaw), c = std::cos(in.yaw);
            if (job_[0] == Flies) {
                const float far_off = std::hypot(in.walk[0], in.walk[1]), k = curve(far_off) * top / far_off, x = in.walk[0] * k, z = in.walk[1] * k;
                way[0] = c * x + s * z, way[2] = s * x - c * z;
            }
            if (job_[1] == Flies) {
                if (std::fabs(in.look[1]) >= std::fabs(in.look[0])) way[1] = std::copysign(curve(std::fabs(in.look[1])) * top, in.look[1]);
                else turn = in.look[0] * in.turn;
            }
            by_stick_ |= job_[0] == Flies || job_[1] == Flies;
        }
        if (in.on && in.placed && !by_stick_) pull(in, r);
        else grips_ = pulls_ = false;
        const float free[3] = {shut & 1 ? 0.f : way[0], shut & 2 ? 0.f : way[1], shut & 1 ? 0.f : way[2]};
        for (int i = 0; i < 3; ++i) v_[i] = in.on ? v_[i] + (free[i] - v_[i]) * std::min(1.f, dt / (std::fabs(free[i]) > std::fabs(v_[i]) ? kUpTo : kDown)) : 0.f;
        speed = std::hypot(v_[0], v_[1], v_[2]);
        if (speed > 0.005f) {   // the point of the stage's room where the player's begins goes along
            const float by[3] = {v_[0] * dt, v_[1] * dt, v_[2] * dt};
            float o[3];
            r.put(by, o), std::copy(o, o + 3, r.o);
            out.moved = true;
        } else std::fill(v_, v_ + 3, 0.f), speed = 0;
        if (turn != 0) {   // about the head
            float a[3], b[3];
            r.put(in.head, a), r.yaw = std::remainder(r.yaw - turn * dt, 6.2831853f), r.put(in.head, b);
            for (int i = 0; i < 3; ++i) r.o[i] += a[i] - b[i];
            speed = std::max(speed, 0.6f * kFull), out.moved = true;
        }
    }

private:
    enum Job { Rest, Game, Flies, Nobody };
    static float curve(float far_off) { const float x = std::clamp((far_off - kDead) / (0.95f - kDead), 0.f, 1.f); return x * x; }
    void pull(const FlyIn& in, Room& r) {
        if (!std::exchange(grips_, true)) std::copy(in.hand, in.hand + 3, from_);
        if (!pulls_) {
            if (std::hypot(in.hand[0] - from_[0], in.hand[1] - from_[1], in.hand[2] - from_[2]) < kPull) return;
            pulls_ = out.moved = true, r.put(in.hand, anchor_);   // from here on: nothing jumps
        }
        float at[3];
        r.put(in.hand, at);
        for (int i = 0; i < 3; ++i) r.o[i] += anchor_[i] - at[i];
    }
    Job job_[2] = {Rest, Rest};
    double since_[2] = {}, last_ = 0;
    bool was_ = false, by_stick_ = false, grips_ = false, pulls_ = false;
    float v_[3] = {}, from_[3] = {}, anchor_[3] = {};
};

// The big screen in the same two hands: nearer and further, higher and lower with their middle, larger as they go apart. What is held is further
// away than the hands reach, so it moves by more than they do. Metres.
struct HeldScreen {
    static constexpr float kArm = 0.6f;   // a pull this long brings the screen all the way
    float w = 0, dist = 0, y = 0;
    void begin(const Hands& h, const Screen& s) { w0_ = w = s.w, dist0_ = dist = s.dist, y0_ = y = s.y, middle(h, mid_), apart_ = std::max(apart(h), 0.05f); }
    void step(const Hands& h) {
        float m[3];
        middle(h, m);
        const float gain = dist0_ / kArm;
        w = w0_ * std::max(apart(h), 0.05f) / apart_, y = y0_ + (m[1] - mid_[1]) * gain, dist = dist0_ - (m[2] - mid_[2]) * gain;
    }

private:
    static void middle(const Hands& h, float out[3]) { for (int i = 0; i < 3; ++i) out[i] = (h.pos[0][i] + h.pos[1][i]) / 2; }
    static float apart(const Hands& h) { return std::hypot(h.pos[1][0] - h.pos[0][0], h.pos[1][1] - h.pos[0][1], h.pos[1][2] - h.pos[0][2]); }
    float mid_[3] = {}, apart_ = 1, w0_ = 0, dist0_ = 0, y0_ = 0;
};

// How far the player likes the character to be: metres away, metres below their eyes.
struct Wish { float dist = 2, height = 0.7f; };

// What the hands meant for the next places: only what they changed counts, not where the character had walked to. was, now: the character from the
// room before the hands closed and as they opened, the character at one spot for both. k: world units in a metre before, by after.
inline Wish kept(Wish w, Wish was, Wish now, float k) {
    constexpr float kLeast = 0.8f, kMost = 4.5f, kAway = 0.25f, kUp = 0.15f;   // a drag shorter than the last two was not about that
    const auto drag = [](float d, float least) { return std::fabs(d) < least ? 0.f : d; };
    Wish out;
    out.dist = std::clamp(w.dist * k + drag(now.dist - was.dist * k, kAway), std::min(w.dist, kLeast), std::max(w.dist, kMost));
    out.height = std::clamp(w.height * k + drag(now.height - was.height * k, kUp), -0.3f, 0.6f * out.dist);   // 31 degrees down at most
    return out;
}

// When a seat of the Stage view changes without being asked: the character was not to be seen for a while, in seconds that depend on why. The rim
// comes in as a sign before it. Never right after another change, so never in a chain.
struct Lost {
    enum How { Seen, Hidden, Far, Aside, Low };   // behind something solid; tiny; past a side of the view, or above it; past its lower edge
    static constexpr double kWait[] = {0, 3, 2, 3, 2}, kWarn = 0.7, kFlicker = 0.25, kOwn = 5, kAsked = 3;
    float warn = 0;   // 0..1: the sign
    // soon: the longest a wait may be
    bool step(How how, double now, double soon = 9) {
        if (how != Seen) {
            if (since_ < 0) since_ = now;
            last_ = now;
        } else if (now - last_ > kFlicker) since_ = -1;
        const double due = std::max(since_ + std::min(kWait[how], soon), free_);
        warn = how == Seen ? 0.f : static_cast<float>(std::clamp(1 - (due - now) / kWarn, 0., 1.));
        return how != Seen && now >= due;
    }
    void moved(double now, bool own) { since_ = -1, warn = 0, free_ = now + (own ? kOwn : kAsked); }
    void wait(double until) { free_ = std::max(free_, until), warn = 0; }

private:
    double since_ = -1, last_ = -1, free_ = 0;
};

// [vr] camera_follows = 0: the seat comes to a lost character by itself once in a visit to the Stage, and never once the player has placed the view.
// From then on they are pointed at when they have been away for a while.
struct OnRequest {
    static constexpr double kWait = 2, kNone = 6, kFlicker = 0.25;   // kNone: it could not come, there is no better place
    bool spent = false;
    bool points(bool away, double now) {
        if (away) since_ = since_ < 0 ? now : since_, last_ = now;
        else if (now - last_ > kFlicker) since_ = -1;
        return since_ >= 0 && now - since_ > (spent ? kWait : kNone);
    }

private:
    double since_ = -1, last_ = -1;
};

// The seat of the Stage view up and down. It goes along with a character who comes to stand higher or lower (blocks put under their feet lift them, one
// by one), softly and long before they are out of the view; a hop or one step moves nothing. The camera stick up raises it, down lowers it.
// Metres, seconds.
struct Rise {
    static constexpr float kDead = 0.45f, kWalks = 0.9f, kFull = 2.f, kEnd = 0.04f, kMost = 1.f, kStick = 0.8f, kEase = 0.25f;   // kDead: one block of 30 cm is less, two are more; nearer than kFull less, a small world has smaller blocks
    float level = 0.7f;   // how far below the eyes the character is meant to stand
    float speed = 0;
    bool ends = false;    // the stick asks for more than there is
    void sit(float below) { level = below, stop(); }
    void stop() { speed = 0, moves_ = pushed_ = false; }

    // How far the seat goes up now. below: where the character stands, seen from it; dist: how far away; push: the stick, up is 1, 0: not used.
    float step(float below, float dist, bool walks, float push, float dt) {
        const float off = level - below;
        float want = 0;
        ends = false;
        if (push != 0) {
            const float lo = std::min(-0.2f * dist, below), hi = std::max(0.6f * dist, below);   // they stay in the view: from 11 degrees up to 31 down
            want = push > 0 ? std::min(push * kStick, 2 * (hi - below)) : std::max(push * kStick, 2 * (lo - below));
            ends = std::fabs(want) < 0.1f * std::fabs(push) * kStick;
            if (!pushed_) level = below;   // from where it is
            moves_ = false, pushed_ = true;
        } else {
            if (moves_ ? std::fabs(off) < kEnd : std::fabs(off) > (walks ? kWalks : kDead) * std::clamp(dist / kFull, 0.5f, 1.f)) moves_ = !moves_;
            if (moves_) want = std::clamp(2 * off, -kMost, kMost);
        }
        speed += (want - speed) * std::min(1.f, dt / kEase);
        if (push == 0 && (moves_ || std::fabs(speed) < 0.02f)) pushed_ = false, speed = moves_ ? speed : 0;
        const float by = speed * dt;
        if (pushed_) level += by;   // the stick, and the last bit of its way
        return by;
    }

private:
    bool moves_ = false, pushed_ = false;
};

// From a seat: how the character is lost to it, if so. dist, below: metres; side: radians to the right of the way the seat faces; wish: as liked; steep: how far down
// the seat itself looks, radians, where only a steep one was free; most_aside: what one looks at without turning the head, 35 degrees.
inline Lost::How lost(float dist, float side, float below, bool clear, float wish, float steep = 0, float most_aside = 0.61f) {
    constexpr float kDown = 0.66f, kUp = 0.6f;   // radians: about the edge of a lens; below, the item bar
    const float down = std::atan2(below, dist);
    return dist > std::max(2.5f * wish, 3.f) ? Lost::Far : down > std::max(kDown, steep + 0.15f) ? Lost::Low : std::fabs(side) > most_aside || down < -kUp ? Lost::Aside : clear ? Lost::Seen : Lost::Hidden;
}

// A round thing that stands upright, such as a tree with its crown: does the line from a to b touch it? World units.
struct Column {
    float x, z, low, high, r;
    bool on(const float a[3], const float b[3]) const {
        const float dy = b[1] - a[1];
        float t0 = 0, t1 = 1;   // the part of the line at its height
        if (std::fabs(dy) < 1e-3f) {
            if (a[1] < low || a[1] > high) return false;
        } else {
            const float p = (low - a[1]) / dy, q = (high - a[1]) / dy;
            t0 = std::max(t0, std::min(p, q)), t1 = std::min(t1, std::max(p, q));
            if (t0 > t1) return false;
        }
        const float dx = b[0] - a[0], dz = b[2] - a[2], n = dx * dx + dz * dz;
        const float t = std::clamp(n > 0 ? ((x - a[0]) * dx + (z - a[2]) * dz) / n : 0.f, t0, t1);
        return std::hypot(a[0] + dx * t - x, a[2] + dz * t - z) < r;
    }
    bool close(const float a[3], float by) const {   // a is less than `by` from its side, top or foot
        return std::hypot(std::max(std::hypot(a[0] - x, a[2] - z) - r, 0.f), std::max({low - a[1], a[1] - high, 0.f})) < by;
    }
};

// The Table's place, by a hand's beam on a level. The model's side towards the player faces them. The level starts at a table's usual height; a
// controller that touches the real one, pointing down, takes it along. The trigger puts it down as it is let go: held, it lifts and lowers it.
struct Place {
    static constexpr float kUnder = 0.03f, kFar = 2.2f, kSlack = 0.02f, kWait = 2.0f;   // metres: the controller's middle over what it lies on; seconds without a hand
    bool on = false;
    float y = 0, spot[3] = {};
    int side = 1;

    static void stand(Room& r, const float at[3], float fx, float fz) {   // fx, fz: away from the player, of length 1
        float o[3];
        r.yaw = std::atan2(fx, -fz), r.o[0] = r.o[1] = r.o[2] = 0;
        r.put(at, o);
        for (int i = 0; i < 3; ++i) r.o[i] = -o[i];
    }
    void start(float level, double now) { on = true, y = level, seen_ = now, was_[0] = was_[1] = true, lifts_ = false; }   // a trigger that is down already puts nothing
    // For every frame of the display. True: it was put down now.
    bool step(const Hand (&hand)[2], const float head[3], double now, Room& r) {
        if (!on) return false;
        bool pressed[2];
        for (int h = 0; h < 2; ++h) {
            const bool down = hand[h].there && hand[h].trigger;
            pressed[h] = down && !was_[h], was_[h] = down;
        }
        if (!hand[side].there || (pressed[1 - side] && !lifts_)) side = hand[1 - side].there ? 1 - side : side, lifts_ = false;
        const Hand& h = hand[side];
        if (!h.there) {
            if (now - seen_ > kWait) on = false;   // a gamepad's player: it stays where it is
            return false;
        }
        seen_ = now;
        if (pressed[side]) lifts_ = true, hand_y_ = h.from[1], level_ = y;
        if (lifts_) {
            const float up = h.from[1] - hand_y_;
            y = level_ + (std::fabs(up) > kSlack ? up - std::copysign(kSlack, up) : 0.f);
        } else {
            if (h.dir[1] < -0.35f) y = std::min(y, h.from[1] - kUnder);
            const float flat = std::max(std::hypot(h.dir[0], h.dir[2]), 1e-3f), t = (y - h.from[1]) / (std::fabs(h.dir[1]) > 1e-3f ? h.dir[1] : 1e-3f), far_off = std::min(t > 0 ? t : 1e3f, kFar / flat);
            for (int i = 0; i < 3; i += 2) spot[i] = h.from[i] + h.dir[i] * far_off;
            const float dx = spot[0] - head[0], dz = spot[2] - head[2], len = std::hypot(dx, dz);
            if (len > 0.1f) fx_ = dx / len, fz_ = dz / len;
        }
        y = spot[1] = std::clamp(y, head[1] - 1.8f, head[1] - 0.1f);
        stand(r, spot, fx_, fz_);
        if (lifts_ && !h.trigger) on = lifts_ = false;
        return !on;
    }

private:
    bool was_[2] = {}, lifts_ = false;
    float hand_y_ = 0, level_ = 0, fx_ = 0, fz_ = -1;
    double seen_ = 0;
};

// The way the character walks with the stick up (atan2(x, z) of it): as the player sees it, that is between the way their seat faces and
// their line to the character. A held stick goes straight on as long as that is so; what lies outside is taken back fast, but not at once.
struct Walk {
    static constexpr float kRate = 2.5f;   // radians a second
    float yaw = 0;
    bool held = false;
    static float wrap(float a) { return std::remainder(a, 6.2831853f); }
    // how far `yaw` is outside, signed
    static float off(float yaw, float ahead, float sight) {
        const float d = wrap(sight - ahead), y = wrap(yaw - ahead), lo = std::min(d, 0.f), hi = std::max(d, 0.f);
        return y < lo ? y - lo : y > hi ? y - hi : 0.f;
    }
    // at_once: the player turned the view themselves
    float step(bool stick, float ahead, float sight, float dt, bool at_once) {
        if (!stick || !held) yaw = sight;
        else if (const float e = off(yaw, ahead, sight); e != 0) yaw = wrap(yaw - (at_once ? e : std::clamp(e, -kRate * dt, kRate * dt)));
        held = stick;
        return yaw;
    }
};

// The head the game's picture is drawn from. A head at rest still sways, and every picture drawn from another place puts all fine detail on other pixels:
// it boils. So the picture's own stands still while the head stays within a small reach of it (the eyes are moved by the depth and follow the head one
// to one), and is drawn along at the end of that reach, never in a step. The faster the head moves, the shorter the reach: it comes to rest around the
// place where the head does. Metres, radians, seconds.
struct Rest {
    static constexpr float kFast = 0.15f, kFastTurn = 0.35f, kEase = 0.15f;   // the speeds that leave no reach
    Pose at = {};
    bool set = false;
    static float apart(const Pose& a, const Pose& b) { return std::hypot(a.pos[0] - b.pos[0], a.pos[1] - b.pos[1], a.pos[2] - b.pos[2]); }
    static float turned(const Pose& a, const Pose& b) {   // small angles
        float s = 0;
        for (int i = 0; i < 3; ++i) s += (a.right[i] - b.right[i]) * (a.right[i] - b.right[i]) + (a.up[i] - b.up[i]) * (a.up[i] - b.up[i]) + (a.fwd[i] - b.fwd[i]) * (a.fwd[i] - b.fwd[i]);
        return std::sqrt(s / 2);
    }
    const Pose& step(const Pose& head, float reach, float reach_turn, double now) {
        const float dt = static_cast<float>(std::clamp(now - then_, 1e-3, 0.2));
        if (!set || head.room != at.room || now - then_ > 0.5 || turned(head, at) > 0.5f || apart(head, at) > 0.5f) {   // another view, another room
            set = true, at = slow_ = head, then_ = now;
            return at;
        }
        // the speed of the head without its trembling: of where it was on average, not from one picture to the next
        const Pose was = slow_;
        const float ease = 1 - std::exp(-dt / kEase);
        mix(slow_, head, ease);
        const float left = std::max(1 - std::max(apart(slow_, was) / kFast, turned(slow_, was) / kFastTurn) / dt, 0.f);
        const float d = apart(head, at), a = turned(head, at);
        if (d > reach * left) for (int i = 0; i < 3; ++i) at.pos[i] += (head.pos[i] - at.pos[i]) * (1 - reach * left / d);
        if (a > reach_turn * left) {
            const float pos[3] = {at.pos[0], at.pos[1], at.pos[2]};
            mix(at, head, 1 - reach_turn * left / a);
            std::copy(pos, pos + 3, at.pos);
        }
        then_ = now;
        return at;
    }

private:
    static void mix(Pose& p, const Pose& to, float k) {   // the axes stay square to each other
        const auto unit = [](float* v) { const float l = std::hypot(v[0], v[1], v[2]); for (int i = 0; i < 3; ++i) v[i] /= l; };
        for (int i = 0; i < 3; ++i) p.pos[i] += (to.pos[i] - p.pos[i]) * k, p.fwd[i] += (to.fwd[i] - p.fwd[i]) * k, p.up[i] += (to.up[i] - p.up[i]) * k;
        unit(p.fwd);
        const float *f = p.fwd, along = p.up[0] * f[0] + p.up[1] * f[1] + p.up[2] * f[2];
        for (int i = 0; i < 3; ++i) p.up[i] -= along * f[i];
        unit(p.up);
        const float* u = p.up;
        p.right[0] = f[1] * u[2] - f[2] * u[1], p.right[1] = f[2] * u[0] - f[0] * u[2], p.right[2] = f[0] * u[1] - f[1] * u[0];
    }
    Pose slow_ = {};
    double then_ = 0;
};

// The next of the distances the camera stick goes through, metres or world units alike: `by` 1 farther, -1 nearer. The same one: there is no further.
inline float next_distance(float now, float least, float most, int by) {
    constexpr float kStep = 1.35f;
    return std::clamp(by > 0 ? now * kStep : now / kStep, std::min(least, now), std::max(most, now));
}
}  // namespace nxrt::vr
