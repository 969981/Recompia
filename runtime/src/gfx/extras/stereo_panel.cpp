// SPDX-License-Identifier: GPL-3.0-or-later
// Where the 2D of the game is in the room (stereo_show.h): the panel, the signs, the bar, the cards.
#include "extras/stereo_show.h"

#if defined(__ANDROID__)
namespace nxrt::extras::stereo {
bool Show::same_cuts(const vr::Panel& a, const vr::Panel& b) {   // the same parts of the image, to half a pixel, wherever they stand
    if (a.pieces != b.pieces) return false;
    for (int i = 0; i < a.pieces; ++i) {   // in any order: the far ones come first
        const auto same = [&](const vr::Panel::Piece& q) { return std::equal(q.from, q.from + 4, a.piece[i].from, [](float x, float y) { return std::fabs(x - y) < 1.5e-4f; }); };
        if (std::none_of(b.piece, b.piece + b.pieces, same)) return false;
    }
    return true;
}

// What the 2D is now, and where its panel stands.
void Show::place_panel(const State::Picture& p, bool first) {
    State& s = st();
    float to[4] = {};
    bool full = p.covered || p.signs.menu, dark = p.covered, most = false;         // most: something covers most of the picture
    dev.invalidate_buffer(s.seen);
    const float* v = static_cast<const float*>(s.seen.mapped) + 8 * p.index;       // mean colour and least cover on the border; mean cover there, share of the picture covered, share made black
    if (p.apart) {
        const float k = v[4] > 0.01f ? v[3] / v[4] : 0.0f;
        for (int i = 0; i < 3; ++i) to[i] = v[i] * k;
        to[3] = v[3];
        most = v[5] > 0.5f && !(v[3] > 0.02f && v[0] + v[1] + v[2] < 0.05f);       // not the game's fade through black
    }
    // the 2D is away while the game's black shape closes over the picture (draw_hud)
    // That shape with its hole at the picture's edge is no menu
    const bool shape = !most || (p.signs.over != vr::Over::Screen && vr::Wipe::is(v));
    if (wipe.step((p.apart || p.whole) && !full && shape && !vr::overlay_up.load(std::memory_order_relaxed) ? v[6] : 0.0f, dt))
        NXLOG_I(kTag, "the game's black shape, %.0f %% of the picture at most: the eyes went dark with it", static_cast<double>(wipe.most * 100.0f));
    full |= most && !wipe.on;
    dark |= p.apart && full && v[5] > 0.97f;
    now_s += dt;
    veil = p.apart && !full && v[7] > 0.02f ? v[7] : 0.0f;                         // it lies over all of the picture (a fade, weather): over all of the view then, and off the 2D's parts (draw_hud)
    if (full) std::fill(std::begin(to), std::end(to), 0.0f);                       // a menu: the light goes down everywhere instead (dim)
    const float ease = first || veil > 0.0f ? 1.0f : 0.3f;
    for (int i = 0; i < 4; ++i) around[i] += ease * (to[i] - around[i]);
    dim += (first || dark ? 1.0f : 0.12f) * ((dark ? 0.0f : full && !p.signs.closing ? 0.35f : vr::head_in_solid.load(std::memory_order_relaxed) ? 0.2f : 1.0f) - dim);   // dark at once: there is no whole world to see
    if (wipe.on) dim = wipe.light;
    const bool was_open = opened;
    if (full) menu_left = 0.2f, told = p.signs.menu;                               // a page turn is no new menu
    else menu_left = told ? 0.0f : menu_left - dt;                                 // the game's word has its own time for that
    menu = menu_left > 0.0f;
    opened = menu || p.signs.over == vr::Over::Screen;
    first |= opened && !was_open;                                                  // a menu or any other screen opens straight ahead and stands still
    // In play, on its own layer, the bar at the picture's bottom hangs lower and the counter at the rim: the middle is for the world.
    const vr::Over over = p.signs.over;
    const bool split = hud.on && (p.apart || p.whole) && !menu && over != vr::Over::Screen && !vr::overlay_up.load(std::memory_order_relaxed);
    vr::counter_apart.store(split, std::memory_order_relaxed);
    // In play all of it at kFront instead of the panel's distance and as large to the eye, a talk and the menus stay where they are
    // it waits until the player looks or moves well past it, then comes along until it is ahead again
    // both live, for the sheet's settings: farther away it looks as large as before
    text_size = static_cast<float>(std::clamp<int64_t>(config_get_int("vr", "panel_size", 100), 50, 200)) / 100.0f;
    const float away = static_cast<float>(std::clamp<int64_t>(config_get_int("vr", "panel_distance_cm", 200), 60, 600)) / 100.0f;
    const float width = 1.175f * away * text_size;
    const float yaw = std::atan2(pose.fwd[0], -pose.fwd[2]), off = std::remainder(yaw - panel.yaw, 6.2831853f), far_off = std::fabs(off);
    following = !first && !menu && far_off > (following ? 0.05f : opened ? 0.8f : 0.436f);   // 25 degrees; an open one only when it is out of sight
    // It opens where the head looks, up to 40 degrees down (the stage is below the eyes), never above them, its face to them
    if (!opened) panel.tilt = 0;
    else if (first) panel.tilt = std::clamp(std::asin(std::clamp(pose.fwd[1], -1.0f, 1.0f)), -0.7f, -0.05f);
    if (first) panel.yaw = yaw, std::copy(pose.pos, pose.pos + 3, stand);
    else if (following) panel.yaw += off * std::min(3.0f * dt, 1.0f);
    // vr::MenuSettle. The speed is of the last tenth of a second: one picture's own is too rough
    head_turn += std::min(dt / 0.05f, 1.0f) * (vr::turned(yaw - std::exchange(yaw_was, yaw)) / std::max(dt, 0.001f) - head_turn);
    const float along = settle.step(first && opened, off, head_turn, vr::pressed_new.load(std::memory_order_relaxed), std::atan(0.577f * std::min(text_size, 1.2f)), seen_by_both(), dt);
    if (menu && !first) panel.yaw += along;
    if (first && menu) {
        opened_at = yaw;
        NXLOG_I(kTag, "a menu opens, the head turns %.0f degrees a second", static_cast<double>(head_turn * 57.29578f));
    }
    if (along != 0.0f) came_along = true;
    else if (std::exchange(came_along, false) && menu) NXLOG_I(kTag, "the menu stands, %.1f degrees from where it opened", static_cast<double>(vr::turned(panel.yaw - opened_at) * 57.29578f));
    // The round of moves, over the living world: nearer than what it is painted over, beside the character, whole for both eyes
    const bool wheel = opened && !menu && p.signs.wheel;
    closer = split && over != vr::Over::Talk ? std::min(kFront / away, 1.0f) : 1.0f;
    const float reach = wheel ? 1.0f : closer * away, wheel_w = 0.5f * std::min(text_size, 1.2f);
    if (wheel) {
        constexpr float kDeg = vr::BarRest::kDeg;
        const float gaze[2] = {yaw, std::asin(std::clamp(pose.fwd[1], -1.0f, 1.0f))}, half[2] = {std::atan(0.57f * wheel_w), std::atan(0.36f * wheel_w)};   // of the picture's half width: the wheel with its names and hint
        const float both[2] = {seen_by_both(), std::atan(std::min(-pose.fov[0][2], pose.fov[0][3])) - 2 * kDeg};
        float foot[3];
        in_room(p.signs.me, foot);
        const float x = foot[0] - pose.pos[0], y = foot[1] - pose.pos[1], z = foot[2] - pose.pos[2], flat = std::max(std::hypot(x, z), 0.1f), tall = p.signs.tall / stage.units, a = std::atan2(x, -z), wide = std::atan(0.35f * tall / flat);
        float at[2] = {panel.yaw, panel.tilt};
        wheel_rest.step(gaze, half, {a - wide, std::atan2(y, flat), a + wide, std::atan2(y + 1.1f * tall, flat)}, p.signs.tall > 0 && vr::view() != vr::View::First, both, dt, at);
        panel.yaw = at[0], panel.tilt = at[1];
    } else wheel_rest.open = false;
    for (int i = 0; i < 3; ++i) {
        const float gone = pose.pos[i] - stand[i], past = std::fabs(gone) - 0.25f;
        if (past > 0.0f && !opened) stand[i] += std::copysign(past * 0.1f, gone);
    }
    panel.half[0] = wheel ? wheel_w : menu ? away * 0.577f * std::min(text_size, 1.2f) : 0.5f * closer * width, panel.half[1] = panel.half[0] * 9 / 16;   // a menu: 60 degrees wide
    table.on = p.stage.half > 0.0f;
    if (table.on) beside_table(p, first);
    const float ys = std::sin(panel.yaw), yc = std::cos(panel.yaw), ts = std::sin(panel.tilt), tc = std::cos(panel.tilt);
    if (!table.on) panel.mid[0] = stand[0] + reach * tc * ys, panel.mid[1] = stand[1] + reach * ts - closer * (opened ? 0.0f : split ? 0.3f : 0.1f), panel.mid[2] = stand[2] - reach * tc * yc;
    const float right[3] = {yc, 0, ys}, up[3] = {-ts * ys, tc, ts * yc};
    os::xr_panel(panel.mid, right, up, panel.half[0], panel.half[1]);   // what the controllers point at
    panel.pieces = panel.signs = 0, panel.low = 1;
    if (!split || over != vr::Over::Talk) os::xr_panel_low(nullptr, nullptr, nullptr, 0, 0), speaks = false;
    hang_signs(p, hud.on && (p.apart || p.whole) && !menu && !p.covered && !wipe.on);
    if (split) cut_panel(p, over == vr::Over::Talk), tighten(p);
    else if (panel.signs || panel.tilt != 0.0f) panel.piece[panel.pieces++] = {{0, 0, 1, 1}, {panel.mid[0], panel.mid[1], panel.mid[2]}, panel.yaw, panel.tilt, {panel.half[0], panel.half[1]}};
    if (menu) for (int i = 0; i < panel.pieces; ++i) panel.piece[i].cover *= settle.shown;
    std::lock_guard<std::mutex> lk(s.mu);
    s.panel = panel;
}

void Show::beside_table(const State::Picture& p, bool first) {
    const float X = (p.stage.at[0] - stage.at[0]) / stage.units, Z = (p.stage.at[2] - stage.at[2]) / stage.units, half = p.stage.half / stage.units;
    const float mid[3] = {stage.fx * Z - stage.fz * X, (p.stage.at[1] - stage.at[1]) / stage.units, -stage.fx * X - stage.fz * Z};
    const float axis = std::atan2(-stage.fx, -stage.fz);          // the world's x in the room, as an angle from the room's x to its z
    const float to = std::atan2(pose.pos[2] - mid[2], pose.pos[0] - mid[0]) - axis;   // where the player is, from the model's x
    constexpr float kSide = 1.5707963f;
    if (first || std::fabs(std::remainder(to - table.turn, 4 * kSide)) > 0.62f * kSide) table.turn = std::round(to / kSide) * kSide;   // 56 degrees: well past the corner
    const float off = std::remainder(table.turn - table.yaw, 4 * kSide);
    table.yaw += first ? off : off * std::min(5.0f * dt, 1.0f);
    const float a = axis + table.yaw, n[2] = {std::cos(a), std::sin(a)}, reach = half / std::max(std::fabs(std::cos(table.yaw)), std::fabs(std::sin(table.yaw)));
    const auto from_eye = [&](const float q[3]) { return std::max(std::hypot(q[0] - pose.pos[0], q[1] - pose.pos[1], q[2] - pose.pos[2]), 0.45f); };
    table.edge[0] = mid[0] + n[0] * (reach + 0.07f), table.edge[1] = mid[1] + 0.01f, table.edge[2] = mid[2] + n[1] * (reach + 0.07f);
    table.away = from_eye(table.edge);
    panel.yaw = std::atan2(-n[0], n[1]);
    panel.mid[0] = mid[0] - n[0] * (reach + 0.05f), panel.mid[2] = mid[2] - n[1] * (reach + 0.05f), panel.mid[1] = pose.pos[1] - 0.15f;
    panel.half[0] = 0.55f * std::min(text_size, 1.2f) * from_eye(panel.mid), panel.half[1] = panel.half[0] * 9 / 16, panel.tilt = 0;
    panel.mid[1] = std::max(mid[1] + panel.half[1] + 0.15f, panel.mid[1]);   // above the model, never over it
    // from low down a house or a tower in the model's middle, 17 blocks, reaches higher in the view: its lower edge stays over the line from the eye past that
    const float eye = pose.pos[1] - mid[1], tall = 17 * p.stage.block / stage.units, close_by = std::max(std::hypot(mid[0] - pose.pos[0], mid[2] - pose.pos[2]), 0.3f);
    const float line = eye + (tall - eye) * std::max(std::hypot(panel.mid[0] - pose.pos[0], panel.mid[2] - pose.pos[2]) / close_by, 1.0f);
    const float want = std::clamp(mid[1] + line + 0.02f - (panel.mid[1] - panel.half[1]), 0.0f, 0.5f);
    table.up += first ? want - table.up : (want - table.up) * std::min(3.0f * dt, 1.0f);
    panel.mid[1] += table.up;
    table.over = mid[1] + 0.35f;
}

// What stands over places in the world, each at its place (nxrt/vr_signs.h): the far ones first, so that a near one lies over them.
void Show::hang_signs(const State::Picture& p, bool on) {
    hung_n = 0;
    if (!on || !p.signs.count || os::xr_panel_rows() <= screen.h) return;
    float place[vr::kSigns][3], away[vr::kSigns], x = 0, y = 1.003f, row = 0;
    vr::SignWall::At wall_at[vr::kSigns];
    vr::Signs placed;   // those the wall hangs, in the picture's order
    int nth[vr::kSigns] = {};
    for (int i = 0; i < p.signs.count; ++i)
        if (p.signs.sign[i].stand == vr::Stand::Place) in_room(p.signs.sign[i].at, place[nth[i] = placed.count]), placed.sign[placed.count++] = p.signs.sign[i];
    for (int i = 0; i < placed.count && table.on; ++i) place[i][1] = std::max(place[i][1], table.over);
    vr::Pose head;
    for (int i = 0; i < 3; ++i) head.pos[i] = pose.pos[i], head.right[i] = pose.right[i], head.up[i] = pose.up[i], head.fwd[i] = pose.fwd[i];
    wall.hang(head, placed, place, dt, wall_at);
    for (int i = 0; i < p.signs.count; ++i) {
        const vr::Sign& g = p.signs.sign[i];
        const float w = g.from[2] - g.from[0], h = g.from[3] - g.from[1], gap = 0.003f;
        if (x + w > 1) x = 0, y += row + gap, row = 0;
        Hung& n = hung[hung_n++];
        vr::SignWall::At at = {};
        const bool there = g.stand == vr::Stand::Place ? (at = wall_at[nth[i]]).on : g.stand == vr::Stand::Bar || card(g, at);
        n = {g, {x, y}, there && y + h <= 1 + vr::kSignRows};
        x += w + gap, row = std::max(row, h);   // also for one that is away: the layer is drawn less often than this is asked
        if (!n.on) continue;
        if (g.stand == vr::Stand::Bar) continue;   // cut_panel
        float d2 = 0;
        for (int k = 0; k < 3; ++k) d2 += (at.mid[k] - pose.pos[k]) * (at.mid[k] - pose.pos[k]);
        int to = panel.pieces++;
        for (; to > 0 && away[to - 1] < d2; --to) panel.piece[to] = panel.piece[to - 1], away[to] = away[to - 1];
        away[to] = d2;
        panel.piece[to] = {{n.to[0], n.to[1], n.to[0] + w, n.to[1] + h}, {at.mid[0], at.mid[1], at.mid[2]}, at.yaw, at.tilt, {at.half[0], at.half[1]}};
        float ahead = 0;
        for (int k = 0; k < 3; ++k) ahead += (at.mid[k] - pose.pos[k]) * pose.fwd[k];
        panel.piece[to].lose = 2 - ahead / std::max(std::sqrt(d2), 0.01f);   // 1 straight ahead, 3 behind
    }
    panel.signs = panel.pieces;
}

// The item bar is at the hand that does not point, a little nearer than the controller, and faces the eyes. As
// another thing is chosen it comes into view for a moment. out: its direction from the head and how far; false: no such hand.
bool Show::bar_in_hand(float out[3]) {
    vr::Hand h;
    if (!vr::hand(vr::left_handed() ? 1 : 0, h)) return held_for = 0, false;
    const float to[3] = {h.from[0] - pose.pos[0], h.from[1] - 0.04f - pose.pos[1], h.from[2] - pose.pos[2]}, d = std::sqrt(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
    if (!(d > 0.05f)) return held_for = 0, false;
    const float gaze = std::atan2(pose.fwd[0], -pose.fwd[2]), up = std::asin(std::clamp(pose.fwd[1], -1.0f, 1.0f));
    float is[3] = {std::atan2(to[0], -to[2]), std::asin(std::clamp(to[1] / d, -1.0f, 1.0f)) - 0.09f, std::clamp(d - 0.05f, 0.35f, 0.8f)};
    const uint64_t at = vr::bar_stepped.load(std::memory_order_relaxed);
    if (at && qpc::now_ns() - at < 2'000'000'000) is[0] = gaze + std::clamp(vr::turned(is[0] - gaze), -0.3f, 0.3f), is[1] = std::max(is[1], up - 0.36f);
    const float ease = held_for > 0 ? std::min(14.0f * dt, 1.0f) : 1.0f;
    held_for += dt;
    in_hand[0] += ease * vr::turned(is[0] - in_hand[0]);
    for (int i = 1; i < 3; ++i) in_hand[i] += ease * (is[i] - in_hand[i]);
    return std::copy(in_hand, in_hand + 3, out), true;
}

float Show::keep_clear(const State::Picture& p, const float from[3], const float half[2], float at[3]) {
    const vr::View view = vr::view();
    if (view == vr::View::First || !(p.signs.tall > 0)) return rest.fresh = true, 0.0f;
    float foot[3];
    in_room(p.signs.me, foot);
    const float x = foot[0] - from[0], y = foot[1] - from[1], z = foot[2] - from[2], flat = std::max(std::hypot(x, z), 0.1f), tall = p.signs.tall / stage.units, a = std::atan2(x, -z);
    const float wide = std::atan(0.35f * tall / flat);
    const vr::Box who = {a - wide, std::atan2(y, flat), a + wide, std::atan2(y + 1.1f * tall, flat)};
    const float want[2] = {at[0], at[1]}, away = rest.step(want, half, who, (view == vr::View::Third ? -50 : -60) * vr::BarRest::kDeg, dt, at);
    return away;
}

void Show::see_through(const float mid[3], float yaw, float tilt, float half_w, float half_h) {
    vr::Hand h;
    bool through = false;
    if (vr::hand(vr::left_handed() ? 0 : 1, h) && h.point) {
        const float s = std::sin(yaw), c = std::cos(yaw), st = std::sin(tilt), ct = std::cos(tilt), n[3] = {-ct * s, -st, ct * c}, right[3] = {c, 0, s}, up[3] = {-st * s, ct, st * c};
        float to = 0, along = 0, x = 0, y = 0;
        for (int i = 0; i < 3; ++i) to += (mid[i] - h.from[i]) * n[i], along += h.dir[i] * n[i];
        const float t = std::fabs(along) > 1e-3f ? to / along : -1, room = bar_cover < 0.9f ? 1.25f : 1.0f;   // back only when it is well out of it
        for (int i = 0; i < 3; ++i) x += (h.from[i] + t * h.dir[i] - mid[i]) * right[i], y += (h.from[i] + t * h.dir[i] - mid[i]) * up[i];
        through = t > 0 && std::fabs(x) < room * half_w && std::fabs(y) < room * half_h;
    }
    bar_cover += std::min(10.0f * dt, 1.0f) * ((through ? 0.25f : 1.0f) - bar_cover);
}

// Where a card of its own hangs. False: not now.
// ponytail: a new text in a card that stays up is not seen as a new one; by the texture of its cell if that matters
bool Show::card(const vr::Sign& g, vr::SignWall::At& at) {
    Card* c = nullptr;
    for (Card& k : cards) if (k.id == g.id) c = &k;
    for (Card& k : cards) if (!c && now_s - k.seen > 1.5f) c = &k;
    if (!c) return false;
    const float gaze = std::atan2(pose.fwd[0], -pose.fwd[2]), up = std::asin(std::clamp(pose.fwd[1], -1.0f, 1.0f));
    const bool ahead = g.stand == vr::Stand::Ahead;
    if (c->id != g.id || now_s - c->seen > 1.5f) *c = {g.id, now_s, now_s, gaze, up + 0.16f};
    c->seen = now_s;
    if (!ahead && now_s - c->since > 6) return false;
    if (ahead) {   // it stays in view, but does not hang on the head
        const float to[2] = {gaze + std::clamp(vr::turned(c->yaw - gaze), -0.15f, 0.15f), std::clamp(c->pitch, up + 0.08f, up + 0.24f)}, ease = std::min(5.0f * dt, 1.0f);
        c->yaw += ease * vr::turned(to[0] - c->yaw), c->pitch += ease * (to[1] - c->pitch);
    } else c->yaw = panel.yaw - 0.47f, c->pitch = 0.12f;   // 27 degrees to the left
    if (table.on) c->pitch = std::max(c->pitch, 0.0f);   // the model is lower
    const float d = 2 * closer, px = vr::SignWall::pixel(2) * (ahead ? 1.0f : 0.75f), k = std::cos(c->pitch);
    at = {{pose.pos[0] + d * k * std::sin(c->yaw), pose.pos[1] + d * std::sin(c->pitch), pose.pos[2] - d * k * std::cos(c->yaw)}, c->yaw, c->pitch,
          {d * std::tan(0.5f * px * 1920 * (g.from[2] - g.from[0])), d * std::tan(0.5f * px * 1080 * (g.from[3] - g.from[1]))}, true};
    return true;
}

// The 2D in play, in pieces (vr::Panel::Piece): what is at the picture's bottom lower and turned to the eyes, the frame rate counter at the rim.
void Show::cut_panel(const State::Picture& p, bool talk) {
    struct Plane { float mid[3], yaw, tilt, half[2]; };   // where all of the picture would be
    const Plane flat = {{panel.mid[0], panel.mid[1], panel.mid[2]}, panel.yaw, 0, {panel.half[0], panel.half[1]}};
    const auto add = [&](const Plane& at, float x0, float y0, float x1, float y1) {
        const float x = (x0 + x1 - 1) * at.half[0], y = (1 - y0 - y1) * at.half[1], s = std::sin(at.yaw), c = std::cos(at.yaw), st = std::sin(at.tilt), ct = std::cos(at.tilt);
        panel.piece[panel.pieces++] = {{x0, y0, x1, y1}, {at.mid[0] + x * c - y * st * s, at.mid[1] + y * ct, at.mid[2] + x * s + y * st * c}, at.yaw, at.tilt, {(x1 - x0) * at.half[0], (y1 - y0) * at.half[1]}};
    };
    const auto through = [](const float at[3], float yaw, float tilt, float half_w, float u, float v) {   // the plane that has the picture's point u, v there
        const float s = std::sin(yaw), c = std::cos(yaw), st = std::sin(tilt), ct = std::cos(tilt), hh = half_w * 9 / 16, x = (1 - 2 * u) * half_w, y = (2 * v - 1) * hh;
        return Plane{{at[0] + x * c - y * st * s, at[1] + y * ct, at[2] + x * s + y * st * c}, yaw, tilt, {half_w, hh}};
    };
    // the plane that has the picture's point u, v that far from straight ahead and faces the eyes there
    const auto seen = [](const float* from, float yaw, float above, float away, float half_w, float u, float v) {
        const float s = std::sin(yaw), c = std::cos(yaw), st = std::sin(above), ct = std::cos(above), hh = half_w * 9 / 16, x = (1 - 2 * u) * half_w, y = (2 * v - 1) * hh;
        return Plane{{from[0] + away * ct * s + x * c - y * st * s, from[1] + away * st + y * ct, from[2] - away * ct * c + x * s + y * st * c}, yaw, above, {half_w, hh}};
    };
    const auto facing = [&](float aside, float above, float away, float half_w, float u, float v) { return seen(stand, panel.yaw + aside, above, away, half_w, u, v); };
    constexpr float down = 38 * 0.0174533f;
    const float cut = panel.low = vr::kBarFrom;
    Plane low = facing(0, -down, 1.6f, (talk ? 0.94f : 0.6f) * text_size, 0.5f, 0.5f * (1 + cut));   // a talk is for reading: four fifths of its size on the big screen, as the panel
    float out_of_way = 0;
    // The bar with its hints a quarter larger, the list beside it and the counter by half, where that fits: their lines are 0.6 and 0.9 degrees high
    if (talk || table.on) held_for = 0, rest.fresh = true;
    else {
        float at[3] = {panel.yaw, -down, 1.6f};
        const bool held = bar_in_hand(at);
        const float* from = held ? pose.pos : stand;
        float half_w = (held ? 0.5f * at[2] : 0.6f) * 1.25f * text_size;
        if (!held) {
            // it waits for the head only so long as both eyes see all of it, the list at its left end too
            const float gaze = std::atan2(pose.fwd[0], -pose.fwd[2]), room = std::max(seen_by_both() - std::atan(1.1f * half_w / at[2]), 0.1f);
            at[0] = gaze + std::clamp(vr::turned(at[0] - gaze), -room, room);
            // Nearer than what it is painted over, else the eyes see it behind that and in front of it at once: things that stand on the ground under it are
            // 1.1 to 1.4 m away in Stage. Always there, so it does not move in depth; as large as at 1.6 m; seen from the head, which leans past it.
            // ponytail: what comes nearer than 1 m is covered still (vr::stage_clear takes most of it away); fade the bar there if that is seen
            const float c = std::cos(at[1]), to[3] = {stand[0] + kFront * c * std::sin(at[0]) - pose.pos[0], stand[1] + kFront * std::sin(at[1]) - pose.pos[1], stand[2] - kFront * c * std::cos(at[0]) - pose.pos[2]};
            const float d = std::max(std::sqrt(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]), 0.1f);
            half_w *= kFront / at[2];
            at[0] = std::atan2(to[0], -to[2]), at[1] = std::asin(std::clamp(to[1] / d, -1.0f, 1.0f)), at[2] = std::clamp(d, 0.7f * kFront, 1.1f * kFront);
            from = pose.pos;
        }
        const float half[2] = {std::atan(half_w / at[2]), std::atan(half_w * 9 / 16 * (1 - cut) / at[2])};
        out_of_way = keep_clear(p, from, half, at);
        low = seen(from, at[0], at[1], at[2], half_w, 0.5f, 0.5f * (1 + cut));
    }
    // A talk's text stands over the head of the one who speaks, as far away as they are, its answers beside it
    const bool there = talk && !table.on && p.signs.talks;
    constexpr float kLeft = vr::kAnswers[0], kUp = 0.30f;
    const float kTo = there ? kUp : vr::kAnswers[1];
    if (there) {
        float w[3];
        in_room(p.signs.talker, w);
        for (int i = 0; i < 3; ++i) w[i] -= pose.pos[i];
        const float kWide = 0.47f * text_size, kTall = kWide * 9 / 8 * (1 - vr::kBarFrom);   // half the picture's width and the text's height at 1 m
        const float d = std::max(std::sqrt(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]), 0.01f), a = std::atan2(w[0], -w[2]), b = std::asin(w[1] / d), gaze = std::atan2(pose.fwd[0], -pose.fwd[2]);
        const float off[2] = {std::clamp(vr::turned(a - gaze), -0.42f, 0.42f) - vr::turned(a - gaze), std::clamp(b + 0.06f + 0.5f * kTall, -0.42f, 0.31f) - b};   // never further aside than can be read, nor higher than 18 degrees
        for (int i = 0; i < 2; ++i) speaks_off[i] += (speaks ? std::min(6.0f * dt, 1.0f) : 1.0f) * (off[i] - speaks_off[i]);
        const float away = std::clamp(d, 1.0f, 4.5f);
        low = seen(pose.pos, a + speaks_off[0], b + speaks_off[1], away, kWide * away, 0.5f, 0.5f * (1 + cut));
    }
    speaks = there;
    vr::answers_from.store(kTo, std::memory_order_relaxed);
    if (table.on) low = through(table.edge, panel.yaw, -0.8f, (talk ? 0.59f : 0.375f) * table.away * text_size, 0.5f, cut);
    if (talk) {   // its answers, on the right, reach a little below the cut
        add(low, 0, cut, kLeft, 1), add(low, kLeft, kTo, 1, 1);
        if (!there) add(flat, kLeft, cut, 1, kTo);
        const float s = std::sin(low.yaw), c = std::cos(low.yaw), st = std::sin(low.tilt), right[3] = {c, 0, s}, up[3] = {-st * s, std::cos(low.tilt), st * c};
        os::xr_panel_low(low.mid, right, up, low.half[0], low.half[1]);
    } else {
        const int from = panel.pieces;
        add(low, 0, cut, 1, 1);
        const vr::Panel::Piece& bar = panel.piece[from];
        see_through(bar.mid, bar.yaw, bar.tilt, bar.half[0], bar.half[1]);
        {   // the list of hints left of the bar a fifth larger still, away from it and up. One piece more, not one for each hint: every piece is a layer, and there are 16
            constexpr float kList = 0.205f, kMore = 1.2f;   // where the bar begins
            const float x = (2 * kList - 1) * low.half[0] * (1 - kMore), y = -low.half[1] * (1 - kMore), s = std::sin(low.yaw), c = std::cos(low.yaw), st = std::sin(low.tilt);
            panel.pieces = from;
            add(low, kList, cut, 1, 1);
            add({{low.mid[0] + x * c - y * st * s, low.mid[1] + y * std::cos(low.tilt), low.mid[2] + x * s + y * st * c}, low.yaw, low.tilt, {low.half[0] * kMore, low.half[1] * kMore}}, 0, cut, kList, 1);
        }
        for (int i = from; i < panel.pieces; ++i) panel.piece[i].cover = bar_cover;
    }
    // the cards that belong to the bar, one over the other above it: its plane goes on upwards; below it while the character is above
    const bool below = out_of_way > 0.5f;
    float row = below ? 1.01f : cut - 0.01f;
    for (int i = 0; i < hung_n && !talk; ++i) {
        const Hung& n = hung[i];
        if (!n.on || n.sign.stand != vr::Stand::Bar) continue;
        const float w = n.sign.from[2] - n.sign.from[0], h = n.sign.from[3] - n.sign.from[1];
        if (below) row += h + 0.005f;
        add(low, 0.5f - 0.5f * w, row - h, 0.5f + 0.5f * w, row);
        if (!below) row -= h + 0.005f;
        vr::Panel::Piece& q = panel.piece[panel.pieces - 1];
        q.from[0] = n.to[0], q.from[1] = n.to[1], q.from[2] = n.to[0] + w, q.from[3] = n.to[1] + h, q.lose = 4;   // before any sign
    }
    const vr::CounterAt counter = vr::counter_at.load(std::memory_order_relaxed);
    const float w = counter.of(counter.right), y0 = counter.of(counter.top), y1 = counter.of(counter.bottom);
    static int pictures = 0, without = 0;   // tests: the counter is on and has no piece
    without += counter.on && !counter.right;
    if (++pictures == 720) {
        NXLOG_I(kTag, "counter: %d of 720 pictures of the panel without its piece while it is on", without);
        pictures = without = 0;
    }
    const float top = there ? kUp : 0, right_to = there ? kLeft : 1;   // the answers' rows are at the talk's place
    if (there) add(flat, 0, 0, 1, top);
    if (!(w > 0 && w < 0.65f && y0 > top && y1 > y0 && y1 < cut)) return add(flat, 0, top, right_to, cut);
    add(flat, 0, top, right_to, y0), add(flat, w, y0, right_to, y1), add(flat, 0, y1, right_to, cut);
    // The counter: 24 degrees to the right and 19 up, upright and even with the panel; on the left when a sign is there, away when one is there too.
    for (int turn = 0; turn < 2; ++turn, counter_side = -counter_side) {
        const float a = panel.yaw + 0.42f * counter_side, s = std::sin(panel.yaw), c = std::cos(panel.yaw), away = 2.0f * closer;
        const float as_drawn = (y1 - y0 > 0.08f ? 1.0f : 0.7f) * panel.half[0], room = away * std::tan(std::max(seen_by_both() - 0.42f, 0.0f)) / w;   // so large both eyes have all of it
        const float hw = std::max(std::min(1.5f * as_drawn, room), as_drawn), hh = hw * 9 / 16;
        const float x = (1 - w) * hw, y = (y0 + y1 - 1) * hh, up = std::sin(0.33f) * away, out = std::cos(0.33f) * away;
        const Plane at = {{stand[0] + out * std::sin(a) + x * c, stand[1] + up + y, stand[2] - out * std::cos(a) + x * s}, panel.yaw, 0, {hw, hh}};
        add(at, 0, y0, w, y1);
        vr::Panel::Piece& it = panel.piece[panel.pieces - 1];
        if (std::none_of(panel.piece, panel.piece + panel.signs, [&](const vr::Panel::Piece& q) { return vr::overlap(pose.pos, it, q); })) {
            break;
        }
        --panel.pieces;
    }
}

// Each part of the picture only as large as what is drawn in it, an empty one not at all; where it was. The signs' own parts are tight already.
void Show::tighten(const State::Picture& p) {
    if (!p.parts) return;
    const auto* const cells = reinterpret_cast<const uint32_t*>(static_cast<const char*>(st().seen.mapped) + kPartsAt + kPartsEach * p.index);   // invalidated in place_panel
    tight.next();
    int kept = panel.signs;
    for (int i = panel.signs; i < panel.pieces; ++i) {
        vr::Panel::Piece q = panel.piece[i];
        float to[4] = {q.from[0], q.from[1], q.from[2], q.from[3]};
        if (to[3] <= 1.0f) {
            if (!tight.fit(cells, p.waiting, p.waits, dt, to)) continue;
            cut_piece(q, to);
        }
        panel.piece[kept++] = q;
    }
    if (!kept && panel.pieces) {   // no parts would be all of it (os::xr_shown): a corner, which is empty
        vr::Panel::Piece& q = panel.piece[kept++];
        const float corner[4] = {q.from[0], q.from[1], q.from[0] + 0.01f, q.from[1] + 0.01f};
        cut_piece(q, corner);
    }
    panel.pieces = kept;
}
}  // namespace nxrt::extras::stereo
#endif
