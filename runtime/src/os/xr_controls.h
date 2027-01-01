// SPDX-License-Identifier: GPL-3.0-or-later
// The headset's controls as plain arithmetic, no OpenXR and no SDL (xr_pad.h, play_events.cpp): analog buttons, the controller
// that points at a panel, the two stick clicks held together.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace nxrt::os::xr {

// An analog button: pressed from `press` on, let go below `release`, so a finger resting at the edge does not chatter.
struct Analog {
    bool on = false;
    bool step(float v, float press, float release) { return on = v >= (on ? release : press); }
};

// A picture in the room (metres): its middle, its right and up (unit length), half its width and height. bend: 0 flat, else the radius of the
// cylinder it is a part of, bent towards the player, its width along the arc.
struct Panel { float mid[3], right[3], up[3], half[2], bend = 0; };

inline void front(const Panel& p, float n[3]) {   // out of the picture, towards the player
    for (int i = 0; i < 3; ++i) n[i] = p.right[(i + 1) % 3] * p.up[(i + 2) % 3] - p.right[(i + 2) % 3] * p.up[(i + 1) % 3];
}

// Where a ray meets the panel, in its picture (0..1 inside, x right, y down). False: it points away from the front.
inline bool meet(const Panel& p, const float from[3], const float dir[3], float uv[2]) {
    float n[3], o[3] = {}, d[3] = {};   // the ray from the middle of the picture: along right, up, front
    front(p, n);
    for (int i = 0; i < 3; ++i) {
        const float off = from[i] - p.mid[i];
        o[0] += off * p.right[i], o[1] += off * p.up[i], o[2] += off * n[i];
        d[0] += dir[i] * p.right[i], d[1] += dir[i] * p.up[i], d[2] += dir[i] * n[i];
    }
    float x, t;
    if (p.bend > 0) {   // from inside the cylinder out through its wall
        const float z = o[2] - p.bend, a = d[0] * d[0] + d[2] * d[2], b = o[0] * d[0] + z * d[2], c = o[0] * o[0] + z * z - p.bend * p.bend;
        if (a < 1e-4f || c >= 0) return false;
        t = (-b + std::sqrt(b * b - a * c)) / a;
        const float ahead = -(z + d[2] * t);
        if (ahead <= 0) return false;   // the half behind the player
        x = p.bend * std::atan2(o[0] + d[0] * t, ahead);
    } else {
        if (d[2] > -0.05f || o[2] <= 0) return false;
        t = -o[2] / d[2];
        x = o[0] + d[0] * t;
    }
    uv[0] = 0.5f + 0.5f * x / p.half[0], uv[1] = 0.5f - 0.5f * (o[1] + d[1] * t) / p.half[1];
    return true;
}

// The way back: the place of a point of the picture, and the picture's right there.
inline void spot(const Panel& p, float u, float v, float at[3], float right[3]) {
    const float x = p.half[0] * (2 * u - 1), y = p.half[1] * (1 - 2 * v), a = p.bend > 0 ? x / p.bend : 0.f, s = std::sin(a), c = std::cos(a);
    float n[3];
    front(p, n);
    for (int i = 0; i < 3; ++i) {
        at[i] = p.mid[i] + p.up[i] * y + (p.bend > 0 ? p.right[i] * p.bend * s + n[i] * p.bend * (1 - c) : p.right[i] * x);
        right[i] = p.right[i] * c + n[i] * s;
    }
}

