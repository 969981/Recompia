// SPDX-License-Identifier: GPL-3.0-or-later
// What the buttons of the headset's controllers are to the game: one table for every view and everything the player can be doing, and what became
// of each press for the log. Plain logic, no OpenXR (xr_pad.h Pad::poll).
//
// Before the table, never in it: both grips together (nxrt/vr_room.h Grab), the menu button as a shift, both sticks pressed, the camera stick
// pressed and pushed, a trigger the pointer took.
//
// kMap is the table; what set() is given changes it, or starts from nothing with the word "old" first (each input the game's own button). Sections with ';'
// between them, each "where: input=button ...". where: a view (screen stage third first table), a doing (walk, point: a block that can be taken is pointed
// at, hold: a thing to place is in the hand, wherever it points, food: another thing, water: it surfs, or the game offers it to; wheel, menu, talk; play: all
// but menu and talk), or "view.doing";
// nothing: play in every view. Later sections win. b=r+b: one press, two buttons of the game. b=r+b>r>r+b: on the ground, in the air, in a glide.
// input=short/long: the second for a press held longer than kLong; the first then comes as it is let go. none: nothing; tick: nothing, and the hand says so.
// In menus and talks A is always A and B always B. By role: the letters and L, R are those of right-handed players.
//   old                    each its own
//   ltrig=r                the left trigger jumps as well
//
// A second press that comes sooner than kWings after the jump is passed on then: the game takes one 0.2 to 0.3 s after it, none at 0.1, held or not.
//
// The game runs from a press of the walking stick on until that stick is let go, but only when it already walks as the press comes. So one that came at
// most kRunsLate before the walk, or is still held, is given again kRunsAfter into it.
//
// The game's wheel of moves lives as long as L is down, and the letting go takes what is chosen; its thumb is then on the button and not on the stick beside it. So
// a long press that is L keeps L down after it is let go: a stick pushed and let go chooses, A too, B or the button again closes the wheel as it was.
// Who chooses with the other stick while the button is held ends it by letting go, as on the console.
//
// What the table leaves out by itself: what is down as a panel comes up or goes away, until it is let go (but for the button that holds the wheel open);
// after the last thing of a stack the button that placed it, until a press was swallowed and it had a rest; a grip that takes, where there is nothing to take.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <string_view>

namespace nxrt::os::xr {

struct Buttons {
    enum In { A, B, X, Y, LStick, RStick, LTrig, RTrig, LGrip, RGrip, Menu, kIns };
    enum Doing { Walk, Point, Hold, OnMenu, Talk, Wheel, Food, Water, kDoings };
    static constexpr int kViews = 5, kOuts = 16;   // outs: bit by bit the console's own order
    static constexpr double kLong = 0.3, kFinds = 0.15, kGlides = 0.5, kWings = 0.23, kPlaced = 1.5, kRest = 1, kRunsLate = 1, kRunsAfter = 0.3, kChosen = 0.12, kCloses = 0.2, kOpens = 1;
    static constexpr const char* kMap =
        "b=r+b>r>r+b y=zl/l rgrip=y lgrip=tick ltrig=none/zl;"
        "hold: b=r y=b/l rtrig=a lgrip=left/none;"
        "food: b=r y=b/l rtrig=tick;"
        "water: b=b;"
        "wheel: b=b y=none ltrig=zl rgrip=none lgrip=none";
    static constexpr uint32_t kA = 1, kTakes = 1u << 3, kWheel = 1u << 6, kB = 1u << 1;   // Y, L, B
    static constexpr const char* kInNames[kIns] = {"a", "b", "x", "y", "lstick", "rstick", "ltrig", "rtrig", "lgrip", "rgrip", "menu"};
    static constexpr const char* kOutNames[kOuts + 2] = {"a", "b", "x", "y", "l3", "r3", "l", "r", "zl", "zr", "plus", "minus", "left", "up", "right", "down", "none", "tick"};
    static constexpr const char* kViewNames[kViews] = {"screen", "stage", "third", "first", "table"};
    static constexpr const char* kDoingNames[kDoings] = {"walk", "point", "hold", "menu", "talk", "wheel", "food", "water"};
    struct To {
        uint16_t brief = 0, lasting = 0;   // the game's buttons, as bits
        bool two = false;                  // short and long; else `brief` for as long as it is held
        bool ticks = false;
        uint16_t first = 0, later = 0;     // in the air, in a glide
        bool counts = false;
        bool operator==(const To&) const = default;
    };
    static constexpr int kGame[kIns] = {0, 1, 2, 3, 4, 5, 8, 9, 6, 7, 10};   // each its own

