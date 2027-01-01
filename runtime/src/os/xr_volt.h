// SPDX-License-Identifier: GPL-3.0-or-later
// [vr] hand_model: the mood of one controller, as plain logic: what is pressed and what happened in, the numbers of its look out (os_android_hands.cpp draws
// them).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

#include "xr_spirit.h"

namespace nxrt::os::xr {
struct VoltLook {
    float band = .26f, bolt = 0, glint = .9f, wave = .04f;   // the glow's width, cm; its bolts, below 0 none, 1 out; their white; how the glow breathes
    float eyes[3] = {};                 // lid 0..1, slant (+ keen, - worried), glad arcs 0..1
    float meter[2] = {0, .14f};         // the level meter: how lively, its curve
    float col[3] = {.55f, .93f, .80f};  // of the glow
    float gaze[2] = {};                 // right, up: -1..1
    float jag = 0;                      // how the bolts crackle
    float notes = 0;                    // glad: how far its notes have risen, 0..1
    static constexpr int kNumbers = 16, kLid = 4, kGlad = 6, kGaze = 12, kNotes = 15;
};
static_assert(sizeof(VoltLook) == VoltLook::kNumbers * sizeof(float));   // Volt eases them one by one

struct Volt {
    static constexpr double kDrowsy = 20, kAsleep = 60, kGlad = 1.0, kSorry = .8, kStays = .35, kWakes = .55;   // seconds
    struct In {
        Spirit::In is;                 // busy: the hand moves, too
        float stick[2] = {}, trigger = 0;
        bool upper = false, lower = false, system = false, press = false, points = false, far = false;   // far: at something out of reach
        uint32_t vain = 0;             // counts up: a press of this hand did nothing
        int sees = 0;                  // 2: there is something to look at, 1: only the player
        float sees_at[2] = {};         // where, as gaze has it
        int set = 0;                   // films: 1 tired, 2 asleep, whatever it does
    };
    VoltLook look;
    float time = 0;                    // of the breath, 0..2 pi
    uint32_t seed = 0;                 // of the crackle
    const char* mood = "awake";        // for the log

    //                                       band   bolt glint wave   lid  slant glad  meter        colour             gaze   jag
    static constexpr VoltLook kRest    = {}, kHalf = {.33f, .42f, 1, .04f, {.24f, .55f, 0}, {.13f, .16f}, {.79f, .44f, .72f}, {}, 0},
                              kFull    = {.42f, 1, 1, .04f, {.40f, 1, 0}, {.34f, .17f}, {.90f, .25f, .24f}, {}, 0},
                              kGladly  = {.26f, 0, 1, .04f, {0, 0, 1}, {.45f, .25f}, {.55f, .93f, .80f}, {}, 0},
                              kWorried = {.14f, -.18f, .4f, .04f, {.22f, -.85f, 0}, {0, -.13f}, {.44f, .62f, .66f}, {0, .5f}, 0},
                              kTired   = {.16f, -.12f, .5f, .04f, {.57f, -.5f, 0}, {0, .06f}, {.40f, .68f, .74f}, {}, 0},
                              kSleeps  = {.06f, -.31f, 0, .1f, {1, 0, 0}, {0, .05f}, {.42f, .52f, .56f}, {}, 0},
                              kWaking  = {.46f, .75f, 1, .04f, {0, -.35f, 0}, {.20f, .02f}, {.55f, .93f, .80f}, {}, .8f};   // startled

