// SPDX-License-Identifier: GPL-3.0-or-later
// [vr] hand_model: the headset session's side of the controllers in the hands (os_android_hands.h draws them, xr_volt.h is their mood).
#include "xr_session.h"
#include "nxrt/hand_art.h"

#if defined(__ANDROID__)
namespace nxrt::os {
xr::Spirit::In Session::feelings(int h) {   // xr_spirit.h
    const Pad::Input& p = pad.newest;
    xr::Spirit::In in;
    vr::Aim a;
    if (vr::aim(h, a)) in.aims = true, in.good = a.took + a.put, in.bad = a.refused;
    in.busy = std::hypot(p.stick[h][0], p.stick[h][1]) > 0.3f || p.trigger[h] > 0.1f || p.grip[h] > 0.1f || p.down[h ? Pad::A : Pad::X] || p.down[h ? Pad::B : Pad::Y] || p.down[h ? Pad::RCLICK : Pad::LCLICK] || (!h && p.down[Pad::MENU]);
    in.gone = pad.asleep.who >> h & 1;
    return in;
}

// One beam of hand h to a place, in this frame. a: what it meets, none over a menu. Returns how many layers.
int Session::ray_layers(const XrPose& head, int h, const float aimed[3], const float to[3], const vr::Aim* a, bool can, bool down, XrCompositionLayerQuad* out) {
    Ray& r = ray[h];
    const double at = static_cast<double>(SDL_GetTicksNS()) * 1e-9;
    float from[3];   // out of the controller's front; it still ends where the hand aims
    if (!hands_3d.tip(h, from)) std::copy(aimed, aimed + 3, from);
    if (at - r.seen > 0.25) r.shown = 0;
    const float dt = static_cast<float>(std::clamp(at - r.seen, 0.0, 0.05));
    r.seen = at, r.shown = std::min(r.shown + dt / 0.18f, 1.f);
    if (a) {
        if (r.known && a->took != r.took) r.sent = at, r.out = false;
        else if (r.known && a->put != r.put) r.sent = at, r.out = true;
        const uint32_t nos = a->refused + pad.vain[h];   // a grip on something too far counts only there
        if (r.known && nos != r.nos) r.no = at;
        r.took = a->took, r.put = a->put, r.nos = nos, r.known = true;
    }
    float len = 0, away = 0, tip[3];
    for (int i = 0; i < 3; ++i) len += (to[i] - from[i]) * (to[i] - from[i]), away += (to[i] - head.pos[i]) * (to[i] - head.pos[i]);
    len = std::sqrt(len), away = std::sqrt(away);
    const float grown = r.shown * (2 - r.shown);
    for (int i = 0; i < 3; ++i) tip[i] = from[i] + (to[i] - from[i]) * grown;
    const float weak = a && !can ? 1 - r.refused : 0;   // out of reach it is thin and pale, but a refusal is to be seen
    r.much = a ? .92f - .37f * weak : .95f, r.waves = std::max(std::round(len / 0.15f), 1.f);
    // the ring lies on what is met, never on a beam still under way; it breathes by its size alone, so nothing is drawn anew for it
    const float ring = r.shown < 1 ? 0 : a ? away * .033f * (can ? 1 + .05f * static_cast<float>(std::sin(at * 5.65)) : 1.35f - .6f * weak) : away * .032f * (down ? .7f : 1.f);
    const float wide = (.0024f + .0016f * .5f * away) * 2 / .30f * (1 - .35f * weak);
    return hands_3d.beam(space, h, from, tip, head.pos, wide, ring, out);
}

// Two controllers' fronts closer than 13 cm: a spark between them, with the right hand's beam while that does not point. Returns how many layers.
int Session::spark_layers(const XrPose& head, XrCompositionLayerQuad* out) {
    float a[3], b[3], far = 0;
    const double at = static_cast<double>(SDL_GetTicksNS()) * 1e-9;
    if (!rays() || at - ray[1].seen < 0.2 || !hands_3d.tip(0, a) || !hands_3d.tip(1, b)) return 0;
    for (int i = 0; i < 3; ++i) far += (a[i] - b[i]) * (a[i] - b[i]);
    if (far > .13f * .13f || far < 1e-5f) return 0;
    if (at - std::exchange(touch_at, at) > .3 && at - felt_at > 2) {
        felt_at = at;
        for (int h = 0; h < 2; ++h) pad.feels(h, "the other", {{0, .35f, 12}, {70, .2f, 10}, {130, .3f, 14}});
    }
    return hands_3d.beam(space, 1, b, a, head.pos, .034f, 0, out);
}

void Session::ray_look(int h, const float col[3], float pull, HandsIn::Hand::Beam& b) {   // for the next picture
    static constexpr float kNo[3] = {1, .70f, .26f};
    Ray& r = ray[h];
    const double at = static_cast<double>(SDL_GetTicksNS()) * 1e-9;
    const float no = static_cast<float>(at - r.no), gone = static_cast<float>(at - r.sent) / (r.out ? .26f : .30f);
    r.refused = no < .07f ? no / .07f : no < .75f ? 1 : std::max(1 - (no - .75f) / .2f, 0.f);
    b.much = at - r.seen < 0.1 ? r.much : 0, b.pull = pull > .05f ? pull : 0, b.refused = r.refused, b.waves = r.waves;
    b.drop = gone >= 0 && gone < 1 ? r.out ? gone : 1 - gone : -1;
    for (int i = 0; i < 3; ++i) b.col[i] = col[i] + (kNo[i] - col[i]) * r.refused;
    if (h && b.much <= 0 && at - touch_at < 0.1) {   // the spark: another shape eight times a second
        static constexpr float kShapes[4] = {2, 3.5f, 2.5f, 3};
        b.much = .95f, b.pull = 1.15f, b.drop = -1, b.refused = 0, b.waves = kShapes[static_cast<int>(std::fmod(at * 8, 4.0))];
    }
}

void Session::draw_hands(const XrPose& now, const float light[2][3]) {
    if (!vr::hand_model() || hands_3d_open < 0) return;
    if (!hands_3d_open && !vr::hand_art.load(std::memory_order_acquire)) return;   // the game layer is not up yet, or has no pictures for them
    if (!hands_3d_open) {   // on a thread of its own: its pipelines are built meanwhile, and the drawings stay so long
        hands_3d_open = 2;
        // [vr] hand_pixels: pixels for a unit of tangent, about what the display shows in the middle
        const int density = static_cast<int>(std::clamp<int64_t>(config_get_int("vr", "hand_pixels", 1400), 600, 2400));
        const int samples = static_cast<int>(config_get_int("vr", "hand_samples", 2));   // 2 or 4 a pixel at the edges: 4 costs a quarter more and only the thinnest lines gain
        hands_3d_opening = std::async(std::launch::async, [this, density, samples] {
          try {
            const uint64_t start = SDL_GetTicksNS();
            vr::HandArt art;
            if (!vr::hand_art.load(std::memory_order_acquire)(art)) return false;   // says why itself
            size_t size = 0;
            void* const mesh = SDL_LoadFile("hands/hands.bin", &size);   // of the app's assets
            if (!mesh) NXLOG_W(kTag, "the hands: no mesh (%s)", SDL_GetError());
            const bool ok = mesh && hands_3d.open(vk_get, vk_instance, vk_gpu, vk_device, gipa, inst, ses, mesh, size, art, density, samples, vk_two);
            SDL_free(mesh);
            if (ok) NXLOG_I(kTag, "the hands: ready after %.0f ms", static_cast<double>(SDL_GetTicksNS() - start) * 1e-6);
            else NXLOG_W(kTag, "the hands cannot be drawn, the drawings stay");
            return ok;
          } catch (const std::exception& e) {   // no memory for the game's lists, for one
            NXLOG_W(kTag, "the hands cannot be drawn (%s), the drawings stay", e.what());
            return false;
          }
        });
    }
    if (hands_3d_open == 2) {
        if (hands_3d_opening.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        hands_3d_open = hands_3d_opening.get() ? 1 : -1;
        if (hands_3d_open < 0) return;
        pad.alive.store(true, std::memory_order_relaxed);
    }
    const Pad::Input& p = pad.newest;
    const double at = static_cast<double>(SDL_GetTicksNS()) * 1e-9;
    const float dt = static_cast<float>(std::min(at - std::exchange(volt_at, at), 0.1));
    HandsIn in;
    in.now = at, in.thread = in.own_queue = vk_two;
    float most = 0;
    for (int s = 0; s < 2; ++s) for (int i = 0; i < 3; ++i) most = std::max(most, light[s][i]);
    // the world's own light: by day white, in a dark place down to 0.72 and its shadow's edge softer, a little of the world's colour in it
    static float dark = 0;
    const bool world = vr::inside() && vr::in_world.load(std::memory_order_relaxed);
    dark += ((world ? 1 - std::clamp(most / 0.35f, 0.f, 1.f) : 0.f) - dark) * std::min(2 * dt, 1.f);
    static float lean[3] = {1, 1, 1};
    for (int i = 0; i < 3; ++i) {
        const float c = world && most > 0.02f ? 1 - 0.12f * (1 - (light[0][i] + light[1][i]) / 2 / most) : 1.f;
        lean[i] += (c - lean[i]) * std::min(2 * dt, 1.f), in.tint[i] = lean[i] * (1 - 0.28f * dark);
    }
    in.soft = 0.12f * dark;
    for (int e = 0; e < 2; ++e) std::copy(now.eye[e], now.eye[e] + 3, in.eye[e]);
    for (int h = 0; h < 2; ++h) {
        const bool upper = p.down[h ? Pad::B : Pad::Y], lower = p.down[h ? Pad::A : Pad::X], press = p.down[h ? Pad::RCLICK : Pad::LCLICK], system = !h && p.down[Pad::MENU];
        xr::Volt::In v;
        v.is = feelings(h);
        float moved = 0;
        for (int i = 0; i < 3; ++i) moved = std::max(moved, std::fabs(p.hold_at[h][i] - volt_seen[h][i]));
        if (p.held[h] && moved > 0.03f) std::copy(p.hold_at[h], p.hold_at[h] + 3, volt_seen[h]), v.is.busy = true;
        // a finger that lies on the trigger, or a hand held out, is no use of it: only a change is. A turn of 6 degrees is one, too
        float along = 0;
        for (int i = 0; i < 4; ++i) along += p.hold_q[h][i] * volt_turned[h][i];
        if (p.held[h] && std::fabs(along) < 0.9986f) std::copy(p.hold_q[h], p.hold_q[h] + 4, volt_turned[h]), v.is.busy = true;
        v.is.busy |= std::exchange(volt_rests[h], p.rests[h]) != p.rests[h];
        v.vain = pad.vain[h];
        const int o_ = 1 - h;
        const bool works = p.held[o_] && (p.trigger[o_] > .3f || p.grip[o_] > .3f || p.down[o_ ? Pad::A : Pad::X] || p.down[o_ ? Pad::B : Pad::Y]);
        if (p.held[h]) {   // at the beam's end, at the other hand when that one does something, else at the player
            const bool end = at - aim_dot_at[h] < 0.1;
            v.sees = end || works ? 2 : 1;
            hands_3d.gaze(h, p.hold_at[h], p.hold_q[h], end ? aim_dot[h] : works ? p.hold_at[o_] : now.pos, v.sees_at);
        }
        std::copy(p.stick[h], p.stick[h] + 2, v.stick), v.trigger = p.trigger[h];
        v.upper = upper, v.lower = lower, v.system = system, v.press = press, v.points = pad.pointing.side == h && !pad.pointing.quiet;
        vr::Aim a;
        v.far = v.points && vr::aim(h, a) && (a.kind == vr::Aim::Kind::Block || a.kind == vr::Aim::Kind::Item) && !a.in_reach;
        HandsIn::Hand& o = in.hand[h];
        const char* const was = volt[h].mood;
        o.look = &volt[h].step(v, at, dt, h == 0);
        if (volt[h].mood != was) NXLOG_I(kTag, "%s hand: %s", h ? "right" : "left", volt[h].mood);
        if (volt[h].mood != was && !std::strcmp(volt[h].mood, "waking")) pad.feels(h, "wake", {{0, .3f, 15}, {120, .45f, 25}});
        o.time = volt[h].time, o.seed = volt[h].seed;
        ray_look(h, o.look->col, v.trigger, o.beam);
        // The one rule: a hand is seen while the headset knows where its controller is. No menu, view, card or loading hides it; asleep or lost it is not held
        hands_there[h] = p.held[h] ? std::min(hands_there[h] + 4 * dt, 1.f) : 0;
        o.on = p.held[h], o.lit = std::max(hands_there[h], .02f);
        std::copy(p.hold_at[h], p.hold_at[h] + 3, o.at), std::copy(p.hold_q[h], p.hold_q[h] + 4, o.q);
        std::copy(p.stick[h], p.stick[h] + 2, o.stick), o.trigger = std::clamp(p.trigger[h], 0.f, 1.f), o.grip = std::clamp(p.grip[h], 0.f, 1.f);
        float (&k)[4] = keys_in[h];
        const bool to[4] = {upper, lower, system, press};   // the buttons only know on and off: 50 ms in, 80 out
        for (int i = 0; i < 4; ++i) k[i] = std::clamp(k[i] + (to[i] ? dt / 0.05f : -dt / 0.08f), 0.f, 1.f);
        o.upper = k[0], o.lower = k[1], o.system = k[2], o.press = k[3];
    }
    hands_3d.draw(in);
    if (!hands_3d.works()) hands_3d_open = -1;   // the drawings come back
}
}  // namespace nxrt::os
#endif