    To to[kViews][kDoings][kIns];
    To now[kIns];   // what a press is, from its start to its end
    uint32_t empty = 0;   // in this step: the inputs whose press did nothing, and their hand should say so
    struct Around {
        bool offers = true;       // there is something to pick up, under the hand or by the game's own prompt
        bool air = false, glides = false;
        bool walks = false;       // the walking stick is pushed
        float push = 0;           // the stick that is pushed most, 0..1
        uint32_t blank = 0;       // inputs: a press that begins now does not count
        uint32_t ended = 0;       // inputs: the press is over and was none
    };

    Buttons() { reset(), std::fill(placed_, placed_ + kIns, -1e9); }   // each its own; set() lays the map over it
    void reset() {
        for (auto& v : to)
            for (auto& d : v)
                for (int i = 0; i < kIns; ++i) d[i] = {static_cast<uint16_t>(1u << kGame[i])};
    }

    // False: `text` is wrong at `bad`, and the table is as it was.
    bool set(std::string_view text, std::string* bad = nullptr, bool raw = false) {
        Buttons b;
        if (const std::string_view w = word(text); w == "old") text.remove_prefix(static_cast<size_t>(w.data() + w.size() - text.data()));
        else if (!raw) b.set(kMap, nullptr, true);
        const auto fail = [&](std::string_view at) { return bad ? void(*bad = at) : void(), false; };
        for (; !text.empty(); text.remove_prefix(std::min(text.find(';'), text.size() - 1) + 1)) {
            std::string_view part = text.substr(0, text.find(';'));
            unsigned views = (1u << kViews) - 1, doings = 1u << Walk | 1u << Point | 1u << Hold | 1u << Wheel | 1u << Food | 1u << Water;
            if (const size_t colon = part.find(':'); colon != part.npos) {
                const std::string_view where = word(part.substr(0, colon));
                part.remove_prefix(colon + 1);
                const size_t dot = where.find('.');
                std::string_view doing = dot == where.npos ? where : where.substr(dot + 1);
                if (const int v = find(kViewNames, where.substr(0, dot)); v >= 0) views = 1u << v, doing = dot == where.npos ? "play" : doing;
                else if (dot != where.npos) return fail(where);
                if (const int d = find(kDoingNames, doing); d >= 0) doings = 1u << d;
                else if (doing != "play") return fail(where);
            }
            for (std::string_view w; !(w = word(part)).empty();) {
                part.remove_prefix(static_cast<size_t>(w.data() + w.size() - part.data()));
                const size_t eq = w.find('=');
                const int in = eq == w.npos ? -1 : find(kInNames, w.substr(0, eq));
                To is;
                const std::string_view what = eq == w.npos ? w : w.substr(eq + 1);
                const size_t slash = what.find('/'), air = what.find('>');
                is.two = slash != w.npos, is.counts = air != w.npos;
                bool ok = in >= 0 && !(is.two && is.counts);
                if (is.counts) {
                    const std::string_view rest = what.substr(air + 1);
                    const size_t then = rest.find('>');
                    ok = ok && then != rest.npos && outs(what.substr(0, air), is.brief) && outs(rest.substr(0, then), is.first) && outs(rest.substr(then + 1), is.later);
                } else if (what == "tick") is.ticks = true;
                else ok = ok && outs(what.substr(0, slash), is.brief) && (!is.two || outs(what.substr(slash + 1), is.lasting));
                if (!ok) return fail(w);
                for (int v = 0; v < kViews; ++v)
                    for (int d = 0; d < kDoings; ++d)
                        if (views >> v & 1 && doings >> d & 1 && !((d == OnMenu || d == Talk) && (in == A || in == B))) b.to[v][d][in] = is;
            }
        }
        std::copy(&b.to[0][0][0], &b.to[0][0][0] + kViews * kDoings * kIns, &to[0][0][0]);
        return true;
    }