    const VoltLook& step(const In& in, double now, float dt, bool left) {
        dt = std::clamp(dt, 0.f, .1f);
        int face = mood_.step(in.is, now, left, kDrowsy, kAsleep) & 7;
        if (in.set) face = in.set > 1 ? Spirit::Asleep : Spirit::Drowsy;
        const int was = std::exchange(face_, face);
        if (face == Spirit::Happy && was != Spirit::Happy) glad_at_ = now;
        if (std::exchange(vain_, in.vain) != in.vain || (face == Spirit::No && was != Spirit::No)) sorry_at_ = now, glad_at_ = -10;
        if (was == Spirit::Asleep && face != Spirit::Asleep) wake_at_ = now, glad_at_ = now + kWakes;                  // startled, then glad
        const int button = in.upper ? 1 : in.lower ? 2 : in.system ? 3 : in.press ? 4 : 0;
        if (button) button_ = button, button_at_ = now;
        far_ = in.far ? far_ + dt : 0;                                                          // a hand that only sweeps past something far is not worried
        pull_ += (std::clamp(in.trigger, 0.f, 1.f) - pull_) * (1 - std::exp(-dt * (in.trigger > pull_ ? 50.f : 7.5f)));

        mood = face == Spirit::Asleep ? "asleep" : now - wake_at_ < kWakes ? "waking" : now >= glad_at_ && now - glad_at_ < kGlad ? "glad" : now - sorry_at_ < kSorry ? "refused" : face == Spirit::Drowsy ? "drowsy" : face == Spirit::Blink ? mood : "awake";
        const double glad = now - glad_at_, woken = now - wake_at_;
        const bool laughs = glad >= 0 && glad < kGlad;
        VoltLook to = kRest;
        float rate = 25;                                                                        // three of these are the time to get there: 120 ms
        const bool acts = button || pull_ > .05f;
        if (face == Spirit::Asleep) {
            to = kSleeps, rate = 2;
            const float b = std::sin(time);
            to.band += .015f * b;
        } else if (laughs) {
            to = kGladly, rate = 37;
            const float c = std::exp(-4.5f * static_cast<float>(glad));
            to.jag = c > .05f ? c : 0, to.bolt = .55f * c, to.band += .12f * c;
        } else if (pull_ > .02f) mix(to, pull_ < .5f ? kRest : kHalf, pull_ < .5f ? kHalf : kFull, pull_ < .5f ? 2 * pull_ : 2 * pull_ - 1), rate = 50;
        else if (now - sorry_at_ < kSorry || far_ > .25f) {
            to = kWorried, rate = 12, to.gaze[0] = .55f * static_cast<float>(std::sin(now * 6.2831853));
        } else if (woken < kWakes && !acts) {
            to = kWaking, rate = 45;
        } else if (face == Spirit::Drowsy) to = kTired, rate = 3.3f;
        if (now >= spark_next_) {                                                               // a spark now and then, never while it is at work
            if (spark_next_ > 0 && face == Spirit::Open && !acts && !in.points && !laughs) spark_at_ = now;
            spark_seed_ = spark_seed_ * 1664525u + (left ? 1013904223u : 12345u);
            spark_next_ = now + 10 + 20 * static_cast<double>(spark_seed_ >> 8) / 16777216.0;
        }
        if (const float c = std::exp(-7 * static_cast<float>(now - spark_at_)); c > .04f && face != Spirit::Asleep) to.bolt += .42f * c, to.jag = std::max(to.jag, .7f * c), to.band += .05f * c, rate = std::max(rate, 45.f);
        if (button) to.band = std::max(to.band, .30f), to.meter[0] = std::max(to.meter[0], .1f), rate = std::max(rate, 60.f);
        if (face != Spirit::Asleep && !laughs && woken >= kWakes) {
            constexpr float kTo[5][2] = {{}, {-.8f, -.8f}, {.15f, -1}, {1, -1}, {.9f, -.7f}};   // of the right hand
            const float side = left ? -1.f : 1.f;
            if (now - button_at_ < kStays) to.gaze[0] = side * kTo[button_][0], to.gaze[1] = kTo[button_][1];
            else if (std::hypot(in.stick[0], in.stick[1]) > .3f) to.gaze[0] = in.stick[0], to.gaze[1] = in.stick[1];
            else if (in.sees > 1) to.gaze[0] = in.sees_at[0], to.gaze[1] = in.sees_at[1];
            else if (in.points && far_ <= .25f) to.gaze[1] = .9f;                               // along the hand
            else if (face == Spirit::Open && !acts && far_ <= .25f) {                           // at rest it looks at the player, and about now and then, the hands not together
                if (in.sees) to.gaze[0] = in.sees_at[0], to.gaze[1] = in.sees_at[1];
                const double t = std::fmod(now, left ? 11.3 : 9.1);
                if (t > 1 && t < 2.3) to.gaze[0] = -1, to.gaze[1] = .7f;
                else if (t > 3.6 && t < 4.7) to.gaze[0] = .9f, to.gaze[1] = .3f;
            }
        }
        const bool turns = std::fabs(to.eyes[2] - look.eyes[2]) > .5f && face != Spirit::Asleep;   // open eyes and glad arcs change places behind the lid
        if (face == Spirit::Blink) to.eyes[0] = .95f;
        if (turns && look.eyes[0] > .8f) look.eyes[2] = to.eyes[2];
        else if (turns) to.eyes[0] = 1;

        const int steps = std::max(static_cast<int>(std::ceil(dt / .012f)), 1);   // a long frame takes several
        const float h = dt / static_cast<float>(steps);
        for (int s = 0; s < steps; ++s)
            for (int i = 0; i < VoltLook::kNumbers; ++i) {
                float& x = at(look, i);
                if (i == VoltLook::kNotes) continue;
                if (i == VoltLook::kGlad) { if (face == Spirit::Asleep && look.eyes[0] > .8f) x = 0; continue; }
                if (i == 1 && rate >= 25) {   // the bolts, one overshoot of 13 percent
                    speed_ += (410 * (at(to, i) - x) - 22 * speed_) * h, x += speed_ * h;
                    continue;
                }
                if (i == 1) speed_ = 0;
                const bool lid = i == VoltLook::kLid && rate >= 6;
                x += (at(to, i) - x) * (1 - std::exp(-h * (lid ? 45.f : i == VoltLook::kGaze || i == VoltLook::kGaze + 1 ? 43.f : rate)));
            }
        look.notes = laughs ? static_cast<float>(glad / kGlad) : 0;
        time = std::fmod(time + dt * (face == Spirit::Asleep ? 1.57f : 1.6f + 3 * pull_), 6.2831853f);
        seed = look.jag > .05f ? static_cast<uint32_t>(std::fmod(now, 1000.) * 12) : 0;
        return look;
    }

private:
    static float& at(VoltLook& l, int i) { return reinterpret_cast<float*>(&l)[i]; }
    static float at(const VoltLook& l, int i) { return reinterpret_cast<const float*>(&l)[i]; }
    static void mix(VoltLook& out, const VoltLook& a, const VoltLook& b, float k) { for (int i = 0; i < VoltLook::kNumbers; ++i) at(out, i) = at(a, i) + (at(b, i) - at(a, i)) * k; }
    Spirit mood_;
    int face_ = Spirit::Open, button_ = 0;
    uint32_t vain_ = 0, spark_seed_ = 7;
    double spark_at_ = -10, spark_next_ = 0;
    double glad_at_ = -10, sorry_at_ = -10, wake_at_ = -10, button_at_ = -10;
    float pull_ = 0, far_ = 0, speed_ = 0;
};
// What hangs loose at a hand: a light part's tip swings after every move (4.5 times a second, dying away), the glow stays a little behind. Centimetres, in the hand's frame.
struct Loose {
    float bend[3] = {}, lag[3] = {};
    void step(const float tip[3], const float mid[3], const float into[3][3], float dt) {   // where both are in the room, cm; into: the rows that take the room to the hand
        const bool first = !known_ || dt <= 0 || dt > .1f;
        known_ = true;
        float a[3] = {}, v[3] = {};
        for (int i = 0; i < 3; ++i) {
            const float t = first ? 0.f : (tip[i] - tip_[i]) / dt, m = first ? 0.f : (mid[i] - mid_[i]) / dt, k = 1 - std::exp(-40 * dt);
            tip_[i] = tip[i], mid_[i] = mid[i];
            if (first) { fast_[i] = pace_[i] = push_[i] = bend[i] = lag[i] = 0; continue; }
            const float was = fast_[i];
            fast_[i] += (t - fast_[i]) * k, pace_[i] += (m - pace_[i]) * k, a[i] = (fast_[i] - was) / dt, v[i] = pace_[i];
        }
        if (first) return;
        float l[3], len = 0;
        for (int i = 0; i < 3; ++i) l[i] = -.0035f * (into[i][0] * v[0] + into[i][1] * v[1] + into[i][2] * v[2]), len += l[i] * l[i];
        len = std::min(1.f, .15f / std::max(std::sqrt(len), 1e-6f));
        constexpr float w = 28.27f, h = .25f;
        for (int i = 0; i < 3; ++i) {
            lag[i] += (l[i] * len - lag[i]) * (1 - std::exp(-14 * dt));
            const float pull = .55f * (into[i][0] * a[0] + into[i][1] * a[1] + into[i][2] * a[2]);
            for (int s = 0; s < 4; ++s) push_[i] += (-w * w * bend[i] - 2 * .22f * w * push_[i] - pull) * h * dt, bend[i] = std::clamp(bend[i] + push_[i] * h * dt, -.7f, .7f);
        }
    }

private:
    bool known_ = false;
    float tip_[3] = {}, mid_[3] = {}, fast_[3] = {}, pace_[3] = {}, push_[3] = {};
};
}  // namespace nxrt::os::xr
