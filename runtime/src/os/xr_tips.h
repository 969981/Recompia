// SPDX-License-Identifier: GPL-3.0-or-later
// When the headset explains something, as plain logic, no OpenXR and no SDL (xr_guide.cpp shows it, VrGuide.kt draws it): the sheet of
// all buttons, the labels at a controller one looks at, and the one line to do.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace nxrt::os::xr {

// The sheet: the menu button held opens it, let go it stays. That button or the one that goes back closes it. Until then no press is the
// game's, and none of the presses that open or close it is.
struct Sheet {
    enum Page { None, Buttons, Settings, Loading };   // Loading: shown by itself, never opened here
    static constexpr uint64_t kHoldNs = 300'000'000, kDropNs = 500'000'000;
    int page = None;
    bool tapped = false;   // the menu button was tapped now: that is the game's own menu
    // In the bag the game's button throws the whole stack away without asking. There a tap goes back, and only a long press begun there is the game's.
    bool closes = false, drops = false;

    // used: something else was pressed with the menu button, a combination. may: there is something to open.
    void step(bool menu, bool back, bool used, bool may, uint64_t now, bool bag = false) {
        const bool pressed = menu && !menu_, let_go = !menu && menu_, left = back && !back_;
        menu_ = menu, back_ = back, tapped = closes = drops = false;
        if (page != None) {
            if (pressed) page = None, over_ = true;
            else if (left) page = page == Settings ? Buttons : None;
            return;
        }
        if (pressed) since_ = now, over_ = false, bag_ = bag;
        over_ |= used;
        if (bag_ || bag) {
            if (menu && !over_ && now - since_ >= kDropNs) over_ = true, drops = bag_ && bag;
            closes = let_go && !over_ && bag;
            return;
        }
        if (menu && !over_ && now - since_ >= kHoldNs) {
            over_ = true;   // a long press is no tap, with nothing to open neither
            if (may) page = Buttons;
        }
        tapped = let_go && !over_;
    }

private:
    bool menu_ = false, back_ = false, over_ = true, bag_ = false;   // bag_: the press began in the bag
    uint64_t since_ = 0;
};

// Another page came up under the beam: what it happens to rest on there is no choice until the beam has left it once, or a moment later.
struct Turned {
    void turn(int tile, double now) { on_ = tile, at_ = now; }
    bool free(int tile, double now) {   // in every frame
        if (tile != on_) at_ = -1e9;
        return now - at_ >= 0.4;
    }

private:
    int on_ = 0;
    double at_ = -1e9;
};

// The player looks at a controller held up before the eyes: its labels are shown at it.
struct Glance {
    bool on = false;
    // away: metres from the eyes; ahead: the cosine of how far it is from the middle of the view; busy: the hand does something
    bool step(float away, float ahead, bool busy, double now) {
        const bool seen = !busy && (on ? away < 0.55f && ahead > 0.87f : away < 0.45f && ahead > 0.94f);
        if (!seen || !std::exchange(seen_, seen)) since_ = now;
        seen_ = seen;
        return on = seen && (on || now - since_ >= 0.4);
    }

private:
    bool seen_ = false;
    double since_ = 0;
};

// The one line to do: first the steps of the first minutes, then each hint when its moment comes. A line is over once the player did it (a
// hint: twice, whether it was shown or not), steps aside when nothing happens, and never comes in a menu or a talk.
struct Lessons {
    enum Line { Walk, Jump, Take, Place, Help, kSteps, Look = kSteps, World, Side, Higher, Talk, Eat, Full, View, PutDown, Fly, Back, Auto, kLines,   // VrGuide.kt LINES
                Bag = kLines, All, kCounts };         // the two halves of Help, counted alone
    enum Mode { Learned, Always, Never };             // [vr] hints as nxrt/vr.h Opt::Hints has it
    static constexpr uint64_t kAll = (uint64_t{1} << 2 * kCounts) - 1;   // every line done as often as it can be
    // Its place in `done`, which is saved: the later lines come after what was counted before them.
    static constexpr int slot(int l) { return l <= View ? l : l >= kLines ? l - kLines + View + 1 : l + 2; }
    struct In {
        int view = 0, mode = Learned;    // vr::View
        bool play = false;               // in the world, nothing of the game's own over it, a controller is awake, the sheet is not up
        float walk = 0, turn = 0;        // how far the two sticks are pushed, 0..1
        float up = 0;                    // the camera stick up or down, 0..1, 0 while it is more to a side
        bool near_one = false;           // somebody to talk to is near
        bool talk = false, menu = false; // a talk, one of the game's menus is up
        bool jump = false, bag = false, help = false;   // the buttons held; the sheet or the labels at a hand are shown
        bool build = false, holds = false;   // blocks are for pointing at; a thing to place is held
        bool food = false, eats = false, pull = false;     // a thing that cannot be placed is held; and it can be eaten; the trigger of the hand that acts
        uint32_t grabbed = 0, turned = 0, took = 0, put = 0, full = 0, stood = 0;   // counters (vr::Did, vr::Aim, vr::table_puts)
        bool placing = false;            // the Table is still to be put down
        bool fly = false;                // The walking hand's grip flies
        uint32_t flown = 0, behind = 0, returned = 0;   // vr::Did
        bool away = false;               // vr::who_away
    };
    uint64_t done = 0;     // how often each line was done, two bits each, 2 at most
    int show = -1;         // the line that is up
    bool ticked = false;   // and it was just done