    // The game's buttons, as bits. down: the inputs now, as bits.
    uint32_t step(uint32_t down, int view, int doing, double t, const Around& a) {
        uint32_t out = 0;
        if (view < 0 || view >= kViews) view = 0;
        const bool screen = doing == OnMenu;
        wheel_ = wheel(doing);
        if (wheel_) doing = Wheel;
        uint32_t stays = keep_wheel(down, screen, t, a.push);
        if (const uint32_t grip = 1u << RGrip; !wheel_ || !(down & grip) || a.ended & grip) fresh_ = false;
        else if (!(was_ & grip) && seen_) fresh_ = true;
        else if (seen_ && !fresh_) dropped_ |= grip;   // held since before the wheel: it is nothing in there
        const bool panel = doing == OnMenu || doing == Talk;
        if (panel != panel_) dropped_ = down | was_, waits_ = 0;
        dropped_ |= a.ended & (down | was_), waits_ &= ~a.ended;
        const uint32_t dropped = dropped_;
        panel_ = panel, dropped_ &= down, empty = 0;
        if (a.glides && !glides_) flown_ = t;
        glides_ = a.glides;
        if (doing == Hold || doing == Food) dead_ = 0;
        for (int i = 0; i < kIns; ++i) {
            const uint32_t bit = 1u << i;
            const bool on = down & bit, was = was_ & bit;
            if (held_ == Hold && (doing == Walk || doing == Point || doing == Water) && t - placed_[i] < kPlaced && !(to[view][doing][i].brief & kA)) dead_ |= bit, swallowed_ &= ~bit;
            if (!on && was) opened_[i] = t;
            if (on && !was) {
                now[i] = to[view][doing][i], since_[i] = t;
                if (now[i].counts && doing != Water && !a.glides && t - jumped_ < kWings) late_ = jumped_ + kWings, late_bits_ = now[i].first, flown_ = late_, now[i].brief = 0;
                else if (now[i].counts) {
                    if (!a.air && !a.glides) jumped_ = t;
                    if (a.air || a.glides) now[i].brief = t - flown_ < kGlides ? uint16_t{0} : a.glides ? now[i].later : now[i].first;   // it takes 0.4 s to change into the one that glides
                    if (a.air && now[i].brief) flown_ = t;
                }
                if (dead_ & bit) {
                    if (swallowed_ & bit && t - opened_[i] >= kRest) dead_ &= ~bit;
                    else swallowed_ |= bit;
                }
                if ((dead_ | a.blank) & bit) dropped_ |= bit, empty |= bit;
                else if ((i == LGrip || i == RGrip) && now[i].brief == kTakes && !panel) waits_ |= bit;
                empty |= now[i].ticks ? bit : 0;
            }
            if (waits_ & bit) {   // it may already be open again: a slow game answers late
                if (a.offers) {
                    waits_ &= ~bit;
                    if (!on) out |= now[i].brief;
                } else if (t - since_[i] >= kFinds) waits_ &= ~bit, dropped_ |= on ? bit : 0, empty |= bit;   // a fist drawn over the world picks nothing up later
                if (!a.offers) continue;
            }
            if ((dropped | dropped_) & bit) continue;
            const bool lasts = t - since_[i] >= kLong;
            if (on) out |= !now[i].two ? now[i].brief : lasts ? now[i].lasting : 0;
            else if (was && now[i].two && !lasts) out |= now[i].brief;
            else if (was && now[i].two && now[i].lasting & kWheel && wheel_ && !chose_) stays_ = i, stays_at_ = t, out |= kWheel;
            if (on && doing == Hold && now[i].brief & kA) placed_[i] = t;
        }
        if (panel || wheel_ || a.ended >> LStick & 1) early_ = walked_ = -1e9;
        else if (!a.walks) {
            walked_ = -1e9;
            if ((down & ~dropped_) >> LStick & 1) early_ = t;
        } else {
            if (walked_ < 0) walked_ = t;
            if (walked_ - early_ > kRunsLate) early_ = -1e9;
            if (t >= walked_ + kRunsAfter + 0.1) early_ = -1e9;   // given
            else if (early_ > -1e9 && t >= walked_ + kRunsAfter) out |= to[view][doing][LStick].brief;
            else if (early_ > -1e9) out &= ~uint32_t{to[view][doing][LStick].brief};   // still held from before: up first, so that it is a new press
        }
        if (panel || doing == Hold || doing == Food) late_ = -1e9;
        if (t >= late_ && t < late_ + 0.1) out |= late_bits_;
        was_ = down, held_ = doing;
        return last_ = out | stays;
    }
    uint32_t step(uint32_t down, int view, int doing, double t) { return step(down, view, doing, t, Around{}); }

    // L is held from the play on: the wheel is open, whatever screen the game makes of it.
    bool wheel(int doing) const { return doing != Talk && last_ & kWheel && (wheel_ || !panel_); }

    // Whether an input is one of these buttons of the game.
    bool gives(int in, int view, int doing, uint32_t bits) const { return view >= 0 && view < kViews && (to[view][doing][in].brief | to[view][doing][in].lasting) & bits; }

