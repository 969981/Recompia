// SPDX-License-Identifier: GPL-3.0-or-later
// 2D that belongs to a place in the world (a bubble over a head, a prompt at a thing), in a headset's views inside the world: each is a small sign
// at that place, as far away as it. The game's side (Signs) moves each one to a free part of its picture and says which place it is for; the eyes'
// thread cuts that part out and hangs it in the room anew for every frame of the display (SignWall). Plain math, no state outside the objects.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <utility>

#include "nxrt/vr.h"

namespace nxrt::vr {
inline float turned(float a) { return std::remainder(a, 6.2831853f); }

// The game closes a black shape over the picture (a fall, a door), or opens one. Inside the world both eyes go dark by as much as it covers, in place of black
// pieces on a panel. seen: the eight numbers a picture (extras/stereo_internal.h State::seen): from 5 the share of it the 2D covers, the share made black.
struct Wipe {
    bool on = false;
    float most = 0, light = 1;   // its greatest share; the world's light with it
    // What covers most of the picture is this shape, whether the hole in it is at the border or not, and no menu: nearly all of it is black.
    static bool is(const float seen[8]) { return seen[6] > 0.6f * seen[5]; }
    // shut: the share made black, 0 while a menu is up. True: it has just gone.
    // ponytail: black bars that stay are left alone only after 4 s; tell them by their shape if a scene inside the world ever has some
    bool step(float shut, float dt) {
        const bool was = on;
        for_ = shut > 0.9f || shut <= 0.02f ? 0 : for_ + dt;   // all black may last (a load), and opens as this shape too
        on = shut > (was ? 0.02f : 0.06f) && for_ < 4;         // a few black specks of the 2D are no shape: it would blink away with them
        if (!on) return light = 1, was;
        most = std::max(was ? most : 0.f, shut);
        const float t = std::clamp(shut / 0.45f, 0.f, 1.f), to = 1 - t * t * (3 - 2 * t);
        light = shut > 0.9f ? 0.f : std::clamp(to, light - 10 * dt, light + dt);   // no jump where the pictures come slowly; its rings open again for a moment on the way: no blink then
        return false;
    }

private:
    float for_ = 0;
};

struct Box { float x0, y0, x1, y1; };
inline bool meets(const Box& a, const Box& b) { return a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1; }

// Whether two parts of the 2D lie over each other for a head at `from`: as upright boxes by their directions, a little apart at least.
inline bool overlap(const float from[3], const Panel::Piece& a, const Panel::Piece& b) {
    float yaw[2], pitch[2], w = 0.02f, h = 0.02f;
    for (int i = 0; i < 2; ++i) {
        const Panel::Piece& q = i ? b : a;
        const float x = q.mid[0] - from[0], y = q.mid[1] - from[1], z = q.mid[2] - from[2], d = std::max(std::sqrt(x * x + y * y + z * z), 0.01f);
        yaw[i] = std::atan2(x, -z), pitch[i] = std::asin(y / d), w += q.half[0] / d, h += q.half[1] / d;
    }
    return std::fabs(turned(yaw[0] - yaw[1])) * std::cos(pitch[0]) < w && std::fabs(pitch[0] - pitch[1]) < h;
}

// A free place of w x h inside `in`, past everything in taken: along the rows, downwards.
inline bool free_place(float w, float h, const Box& in, const Box* taken, int n, float& x, float& y) {
    constexpr float kStep = 12;
    for (y = in.y0; y + h <= in.y1; y += kStep)
        for (x = in.x0; x + w <= in.x1;) {
            const Box* hit = nullptr;
            for (int i = 0; i < n && !hit; ++i)
                if (meets({x, y, x + w, y + h}, taken[i])) hit = &taken[i];
            if (!hit) return true;
            x = std::max(x + 1, hit->x1);
        }
    return false;
}

// Which of n places somebody at `me` who looks along (fx, fz) means with a prompt: the one nearest to the spot `ahead` before them, flat, within
// `reach` of it and as high as they are, or nearly. -1: none, it is for the spot itself.
inline int faced(const float me[3], float fx, float fz, float ahead, float reach, const float (*at)[3], int n) {
    int is = -1;
    for (int i = 0; i < n; ++i)
        if (const float off = std::hypot(at[i][0] - me[0] - ahead * fx, at[i][2] - me[2] - ahead * fz); off < reach && std::fabs(at[i][1] - me[1]) < 1.5f * ahead) is = i, reach = off;
    return is;
}

// The signs of the game's last frames, by its frame number. The 2D of a picture is that of the frame being presented, and so is its list: the frame its
// camera was set in is only a guess while nothing moves, and the newest one's list is still empty.
struct SignLists {
    struct { uint64_t frame = ~uint64_t{0}; Signs signs; } last[8];
    void set(uint64_t frame, const Signs& s) { last[frame % 8].frame = frame, last[frame % 8].signs = s; }
    const Signs* of(uint64_t frame) const { return last[frame % 8].frame == frame ? &last[frame % 8].signs : nullptr; }
    // The parts of the picture where a sign waits to be cut out, in this frame or one next to it: nothing there is ever for the eyes as it is.
    static constexpr int kParts = 4 * kSigns;
    int waiting(uint64_t frame, Box out[kParts]) const {
        int n = 0;
        for (const auto& l : last)
            if (l.frame + 2 >= frame && l.frame <= frame + 1 && l.frame != ~uint64_t{0})
                for (int i = 0; i < l.signs.count; ++i) out[n++] = {l.signs.sign[i].from[0], l.signs.sign[i].from[1], l.signs.sign[i].from[2], l.signs.sign[i].from[3]};
        return n;
    }
};

// Where the item bar hangs so that it never covers the player's character: where it is wanted (at the hand, or ahead), and under the feet as it comes near
// them to the side. How far under goes by the gap between the two, not by time: however fast the hand is, the bar is down before it could touch.
struct BarRest {
    static constexpr float kDeg = 0.0174533f, kNear = 12 * kDeg;
    float under = 0, aside = 0;   // the pitch under the feet, which stays while they move a little; how far beside them, when under is too far down
    int side = 0;
    bool fresh = true;
    // want: yaw, pitch of the bar's middle, half: its half size, who: the character by directions, all radians. lowest: no deeper. out: like want.
    // Returned: how much it is under or beside, 0..1.
    float step(const float want[2], const float half[2], const Box& who, float lowest, float dt, float out[2]) {
        const float mid = 0.5f * (who.x0 + who.x1), x = turned(want[0] - mid), clear = half[0] + 0.5f * (who.x1 - who.x0), feet = who.y0 - half[1];
        const float t = std::clamp(1 - (std::fabs(x) - clear) / kNear, 0.0f, 1.0f), near_to = t * t * (3 - 2 * t);
        const float to = feet - 2 * kDeg, slow = std::exchange(fresh, false) ? 1.0f : std::min(6.0f * dt, 1.0f);
        if (slow == 1 || under > feet - kDeg || under < to - 4 * kDeg) under += slow * (to - under);
        const bool deep = to < lowest;   // from high above them the bar is clear of them where it is wanted: not beside then either
        if (!side || std::fabs(x) > clear) side = x < 0 ? -1 : 1;
        aside += slow * ((deep && who.y1 > want[1] - half[1] - 4 * kDeg ? side * std::max(clear + 2 * kDeg - side * x, 0.0f) : 0.0f) - aside);
        out[0] = want[0] + aside, out[1] = deep ? want[1] : want[1] + near_to * (std::min(under, want[1]) - want[1]);
        return near_to;
    }
};

// Which of n pieces are shown when there is room for that many: the one with the greatest lose goes first, of equal ones the last.
inline void keep_pieces(const Panel::Piece* piece, int n, int room, bool* keep) {
    std::fill(keep, keep + n, true);
    for (int gone = 0; gone < n - std::max(room, 0); ++gone) {
        int worst = -1;
        for (int i = 0; i < n; ++i) if (keep[i] && (worst < 0 || piece[i].lose >= piece[worst].lose)) worst = i;
        keep[worst] = false;
    }
}

// A menu stands still. Only when the head has been calm for half a second and has not had it whole before both eyes since it opened, it comes softly to the middle; later
// only when the head rests past its edge. From more than 45 degrees aside it goes out there and comes up again in the middle (shown: 1 all of it). It never follows a head that turns, and waits half a second more after a press.
// off: from the menu to straight ahead, turn: the head's speed, radians a second; used: counts presses; half: half its width, seen: how far aside both eyes see. Returned: its step.
struct MenuSettle {
    float calm = 0;
    uint32_t used_was = 0;
    bool placed = false, comes = false, jumps = false;
    float shown = 1;
    float step(bool opens, float off, float turn, uint32_t used, float half, float seen, float dt) {
        constexpr float kDeg = 0.0174533f, kWait = 0.5f;
        const bool pressed = std::exchange(used_was, used) != used;
        shown = opens ? 1.0f : std::clamp(shown + (jumps ? -dt / 0.12f : dt / 0.2f), 0.0f, 1.0f);
        if (opens || pressed || std::fabs(turn) > 15 * kDeg) return calm = 0, comes = jumps = false, placed &= !opens, 0.0f;
        calm += dt;
        if (calm < kWait) return 0;
        if (!comes && std::fabs(off) <= (placed ? half + 5 * kDeg : std::max(seen - half, 2 * kDeg))) return placed = true, 0.0f;
        if (!comes) jumps = std::fabs(off) > 45 * kDeg;
        if (jumps && shown > 0) return comes = true, placed = false, 0.0f;
        if (std::exchange(jumps, false)) return comes = false, placed = true, off;
        placed = std::fabs(off) < kDeg, comes = !placed;   // begun again if the head turns before it is there
        const float most = 130 * kDeg * dt * std::min((calm - kWait) / 0.2f, 1.0f);
        return comes ? std::clamp(off * std::min(5.0f * dt, 1.0f), -most, most) : 0.0f;
    }
};

// Where the move wheel stands, by direction: beside the character (who; false: there is none to see) when it opens, on the side the player looks to, left when
// that is neither; then it stays there, and comes along only so far that both eyes have all of it. half: the wheel's half size, seen: how far from
// straight ahead both eyes see, aside and up or down; all radians. at: its yaw and pitch, kept by the caller.
struct WheelRest {
    bool open = false;
    void step(const float gaze[2], const float half[2], const Box& who, bool there, const float seen[2], float dt, float at[2]) {
        const bool fresh = !std::exchange(open, true);
        if (fresh) {
            at[0] = gaze[0], at[1] = std::clamp(gaze[1], -0.7f, -0.05f);
            const float x = turned(gaze[0] - 0.5f * (who.x0 + who.x1)), clear = half[0] + 0.5f * (who.x1 - who.x0) + 2 * BarRest::kDeg;
            if (there && std::fabs(x) < clear && at[1] - half[1] < who.y1 && at[1] + half[1] > who.y0) at[0] += (x > 3 * BarRest::kDeg ? clear : -clear) - x;
        }
        for (int i = 0; i < 2; ++i) {
            const float off = i ? at[1] - gaze[1] : turned(at[0] - gaze[0]), room = std::max(seen[i] - half[i], 0.0f);
            at[i] += (fresh ? 1.0f : std::min(10.0f * dt, 1.0f)) * (std::clamp(off, -room, room) - off);
        }
    }
};

// Moves a place in the room round the head, as far away as it was, until it is at most room[0] aside and room[1] up or down from where the head looks. In there it stays.
inline void keep_in_view(const float head[3], const float fwd[3], const float room[2], float at[3]) {
    const float x = at[0] - head[0], y = at[1] - head[1], z = at[2] - head[2], d = std::max(std::sqrt(x * x + y * y + z * z), 0.01f);
    const float gaze[2] = {std::atan2(fwd[0], -fwd[2]), std::asin(std::clamp(fwd[1], -1.0f, 1.0f))}, off[2] = {turned(std::atan2(x, -z) - gaze[0]), std::asin(std::clamp(y / d, -1.0f, 1.0f)) - gaze[1]};
    if (std::fabs(off[0]) <= room[0] && std::fabs(off[1]) <= room[1]) return;
    const float a = gaze[0] + std::clamp(off[0], -room[0], room[0]), b = gaze[1] + std::clamp(off[1], -room[1], room[1]);
    at[0] = head[0] + d * std::cos(b) * std::sin(a), at[1] = head[1] + d * std::sin(b), at[2] = head[2] - d * std::cos(b) * std::cos(a);
}

// The arrow towards a character who is in neither eye's picture (vr::who_away): when it is there, where it hangs, and which way it points.
struct Astray {
    static constexpr float kIn = 1.0f, kOut = 1.08f;   // of outside(): gone at once under kIn, there after kCalm seconds over kOut
    static constexpr double kCalm = 0.8;
    bool on = false;