// Which hand points at the world: the one whose index finger is lifted off the trigger, as one points at something. The hand that has it keeps it: many
// hold the other one with that finger up as well. That one takes over only when it is turned on purpose while the first stays, or by its own grip or
// trigger, if these do something there; the main hand also as soon as the other no longer points. With the finger on the trigger every button is the game's own. A press that began in one of the two ends in it. A hand that lies still
// for a while with its finger beside the trigger is at rest and does not point, until it is moved.
// The finger that comes down from there, or that has just pulled, is about to use a move: the hand goes on pointing (quiet) for as long as it lies there and `ready`.
struct Pointing {
    static constexpr double kUp = .12, kDown = .06, kRest = 5, kGone = .8, kAfter = .15, kTrail = .5, kAgain = 1, kStill = 12;   // seconds
    static constexpr float kMeant = .262f, kMeantMain = .105f;   // 15 and 6 degrees within about half a second
    struct Hand { bool aimed = false, up = false; float dir[3] = {}; bool pull = false, closes = false, begins = false, ready = false; };   // closes: a grip that takes is on its way; begins: the trigger of the moves leaves its rest; ready: a pull would use a move, and the hand is held up
    int side = -1;   // 0 left, 1 right, -1 neither
    bool quiet = false;   // it points without the gesture: nothing is taken by it

    // pressing: a button of the world is held. always: no gesture, the `first` hand points all the time, the other only while that controller is gone.
    // A finger that comes down to pull a trigger keeps the aim (quiet): for a moment, while it is pulled, and between one pull and the next.
    // out: the game has a thing out to place, the hand that pointed last (at the start the `first`) points without the gesture.
    int step(const Hand (&h)[2], bool pressing, bool always, int first, double now, bool out = false) {
        if (last_ < 0) last_ = first;
        for (int i = 0; i < 2; ++i) {
            Track& t = t_[i];
            if (h[i].aimed) t.seen = now;
            const bool up = h[i].aimed && h[i].up;
            if (up != t.raw) t.raw = up, t.since = now;
            if (up != t.on && now - t.since >= (up ? kUp : kDown)) {
                t.on = up;
                t.stirred = now;
            }
            const float part = now - t.at > .5 ? 1.f : static_cast<float>((now - t.at) / .5);   // where it pointed until now
            t.at = now, t.turned = 0;
            for (int k = 0; k < 3; ++k) t.slow[k] += (h[i].dir[k] - t.slow[k]) * part, t.turned += (h[i].dir[k] - t.slow[k]) * (h[i].dir[k] - t.slow[k]);
            t.turned = h[i].aimed ? std::sqrt(t.turned) : 0;
            float along = 0;
            for (int k = 0; k < 3; ++k) along += h[i].dir[k] * t.dir[k];
            if (along < .99939f) std::copy(h[i].dir, h[i].dir + 3, t.dir), t.stirred = now;   // two degrees
        }
        for (int i = 0; i < 2; ++i)   // the outline comes before the fist has closed, and only that hand points
            if (h[i].aimed && h[i].closes && !h[1 - i].closes && !(pressing && side == 1 - i)) return pressed_ = now, quiet = false, last_ = i, side = i;
        if (pressing) pressed_ = now;
        if (now - pressed_ < kAfter) return side;   // the game reads a short press some of its frames later
        quiet = false;
        if (always) return side = h[first].aimed || now - t_[first].seen < kGone ? first : h[1 - first].aimed ? 1 - first : -1;
        const auto points = [&](int i) { return t_[i].on && now - t_[i].stirred < kRest; };
        const int other = 1 - last_;
        if (points(other) && (!h[last_].aimed || (other == first && !points(last_)) || (t_[other].turned > (other == first ? kMeantMain : kMeant) && t_[other].turned > 2 * t_[last_].turned))) last_ = other;
        if (points(last_)) return trail_ = now + kTrail, rests_ = true, side = last_;
        if (now < trail_ && (h[0].pull || h[1].pull)) trail_ = now + kAgain;
        for (int i = 0; i < 2 && !out; ++i)   // a finger that lay on the trigger begins to pull: the move goes where this hand points
            if (h[i].begins && h[i].aimed) last_ = i, trail_ = now + kAgain, rests_ = true;
        rests_ = rests_ && h[last_].ready && !t_[last_].on && now - t_[last_].stirred < kStill;
        quiet = (out || now < trail_ || rests_) && h[last_].aimed;
        return side = quiet ? last_ : -1;
    }

private:
    struct Track { bool raw = false, on = false; double since = -1e9, stirred = -1e9, seen = -1e9, at = -1e9; float dir[3] = {}, slow[3] = {}, turned = 0; } t_[2];
    int last_ = -1;
    bool rests_ = false;
    double pressed_ = -1e9, trail_ = -1e9;
};