    // What to press for one of the game's buttons: the input + 1, and kHeld when only a press longer than kLong gives it; 0: nothing does. One that
    // lasts as long as the finger, then a tap, then a long press; the button's own input before another. stays: the game wants it held, a tap is no use.
    static constexpr uint8_t kHeld = 32;
    uint8_t sign(int out, int view, int doing, bool stays = false) const {
        if (view < 0 || view >= kViews) return 0;
        int best = 1;
        uint8_t is = 0;
        for (int i = 0; i < kIns; ++i) {
            const To& t = to[view][doing][i];
            const uint16_t bit = static_cast<uint16_t>(1u << out);
            const int fits = t.two ? (t.brief == bit && !stays ? 3 : t.lasting == bit ? 2 : 0) : t.counts ? (t.brief & bit ? 1 : 0) : t.brief == bit ? 4 : 0, points = fits ? 2 * fits + (kGame[i] == out) : 0;
            if (points > best) best = points, is = static_cast<uint8_t>(i + 1 + (fits == 2 ? kHeld : 0));
        }
        return is;
    }

    // What an input is right now, for the log.
    const char* name(int in, double t) const {
        if ((dropped_ | waits_) >> in & 1) return "nothing";
        return label(now[in].two && t - since_[in] >= kLong ? now[in].lasting : now[in].brief);
    }

private:
    // The wheel after its button was let go: what goes to the game for it. chose_: a stick was pushed since it opened.
    uint32_t keep_wheel(uint32_t down, bool screen, double t, float push) {
        if (!wheel_) stays_ = -1, chose_ = seen_ = false, closes_ = centre_ = -1e9;
        if (!wheel_) return 0;
        if (push > 0.6f) chose_ = true, centre_ = t;
        else if (push > 0.3f) centre_ = t;
        if (screen) seen_ = true, seen_at_ = t;
        if (stays_ < 0) return 0;
        const uint32_t fresh = down & ~was_, ends = 1u << A | 1u << B | 1u << stays_;
        if (closes_ > -1e9) {   // B first, then L: what was chosen is not taken
            if (t < closes_ + kCloses) return kWheel | kB;
            stays_ = -1;
        } else if (fresh & ends) {
            dropped_ |= fresh & ends;
            if (fresh & 1u << A) stays_ = -1;
            else return closes_ = t, kWheel | kB;
        } else if (chose_ && t - centre_ >= kChosen) stays_ = -1;
        else if (seen_ ? t - seen_at_ > kCloses : t - stays_at_ > kOpens) stays_ = -1;   // it closed by itself, or never came
        return stays_ < 0 ? 0 : kWheel;
    }
    static std::string_view word(std::string_view s) {   // the first one
        const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
        while (!s.empty() && space(s.front())) s.remove_prefix(1);
        size_t n = 0;
        while (n < s.size() && !space(s[n])) ++n;
        return s.substr(0, n);
    }
    template <int N> static int find(const char* const (&names)[N], std::string_view s) {
        for (int i = 0; i < N; ++i)
            if (s == names[i]) return i;
        return -1;
    }
    static bool outs(std::string_view s, uint16_t& bits) {   // "r", "r+b"
        for (;; s.remove_prefix(s.find('+') + 1)) {
            const int b = find(kOutNames, s.substr(0, s.find('+')));
            if (b < 0) return false;
            if (b < kOuts) bits = static_cast<uint16_t>(bits | 1u << b);
            if (s.find('+') == s.npos) return true;
        }
    }
    static const char* label(uint16_t bits) {   // stays valid
        static std::map<uint16_t, std::string> made;
        std::string& s = made[bits];
        if (!s.empty()) return s.c_str();
        for (int b = 0; b < kOuts; ++b)
            if (bits >> b & 1) s += (s.empty() ? "" : "+") + std::string(kOutNames[b]);
        if (s.empty()) s = "none";
        return s.c_str();
    }
    double since_[kIns] = {};
    uint32_t was_ = 0, last_ = 0, dropped_ = 0, waits_ = 0;   // dropped: nothing until it is let go; waits: for something to take
    uint32_t dead_ = 0, swallowed_ = 0;                       // it placed the last thing: dead until one press was swallowed and it rested
    double placed_[kIns], opened_[kIns] = {}, flown_ = -1e9;   // the last A of a thing in the hand; let go; the last press in the air, or a glide began
    double early_ = -1e9, walked_ = -1e9;                     // the walking stick was last pressed at rest; the walk began
    double jumped_ = -1e9, late_ = -1e9;                      // the last press on the ground; when the one that came too soon after it is passed on
    uint16_t late_bits_ = 0;
    int held_ = Walk, stays_ = -1;                            // the input whose L goes on
    double stays_at_ = 0, seen_at_ = 0, centre_ = -1e9, closes_ = -1e9;
    bool chose_ = false, seen_ = false;
    bool fresh_ = false;                                      // the grip that takes was pressed in the wheel
    bool wheel_ = false, panel_ = false, glides_ = false;
};

}  // namespace nxrt::os::xr