    // How far a place is from the middle of an eye's picture, 1: at its border, a round one, as the lenses show it. v: from the eye along its right, up and forward; fov: tangents, left, right, down, up.
    static float outside(const float v[3], const float fov[4]) {
        if (v[2] <= 0.01f) return 1e3f;
        const auto part = [&](float t, float lo, float hi) { return (2 * t - lo - hi) / (hi - lo); };
        return std::min(std::hypot(part(v[0] / v[2], fov[0], fov[1]), part(v[1] / v[2], fov[2], fov[3])), 1e3f);
    }
    // least: outside() of the character's nearest part in the eye that sees the most of them. may: nothing else is up, and they are missed.
    bool step(float least, bool may, double now) {
        if (!may || least < (on ? kIn : kOut)) on = false, since_ = -1;
        else if (since_ < 0) since_ = now;
        return on = on || (since_ >= 0 && now - since_ >= kCalm);
    }
    // at: as keep_in_view, `away` from the head; to: one long, from there the way the head has to turn. All in a room, where ahead is -z.
    void point(const float head[3], const float fwd[3], const float room[2], const float who[3], float away, float at[3], float to[3]) {
        const float x = who[0] - head[0], y = who[1] - head[1], z = who[2] - head[2], d = std::max(std::sqrt(x * x + y * y + z * z), 0.01f);
        const float gaze[2] = {std::atan2(fwd[0], -fwd[2]), std::asin(std::clamp(fwd[1], -1.0f, 1.0f))};
        float off[2] = {turned(std::atan2(x, -z) - gaze[0]), std::asin(std::clamp(y / d, -1.0f, 1.0f)) - gaze[1]};
        if (on && std::fabs(off[0]) > 2.6f && off[0] * side_ < 0) off[0] += side_ > 0 ? 6.2831853f : -6.2831853f;   // right behind: it keeps to its side
        side_ = off[0];
        const float in[2] = {std::clamp(off[0], -room[0], room[0]), std::clamp(off[1], -room[1], room[1])}, a = gaze[0] + in[0], b = gaze[1] + in[1];
        float da = (off[0] - in[0]) * std::cos(b), db = off[1] - in[1];
        if (const float l = std::hypot(da, db); l > 1e-4f) da /= l, db /= l;
        else da = off[0] < 0 ? -1.0f : 1.0f, db = 0;
        at[0] = head[0] + away * std::cos(b) * std::sin(a), at[1] = head[1] + away * std::sin(b), at[2] = head[2] - away * std::cos(b) * std::cos(a);
        to[0] = da * std::cos(a) - db * std::sin(b) * std::sin(a), to[1] = db * std::cos(b), to[2] = da * std::sin(a) + db * std::sin(b) * std::cos(a);
    }

private:
    double since_ = -1;
    float side_ = 0;
};

// Where the signs hang, from the head's place, by their distance: the nearest in full at its place, one that would cover it above it and smaller.
struct SignWall {
    struct At { float mid[3], yaw, tilt, half[2]; bool on; };   // Panel::Piece's
    // The size of a pixel of the 1920 x 1080 canvas, radians: as on the panel at 2.5 m, less far away, more close by, always for reading.
    static float pixel(float d) { return 0.0174533f * std::clamp(0.032f * std::sqrt(2.5f / std::max(d, 0.1f)), 0.021f, 0.040f); }
    struct Kept { uint32_t id = 0; bool seen = false; float pitch = 0, scale = 1; } kept[2 * kSigns];   // pitch: off its place, eased