    int times(int l) const { return static_cast<int>(done >> 2 * slot(l) & 3); }

    // True: `done` has changed.
    bool step(const In& in, double now) {
        const double dt = std::clamp(now - last_, 0.0, 0.1);
        const In was = first_ ? in : was_;
        if (first_ || in.view != was.view) entered_ = now;
        if (first_) quiet_ = now;
        first_ = false, last_ = now, was_ = in;
        if (in.play) played_ += dt;
        if (in.bag && !was.bag) bag_ = now;
        if (in.full != was.full) full_ = now;
        walk_ += in.play && in.walk > 0.5f ? dt : 0;
        turn_ = in.play && in.turn > 0.5f ? turn_ + dt : 0;
        up_ = in.play && in.up > 0.5f ? up_ + dt : 0;
        const bool opened = in.menu && !was.menu && now - bag_ < 2;
        const bool looked = turn_ > 0.25 && turn_ - dt <= 0.25;
        if (in.eats && in.pull && !was.pull) bite_ = now;
        bool did[kCounts] = {};
        did[Walk] = walk_ > 1.5, did[Talk] = in.talk && !was.talk, did[Jump] = in.play && in.jump && !was.jump, did[Bag] = opened;
        did[All] = in.help && !was.help, did[Look] = looked, did[World] = in.grabbed != was.grabbed, did[Side] = in.turned != was.turned, did[Higher] = in.view == 1 && up_ > 0.25 && up_ - dt <= 0.25;
        did[Eat] = was.eats && !in.food, did[Take] = in.took != was.took, did[Place] = in.put != was.put, did[PutDown] = in.stood != was.stood, did[Fly] = in.flown != was.flown, did[Back] = in.behind != was.behind;
        did[Full] = opened && now - full_ < 10, did[View] = in.view != was.view;
        did[Help] = !times(Help) && (did[Bag] || times(Bag)) && (did[All] || times(All));
        const uint64_t before = done;
        for (int l = 0; l < kCounts; ++l)
            if (did[l] && times(l) < 2) done += uint64_t{1} << 2 * slot(l);
        if (show >= 0 && !ticked && did[show]) ticked = true, since_ = now;

        // The view came back to the character and will not again: how to fly, how to come back, where to have it follow; told in two visits. And when they are away, how to come back
        if (in.returned != was.returned && (in.mode == Always || times(Auto) < 2)) back_ = now;
        if (!in.play || in.near_one) back_ += dt, away_ += dt;
        if (in.away && !was.away) away_ = now;
        const double told = now - back_;
        const int tour = told < 5 && in.fly ? Fly : told < 10 ? Back : told < 16 ? Auto : -1;
        const int about = !in.play || in.near_one || in.mode == Never || in.view != 1 ? -1 : tour >= 0 ? tour : in.away && now - away_ < 6 && (in.mode == Always || times(Back) < 2) ? Back : -1;
        if (show == Auto && told >= 16 && times(Auto) < 2) done += uint64_t{1} << 2 * slot(Auto);
        if (about >= 0) {
            if (show != about) show = about, ticked = false, since_ = now;
            return done != before;
        }
        if (show == Back || show == Auto) hide(now);

        if (!in.play || (in.mode == Never && !ticked)) {
            if (show >= 0) hide(now);
            if (!in.play) quiet_ = now;   // a moment of peace after a menu
            return done != before;
        }
        for (const int l : {static_cast<int>(PutDown), static_cast<int>(Full), static_cast<int>(Eat)})   // the player has just run into it
            if (show != l && !ticked && now >= rest_[l] && due(l, in, now)) show = l, since_ = now;
        if (show >= 0) {
            if (ticked ? now - since_ > 1.3 : now - since_ > 20 && show != PutDown) {   // that one stays until the model stands
                if (!ticked) {
                    rest_[show] = now + (show < kSteps ? 40 : 120);
                    if (show < kSteps && ++aside_[show] == 2) done |= 2u << 2 * show, done &= ~(1u << 2 * show);   // not wanted: it stays away
                }
                hide(now);
            } else if (!ticked && now - since_ > 1.5 && !due(show, in, now)) hide(now);
            return done != before;
        }
        if (now - quiet_ < 2) return done != before;
        for (int i = 0; i < kLines && show < 0; ++i) {
            const int l = i < kSteps ? i : i < kSteps + kLines - PutDown ? i - kSteps + PutDown : i - (kLines - PutDown);   // what one does before how one looks at it
            if (i == kSteps && !(times(Walk) && times(Jump) && times(Help))) break;   // the steps first; taking and placing need something to take
            if (now >= rest_[l] && due(l, in, now)) show = l, ticked = false, since_ = now;
        }
        return done != before;
    }