// A panel or a talk that has just come up takes no new press for a moment: the player has not seen it yet. A press that began in that time counts
// for nothing until it is let go; one that was already held goes on. rest: and after that not before every button was open for so long; who builds in a
// rhythm does not stop at once for a talk they did not begin.
struct Fresh {
    unsigned step(int up, unsigned down, double now, double wait, double rest = 0) {   // up: 0 nothing, else which kind; the bits of `down` to leave out
        if (up && up != up_) until_ = now + wait, rest_ = rest;
        up_ = up;
        if (up && (now < until_ || now - last_ < rest_)) eaten_ |= down & ~before_;
        else rest_ = 0;
        if (down) last_ = now;
        before_ = down;
        return eaten_ &= down;
    }

private:
    int up_ = 0;
    unsigned before_ = 0, eaten_ = 0;
    double until_ = -1e9, last_ = -1e9, rest_ = 0;
};

// Whether the loading card stands between the title and the world. A save that was played before: from the moment the title is gone, through the
// game's own picture of loading and the black after it, until the player can play and the world's pictures have come evenly for a second of that. The first of them are up to
// 1.3 s apart, while the world's textures go to the GPU. A new game begins with a story of its own: there it only stands for a long black.
struct LoadCard {
    static constexpr double kEven = 1.0, kGap = 0.15, kMost = 20, kHere = 12, kLong = 60, kDark = 1.2;   // seconds: at most kHere for the player's turn, at most kMost after the load, and never longer than kLong in all
    // loads: the game loads a save's world; free: nothing of the game's to choose or read is up; dark: its picture; silent: seconds since its last one;
    // here: the player can play. Without that the first even second is too early: a freeze of 1.2 s came 2 s after it
    bool step(bool loads, bool free, bool dark, double silent, bool here, double now) {
        if (!dark) dark_ = now;
        if (loads || dark || silent > kGap || even_ < 0) even_ = now;
        if (loads && !loads_) from_ = now;
        loads_ = loads;
        if (!here) turn_ = now;
        if (loads) loaded_ = now;
        if (loads && free && now - from_ < kLong) holds_ = true, until_ = std::min(now + kMost, from_ + kLong);
        if (!free || now > until_ || (!loads && now - even_ > kEven && (now - turn_ > kEven || now - loaded_ > kHere))) holds_ = false;
        const bool on = holds_ || (free && now - dark_ > kDark);
        if (!on) off_ = now;
        return on && now - off_ < kLong;
    }
    bool holds() const { return holds_; }   // for a world that is there already, too

private:
    bool holds_ = false, loads_ = false;
    double dark_ = 1e18, even_ = -1, until_ = 0, from_ = 0, off_ = 0, loaded_ = 0, turn_ = -1e9;   // the last light picture; since when they come evenly; off_: the card was last down; turn_: the player could not play yet
};

// The loading card over a whole session. leg 0: until the title is on top it stands there without a break, whatever the game shows meanwhile (black,
// with a small figure in a corner); 1: from the title into the world (LoadCard); 2: the world was there once: LoadCard again for another save, else
// only a real standstill brings it. Its clock and its bar stand still while the game does.
struct Loading {
    struct Now {
        bool started, loads, here, free, dark;   // the title was there; the others as LoadCard has them
        bool overlay, away;                      // our own menu or prompt is up: no card over it; the headset is off or its own menu open: the game stands still
        double silent;
    };
    int leg = 0;
    bool up = false;
    double took = 0;   // how long the leg that has just ended was
    int step(const Now& n, double dt) {   // the leg that has just ended, or -1
        if (n.away) dt = 0;
        at_ += dt;
        int ended = -1;
        if (leg == 0 ? n.started || at_ - from_ > 240 : leg == 1 && n.here) ended = leg++, took = at_ - from_;
        if (ended == 0 || (leg == 1 && !n.free)) from_ = at_;
        const bool way = leg && card_.step(n.loads, n.free, n.dark, n.silent, n.here, at_);
        quiet_ = n.silent > 0.3 ? quiet_ + dt : 0;
        const bool want = leg == 0 || (leg == 1 ? way : card_.holds() || (!n.here && quiet_ > 3));
        if (leg == 2 && want && !want_) from_ = at_;   // it comes again: a bar of its own
        want_ = want, up = want && !n.overlay;
        return ended;
    }
    float bar(double made) const {   // 0..1 of the seconds it took last time; never full by itself when it takes longer
        const float t = static_cast<float>((at_ - from_) / made);
        return t < 1 ? 0.92f * t : 1 - 0.08f * std::exp(-11.5f * (t - 1));
    }

private:
    LoadCard card_;
    bool want_ = false;
    double at_ = 0, from_ = 0, quiet_ = 0;   // its clock; the leg's start; without a new picture
};