    // place: in the room, metres; out[i] for sign i. dt: seconds since the last call.
    void hang(const Pose& head, const Signs& s, const float (*place)[3], float dt, At* out) {
        struct Seen { int i; float d, yaw, pitch, w, h, order; };
        Seen v[kSigns];
        const float gaze = std::atan2(head.fwd[0], -head.fwd[2]);
        for (Kept& k : kept) k.seen = false;
        for (int i = 0; i < s.count; ++i) {
            const float x = place[i][0] - head.pos[0], y = place[i][1] - head.pos[1], z = place[i][2] - head.pos[2], d = std::max(std::sqrt(x * x + y * y + z * z), 0.01f), px = pixel(d);
            const Sign& g = s.sign[i];
            v[i] = {i, std::max(d, 0.5f), std::atan2(x, -z), std::asin(y / d), (g.from[2] - g.from[0]) * 1920 * px, (g.from[3] - g.from[1]) * 1080 * px, d};
            if (g.over) v[i].pitch += 0.5f * v[i].h;
        }
        std::sort(v, v + s.count, [&](const Seen& a, const Seen& b) { return a.order != b.order ? a.order < b.order : a.i < b.i; });
        Box taken[kSigns];
        for (int n = 0; n < s.count; ++n) {
            const Seen& q = v[n];
            const Sign& g = s.sign[q.i];
            Kept* k = nullptr;
            for (Kept& c : kept) if (c.id == g.id) k = &c;
            const bool fresh = !k;
            for (Kept& c : kept) if (!k && !c.id) k = &c;
            if (!k) { out[q.i].on = false; continue; }   // never: twice as many as signs
            k->id = g.id, k->seen = true;
            float pitch = q.pitch, scale = 1;
            const auto box = [&] { return Box{turned(q.yaw - gaze) - 0.5f * scale * q.w, pitch - 0.5f * scale * q.h, turned(q.yaw - gaze) + 0.5f * scale * q.w, pitch + 0.5f * scale * q.h}; };
            for (int tries = 0; tries < n; ++tries)
                for (int i = 0; i < n; ++i)
                    if (meets(box(), taken[i])) scale = std::min(scale, 0.75f), pitch = taken[i].y1 + 0.5f * scale * q.h + 0.004f;
            taken[n] = box();
            const float ease = fresh ? 1.0f : std::min(9.0f * dt, 1.0f);
            k->pitch += ease * (pitch - q.pitch - k->pitch), k->scale += ease * (scale - k->scale);
            const float a = q.yaw, t = std::clamp(q.pitch + k->pitch, -1.4f, 1.4f), d = q.d, c = std::cos(t);
            out[q.i] = {{head.pos[0] + d * c * std::sin(a), head.pos[1] + d * std::sin(t), head.pos[2] - d * c * std::cos(a)}, a, t, {d * std::tan(0.5f * k->scale * q.w), d * std::tan(0.5f * k->scale * q.h)}, true};
        }
        for (Kept& k : kept) if (!k.seen) k = {};
    }
};
}  // namespace nxrt::vr
