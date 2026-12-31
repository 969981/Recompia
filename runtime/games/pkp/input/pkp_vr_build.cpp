// SPDX-License-Identifier: GPL-3.0-or-later
// Building with a headset's controllers (nxrt/vr.h Hand, Aim): each game frame a hand's ray goes into the world (through the big screen's
// picture, or straight where the player stands inside it), its first solid cell and the free cell before it are told to the headset, and
// the game's own target query answers with exactly those cells (aim::set_cells). The buttons here are the game's, not the controller's:
// xr_buttons.h says what gives them (its Y is the grip of the main hand). While a hand rests on something in reach, the game's Y is one hit
// of its rock smash on that cell alone (the call its swing makes for every cell its shape touches; no swing is played) and its pick-up of
// what falls out. The hand then holds that thing: the game's A puts it into the free cell with the game's own placing and takes it out of
// the bag, the game's B lets go. While the game itself has a thing out to place, A stays its button. Y or A held down goes on over the face
// the first cell was on, once it has been held for 0.3 s (kRowFor); a grip takes one thing for each squeeze. `took` and
// `put` count when the cell in the world has really changed, `refused` when a press left it as it was.
// A block the bag has no room for stays where it is: the press is refused before the first hit. A press that comes while the last one is
// still at work waits for it. Without a hand (no headset session) nothing here runs.
#include "input/pkp_vr_build.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bitset>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "core/pkp_cells.h"
#include "core/pkp_guest.h"
#include "core/pkp_items.h"
#include "core/pkp_layout.h"
#include "core/pkp_resident_census.h"
#include "input/pkp_aim.h"
#include "nxrt/config.h"
#include "nxrt/input_source.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "nxrt/vr.h"
#include "nxrt/vr_press.h"
#include "nxrt/vr_room.h"
#include "render/pkp_view_projection.h"
#include "ui/pkp_key_guide.h"
#include "ui/pkp_screens.h"