// A hand that closes pulls its controller off what it points at. From where a grip begins to close until a moment after it has, the hand is where it
// was just before; one that is really moved on is followed at once. The same for a finger that pulls a trigger.
struct Steady {
    static constexpr double kMost = .5, kAfter = .2;   // seconds: a squeeze; the game's frames until it has read it
    static constexpr float kRises = .12f, kRests = .04f, kTurned = .985f, kMoved = .06f;   // of the grip's way; 10 degrees; metres
    float from[3] = {}, dir[3] = {};   // where it points
    bool frozen = false;
    bool closes = false;   // from the same moment, wherever the hand goes, until it has closed, or did not in kMost
    void step(const float now_from[3], const float now_dir[3], float squeeze, bool pressed, double now) {
        slow_ += (squeeze - slow_) * static_cast<float>(std::clamp((now - last_) / .08, 0., 1.));
        last_ = now;
        const float rise = squeeze - slow_;
        if (rise < kRests) armed_ = true;
        if (!frozen && armed_ && rise > kRises) frozen = closes = true, armed_ = false, until_ = now + kMost;
        if (closes && pressed && !was_) until_ = now + kAfter;
        if (now >= until_) closes = false;
        was_ = pressed;
        const float along = now_dir[0] * dir[0] + now_dir[1] * dir[1] + now_dir[2] * dir[2];
        if (now >= until_ || along < kTurned || std::hypot(now_from[0] - from[0], now_from[1] - from[1], now_from[2] - from[2]) > kMoved) frozen = false;
        if (!frozen) std::copy(now_from, now_from + 3, from), std::copy(now_dir, now_dir + 3, dir);
    }

private:
    float slow_ = 0;
    double last_ = 0, until_ = 0;
    bool armed_ = false, was_ = false;
};

// A controller as a finger on the picture, while the game takes touches (`wanted`). A trigger already held when it starts stays the game's,
// and so does one pulled while pointing past the picture.
struct Pointer {
    static constexpr float kAspect = 16.f / 9.f, kSlop = 0.03f;   // picture heights: still a tap
    struct Hand { bool there = false; float u = 0, v = 0; bool trigger = false; };
    struct Touch { char kind = 0; float u = 0, v = 0; bool still = false; };   // d down, m moved, u up, c canceled, 0 nothing; still: let go where it landed
    bool shown = false, down = false;
    int side = 1;
    float u = 0, v = 0;
    bool eaten[2] = {};   // this trigger press is the pointer's: the game does not get it

    static float apart(float u0, float v0, float u1, float v1) { return std::hypot((u1 - u0) * kAspect, v1 - v0); }
    static bool inside(const Hand& h) { return h.there && h.u >= 0 && h.u <= 1 && h.v >= 0 && h.v <= 1; }

