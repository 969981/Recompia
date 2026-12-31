// SPDX-License-Identifier: GPL-3.0-or-later
// What the headset explains (xr_session.h): the sheet of all buttons, the loading card, the hint cards, the controllers' picture. xr_tips.h decides when,
// VrGuide.kt draws it.
#include "xr_session.h"

#if defined(__ANDROID__)
namespace nxrt::os {
// What the buttons do now, for the cards of the hands. The numbers are VrGuide.kt's too.
// What every input is now, 5 bits each in the order of xr::Buttons: the game's button by its bit, or none; the words on the sheet come from it
// (VrGuide.kt WORDS). Of two buttons at once the one that matters. held: what a longer press is where that differs.
int64_t Session::button_code(unsigned bits) {
    for (const int b : {7, 6, 3, 2, 0, 9, 1, 8, 11, 13, 15, 12, 14, 10, 4, 5})
        if (bits >> b & 1) return b;
    return 16;
}

void Session::button_map(int view, int doing, int64_t& map, int64_t& held) const {
    using xr::Buttons;
    int64_t out[Buttons::Menu], longer[Buttons::Menu];
    for (int i = 0; i < Buttons::Menu; ++i) {
        const Buttons::To& to = pad.buttons.to[std::clamp(view, 0, Buttons::kViews - 1)][doing][i];
        out[i] = button_code(to.brief), longer[i] = button_code(to.two ? to.lasting : 0);
    }
    map = held = 0;
    for (int i = 0; i < Buttons::Menu; ++i) map |= out[i] << 5 * i, held |= longer[i] << 5 * i;
}

// A tile of the sheet, by VrGuide.kt's numbers.
void Session::act(int tile) {
    NXLOG_I(kTag, "the sheet: tile %d", tile);
    pad.tick(ses, pad.on_sheet.side, 0.35f, 15);
    const auto press = [&](SDL_GamepadButton b, uint64_t ms = 100) { pad.send = b, pad.send_until = SDL_GetTicksNS() + ms * 1'000'000; };   // it lasts until the game has read it
    if (tile >= 32) return vr::set_opt(static_cast<vr::Opt>((tile - 32) / 3), (tile - 32) % 3);
    if (tile == 10 || tile == 11) return void(pad.sheet.page = tile == 10 ? xr::Sheet::Settings : xr::Sheet::Buttons);
    pad.sheet.page = xr::Sheet::None;
    switch (tile) {
        case 1: case 2: case 3: case 4: case 5: return vr::set_view(static_cast<vr::View>(tile - 1));
        case 6: front = true, vr::view_home(); return;
        case 7: return press(SDL_GAMEPAD_BUTTON_BACK);
        case 8: return press(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
        case 9: return press(SDL_GAMEPAD_BUTTON_DPAD_UP);
        case 12: vr::settings_asked = true; return;
        case 13:
            lessons.again(), vr::set_tips_done(0);
            if (vr::opt(vr::Opt::Hints) == xr::Lessons::Never) vr::set_opt(vr::Opt::Hints, xr::Lessons::Learned);
            return;
        default: return;
    }
}

void Session::learn(int view, bool help) {
    const Pad::Input& p = pad.newest;
    const bool swap = vr::left_handed();
    const auto far_off = [&](int h) { return std::hypot(p.stick[h][0], p.stick[h][1]); };
    const vr::Over over = vr::over.load(std::memory_order_relaxed);
    static const bool build = config_get_bool("vr", "build", true);
    xr::Lessons::In in;
    in.view = view, in.mode = vr::opt(vr::Opt::Hints) % 3;
    in.play = pad.here && !pad.asleep.who && vr::in_world.load(std::memory_order_relaxed) && over == vr::Over::Play && !g_touches_wanted.load(std::memory_order_relaxed) &&
              !vr::overlay_up.load(std::memory_order_relaxed) && pad.sheet.page == xr::Sheet::None;
    in.walk = far_off(swap ? 1 : 0), in.turn = far_off(swap ? 0 : 1);
    const float* look = p.stick[swap ? 0 : 1];
    in.up = std::fabs(look[1]) > std::fabs(look[0]) ? std::fabs(look[1]) : 0;
    in.near_one = vr::near_one, in.talk = over == vr::Over::Talk, in.menu = over == vr::Over::Screen;
    in.jump = pad.jumps, in.bag = pad.bags, in.help = help;
    in.build = build;
    in.holds = vr::out_to_place, in.food = Pad::doing() == Pad::Food, in.eats = in.food && vr::item_verb, in.pull = p.trigger[swap ? 0 : 1] > 0.5f;
    in.fly = true, in.flown = vr::did.flown, in.behind = vr::did.behind, in.returned = vr::did.returned, in.away = vr::who_away, in.grabbed = vr::did.grabbed, in.turned = vr::did.turned, in.stood = vr::table_puts(), in.placing = vr::placing();
    for (int h = 0; h < 2; ++h) {
        vr::Aim a;
        if (!vr::aim(h, a)) continue;
        in.took += a.took, in.put += a.put, in.full += a.full;
        in.holds |= extras::aim::filled(a.put_lo, a.put_hi);
    }
    const int before = lessons.show;
    if (lessons.step(in, static_cast<double>(SDL_GetTicksNS()) * 1e-9)) {
        vr::set_tips_done(lessons.done);
        NXLOG_I(kTag, "first steps and hints done now %llx", static_cast<unsigned long long>(lessons.done));
    }
    if (lessons.show != before && lessons.show >= 0) NXLOG_I(kTag, "line to do %d shown", lessons.show);
}

int Session::guide_layers(const XrPose& head, XrCompositionLayerQuad* out) {
    const uint64_t now = SDL_GetTicksNS();
    const double at = static_cast<double>(now) * 1e-9;
    const float yaw = std::atan2(head.fwd[0], -head.fwd[2]);
    const int view = static_cast<int>(vr::view());
    const Pad::Input& p = pad.newest;
    const vr::Over over = vr::over.load(std::memory_order_relaxed);
    loading = pad.sheet.page == xr::Sheet::None && cover > 0;
    pad.sheet_may = !loading;
    const int page = loading ? xr::Sheet::Loading : pad.sheet.page;
    vr::sheet_up.store(page != xr::Sheet::None && page != xr::Sheet::Loading, std::memory_order_relaxed);
    const bool touches = g_touches_wanted.load(std::memory_order_relaxed);
    bool looks = false;
    for (int h = 0; h < 2; ++h) {
        float to[3], away = 0, ahead = 0;
        for (int i = 0; i < 3; ++i) to[i] = p.from[h][i] - head.pos[i], away += to[i] * to[i], ahead += to[i] * head.fwd[i];
        away = std::max(std::sqrt(away), 0.05f);
        looks |= glance[h].step(away, ahead / away, page || !p.placed[h] || rays() || touches || pad.pointing.side == h || p.trigger[h] > 0.2f || p.grip[h] > 0.2f, at);
    }
    learn(view, page == xr::Sheet::Buttons || looks);
    const bool wakes = pad.asleep.who && (loading || !page);   // both, the left one, the right one: three lines after the lessons', on the loading card in its last row
    const bool paused = (loading || !page) && g_away.load(std::memory_order_relaxed);   // the headset's own menu is over the game, or a message: it stands still until that is closed. The line after those three, on the loading card in its last row too
    const int line = paused ? xr::Lessons::kLines + 3 : wakes ? xr::Lessons::kLines + pad.asleep.who % 3 : page ? -1 : lessons.show;
    if (page != page_was) {
        if (page != xr::Sheet::Loading && !(page && page_was)) does = Pad::doing();   // it does not change while it is read
        if (!page || !page_was) NXLOG_I(kTag, "the sheet: %s", loading ? "loading" : page ? "open" : "closed");
    }
    if (!page) does = Pad::doing();
    else if (loading) does = Pad::Walk;
    if (line >= 0 && !looks) does = line == xr::Lessons::Take ? Pad::Point : line == xr::Lessons::Place ? Pad::Hold : line == xr::Lessons::Eat ? Pad::Food : Pad::Walk;   // when its button does it
    if (named >= 0 && named != view) name_until = now + 1'500'000'000, name_place.placed = false;
    named = view;
    const float size = vr::held_size.load(std::memory_order_relaxed);
    if (size > 0 && vr::holding()) sign_until = now + 1'200'000'000, sign = std::clamp(static_cast<int>(std::lround(vr::held_away.load(std::memory_order_relaxed) * 10)), 0, 127) | std::clamp(static_cast<int>(std::lround(size * 10)), 1, 31) << 7;
    else if (now >= sign_until) sign = 0;
    const bool name = (now < name_until || sign) && !page;
    const bool pads = !page && (line >= 0 || pad.beam.on || over != vr::Over::Play || vr::overlay_up.load(std::memory_order_relaxed));
    static const bool gesture = config_get_bool("vr", "build", true);

    // in play they are always there, before the big screen too, a little darker than in a menu: they come and go softly, and only where they really are.
    const bool play = !pads && !page && (!vr::inside() || vr::in_world.load(std::memory_order_relaxed));
    const float soft = std::min(static_cast<float>(now - std::exchange(hands_ns, now)) * 1e-9f, 0.05f) * 4;
    for (int h = 0; h < 2; ++h) hands_lit[h] = pads ? 1 : std::clamp(hands_lit[h] + (play && p.placed[h] ? soft : -soft), 0.f, 1.f);
    const bool lit = hands_lit[0] > 0 || hands_lit[1] > 0;

    // the picture (VrGuide.kt has the same bits)
    constexpr int64_t kView = 7 << 4, kLine = 31 << 8, kPage = 3 << 15, kSign = int64_t{4095} << 51;
    int64_t want = does | view << 4 | (line + 1) << 8 | (gesture ? 1 << 13 : 0) | (vr::left_handed() ? 1 << 14 : 0);
    want |= static_cast<int64_t>(page ? page : looks ? xr::Sheet::Buttons : xr::Sheet::None) << 15;
    if (page != xr::Sheet::Settings) want |= static_cast<int64_t>(lessons.ticked) << 50 | static_cast<int64_t>(sign) << 51;   // its choices reach as far
    if (line == xr::Lessons::Help) want |= (lessons.times(xr::Lessons::Bag) ? 1 << 3 : 0) | (lessons.times(xr::Lessons::All) ? 1 << 7 : 0);   // its halves
    int64_t map, longer;
    if (vr::plus_drops.load(std::memory_order_relaxed)) want |= std::numeric_limits<int64_t>::min();   // the menu button goes back there
    button_map(view, does, map, longer);
    if (does == Pad::Hold && vr::own_block.load(std::memory_order_relaxed))   // the game turns only its own things: no word for the four ways then
        for (int i = 0; i < 10; ++i)
            if (const int64_t is = map >> 5 * i & 31; is >= 12 && is <= 15) map |= int64_t{31} << 5 * i;
    if (does == Pad::Food && line != xr::Lessons::Eat && !vr::item_verb.load(std::memory_order_relaxed))   // a thing nobody can eat: no word for the button that eats
        for (int i = 0; i < 10; ++i)
            if (!(map >> 5 * i & 31)) map |= int64_t{31} << 5 * i;
    if (constexpr int at = 5 * xr::Buttons::LGrip; view == static_cast<int>(vr::View::Stage) && (does == Pad::Walk || does == Pad::Point) && (map >> at & 31) == 16 && (longer >> at & 31) == 16)
        longer = (longer & ~(int64_t{31} << at)) | int64_t{18} << at;   // "Hold: fly", VrGuide.kt WORDS
    const bool moved = drawn_map != map || drawn_held != longer;
    int tile = 0;
    const int tall = loading || (page == xr::Sheet::Buttons) ? kSheetH : 900;   // of that page (VrGuide.kt)
    bool live = false;
    for (int h = 0; h < 2 && (pads || hands_lit[h] > 0) && !live; ++h) {   // only what is before the eyes: each picture costs a few milliseconds on another thread
        float ahead = 0, away = 0;
        for (int i = 0; i < 3; ++i) ahead += (p.from[h][i] - head.pos[i]) * head.fwd[i], away += (p.from[h][i] - head.pos[i]) * (p.from[h][i] - head.pos[i]);
        live = p.placed[h] && ahead > 0.6f * std::sqrt(away) && !rays();
    }
    int64_t touch = 0;
    if (page || looks || live) {
        for (int h = 0; h < 2; ++h) {
            for (int k = 0; k < 2; ++k) touch |= static_cast<int64_t>(8 + std::lround(std::clamp(p.stick[h][k], -1.f, 1.f) * 7)) << (8 * h + 4 * k);
            touch |= static_cast<int64_t>(std::lround(std::clamp(p.trigger[h], 0.f, 1.f) * 7)) << (16 + 3 * h) | static_cast<int64_t>(std::lround(std::clamp(p.grip[h], 0.f, 1.f) * 7)) << (22 + 3 * h);
        }
        unsigned held = 0;
        for (int h = 0; h < 2; ++h)
            held |= (std::hypot(p.stick[h][0], p.stick[h][1]) > 0.4f ? 1u << h : 0u) | (p.trigger[h] > 0.35f ? 1u << (Pad::LTRIG + h) : 0u) | (p.grip[h] > 0.5f ? 1u << (Pad::LGRIP + h) : 0u);
        for (int i = Pad::A; i <= Pad::MENU; ++i) held |= p.down[i] ? 1u << i : 0u;
        want |= static_cast<int64_t>(held) << 23;
        if (page == xr::Sheet::Settings)
            for (int i = 0; i < static_cast<int>(vr::Opt::Count); ++i) want |= static_cast<int64_t>(vr::opt(static_cast<vr::Opt>(i))) << (36 + 2 * i);
        if (pad.sheet_here && pad.beam.dot && !loading) {
            tile = art_env->CallIntMethod(art_owner, art_tile, static_cast<jlong>(want), pad.on_sheet.u * kCardW, pad.on_sheet.v * tall);
            if (art_env->ExceptionCheck()) art_env->ExceptionClear(), tile = 0;
        }
        want |= static_cast<int64_t>(tile) << 17;
    }
    if (loading) want |= static_cast<int64_t>((now / 9'000'000'000) % kTips + (load.leg ? 8 : 0)) << 17;   // the tip, and what is waited for
    const bool pushed = touch != asked_touch && now - asked_ns > 50'000'000;   // sticks and triggers: 20 pictures a second at most
    if ((page || looks || line >= 0 || name || pads || lit) && (drawn != want || moved || pushed) &&
        (moved || pushed || ((drawn ^ want) & ~kSign) || !sign || !(drawn & kSign) || now - asked_ns > 150'000'000)) {   // the sign's numbers alone: not at every step
        asked_ns = now, asked_touch = touch;
        const int64_t got = art_env->CallLongMethod(art_owner, art_guide, static_cast<jlong>(want), static_cast<jlong>(map), static_cast<jlong>(longer), static_cast<jlong>(touch));
        if (art_env->ExceptionCheck()) art_env->ExceptionClear(), drawn = -1;
        else {
            if ((got ^ drawn) & (kView | kPage | (page ? 0 : kLine))) drawn_ns = now;
            if (got == want) drawn_map = map, drawn_held = longer;
            drawn = got;
        }
    }
    const auto ready = [&](int64_t part) { return drawn >= 0 && !((drawn ^ want) & part) && now - drawn_ns > 30'000'000; };   // the compositor has it
    const float dt = std::min(static_cast<float>(now - std::exchange(dim_ns, now)) * 1e-9f, 0.05f);
    sheet_turn += std::min(dt / 0.05f, 1.0f) * (vr::turned(yaw - std::exchange(yaw_was, yaw)) / std::max(dt, 0.001f) - sheet_turn);   // as the menus' (stereo_panel.cpp)
    sheet_dim = std::clamp(sheet_dim + (page && !loading ? dt : -dt) / 0.2f, 0.0f, 1.0f);

    if (page) {
        if (!page_was || loading != (page_was == xr::Sheet::Loading)) sheet_place.placed = false;
        if (!page_was) opened_ns = now;
        const bool page_was_open = page_was && page_was != xr::Sheet::Loading;
        if (page_was_open && page != page_was) turned.turn(tile, at);
        page_was = page, line_was = -1;
        const float along = sheet_settle.step(!page_was_open, vr::turned(yaw - sheet_place.yaw), sheet_turn, vr::pressed_new.load(std::memory_order_relaxed), std::atan(1 / 2.4f),
                                              std::atan(std::min(-head.fov[1][0], head.fov[0][1])) - 2 * vr::BarRest::kDeg, dt);
        sheet_place.step(yaw, head.pos, !loading, at);
        if (page_was_open && !loading) sheet_place.yaw += along;
        const float away = loading ? 2.2f : 1.2f, half = away / 2.4f, s = std::sin(sheet_place.yaw), c = std::cos(sheet_place.yaw);   // 45 degrees wide, its words 1.4 high
        pad.sheet_at = {{sheet_place.pos[0] + away * s, sheet_place.pos[1] - 0.06f * away, sheet_place.pos[2] - away * c}, {c, 0, s}, {0, 1, 0}, {half, half * tall / kCardW}, 0};
        if (!ready(kPage)) {
            if (!loading && now - opened_ns > 1'000'000'000) pad.sheet.page = xr::Sheet::None;   // it cannot be drawn: it keeps no button either
            return pad.sheet_here = false;
        }
        opened_ns = now;
        pad.sheet_here = !loading;
        if (tile && tile != tile_was) pad.tick(ses, pad.on_sheet.side, 0.09f, 6);
        tile_was = tile;
        out[0] = art_quad({{0, 0}, {kCardW, tall}}, pad.sheet_at.mid, pad.sheet_at.right, pad.sheet_at.up, 2 * half, 2 * half * tall / kCardW);
        if (const float a = loading ? cover : sheet_settle.shown; tint && a < 0.999f)
            hands_tint[0] = {XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR, nullptr, {a, a, a, a}, {0, 0, 0, 0}}, out[0].next = &hands_tint[0];   // no hands are drawn with it
        if (turned.free(tile, at) && pad.sheet_pressed && tile) act(tile);
        if (!loading) return 1;
        // the bar: the full one is drawn under the cards, its left part and its round end are shown over the empty one
        constexpr int kBarX = 320, kBarY = 236, kBarW = 960, kBarH = 18, kBarAt = kSheetH + 280, kEnd = kBarH / 2;
        const float bar = loaded();
        const float px = 2 * half / kCardW;
        const int long_ = std::max(static_cast<int>(std::lround(bar * kBarW)), kBarH) - kEnd;
        const auto piece = [&](int from, int wide, int at_x) {
            float mid[3];
            const float dx = (static_cast<float>(kBarX + at_x) + static_cast<float>(wide) / 2 - kCardW / 2) * px, dy = (static_cast<float>(tall) / 2 - kBarY - kBarH / 2.0f) * px;
            for (int i = 0; i < 3; ++i) mid[i] = pad.sheet_at.mid[i] + pad.sheet_at.right[i] * dx + pad.sheet_at.up[i] * dy;
            XrCompositionLayerQuad q = art_quad({{from, kBarAt}, {wide, kBarH}}, mid, pad.sheet_at.right, pad.sheet_at.up, static_cast<float>(wide) * px, kBarH * px);
            q.next = out[0].next;
            return q;
        };
        out[1] = piece(0, long_, 0), out[2] = piece(kBarW - kEnd, kEnd, long_);
        return 3;
    }
    page_was = 0, pad.sheet_here = false, tile_was = 0;

    int n = 0;
    for (int h = 0; h < 2; ++h) {
        XrHand hand;
        if (!xr_hand(h, hand)) continue;
        if (glance[h].on && ready(kPage)) {   // its labels in the place of the controller, as large as on the sheet to the eye
            float z[3], away = 0;
            for (int i = 0; i < 3; ++i) z[i] = head.pos[i] - hand.from[i], away += z[i] * z[i];
            away = std::max(std::sqrt(away), 0.05f);
            for (float& v : z) v /= away;
            const float flat = std::hypot(z[0], z[2]), wide = 0.42f * away;
            if (flat < 0.05f) continue;
            const float x[3] = {z[2] / flat, 0, -z[0] / flat}, y[3] = {z[1] * x[2], z[2] * x[0] - z[0] * x[2], -z[1] * x[0]};
            out[n++] = art_quad({{h * kHand, 0}, {kHand, kHandH}}, hand.from, x, y, wide, wide * kHandH / kHand);
        } else if (rays()) {   // draw_hands has them, in every place; never a drawing beside them
        } else if (drawn >= 0 && hands_lit[h] > 0 && (tint || pads || play)) {   // the controllers themselves, at the hands and along them
            float back[3], tip[3];
            for (int i = 0; i < 3; ++i) back[i] = hand.from[i] - 0.13f * hand.dir[i], tip[i] = hand.from[i] + 0.04f * hand.dir[i];
            const int one = beam_quad(head, back, tip, {{kLineW + h * kPadW, kSheetH}, {kPadW, kPadH}}, 0.1275f, out + n);
            n += one;
            if (one && tint && !pads) {
                const float a = hands_lit[h], c = a * 0.8f;
                hands_tint[h] = {XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR, nullptr, {c, c, c, a}, {0, 0, 0, 0}}, out[n - 1].next = &hands_tint[h];
            }
        }
    }
    const auto card = [&](const xr::Still& from, XrRect2Di part, float pitch, float wide) {
        constexpr float away = 1.2f;
        const float s = std::sin(from.yaw), c = std::cos(from.yaw), up = std::sin(pitch), k = std::cos(pitch);
        const float mid[3] = {from.pos[0] + away * k * s, from.pos[1] + away * up, from.pos[2] - away * k * c}, x[3] = {c, 0, s}, y[3] = {-up * s, k, up * c};
        return art_quad(part, mid, x, y, wide, wide * static_cast<float>(part.extent.height) / static_cast<float>(part.extent.width));
    };
    if (name && ready(kView) && !(drawn & kSign) == !sign) {
        name_place.step(yaw, head.pos, true, at);
        out[n++] = card(name_place, {{0, kSheetH + 210}, {kHand, 64}}, 0.0f, 0.62f);
    }
    if (line < 0) return line_was = -1, n;
    if (line_was < 0) line_place.placed = false;
    line_was = line;
    line_place.step(yaw, head.pos, false, at);
    // straight ahead: before the lower part of the big screen, in the world above the character
    float pitch = view == 0 ? -0.24f : 0.1f;
    if ((wakes || paused) && (over != vr::Over::Play || touches || vr::overlay_up.load(std::memory_order_relaxed))) {   // a menu or a talk is up: below it, never over it
        xr::Panel low, all = Pad::panel_now();
        const auto foot = [&](const xr::Panel& p) { return std::atan2(p.mid[1] - p.up[1] * p.half[1] - head.pos[1], std::hypot(p.mid[0] - head.pos[0], p.mid[2] - head.pos[2])); };
        pitch = std::max(std::min(foot(all), Pad::low_panel(low) ? foot(low) : 0.f) - 0.08f, -0.8f);
        if (const int is = line << 1 | ready(kLine); is != std::exchange(line_told, is)) NXLOG_I(kTag, "line %d below a menu: pitch %.2f, %s", line, pitch, ready(kLine) ? "drawn" : drawn < 0 ? "no drawing" : "not drawn yet");
    }
    if (ready(kLine)) out[n++] = card(line_place, {{0, kSheetH}, {kLineW, kLineH}}, pitch, 0.62f);
    return n;
}
}  // namespace nxrt::os
#endif