namespace nxrt::games::pkp {
namespace {

constexpr const char* kTag = "vrbuild";
constexpr int kFar = 64;         // cells a ray is followed
constexpr int kFarTable = 400, kReachTable = 64;   // over the Table's model, from its border on, a block is a centimetre or two: the hand reaches all of it
using Clock = std::chrono::steady_clock;
using Ms = std::chrono::milliseconds;
constexpr float kInside = 5.f;    // from the cell's edge: nearer to it, a block under the own feet can push the player aside instead of lifting them
constexpr Ms kPutFor{1500}, kTakeFor{400};   // a press may take to change its cell; the game runs at 10 to 30 frames a second, so a few of these too
constexpr Ms kRowFor{300};       // a button held that long goes on to the next cell; a tap is 0.1 to 0.2 s and stays one block, also with a moving hand
constexpr int kFewest = 4, kHitFrames = 1;   // and between two hits
constexpr Ms kCloseFor{350};   // a hand rests on something close for that long before it is meant
constexpr Ms kBagFor{200};      // the game opens the bag for a short X only: a long one ends for it here
constexpr Ms kNoBag{1500}, kUnseen{350};
constexpr int kDropFrames = 12;  // at most until what fell out of it lies there
constexpr uint8_t kSmash = layout::kBrickBreakAbility;   // the move that takes blocks and placed things
constexpr uint16_t kSmashTool = 2;
constexpr uint8_t kSmashLevel = 3;
constexpr uint8_t kSmashHit = 6;     // its kind of hit (kHitMoves)
constexpr uint8_t kPlacing = 2;  // kPlayerHandState: the item in hand is one to place, and the game shows where
constexpr uint64_t kX = hid::btn(hid::kBtnX), kY = hid::btn(hid::kBtnY), kA = hid::btn(hid::kBtnA), kB = hid::btn(hid::kBtnB);

using Cell = int[3];
using Lying = std::bitset<layout::kDropNormalCount>;   // which places of the game's list of things on the ground are taken

// A press on its way: the game's query keeps answering its cell until the world changed there.
struct Work {
    enum { Idle, Put, Take, Drop } step = Idle;
    int side = 0, frames = 0;
    Clock::time_point since = Clock::now();
    bool loose = false;      // a thing that lay on the ground, at `at`
    float at[3] = {};
    Lying before;            // what lay there already: a take picks up only what fell out of its cell
    int hit[3] = {}, free[3] = {};
    uint16_t was = 0;
    uint64_t button = 0;     // while it stays down the next cell the hand rests on follows, on the same face, once kRowFor is over
    Clock::time_point down_at = {};   // when its press was answered
    int axis = 0;
    bool again = false, last = false;   // last: this frame decides
    bool taking = false;     // what the button does
    bool asked = false;      // the game said before the take that it stays
    float o[3] = {}, d[3] = {};
};

struct State {
    uint64_t base = 0;
    int reach = 5;
    int move_reach = 8;
    std::atomic<bool> on = false;   // a hand was there in the last frame
    vr::Aim aim[2];
    int told[14] = {};
    Work work;
    int fed[3] = {}, fed_hit[3] = {}, fed_frames = 0;   // the free cell the game was given, the cell the hand was on then, and for how long
    uint16_t fed_was = 0;    // what stood in it
    uint32_t held = 0;       // Aim::held
    int side = 1;            // the hand that points, or did last
    Cell close = {};         // a thing right before the hand or the face it came upon, since when; is it shown
    Clock::time_point close_at;
    bool close_on = false;
    Clock::time_point place_at{};   // when the hand last had a place for the thing the game has out
    int refused[3] = {-1, -1, -1};   // the cell the game last did not give up: not shown as one to take while the hand rests on it, but a new press tries it
    uint8_t facing = 0;      // the way it goes down now
    bool taken[2] = {};      // somebody stands where the thing in the hand would go
    uint64_t item[2] = {};   // the thing in the hand as the game's item slot {vtable, word and count}; it is in the bag. No word: none
    struct { int side = -1, hit[3], free[3]; } steady;   // the cell a hand over the Table is on (table_steady); -1: none
    bool visitor = false;    // the co-op client: the world is the server's to change
    // with the input filter (the sampling thread)
    std::atomic<bool> can_take{false}, can_put{false}, take{false}, put{false}, drop{false}, holding{false};
    std::atomic<bool> coming{false};   // a take is under way, or its button still held: an A now is for the thing it brings
    std::atomic<bool> cannot{false}, veiled{false}, no{false};   // a thing is held, or out to place, over something where it cannot go; A was pressed there
    std::atomic<uint64_t> hold{0};     // the game's buttons held for the player
    std::atomic<uint64_t> down{0}, mask{0};   // the taking button and A as they are held; which of them the game does not get
    std::atomic<bool> x_game{false};   // an X went to the game in the world
    bool x_wait = false;               // the bag should come up
    Clock::time_point x_wait_at;
    std::atomic<bool> mine{false};   // a thing is in the hand
    std::atomic<bool> out{false};    // the last one of it is used, nothing else has come into the hand and no press asked for another yet
    bool whole = false;                // what the game has out is a whole thing, not a block
    bool shows = false;                // the hand's thing has a place the game's own preview can show
    std::atomic<bool> x_short{false};  // in the world with nothing out to place
    uint32_t x_frame = 0;              // the filter's own: when X was pressed
    Clock::time_point x_at;
    uint64_t was = 0, kept = 0;        // the filter's own
};
State g;

int cell_of(float v, bool up) { return static_cast<int>(std::floor((up ? v : v + 102400.f) / 100.f)); }
float corner(int c, bool up) { return static_cast<float>(c) * 100.f - (up ? 0.f : 102400.f); }

// Of the Table's ground that is shown lower than it is (vr_press.h).
bool pressed(const Cell& c) {
    return vr::inside() && vr::view() == vr::View::Table && vr::press().leaves_out(corner(c[0], false) + 50.f, corner(c[1], true) + 50.f, corner(c[2], false) + 50.f);
}

// Solid and drawn: the Table's ground that is shown lower is pointed into, not at.
bool in_way(const Cell& c) { return cells::solid(g.base, c[0], c[1], c[2]) && !pressed(c); }

// The first solid cell along the ray before `end` (0: none, only so many cells) and the one before it (Amanatides and Woo); t: how far, in lengths of d.
bool walk(const float o[3], const float d[3], Cell& hit, Cell& before, float& t, float end) {
    int c[3], step[3];
    float next[3], each[3];
    for (int i = 0; i < 3; ++i) {
        c[i] = cell_of(o[i], i == 1);
        step[i] = d[i] > 0 ? 1 : -1;
        const bool flat = std::fabs(d[i]) < 1e-6f;
        each[i] = flat ? 1e30f : 100.f / std::fabs(d[i]);
        next[i] = flat ? 1e30f : (corner(c[i] + (d[i] > 0), i == 1) - o[i]) / d[i];
    }
    for (int n = 0; n < (end > 0 ? kFarTable : kFar) * 3 && (end <= 0 || std::min({next[0], next[1], next[2]}) < end); ++n) {
        const int i = next[0] <= next[1] && next[0] <= next[2] ? 0 : next[1] <= next[2] ? 1 : 2;
        std::copy(c, c + 3, before);
        t = next[i], c[i] += step[i], next[i] += each[i];
        if (in_way(c)) {
            std::copy(c, c + 3, hit);
            return !in_way(before) && !(pressed(before) && cells::solid(g.base, before[0], before[1], before[2]));   // a ray that starts inside the ground points at nothing, nor does one at pressed ground
        }
    }
    return false;
}

// The cells beside the face a held button began on, where the ray crosses that face's plane: a placed block does not catch the hand, a
// taken one does not let it through.
bool glide(const Work& w, const float o[3], const float d[3], Cell& hit, Cell& before, float& t) {
    if (std::fabs(d[w.axis]) < 1e-6f) return false;
    t = (corner(std::max(w.hit[w.axis], w.free[w.axis]), w.axis == 1) - o[w.axis]) / d[w.axis];
    if (t <= 0 || t > kFar * 100.f) return false;
    for (int i = 0; i < 3; ++i) hit[i] = before[i] = cell_of(o[i] + d[i] * t, i == 1);
    hit[w.axis] = w.hit[w.axis], before[w.axis] = w.free[w.axis];
    return in_way(hit);
}

// Over the Table a block is a degree wide, less than a hand trembles. It stays on the face it is on until the ray
// is kEdge of a block past that face's border, or meets something well before it. The middle of the next block is half a block past it: aimed at, that one is taken at once.
bool steady(int side, const float o[3], const float d[3], Cell& hit, Cell& before, float& t, bool met) {
    constexpr float kEdge = 30, kBefore = 150;   // world units
    auto& s = g.steady;
    if (!vr::inside() || vr::view() != vr::View::Table) return s.side = -1, met;
    if (s.side == side && in_way(s.hit) && !cells::solid(g.base, s.free[0], s.free[1], s.free[2])) {
        int x = 0;
        while (x < 2 && s.hit[x] == s.free[x]) ++x;
        const float at = std::fabs(d[x]) < 1e-6f || (d[x] > 0) != (s.hit[x] > s.free[x]) ? -1 : (corner(std::max(s.hit[x], s.free[x]), x == 1) - o[x]) / d[x];
        bool stays = at > 0 && !(met && t < at - kBefore);
        for (int i = 0; i < 3; ++i)
            if (i != x) stays = stays && std::fabs(o[i] + d[i] * at - corner(s.hit[i], i == 1) - 50) < 50 + kEdge;
        if (stays) return std::copy(s.hit, s.hit + 3, hit), std::copy(s.free, s.free + 3, before), t = at, true;
    }
    s.side = met ? side : -1;
    if (met) std::copy(hit, hit + 3, s.hit), std::copy(before, before + 3, s.free);
    return met;
}

// The hand's ray in the world, d of unit length, and how far it goes (0: walk's own limit). Over the Table's model it begins at the border: the ground outside is not shown.
bool ray(int side, float o[3], float d[3], float& end) {
    end = 0;
    vr::Hand h;
    if (!vr::hand(side, h)) return false;
    vr::Stage st;
    if (vr::inside()) {
        if (!vr::stage(st)) return false;
        st.turn(h.from, o), st.turn(h.dir, d);
        for (int i = 0; i < 3; ++i) o[i] = st.at[i] + o[i] * st.units;
        if (st.half > 0) {
            const vr::Stage model = vr::under(st, vr::room(st));
            float in = 0, out = kFarTable * 100.f;
            for (int i = 0; i < 3; i += 2) {
                if (std::fabs(d[i]) < 1e-6f) { if (std::fabs(o[i] - model.at[i]) > model.half) return false; else continue; }
                const float a = (model.at[i] - model.half - o[i]) / d[i], b = (model.at[i] + model.half - o[i]) / d[i];
                in = std::max(in, std::min(a, b)), out = std::min(out, std::max(a, b));
            }
            if (d[1] < 0) out = std::min(out, (model.at[1] - o[1]) / d[1]);   // the foot: ground further down is not shown, and what is built there nobody sees
            if (in >= out) return false;
            for (int i = 0; i < 3; ++i) o[i] += d[i] * (in > 0 ? in - 0.5f : 0);   // just outside: the first cell may be solid
            end = out - in;
        }
        return true;
    }
    float uv[2];
    return vr::on_screen(side, uv) && view_projection::picture_ray(view_projection::capture(g.base, 0), uv[0], uv[1], o, d);
}

void box(const Cell& c, float lo[3], float hi[3]) {
    for (int i = 0; i < 3; ++i) lo[i] = corner(c[i], i == 1), hi[i] = lo[i] + 100.f;
}

// Where a ray enters a box (in lengths of d), if before t.
bool enters(const float o[3], const float d[3], const float lo[3], const float hi[3], float& t) {
    float in = 0, out = t;
    for (int i = 0; i < 3; ++i) {
        if (std::fabs(d[i]) < 1e-6f) {
            if (o[i] < lo[i] || o[i] > hi[i]) return false;
            continue;
        }
        const float a = (lo[i] - o[i]) / d[i], b = (hi[i] - o[i]) / d[i];
        in = std::max(in, std::min(a, b)), out = std::min(out, std::max(a, b));
    }
    if (in >= out) return false;
    t = in;
    return true;
}

// The things lying on the ground: their place in the game's list and in the world.
template <class Each>
void drops(Each each) {
    const uint64_t gm = guest::deref(g.base + layout::kGameState), mgr = gm ? guest::deref(gm + layout::kDropManager) : 0;
    if (!mgr || !guest::ok(mgr + layout::kDropNormal, layout::kDropNormalCount * layout::kDropEntrySize)) return;
    for (uint32_t i = 0; i < layout::kDropNormalCount; ++i) {
        const uint64_t e = guest::rd<uint64_t>(mgr + layout::kDropNormal + i * layout::kDropEntrySize);
        if (!e || !guest::ok(e, layout::kDropElemPos + 12) || !items::id_of(guest::rd<uint32_t>(e + layout::kDropElemItem))) continue;
        const float p[3] = {guest::rd<float>(e + layout::kDropElemPos), guest::rd<float>(e + layout::kDropElemPos + 4), guest::rd<float>(e + layout::kDropElemPos + 8)};
        each(i, p);
    }
}

// The characters around the player with the size the game gives their bodies now (vtable: +0x20 () -> s0 the radius, +0x28 the height). One
// without a body yet, or with a size that cannot be: kSmall.
struct Body { float at[3], half, tall; };
constexpr float kSmall[2] = {35.f, 80.f};
constexpr uint64_t kBodyRadius = 0x20, kBodyHeight = 0x28;
void sized(::Ctx* c, uint64_t body, Body& b) {
    b.half = kSmall[0], b.tall = kSmall[1];
    const uint64_t vt = guest::deref(body);
    if (!vt || !guest::ok(vt + kBodyRadius, 16)) return;
    ::Ctx after;
    guest::call_nf<1, 0>(c, guest::rd<uint64_t>(vt + kBodyRadius), {body}, {}, &after);
    const float half = after.v[0].f[0];
    guest::call_nf<1, 0>(c, guest::rd<uint64_t>(vt + kBodyHeight), {body}, {}, &after);
    const float tall = after.v[0].f[0];
    if (half > 5.f && half < 300.f && tall > 10.f && tall < 600.f) b.half = half, b.tall = tall;
}
size_t bodies(::Ctx* c, const float me[3], Body* out, size_t max) {
    float at[32][3];
    const size_t n = resident_census::positions(g.base, me[0], me[2], 1500.f, at, std::min(max, std::size(at)));
    for (size_t i = 0; i < n; ++i) std::copy(at[i], at[i] + 3, out[i].at), out[i].half = kSmall[0], out[i].tall = kSmall[1];
    const uint64_t pm = guest::deref(g.base + layout::kPlayerManager);
    if (!pm || !guest::ok(pm + layout::kManagerKind2, 8 * layout::kManagerKind2Count)) return n;
    for (uint64_t k = 0; k < layout::kManagerKind2Count; ++k) {
        const uint64_t who = guest::rd<uint64_t>(pm + layout::kManagerKind2 + 8 * k);
        if (!who || !guest::ok(who + layout::kResidentChara, 4) || guest::rd<uint64_t>(who) != g.base + layout::kResidentVtable) continue;
        const uint64_t rec = guest::deref(guest::deref(g.base + layout::kCharaStatusRoot)) + layout::kCharaStatus + layout::kCharaStatusStride * guest::rd<uint32_t>(who + layout::kResidentChara) + 0x10;
        if (guest::rd<uint32_t>(who + layout::kResidentChara) >= layout::kCharaCount || !guest::ok(rec, 12)) continue;
        for (size_t i = 0; i < n; ++i)
            if (!std::memcmp(out[i].at, reinterpret_cast<const void*>(rec), 12)) { sized(c, who, out[i]); break; }   // the census read the same record
    }
    return n;
}

// The character (none of them: nullptr) or the item on the ground the ray meets before t: its box and the new t. They are drawn over the blocks, so they win.
vr::Aim::Kind thing(const float o[3], const float d[3], const float me[3], const Body* who, size_t n, float& t, float lo[3], float hi[3]) {
    using Kind = vr::Aim::Kind;
    Kind kind = Kind::None;
    const auto test = [&](const float at[3], float half, float tall, Kind k) {
        const float l[3] = {at[0] - half, at[1], at[2] - half}, h[3] = {at[0] + half, at[1] + tall, at[2] + half};
        if (enters(o, d, l, h, t)) kind = k, std::copy(l, l + 3, lo), std::copy(h, h + 3, hi);
    };
    for (size_t i = 0; who && i < n; ++i)
        if (std::hypot(who[i].at[0] - me[0], who[i].at[2] - me[2]) > 30.f || std::fabs(who[i].at[1] - me[1]) > 30.f) test(who[i].at, who[i].half, who[i].tall, Kind::Actor);
    drops([&](uint32_t, const float p[3]) {
        if (std::hypot(p[0] - me[0], p[2] - me[2]) < 1500.f) test(p, 35.f, 60.f, Kind::Item);
    });
    return kind;
}

bool can_smash() {
    const uint64_t save = guest::deref(g.base + layout::kSaveRoot);
    return save && guest::rd<uint64_t>(save + layout::kSkillHistory + layout::kSkillHistoryStride * kSmash) & 1;
}

uint64_t with_cell(uint64_t p, const Cell& at) {
    for (int i = 0; i < 3; ++i) guest::wr<uint16_t>(p + 2u * static_cast<unsigned>(i), static_cast<uint16_t>(at[i]));
    return p;
}

// The cells from the first corner up to, but without, the second.
uint64_t with_box(uint64_t p, const Cell& at) {
    const Cell end = {at[0] + 1, at[1] + 1, at[2] + 1};
    with_cell(p + 6, end);
    return with_cell(p, at);
}

// One hit of the rock smash on one cell; the game decides about hardness, several hits, drops and effects.
// ponytail: always the ordinary smash; what a meal adds to it is left out
void hit_cell(::Ctx* c, uint64_t player, const Cell& at) {
    const uint64_t sp = guest::scratch(c, 0x200), rec = sp + 0x80, out = sp + 0x100;
    std::memset(reinterpret_cast<void*>(sp), 0, 0x200);
    // the rest as the record of a swing has it; the power is what one hit takes off a thing that needs several
    guest::wr<uint16_t>(rec, guest::rd<uint16_t>(player + layout::kPlayerActorId));
    guest::wr<uint32_t>(rec + layout::kDamageFlags, 0x17), guest::wr<uint32_t>(rec + 8, 0xffff);
    for (int i = 0; i < 3; ++i) guest::wr<int32_t>(rec + layout::kDamageCell + 4u * static_cast<unsigned>(i), at[i]);
    guest::wr<uint16_t>(rec + 0x18, 1), guest::wr<uint16_t>(rec + 0x1a, kSmashTool), guest::wr<uint16_t>(rec + 0x1c, 100), guest::wr<uint16_t>(rec + 0x1e, 9);
    guest::wr<uint16_t>(rec + 0x20, 2000), guest::wr<uint16_t>(rec + 0x22, 3), guest::wr<uint32_t>(rec + 0x24, 2);
    guest::wr<uint8_t>(rec + 0x28, kSmashHit), guest::wr<uint8_t>(rec + 0x29, kSmashLevel);
    guest::call(c, g.base + layout::kDamageHit, 0, rec, out, 0, 0, sp);
}

// What will not come looks so before the squeeze. The squeeze is let through all the same.
bool asks() {
    return layout::kHitStays;
}

// Whether that smash would leave the cell as it is, as the game sees it before any hit; false also when it cannot be asked.
bool stays(::Ctx* c, uint64_t player, const Cell& at) {
    if constexpr (!layout::kHitStays) return false;
    static Cell last = {-1, -1, -1};
    static uint16_t was = 0;
    static int frames = 0;
    static bool answer = false;
    if (!asks()) return false;
    const uint16_t now = cells::block(g.base, at[0], at[1], at[2]);
    if (std::equal(at, at + 3, last) && now == was && ++frames < 15) return answer;
    std::copy(at, at + 3, last), was = now, frames = 0, answer = false;
    const uint64_t sp = guest::scratch(c, 0x200), out = sp + 0x100, part = sp + 0x120, box = sp + 0x130, by = sp + 0x140, hard = sp + 0x148, who = sp + 0x150;
    std::memset(reinterpret_cast<void*>(sp), 0, 0x200);
    const uint64_t x = static_cast<uint64_t>(at[0]), y = static_cast<uint64_t>(at[1]), z = static_cast<uint64_t>(at[2]);
    guest::wr<uint64_t>(sp, out + 8);
    const uint64_t row = guest::call_n<8>(c, g.base + layout::kCellFills, {x, y, z, out, part, box, out + 4, out + 6}, sp) & 0xffff;
    if (!row || row > 0xfff) return false;
    guest::wr<uint8_t>(by, 9), guest::wr<uint16_t>(who, guest::rd<uint16_t>(player + layout::kPlayerActorId));
    guest::wr<uint64_t>(sp, by), guest::wr<uint64_t>(sp + 8, kSmashLevel), guest::wr<uint64_t>(sp + 16, hard), guest::wr<uint64_t>(sp + 24, kSmashHit);
    guest::wr<uint64_t>(sp + 32, 0), guest::wr<uint64_t>(sp + 40, 0);
    answer = guest::call_n<8>(c, g.base + layout::kHitStays, {x, y, z, part, box, row, kSmashTool, 0}, sp) & 0xff;
    if (answer && guest::rd<uint8_t>(hard)) answer = !(guest::call(c, g.base + layout::kHitStrong, 0, who, kSmashHit, 0, 0, sp) & 1);
    return answer;
}

// What the thing in the hand would become: a block (kItemKindBlock) or a placed part (kItemKindPart), and its id; 0: nothing to place.
uint8_t places(::Ctx* c, uint16_t& id) {
    const uint64_t row = g.item[1] ? items::record(c, g.base, static_cast<uint32_t>(g.item[1]) & items::kIdMask) : 0;
    if (!row) return 0;
    id = guest::rd<uint16_t>(row + layout::kItemBlockId);
    return !id ? 0 : guest::rd<uint8_t>(row + layout::kItemKindByte) == layout::kItemKindBlock ? layout::kItemKindBlock : layout::kItemKindPart;
}

// The whole question the game's own button asks before it places: closed and kept places, a placed thing the cell belongs to, somebody in it, how
// many of a kind there may be. It writes only what it is given here (its x5 = 0x40 would act on the player).
bool allowed(::Ctx* c, uint64_t player, uint16_t item, const Cell& at, uint8_t facing) {
    if constexpr (!layout::kPlaceAllowed) return true;
    const uint64_t sp = guest::scratch(c, 0xa00), near_by = sp + 0x100, solid = sp + 0x500, count = sp + 0x900, cell = sp + 0x910, area = sp + 0x920, error = sp + 0x930, why = sp + 0x938;
    std::memset(reinterpret_cast<void*>(sp), 0, 0xa00);
    guest::wr<uint64_t>(sp, with_cell(cell, at)), guest::wr<uint8_t>(sp + 8, facing), guest::wr<uint64_t>(sp + 0x18, area), guest::wr<uint64_t>(sp + 0x20, error);
    guest::wr<uint64_t>(sp + 0x28, why), guest::wr<uint8_t>(sp + 0x30, 1);
    return !(guest::call_n<8>(c, g.base + layout::kPlaceAllowed, {near_by, layout::kPlaceAllowedRoom, solid, layout::kPlaceAllowedRoom, count, 0, player, item}, sp) & 0xff);
}

// Whether the game lets it stand there: outside the places it keeps free, and for a part its own question, which also gives the cells the
// part fills when turned that way. area: those cells. sp: a zeroed room of 0x100 bytes
bool room(::Ctx* c, uint64_t sp, uint8_t kind, uint16_t id, const Cell& at, uint8_t facing, uint64_t area) {
    const uint64_t rec = sp + 0x40, look = sp + 0x50;
    const bool block = kind == layout::kItemKindBlock;
    if (!block) facing = (facing + 2) & 3;   // both questions take a part's own turn, the placing takes the player's
    with_box(area, at);
    if (!block) {
        guest::wr<uint16_t>(rec, id), with_cell(rec + 2, at), guest::wr<uint8_t>(rec + layout::kPartFitsFacing, facing);
        guest::wr<uint16_t>(look + layout::kPartFitsFlags, layout::kPartFitsFromRecord);
        if (guest::call(c, g.base + layout::kPartFits, guest::rd<uint64_t>(g.base + layout::kWorld), rec, look, area, 0, sp) & 0xff) return false;
    }
    return !(guest::call_n<8>(c, g.base + layout::kPlaceForbidden, {area, sp + 0xa0, 0, block ? 0u : id, 0xff, 2, facing, 0}, sp) & 0xffffffff);
}

// Puts the thing in the hand into a free cell as the game does for the player, and takes it out of the bag. The game's own button also calls
// 0x5fdcd4 (player, item, part) after it, which only plays effects; that is left out.
bool put_cell(::Ctx* c, uint64_t player, const Cell& at, uint8_t facing) {
    uint16_t id = 0;
    const uint8_t kind = places(c, id);
    if (kind && !allowed(c, player, static_cast<uint16_t>(items::id_of(g.item[1])), at, facing)) return false;   // first: its room lies over the one below
    const uint64_t sp = guest::scratch(c, 0x400), item = sp + 0x100, cell = sp + 0x120, area = sp + 0x140, rec = sp + 0x180, out = sp + 0x200;
    std::memset(reinterpret_cast<void*>(sp), 0, 0x400);
    guest::wr<uint64_t>(item, g.item[0]), guest::wr<uint64_t>(item + 8, items::with_count(g.item[1] & ~uint64_t{0x80000000u}, 1));
    const auto slot = [&] { return static_cast<uint16_t>(guest::call(c, g.base + layout::kSlotOfItem, player, item, 1, 1, 0, sp)); };
    const uint64_t world = guest::rd<uint64_t>(g.base + layout::kWorld);
    const uint16_t from = slot();
    if (!kind || !world || from > 0x81) return g.item[1] = 0, false;   // it is not in the bag any more
    with_cell(cell, at);
    if (!room(c, sp, kind, id, at, facing, area)) return false;   // the game's part leaf does not ask about the kept places
    const uint64_t x = static_cast<uint64_t>(at[0]), y = static_cast<uint64_t>(at[1]), z = static_cast<uint64_t>(at[2]);
    const uint64_t tell = guest::deref(guest::deref(g.base + layout::kGameState) + layout::kContentsScheduler);
    if (kind == layout::kItemKindBlock) {
        const uint64_t row = items::record(c, g.base, static_cast<uint32_t>(g.item[1]) & items::kIdMask);
        if (guest::call_n<8>(c, g.base + layout::kPlaceBlock, {world, item, cell, facing, area, rec, player, guest::rd<uint16_t>(row + 0x35) >> 1 & 1u}, sp)) return false;
        guest::call_n<5>(c, g.base + layout::kBlockPlacedNotice, {tell, id, x, y, z}, sp);
    } else {
        guest::wr<uint64_t>(sp, rec), guest::wr<uint64_t>(sp + 8, out + 0x10), guest::wr<uint64_t>(sp + 0x10, player);
        if (guest::call_n<8>(c, g.base + layout::kPlacePart, {world, out, out + 0x20, out + 0x30, item, cell, facing, area}, sp)) return false;
        guest::call_n<6>(c, g.base + layout::kPlacedNotice, {tell, id, x, y, z, facing}, sp);
    }
    guest::call(c, g.base + layout::kBagUse, player, item, from, 1, 0, sp);
    guest::call(c, g.base + layout::kItemBarRefresh, 0, 1, 1);
    if (slot() > 0x81) g.item[1] = 0, g.out = true, ++vr::used_up;   // that was the last one
    return true;
}

// Before a block goes under the own feet: the player as far inside that cell as the lift needs, a few units, not to be seen.
void step_in(::Ctx* c, uint64_t player, const float at[3], const Cell& feet) {
    float to[3] = {at[0], at[1], at[2]};
    for (int i = 0; i < 3; i += 2) to[i] = std::clamp(to[i], corner(feet[i], false) + kInside, corner(feet[i] + 1, false) - kInside);
    if (std::equal(to, to + 3, at)) return;
    const uint64_t sp = guest::scratch(c);
    std::memset(reinterpret_cast<void*>(sp), 0, 0x10);   // the warp's stack arguments
    std::memcpy(reinterpret_cast<void*>(sp + 0x10), to, 12), guest::wr<float>(sp + 0x1c, 1.f);
    guest::call_n<8>(c, g.base + layout::kWarpPlayer, {player, sp + 0x10, 0, 1, 1, 1, 0, 0}, sp);
}

// Whether it may go there: an empty cell, where the game lets it stand, and nobody in the cells it would fill. But a block may go under the player's
// own feet, as with the game's own placing: it lifts them by one, if there is room over them. who: the last one is the player.
bool fits(::Ctx* c, const Cell& at, const Body* who, size_t n, uint8_t facing, bool& taken) {
    uint16_t id = 0;
    const uint8_t kind = places(c, id);
    if (!kind || cells::block(g.base, at[0], at[1], at[2])) return false;
    const uint64_t sp = guest::scratch(c), area = sp + 0xb0;
    std::memset(reinterpret_cast<void*>(sp), 0, 0x100);
    if (!room(c, sp, kind, id, at, facing, area)) return false;
    Cell q, from, to;
    for (unsigned i = 0; i < 3; ++i) from[i] = guest::rd<int16_t>(area + 2 * i), to[i] = std::min<int>(guest::rd<int16_t>(area + 6 + 2 * i), from[i] + 16);
    for (q[1] = from[1]; q[1] < to[1]; ++q[1]) for (q[2] = from[2]; q[2] < to[2]; ++q[2]) for (q[0] = from[0]; q[0] < to[0]; ++q[0]) if (pressed(q)) return false;
    float lo[3], hi[3];
    for (unsigned i = 0; i < 3; ++i) lo[i] = corner(guest::rd<int16_t>(area + 2 * i), i == 1), hi[i] = corner(guest::rd<int16_t>(area + 6 + 2 * i), i == 1);
    const Body& me = who[n - 1];
    const bool lifts = kind == layout::kItemKindBlock && cell_of(me.at[0], false) == at[0] && cell_of(me.at[2], false) == at[2] && cell_of(me.at[1] + 20.f, true) == at[1] &&
                       !cells::block(g.base, at[0], at[1] + 1, at[2]) && !cells::block(g.base, at[0], at[1] + 2, at[2]);
    for (size_t i = 0; i < n - lifts; ++i) {
        const Body& b = who[i];
        const float by = b.half + 5.f;
        taken |= b.at[0] > lo[0] - by && b.at[0] < hi[0] + by && b.at[2] > lo[2] - by && b.at[2] < hi[2] + by && b.at[1] > lo[1] - b.tall && b.at[1] < hi[1] - 10.f;
    }
    return !taken && allowed(c, aim::player(), static_cast<uint16_t>(items::id_of(g.item[1])), at, facing);
}

// The game's own pick-up (what its button calls for the thing in front) of what lies within r of p and is not in `but`.
// The hand holds the first. How many are gone; left: how many stay (no room for them).
int pick_up(::Ctx* c, uint64_t player, const float p[3], float r, const Lying& but, bool keep, int& left) {
    const uint64_t mgr = guest::deref(guest::deref(g.base + layout::kGameState) + layout::kDropManager);
    uint64_t entry[8];
    size_t n = 0;
    drops([&](uint32_t i, const float q[3]) {
        if (n < std::size(entry) && !but[i] && std::hypot(q[0] - p[0], q[2] - p[2]) < r && std::fabs(q[1] - p[1]) < r)
            entry[n++] = mgr + layout::kDropNormal + i * layout::kDropEntrySize;
    });
    int gone = 0;
    left = 0;
    for (size_t i = 0; i < n; ++i) {
        const uint64_t e = guest::rd<uint64_t>(entry[i]);
        const uint64_t item[2] = {guest::rd<uint64_t>(e + layout::kDropElemItem - 8), guest::rd<uint64_t>(e + layout::kDropElemItem)};
        guest::call(c, g.base + layout::kDropPickup, mgr, entry[i], player);
        if (guest::rd<uint64_t>(entry[i]) == e && items::id_of(guest::rd<uint32_t>(e + layout::kDropElemItem))) {
            ++left;
            continue;
        }
        if (!gone++ && keep) std::copy(item, item + 2, g.item);
    }
    return gone;
}

// The item a block of the world is in the bag: the first that places it; 0 none.
uint32_t item_of_block(::Ctx* c, uint16_t block) {
    static std::array<uint16_t, 0x800> item = {};
    static bool read = false;
    if (!read) {   // once, a few milliseconds
        read = true;
        for (uint32_t i = items::kIdMask; i; --i)
            if (const uint64_t row = items::record(c, g.base, i); row && guest::ok(row, layout::kItemKindByte + 1) && guest::rd<uint8_t>(row + layout::kItemKindByte) == layout::kItemKindBlock)
                item[guest::rd<uint16_t>(row + layout::kItemBlockId) & 0x7ff] = static_cast<uint16_t>(i);
    }
    return item[block & 0x7ff];
}

// Whether the bag takes one more of an item: a free slot, or a stack of it that is not full; item 0, not known: a free slot. True when that cannot be told: the game decides then.
// ponytail: blocks that come with extra data in their item word would need the whole word compared
bool has_room(::Ctx* c, uint32_t item) {
    const uint64_t save = guest::rd<uint64_t>(g.base + layout::kSaveRoot);
    const bool online = guest::call(c, g.base + layout::kIsOnline, 0) & 1;
    const uint64_t bag = save ? save + layout::kSaveCommon + (online ? layout::kBagOnline : layout::kBagOffline) : 0;
    if (!bag || !guest::ok(bag, layout::kBagWholeSlots * items::kSlotSize)) return true;
    const uint32_t open = std::min<uint32_t>(guest::call(c, g.base + layout::kBagCapacity, 0) & 0xff, layout::kBagSlots);
    const uint32_t most = guest::call(c, g.base + layout::kMaxStack, 0) & 0xffff;
    for (uint32_t i = 0; i < layout::kBagWholeSlots; ++i) {
        if (i >= open && i < layout::kBagSlots) continue;
        const uint64_t p = guest::rd<uint64_t>(bag + i * items::kSlotSize + items::kSlotPayload);
        if (!items::id_of(p) || (item && items::id_of(p) == item && items::count_of(p) < most)) return true;
    }
    return false;
}

// The sampling thread: a press of Y or A while the hand rests on something in reach is this module's to see; the one that takes does not
// reach the game. X is always the bag.
void filter(hid::InputSnapshot& s, void*) {
    uint64_t now = 0;
    for (const hid::NpadInput& n : s.npad) now |= n.buttons;
    const uint64_t down = now & ~g.was;
    g.was = now;
    if (down & kY && g.can_take) g.kept |= kY, g.take = true;
    else if (down & kX && g.x_short) g.x_game = true;
    else if (down & kY && g.on && !g.coming && qpc::now_ns() - vr::offers_y > 500'000'000) ++vr::took_nothing;
    if (down & kA && (g.can_put || g.coming)) {
        g.put = true;
        if (g.holding || g.coming) g.kept |= kA;
    }
    if (down & kA && g.on && !g.coming && g.out.exchange(false)) ++vr::used_up;   // once: from then on the button is the game's again
    if (down & kA && !g.can_put && !g.coming && g.cannot) {
        g.no = true;   // the game gets the button all the same, but not to place it where the Table shows nothing
        if (g.veiled) g.kept |= kA;
    }
    if (down & kB && (g.holding || (g.mine && vr::touch_pad))) g.drop = true, g.kept |= kB;
    g.kept = (g.kept | g.mask) & now;
    if (down & kX) g.x_frame = vr::game_frames, g.x_at = Clock::now();
    if (now & kX && g.x_short && vr::game_frames - g.x_frame >= 2 && Clock::now() - g.x_at >= kBagFor) g.kept |= kX;
    g.down = now & (kY | kA);
    const uint64_t hold = g.hold;
    if (!g.kept && !hold) return;
    for (hid::NpadInput& n : s.npad)
        if (n.connected) n.buttons = (n.buttons & ~g.kept) | hold;
}

// A thing right before the hand or the face is not what one points at by walking past it: only once the hand has rested on it for a moment.
// Metres of the player's room; on the big screen nothing is close.
bool too_close(int side, const float o[3], const float at[3], const Cell& q) {
    vr::Hand h;
    vr::Pose head;
    vr::Stage st;
    if (!vr::inside() || !vr::stage(st) || st.half > 0 || !vr::hand(side, h)) return false;   // the Table's model: nobody walks past it, all of it is close and meant
    const float close_by = vr::view() == vr::View::Stage ? .3f : 1.2f;   // the Stage's blocks are smaller
    const float t = std::hypot(at[0] - o[0], at[1] - o[1], at[2] - o[2]) / st.units;
    float to_head = 1e9f;
    if (vr::pose(head)) to_head = std::hypot(h.from[0] + h.dir[0] * t - head.pos[0], h.from[1] + h.dir[1] * t - head.pos[1], h.from[2] + h.dir[2] * t - head.pos[2]);
    if (std::min(t, to_head) > close_by) return g.close_on = false, g.close[1] = -1, false;
    if (g.close_on) return false;
    const auto now = Clock::now();
    if (!std::equal(q, q + 3, g.close)) std::copy(q, q + 3, g.close), g.close_at = now;
    return !(g.close_on = now - g.close_at >= kCloseFor);
}

void stop(bool keep = false) {
    if (!keep) g.item[1] = 0;
    if (!g.on) return;
    if (g.work.step != Work::Drop) g.work = {};   // what fell out of a block that is gone already is still picked up (game_frame)
    g.work.button = 0;
    g.on = false, g.held = 0, g.fed_frames = 0, g.hold = 0, g.mask = 0;
    g.can_take = g.can_put = g.take = g.put = g.drop = g.holding = g.cannot = g.veiled = g.no = g.coming = g.x_short = g.x_game = g.x_wait = g.mine = false;
    vr::out_to_place = vr::far_move = false, g.shows = false;
    aim::clear_pointer();
    for (int side = 0; side < 2; ++side) {
        const vr::Aim none{.took = g.aim[side].took, .put = g.aim[side].put, .refused = g.aim[side].refused, .full = g.aim[side].full, .stuck = g.aim[side].stuck};
        vr::aim_set(side, g.aim[side] = none);
    }
}

// The press did nothing: the hand and the outline say so.
void refuse(int side, bool full = false) {
    const vr::Aim& a = g.aim[side];
    ++g.aim[side].refused;
    if (full) ++g.aim[side].full;
    NXLOG_I(kTag, "refused: %s hand, %s", side ? "right" : "left", full ? "the bag is full" : g.taken[side] ? "a character stands there" : a.kind == vr::Aim::Kind::Actor ? "a character before it" : a.in_reach ? "it cannot be done there" : "too far");
}

void tell_hand(uint64_t player, bool mine) {
    vr::own_block = mine;
    const bool known = player && guest::ok(player + layout::kPlayerHandState, 1) && guest::ok(player + layout::kPlayerItemOut, 1);
    vr::in_hand = mine || (known && guest::rd<uint8_t>(player + layout::kPlayerHandState) == kPlacing) ? vr::InHand::ToPlace
                  : known && guest::rd<uint8_t>(player + layout::kPlayerItemOut)                       ? vr::InHand::Other
                                                                                                       : vr::InHand::Nothing;
}

// The game's own offer to surf: the row of prompts that has it (its action, whatever its text), 0 none. The row is laid out anew as its prompts change.
std::atomic<uint64_t> g_surf_row{0};
void prompts_laid_out(::Ctx* c, uint64_t row) {
    constexpr uint16_t kSurf = 28;   // input action
    key_guide::Entries e;
    key_guide::Record r;
    bool surf = false;
    if (key_guide::entries(row, &e))
        for (uint64_t i = 0; i < e.count; ++i) surf |= key_guide::record(key_guide::guide_row(c, e.id(i)), &r) && r.action == kSurf;
    if (surf) g_surf_row = row;
    else if (g_surf_row == row) g_surf_row = 0;
}

// Where the character is (vr::Body), and whether off the ground.
void tell_body(uint64_t player) {
    constexpr uint16_t kSurfing = 31, kGliding = 153;   // forms, seen on 3.0.0
    const bool known = player && guest::ok(player + layout::kPlayerForm, 2) && guest::ok(player + layout::kPlayerBody, 8);
    const uint16_t form = known ? guest::rd<uint16_t>(player + layout::kPlayerForm) : 0;
    const uint64_t frame = known ? guest::rd<uint64_t>(player + layout::kPlayerBody) : 0;
    vr::body_air = guest::ok(frame, layout::kBodyFlags + 2) && guest::rd<uint16_t>(frame + layout::kBodyFlags) & layout::kBodyAirborne;
    const vr::Body now = form == kGliding ? vr::Body::Glide : form == kSurfing || key_guide::shown(g_surf_row) ? vr::Body::Water : vr::Body::Land;
    if (const vr::Body was = vr::body.exchange(now); was != now) NXLOG_I(kTag, "the character %s", now == vr::Body::Glide ? "glides" : now == vr::Body::Land ? "is on its feet" : form == kSurfing ? "surfs" : "may surf");
}

// A scene of the game's holds the character, also one without a screen: the world is not the player's to change then. Two of the game's locks do
// that: a running script's, and the one of the way to and from the dream island. No other: some are held in normal play.
bool in_scene(uint64_t player) {
    static int lock = -1;
    static Clock::time_point since;
    const int now = guest::rd<uint8_t>(player + layout::kPlayerLocks) & 1u << layout::kScriptLock ? 0 : guest::rd<uint8_t>(player + layout::kInputLock) & layout::kInputLockBit ? 1 : -1;
    if (now >= 0 && lock < 0) {
        since = Clock::now();
        NXLOG_I(kTag, "the game has locked the character (%s): no building", now ? "the input lock" : "a script's lock");
    } else if (now < 0 && lock >= 0) NXLOG_I(kTag, "the game's lock is over after %.1f s", std::chrono::duration<double>(Clock::now() - since).count());
    lock = now;
    return now >= 0;
}

// What a taken cell let fall, or a thing on the ground, is picked up as soon as the game lets it go. True when that is over.
bool collect(::Ctx* c, uint64_t player, bool keep) {
    Work& w = g.work;
    int left = 0;
    const int gone = pick_up(c, player, w.at, w.loose ? 40.f : 170.f, w.before, keep && !w.loose, left);   // what lay about goes into the bag, the hand keeps what it holds
    if (!gone && !w.loose && w.frames < kDropFrames) return false;
    if (w.loose && gone) ++g.aim[w.side].took;
    NXLOG_I(kTag, "picked up %d, left %d after %d frames", gone, left, w.frames);
    if (!gone && left) refuse(w.side, true), w.button = 0, g.mask = 0;
    w.step = Work::Idle;
    return true;
}

void game_frame(::Ctx* c) {
    vr::game_frames.fetch_add(1, std::memory_order_relaxed);
    if (vr::headset()) tell_hand(aim::player(), g.on && g.item[1]), tell_body(aim::player());   // also where no hand builds
    vr::Hand h;
    static const bool wanted = config_get_bool("vr", "build", true) && PKP_GAME_BUILD == 300;   // aim::set_cells knows the registers of 3.0.0
    if (!wanted || g.visitor) return;
    const bool hands = vr::hand(0, h) || vr::hand(1, h);
    if (!hands && g.work.step != Work::Drop) return stop();
    const uint64_t player = aim::player();
    if (player && screens::menu_up(g.base)) return stop(hands);   // what is in the hand is still there after the bag was looked into
    if (!player || !guest::ok(player + layout::kPosition, 12) || !guest::ok(player + layout::kPlayerLocks, 3) || guest::call(c, g.base + layout::kIsVisitor, 0) & 1) {   // nobody, or someone else's world
        g.work = {};
        return stop();
    }
    if (in_scene(player)) return stop(hands);
    if (!hands) {   // put down between the block and what fell out of it
        ++g.work.frames, collect(c, player, false);
        return stop();
    }
    static const bool filtered = (hid::set_input_filter(&filter, nullptr, hid::InputFilterOf::Headset), true);
    (void)filtered;
    g.on = true;
    Work& w = g.work;
    if (w.button && !(g.down & w.button)) w.button = 0, g.mask = 0;
    const bool placing = guest::rd<uint8_t>(player + layout::kPlayerHandState) == kPlacing, smash = can_smash();
    if (g.drop.exchange(false) || placing) g.item[1] = 0;
    const bool mine = g.item[1] != 0;
    if (mine || placing) g.out = false;
    const bool idle = w.step == Work::Idle;   // a press during the last one's work waits here
    bool put = idle && g.put.exchange(false);
    if (put && mine && w.taking) w.button = 0, g.mask = 0;   // an A ends the held take: the hand's ray is free again, and the thing goes where it points now
    g.mine = mine;
    static uint32_t off_seen = 0;
    if (const uint32_t off = vr::called_off; std::exchange(off_seen, off) != off) g.take = false;   // both grips: the first one's take was not meant; one that has begun finishes
    bool quiet = false;
    int side = -1;   // one hand at most points (nxrt/vr.h Hand); without one every button is the game's
    for (int s = 0; s < 2; ++s)
        if (vr::hand(s, h) && h.point) side = s, quiet = h.quiet;
    const bool point = side >= 0;
    if (g.x_game.exchange(false)) g.x_wait = true, g.x_wait_at = Clock::now();
    else if (g.x_wait && Clock::now() - g.x_wait_at > kNoBag) {
        g.x_wait = false;
        NXLOG_I(kTag, "X did nothing: the game got it and shows no bag (%s)", point ? "a hand points" : "no hand points");
    }
    if (point && w.step == Work::Idle) g.side = side;
    if (!point) g.close_on = false, g.close[1] = -1;
    side = g.side;
    vr::out_to_place = placing || mine;   // the player wants to place it, and the finger that does may be on the trigger
    g.holding = mine && point, g.x_short = !placing;
    const auto facing = static_cast<uint8_t>((std::lround(guest::rd<float>(player + layout::kHeading) / 1.5707964f)) & 3);

    int me[3];
    float at[3];
    for (int i = 0; i < 3; ++i) at[i] = guest::rd<float>(player + layout::kPosition + 4u * static_cast<unsigned>(i)), me[i] = cell_of(at[i] + (i == 1 ? 20.f : 0.f), i == 1);
    Cell hit[2] = {}, free[2] = {};
    float o[2][3] = {}, d[2][3] = {};
    Body who[33];   // the last: the player
    const size_t others = point ? bodies(c, at, who, 32) : 0;
    std::copy(at, at + 3, who[others].at), sized(c, player, who[others]);
    bool loose[2] = {};   // the hand is on a thing that lies on the ground
    const auto far_off = [&](const Cell& q) { return std::max({std::abs(q[0] - me[0]), std::abs(q[1] - me[1]), std::abs(q[2] - me[2])}); };
    const auto close_by = [&](const Cell& q) { return far_off(q) <= (vr::inside() && vr::view() == vr::View::Table ? kReachTable : g.reach); };
    for (int side = 0; side < 2; ++side) {
        const vr::Aim none{.took = g.aim[side].took, .put = g.aim[side].put, .refused = g.aim[side].refused, .full = g.aim[side].full, .stuck = g.aim[side].stuck};
        vr::Aim a = none;
        g.taken[side] = false;
        if (!point || side != g.side) { g.aim[side] = none; continue; }
        float t = 0;
        const bool gliding = w.button && side == w.side;
        float end = 0;
        if (ray(side, o[side], d[side], end) && (gliding ? glide(w, o[side], d[side], hit[side], free[side], t) : steady(side, o[side], d[side], hit[side], free[side], t, walk(o[side], d[side], hit[side], free[side], t, end)))) {
            a.kind = cells::block(g.base, hit[side][0], hit[side][1], hit[side][2]) == layout::kBlockOfPart ? vr::Aim::Kind::Item : vr::Aim::Kind::Block;
            for (int i = 0; i < 3; ++i) a.at[i] = o[side][i] + d[side][i] * t;
            box(hit[side], a.lo, a.hi);
            a.in_reach = close_by(hit[side]) || (vr::move_meant && far_off(hit[side]) <= g.move_reach);   // a move goes farther than a hand
            a.can_take = close_by(hit[side]) && smash && !quiet;
            a.refuses = a.can_take && (std::equal(hit[side], hit[side] + 3, g.refused) || (!mine && !placing && stays(c, player, hit[side]))), a.can_take = a.can_take && !a.refuses;
            if (mine) {
                a.can_put = a.in_reach && close_by(free[side]) && fits(c, free[side], who, others + 1, facing, g.taken[side]);
                box(free[side], a.put_lo, a.put_hi);
            } else if (placing) {
                // the game's own answer for this cell, once it has seen it; until then the last one
                const bool seen = g.fed_frames > 1 && std::equal(free[side], free[side] + 3, g.fed);
                a.can_put = a.in_reach && close_by(free[side]) && !pressed(free[side]) && (seen ? guest::rd<uint8_t>(player + layout::kPlayerPutOk) != 0 || (g.whole && guest::rd<uint8_t>(player + layout::kPlayerThingOk) != 0) : g.aim[side].can_put || !g.fed_frames);
                box(free[side], a.put_lo, a.put_hi);
            }
        }
        const float block = a.kind == vr::Aim::Kind::None ? kFar * 100.f : t;   // how far the ray goes before the blocks stop it
        float lo[3], hi[3];
        if (a.kind != vr::Aim::Kind::None && !gliding)   // with a thing in the hand or for a move the ray goes past the characters; not yet with one the game has out to place
            if (const vr::Aim::Kind k = thing(o[side], d[side], at, mine || vr::move_meant ? nullptr : who, others, t, lo, hi); k != vr::Aim::Kind::None) {
                a.kind = k, a.can_put = a.refuses = false;
                Cell q;
                for (int i = 0; i < 3; ++i) q[i] = cell_of((lo[i] + hi[i]) / 2, i == 1);
                loose[side] = k == vr::Aim::Kind::Item;
                a.in_reach = loose[side] && (close_by(q) || (vr::move_meant && far_off(q) <= g.move_reach)), a.can_take = loose[side] && close_by(q) && !quiet;
                if (loose[side]) std::copy(q, q + 3, hit[side]);
                std::copy(lo, lo + 3, a.lo), std::copy(hi, hi + 3, a.hi);
                for (int i = 0; i < 3; ++i) a.at[i] = o[side][i] + d[side][i] * t, a.put_lo[i] = a.put_hi[i] = 0;
            }
        // the own character stands before the top of what it stands on, and from below that is not to be seen at all: with a block in the hand it stands for the cell under its feet
        if (mine && !gliding) {
            const Body& own = who[others];
            const float l[3] = {own.at[0] - own.half, own.at[1], own.at[2] - own.half}, h[3] = {own.at[0] + own.half, own.at[1] + own.tall, own.at[2] + own.half};
            const Cell feet = {me[0], me[1], me[2]}, under = {me[0], me[1] - 1, me[2]};
            uint16_t id = 0;
            bool other = false;
            float in = block;   // what lies at its feet does not count; 0: a hand inside the own body, as in First, points past it
            if (enters(o[side], d[side], l, h, in) && in > 0 && places(c, id) == layout::kItemKindBlock && cells::solid(g.base, under[0], under[1], under[2]) && fits(c, feet, who, others + 1, facing, other)) {
                std::copy(under, under + 3, hit[side]), std::copy(feet, feet + 3, free[side]);
                a.kind = vr::Aim::Kind::Block, a.in_reach = a.can_put = true, a.can_take = a.refuses = loose[side] = g.taken[side] = false;
                for (int i = 0; i < 3; ++i) a.at[i] = o[side][i] + d[side][i] * in;
                box(under, a.lo, a.hi), box(feet, a.put_lo, a.put_hi);
            }
        }
        if (a.kind != vr::Aim::Kind::None && !gliding && w.step == Work::Idle && too_close(side, o[side], a.at, hit[side])) a = none;
        g.aim[side] = a;
    }
    bool take = idle && g.take.exchange(false), again = false, no = g.no.exchange(false) && (!placing || g.veiled), full = false;   // a thing the game has out: its own place for it may still be free, and it answers itself
    if (put && !mine && !placing) put = false;   // what it was for did not come
    if (!point) take = put = no = false;
    if (w.button) {
        g.mask = w.button, side = w.side;
        const Cell& f = free[side];
        if (w.step != Work::Idle || take || put || Clock::now() - w.down_at < kRowFor) {
        } else if (w.taking) {
            take = again = g.aim[side].can_take;
        } else {
            put = again = g.aim[side].can_put && (mine || (g.fed_frames > 1 && std::equal(f, f + 3, g.fed))) && !cells::block(g.base, f[0], f[1], f[2]);
        }
    }
    if (take && !loose[side])
        if (const uint16_t b = cells::block(g.base, hit[side][0], hit[side][1], hit[side][2]); !has_room(c, b == layout::kBlockOfPart ? 0 : item_of_block(c, b))) take = false, no = full = true, w.button = 0, g.mask = 0;
    if (put && mine && !g.aim[side].can_put) put = false, no = true;   // the press was let in by the frame before; the hand has moved on since
    // The game may have placed its own thing in the frame of the press: the hand is on the new block by now, and the press was for the cell before it.
    const bool stands = put && !take && !mine && !again && g.fed_frames && cells::block(g.base, g.fed[0], g.fed[1], g.fed[2]) != g.fed_was;
    if (stands || ((take || put) && w.step == Work::Idle && g.aim[side].in_reach && (put || close_by(hit[side]) || (loose[side] && vr::move_meant)))) {
        const Clock::time_point down_at = again ? w.down_at : Clock::now();
        w = {.step = !take ? Work::Put : loose[side] ? Work::Drop : Work::Take, .side = side, .loose = take && loose[side], .down_at = down_at};
        const Cell &on = stands ? g.fed_hit : hit[side], &to = stands ? g.fed : free[side];
        std::copy(on, on + 3, w.hit), std::copy(to, to + 3, w.free);
        std::copy(o[side], o[side] + 3, w.o), std::copy(d[side], d[side] + 3, w.d);
        const Cell& at = take ? w.hit : w.free;
        w.taking = take, w.asked = w.step == Work::Take && stays(c, player, w.hit);
        w.button = w.loose || !(g.down & (take ? kY : kA)) || (take && vr::grip_takes) ? 0 : take ? kY : kA;   // a grip holds the one thing
        w.again = again;   // the game gets its A from here
        while (w.axis < 2 && w.hit[w.axis] == w.free[w.axis]) ++w.axis;   // the face the ray came through
        for (int i = 0; i < 3; ++i) w.at[i] = w.loose ? (g.aim[side].lo[i] + g.aim[side].hi[i]) / 2 : corner(w.hit[i], i == 1) + 50.f;
        w.was = stands ? g.fed_was : cells::block(g.base, at[0], at[1], at[2]);
        if (w.step == Work::Take) drops([&](uint32_t i, const float*) { w.before.set(i); });
        if (w.step == Work::Put && mine) {   // done now or not at all
            if (std::equal(w.free, w.free + 3, me)) {
                w.button = 0;   // one press, one block: the ray may have met the character, and goes on to a cell behind them
                step_in(c, player, who[others].at, w.free);
            }
            put_cell(c, player, w.free, facing), w.last = true;
        }
    } else if ((take || put) && w.step == Work::Idle) no = true;   // it has gone out of reach since
    if (no) refuse(side, full);
    if ((w.step == Work::Take || w.step == Work::Put) && !close_by(w.hit)) w = {}, g.mask = 0, g.hold = 0;   // walked or taken off: the same cell numbers may be another place
    if (w.step != Work::Idle) {
        const bool taking = w.step != Work::Put;
        const Cell& at = taking ? w.hit : w.free;
        if (w.step == Work::Take && w.frames % kHitFrames == 0) hit_cell(c, player, w.hit);
        const uint16_t now = cells::block(g.base, at[0], at[1], at[2]);
        ++w.frames;
        side = w.side;
        if (w.step == Work::Drop) {
            collect(c, player, true);
        } else if (now != w.was || w.last || (w.frames > kFewest && Clock::now() - w.since > (taking ? kTakeFor : kPutFor))) {
            const bool done = now != w.was;
            if (done) ++(taking ? g.aim[side].took : g.aim[side].put);
            else w.button = 0, g.mask = 0, refuse(side);   // not again before the next press
            if (taking && !done) std::copy(at, at + 3, g.refused), ++g.aim[side].stuck;
            if (taking && asks() && w.asked == done) NXLOG_W(kTag, "the game was asked and said it %s", done ? "stays" : "comes");
            NXLOG_I(kTag, "%s: %s hand, cell %d,%d,%d block %u -> %u after %d frames%s", taking ? "took" : "put", side ? "right" : "left", at[0], at[1], at[2], w.was, now, w.frames,
                    done ? "" : ": the game did not");
            g.hold = 0;
            w.step = taking && done ? Work::Drop : Work::Idle, w.frames = 0, w.since = Clock::now();
        } else {
            g.hold = !taking && w.again && w.frames / 4 % 2 ? kA : 0;
        }
    }
    if (w.step == Work::Idle && !std::equal(hit[side], hit[side] + 3, g.refused)) g.refused[0] = -1;
    if (w.step == Work::Idle || w.step == Work::Put) {   // what the hands hold and are on, for how it is drawn
        uint16_t id = 0;
        const uint8_t kind = places(c, id);
        g.held = !g.item[1] ? 0 : kind == layout::kItemKindBlock ? id & 0x7ffu : vr::kLookPart + items::id_of(g.item[1]);
    }
    for (int s = 0; s < 2; ++s) {
        vr::Aim& t = g.aim[s];
        t.held = s == side ? g.held : 0;
        t.look = t.kind == vr::Aim::Kind::Block ? cells::block(g.base, hit[s][0], hit[s][1], hit[s][2]) & 0x7ffu : t.kind == vr::Aim::Kind::Item ? vr::kLookPart : 0;
    }
    const vr::Aim& a = g.aim[side];
    g.can_take = a.can_take || a.refuses, g.can_put = a.can_put;
    g.coming = point && (w.step == Work::Take || w.step == Work::Drop || (g.item[1] && (!mine || (w.button && w.taking))));   // !mine: it came in this frame. Right after can_put: between the two an A would be nobody's
    g.veiled = (g.item[1] || placing) && point && a.kind != vr::Aim::Kind::None && w.step == Work::Idle && pressed(free[side]);
    g.cannot = (g.item[1] || placing) && !a.can_put && a.kind != vr::Aim::Kind::None && w.step == Work::Idle;
    const Cell& fed = w.step != Work::Idle ? w.free : free[side];
    if (w.step != Work::Idle) aim::set_cells(w.o, w.d, w.hit, w.free);
    else if (a.in_reach) aim::set_cells(o[side], d[side], hit[side], free[side]);
    else aim::clear_pointer();
    g.fed_frames = w.step == Work::Idle && !a.in_reach ? 0 : std::equal(fed, fed + 3, g.fed) ? g.fed_frames + 1 : 1;
    std::copy(fed, fed + 3, g.fed), g.fed_was = cells::block(g.base, fed[0], fed[1], fed[2]);
    const Cell& fed_hit = w.step != Work::Idle ? w.hit : hit[side];
    std::copy(fed_hit, fed_hit + 3, g.fed_hit);
    // a hand that points only because a thing is out is not seen until it has found a place for it, nor when it has had none for a while
    if (a.can_put || !quiet || !(placing || mine)) g.place_at = Clock::now();
    const bool unseen = Clock::now() - g.place_at > kUnseen;
    vr::far_move = point && !vr::move_meant && a.in_reach && !close_by(hit[side]);
    g.shows = mine && point && a.in_reach && !unseen;
    for (int s = 0; s < 2; ++s) {
        vr::Aim t = g.aim[s];
        if (unseen) t = {.took = t.took, .put = t.put, .refused = t.refused, .full = t.full, .stuck = t.stuck, .held = t.held};
        vr::aim_set(s, t);
    }

    const int tell2[14] = {side, hit[side][0], hit[side][1], hit[side][2], free[side][0], free[side][1], free[side][2], me[0], me[1], me[2], a.kind == vr::Aim::Kind::None ? 0 : 1 + a.in_reach, a.can_put, placing, a.refuses};
    if (!std::equal(tell2, tell2 + 14, g.told)) {
        std::copy(tell2, tell2 + 14, g.told);
        char who_is[64] = "";
        if (a.kind == vr::Aim::Kind::Actor) std::snprintf(who_is, sizeof who_is, " (%.0f wide, %.0f high)", static_cast<double>(a.hi[0] - a.lo[0]), static_cast<double>(a.hi[1] - a.lo[1]));
        NXLOG_I(kTag, "%s hand on %d,%d,%d (block %u), free %d,%d,%d, player %d,%d,%d, %s%s", side ? "right" : "left", hit[side][0], hit[side][1], hit[side][2],
                cells::block(g.base, hit[side][0], hit[side][1], hit[side][2]), free[side][0], free[side][1], free[side][2], me[0], me[1], me[2],
                a.kind == vr::Aim::Kind::None ? "nothing" : a.kind == vr::Aim::Kind::Actor ? "a character before it" : a.in_reach ? a.can_put ? "in reach, can place" : a.refuses ? "cannot be taken" : "in reach" : "too far", who_is);
    }
}

// What the hand holds is shown where it would go by the game's own preview of it, see-through and in its shape. The game
// asks the player what is held; ours lies in the bag, so for this one call it gets a copy of the player that holds it: nobody else sees that, and nothing is written.
// ponytail: the hand's item has no room for a colour, a coloured thing keeps the box; the bag's slot would have it
int target_marks(::Ctx* c, uint64_t, void*) {
    constexpr size_t kPlayer = 0x10000;   // past the last field these calls read
    alignas(16) static uint8_t copy[kPlayer];
    static bool within = false;           // the game's thread only
    if (within) return 0;
    const uint64_t marks = c->x[0], player = c->x[1];
    if (!marks || !player || player != aim::player()) return 0;
    if (!g.on) return 0;
    const uint32_t word = static_cast<uint32_t>(g.item[1]) & 0x7fffffffu;
    const bool ours = g.shows && word && !(word & ~items::kIdMask) && guest::ok(player, kPlayer);
    const uint64_t twin = reinterpret_cast<uint64_t>(copy);
    if (ours) {
        std::memcpy(copy, reinterpret_cast<const void*>(player), kPlayer);
        guest::wr<uint32_t>(twin + layout::kPlayerHandState, kPlacing), guest::wr<uint16_t>(twin + layout::kPlayerHandItem, static_cast<uint16_t>(word)), guest::wr<uint16_t>(twin + layout::kPlayerHandPart, 0);
        aim::stand_in(twin);
    }
    within = true;
    guest::call_nf<2, 1>(c, g.base + layout::kTargetMarks, {marks, ours ? twin : player}, {c->v[0].f[0]});
    within = false;
    if (ours) aim::stand_in(0);
    const bool shown = guest::rd<uint8_t>(marks + layout::kMarksPreview) != 0;
    // The hand takes the game's own yes for a whole thing (a table, a cone) too
    g.whole = PKP_GAME_BUILD == 300 && !ours && shown;
    for (uint64_t i = 0; g.whole && i < layout::kMarksShownCount; ++i)
        g.whole = guest::rd<uint16_t>(marks + layout::kMarksShown + i * layout::kMarksShownStride + layout::kMarksShownHandle) == 0xffff;
    // what shows is what a press will do: no as well where somebody stands
    if (ours && shown)
        for (uint64_t i = 0; i < layout::kMarksShownCount; ++i) {
            const uint64_t look = marks + layout::kMarksShown + i * layout::kMarksShownStride + layout::kMarksShownLook;
            if (const uint8_t was = guest::rd<uint8_t>(look); was & 6) guest::wr<uint8_t>(look, static_cast<uint8_t>((was & ~6) | (g.aim[g.side].can_put ? 2 : 4)));
        }
    if (vr::own_preview.exchange(shown) != shown) NXLOG_I(kTag, "the game's own preview %s (item %u%s)", shown ? "is shown" : "is gone", word & items::kIdMask, ours ? ", the hand's" : "");
    return 1;
}

void install(const FeatureInstall& in) {
    g.base = in.base, g.visitor = in.coop;
    if (vr::headset()) key_guide::add({.name = "vr body", .laying_out = &prompts_laid_out});
    if constexpr (PKP_GAME_BUILD == 300)
        if (vr::headset()) in.hooks.add_entry(in.base + layout::kTargetMarks, &target_marks);
    g.reach = 5;
    g.move_reach = 8;
}

}  // namespace

bool vr_build_on() { return g.on; }

const Feature kVrBuildFeature = {.name = "vr_build", .install = &install, .game_frame = &game_frame};

}  // namespace nxrt::games::pkp