    void again() { *this = Lessons{}; }

private:
    bool due(int l, const In& in, double now) const {
        if (l < kSteps ? times(l) > 0 : l != Eat && in.mode != Always && times(l) > 1) return false;   // why the trigger does nothing is told every time
        if (in.holds && l != Place && l != Full && l != PutDown) return false;   // with a block in the hand only what one does with it
        const bool stage = in.view == 1, table = in.view == 4;
        switch (l) {
            case Talk: return in.near_one;
            case Look: return !stage && !table;   // there the stick goes round the character, Side; on the Table it does nothing
            case World: return (stage || (table && !in.placing)) && now - entered_ > 3;
            case Side: return stage && now - entered_ > 20;
            case Higher: return stage && now - entered_ > 45;
            case Take: return in.build && !in.holds && !in.food;
            case Eat: return in.eats && now - bite_ < 4;
            case Place: return in.holds;
            case Full: return now - full_ < 8;
            case View: return played_ > 180;
            case PutDown: return in.placing;
            case Back: case Auto: return false;   // step has them
            case Fly: return stage && in.fly && times(World) > 0 && now - entered_ > 40;   // one way to move the view after the other
            default: return true;
        }
    }
    void hide(double now) {
        show = -1, ticked = false, quiet_ = now;
    }

    In was_;
    bool first_ = true;
    double last_ = 0, entered_ = 0, quiet_ = 0, since_ = 0, played_ = 0, bag_ = -1e9, full_ = -1e9, bite_ = -1e9, walk_ = 0, turn_ = 0, up_ = 0, back_ = -1e9, away_ = -1e9;
    double rest_[kCounts] = {};
    int aside_[kCounts] = {};
};

// The headset's runtime refuses calls: how long already, in a row, and whether it says something new. {} starts again.
struct Refused {
    int last = 0;
    uint64_t since = 0;   // ms
    bool news(int error, uint64_t now) {
        if (!last) since = now;
        return std::exchange(last, error) != error;
    }
    bool too_long(uint64_t now) const { return last && now - since >= 3000; }
};

// The controllers that do not answer: bit 0 the left one, bit 1 the right one, each once it has been silent for a while.
struct Asleep {
    static constexpr uint64_t kAfterNs = 3'000'000'000;
    int who = 0;
    // off: nothing to tell, another gamepad is played or the headset's own menu has the controllers; the while begins anew after it
    int step(bool off, bool left, bool right, uint64_t now) {
        const bool here[2] = {left, right};
        who = 0;
        for (int h = 0; h < 2; ++h) {
            if (off || here[h] || !since_[h]) since_[h] = now;
            who |= now - since_[h] > kAfterNs ? 1 << h : 0;
        }
        return who;
    }

private:
    uint64_t since_[2] = {};
};

// Something that is placed ahead of the player and then stands still, until they have turned or gone well away from it for a while.
struct Still {
    bool placed = false;
    float yaw = 0, pos[3] = {};
    // for_good: it stays wherever the player goes
    void step(float head_yaw, const float head[3], bool for_good, double now) {
        const float off = std::fabs(std::remainder(head_yaw - yaw, 6.2831853f));
        const bool lost = off > 0.8f || std::hypot(head[0] - pos[0], head[1] - pos[1], head[2] - pos[2]) > 0.5f;
        if (!lost || for_good) lost_ = now;
        if (placed && now - lost_ < 0.8) return;
        placed = true, yaw = head_yaw, lost_ = now;
        std::copy(head, head + 3, pos);
    }

private:
    double lost_ = 0;
};

}  // namespace nxrt::os::xr