    Touch step(bool wanted, const Hand (&hand)[2]) {
        bool pressed[2];
        for (int h = 0; h < 2; ++h) {
            pressed[h] = hand[h].trigger && !was_[h];
            was_[h] = hand[h].trigger;
            if (!hand[h].trigger) eaten[h] = false;
        }
        if (!wanted) {
            const bool end = down;
            shown = down = track_ = false;
            return end ? Touch{'c', u, v} : Touch{};
        }
        if (down) {
            const Hand& h = hand[side];
            if (!h.trigger) {
                down = false;
                return {h.there ? 'u' : 'c', u, v, !moved_};   // a controller that went away lets go of nothing on purpose
            }
            if (!h.there) return {};
            if (!moved_) {   // held where it landed until it clearly drags: pulling a trigger turns the hand
                if (apart(land_u_, land_v_, h.u, h.v) <= kSlop) return {};
                moved_ = true, off_u_ = u - h.u, off_v_ = v - h.v;
            }
            u = std::clamp(h.u + off_u_, 0.f, 1.f), v = std::clamp(h.v + off_v_, 0.f, 1.f);
            return {'m', u, v};
        }
        const int other = 1 - side;
        if (inside(hand[other]) && (!inside(hand[side]) || pressed[other])) side = other, track_ = false;
        shown = inside(hand[side]);
        if (!shown) {
            track_ = false;
            return {};
        }
        const Hand& h = hand[side];
        const float k = track_ ? std::clamp(apart(u, v, h.u, h.v) / 0.03f, 0.12f, 1.f) : 1.f;   // steady when slow, no lag when fast
        u += (h.u - u) * k, v += (h.v - v) * k;
        track_ = true;
        if (!pressed[side]) return {};
        down = eaten[side] = true;
        moved_ = false;
        land_u_ = h.u, land_v_ = h.v;
        return {'d', u, v};
    }

private:
    bool was_[2] = {}, track_ = false, moved_ = false;
    float land_u_ = 0, land_v_ = 0, off_u_ = 0, off_v_ = 0;
};

// A stick's direction as a D-pad's: 0 up, 1 down, 2 left, 3 right, -1 none. It stays with a direction until another is clearly meant.
inline int direction(float x, float y, int was) {
    const float ax = std::fabs(x), ay = std::fabs(y);
    if (std::max(ax, ay) < (was < 0 ? 0.55f : 0.35f)) return -1;
    const bool side = was < 0 ? ax > ay : was >= 2 ? ax * 1.4f > ay : ax > ay * 1.4f;
    return side ? (x < 0 ? 2 : 3) : (y > 0 ? 0 : 1);
}

// The camera stick pressed in at its middle and then pushed is a D-pad: one thumb, the character walks on. Its click reaches the game when
// it is let go without a push, or at once when it was pressed in while the camera turned.
struct PressedStick {
    int dpad = -1;
    bool click = false;   // the game's
    bool held = false;    // the stick turns no camera

    void step(bool pressed, float x, float y) {
        const float far_off = std::max(std::fabs(x), std::fabs(y));
        click = false;
        if (pressed && !was_) own_ = far_off < 0.4f, used_ = false;
        if (pressed && own_) {
            dpad = direction(x, y, dpad);
            used_ |= dpad >= 0;
            held = true;
        } else {
            click = pressed || (was_ && own_ && !used_);
            dpad = -1;
            held = held && far_off > 0.3f;   // back to the middle first
        }
        was_ = pressed;
    }

private:
    bool was_ = false, own_ = false, used_ = false;
};

// A push to a side is one step at once; held it repeats, first after a while. (The game repeats a held D-pad so fast that half a second is five things.)
struct Steps {
    static constexpr uint64_t kFirst = 400'000'000, kNext = 200'000'000;
    uint32_t step(uint32_t ways, uint64_t now) {   // bits of the ways pushed: those that take a step now
        const bool fresh = ways != std::exchange(was_, ways);
        if (!ways || (!fresh && now < due_)) return 0;
        due_ = now + (fresh ? kFirst : kNext);
        return ways;
    }

private:
    uint32_t was_ = 0;
    uint64_t due_ = 0;
};

// A button that is a shift while it is held: what is pressed meanwhile is a combination, kept from the game until it is let go. Pressed and
// released with nothing in between it is itself. What was down before stays the game's.
struct Shift {
    unsigned kept = 0;     // bits of the others
    unsigned begun = 0;    // of these, what was pressed now, with it held
    bool used = false, tapped = false;
    void step(bool on, unsigned down, bool more) {   // more: something else was done with it, a stick
        kept &= down;
        begun = on ? down & ~was_ : 0;
        kept |= begun, used |= on && (more || begun);
        tapped = held_ && !on && !used;
        if (!on) used = false;
        was_ = down, held_ = on;
    }

private:
    unsigned was_ = 0;
    bool held_ = false;
};

// Both stick clicks of a pad: held together for half a second they are Held, let go before that Tapped. A click alone reaches the game kWaitNs
// late, or for kPulseNs once it is let go sooner, so the first of the two never does. Bits: 1 left, 2 right.
struct StickClicks {
    enum What { None, Tapped, Held };
    static constexpr uint64_t kWaitNs = 90'000'000, kPulseNs = 80'000'000, kHoldNs = 500'000'000;
    unsigned pass = 0;   // the clicks the game gets now

    What step(unsigned down, uint64_t now) {
        What w = None;
        if (down == 3 && !both_ns_) both_ns_ = now, told_ = false, pulse_ = 0;
        if (both_ns_) {   // theirs until both are let go
            if (down == 3 && !told_ && now - both_ns_ >= kHoldNs) told_ = true, w = Held;
            else if (down != 3 && !told_) told_ = true, w = Tapped;
            if (!down) both_ns_ = 0;
            was_ = down, passing_ = false, pass = 0;
            return w;
        }
        if (down && down != was_) since_ = now, passing_ = false;
        if (!down && was_ && !passing_) pulse_ = was_, pulse_end_ = now + kPulseNs;
        if (down && now - since_ >= kWaitNs) passing_ = true;
        if (now >= pulse_end_) pulse_ = 0;
        was_ = down;
        pass = (passing_ ? down : 0) | pulse_;
        if (!down) passing_ = false;
        return w;
    }

private:
    unsigned was_ = 0, pulse_ = 0;
    uint64_t both_ns_ = 0, since_ = 0, pulse_end_ = 0;
    bool told_ = false, passing_ = false;
};

// A button as the game gets it: a press lasts for one of its frames however short it was, and two quick presses stay two. The first poll of a
// press goes out at once; one that comes during the last press waits for its end and a gap.
// frames: the game frames that have read their input so far (0: nobody counts them). Neither the press nor the gap ends before two of them
// have begun, however long they are; a game that reads nothing for a second (a load) has lost it.
struct Press {
    static constexpr uint64_t kGap = 70'000'000, kGone = 1'000'000'000;
    bool was = false, waits = false, out = false;
    uint64_t since = 0;   // the last change of `out`
    uint32_t frame = 0;   // and the game's frame then
    bool step(bool on, uint64_t now, uint64_t least, uint32_t frames = 0) {
        if (on && !was) waits = true;
        was = on;
        const bool read = !frames || frames - frame >= 2 || now - since >= kGone;
        if (out ? now - since >= least && read && (!on || waits) : waits && (!since || (now - since >= kGap && read))) {
            out = !out, since = now, frame = frames;
            if (out) waits = false;
        }
        return out;
    }
};

// The camera stick in steps: one for each push, the next only after it was back near the middle. A push between two ways is none.
struct Push {
    enum { Down = -2, Left, None, Right, Up };
    bool armed = false;
    int step(float x, float y = 0) {   // not a number: not read this time
        const float ax = std::fabs(x), ay = std::fabs(y), far_off = std::max(ax, ay);
        if (std::isnan(x) || std::isnan(y)) return None;
        if (far_off < 0.4f) armed = true;
        if (!armed || far_off < 0.7f || std::min(ax, ay) > 0.6f * far_off) return None;
        armed = false;
        return ax > ay ? (x < 0 ? Left : Right) : (y < 0 ? Down : Up);
    }
};

}  // namespace nxrt::os::xr
