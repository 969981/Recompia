// SPDX-License-Identifier: GPL-3.0-or-later
// World client: the server's animation state on this client's bodies (pkp_world_remote_anim.h).
#include "world/client/pkp_world_remote_anim.h"

#include <array>
#include <cstdio>
#include <map>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_anim.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::client::remote_anim {
namespace {

using proto::kTag;
namespace L = layout;

// The last face asked for. A body that has another one all the same (from a motion of this game's own) is asked once a second.
struct Face {
    int last = -1;
    int eye_last = -1;
    double at = 0;
};
struct ResAnim {
    uint16_t action = 0;
    proto::Carried carried;
    uint16_t motion = 0;
    double motion_s = 0;
    // in a talk: the last state logged, and the fade the server's state was given for
    uint16_t talk_motion = 0;
    bool talk_logged = false, fade_logged = false, fade_here = false;
    uint64_t fade_actor = 0;
    bool fade_differs = false, fade_ours = false;   // ours: hidden from the server's state, so nothing here ends it
    double fade_differs_s = 0;
    proto::Held held;
    double held_s = 0;
    unsigned held_logs = 0;
    Face face;
    anim::EffectSeen effect;
};
struct BodyAnim {
    Face face;
    uint16_t form = 0, motion = 0, server_motion = 0, server_action = 0;
    double motion_s = 0, form_s = 0;
    bool changing = false, late = false;
    uint16_t seen_motion = 0, seen_server = 0;
    unsigned motion_logs = 0;
    unsigned action_logs = 0, carried_logs = 0, held_logs = 0, water_logs = 0;
    proto::Held held;   // asked for last
    double held_s = 0;
    uint64_t plays = 0, refused = 0, overridden = 0;
    bool logged = false;
};

uint64_t g_base = 0;
std::map<uint16_t, ResAnim> g_res;   // chara -> the last reported pose
std::array<BodyAnim, players::kSlots> g_body{};
uint64_t g_res_motion_plays = 0, g_res_motion_refused = 0;

// A motion played by its index leaves the face of the one before: creatures slept with open eyes or stood with closed ones (#1640, #1664).
void face(::Ctx* c, const char* who, unsigned number, uint64_t actor, Face& f, const proto::Anim& want, double t) {
    static uint32_t expr_lines = 0;   // game thread
    if (anim::show_expr(actor, want.expr_id, want.expr_default) && (++expr_lines <= 200 || expr_lines % 100 == 0))
        NXLOG_I(kTag, "remote anim: %s %u expr -> %u (default %u) with motion %u (line %u)", who, number, want.expr_id, want.expr_default, want.motion, expr_lines);
    static uint32_t eye_lines = 0;   // game thread
    if (want.eye_mode != f.eye_last || t - f.at >= kFaceRetrySeconds) {
        f.eye_last = want.eye_mode;
        if (anim::show_eye_mode(c, g_base, actor, want.eye_mode) && (++eye_lines <= 200 || eye_lines % 100 == 0))
            NXLOG_I(kTag, "remote anim: %s %u eye_mode -> %u with motion %u (face %u, line %u)", who, number, want.eye_mode, want.motion, want.face, eye_lines);
    }
    if (want.face == f.last && t - f.at < kFaceRetrySeconds) return;
    f.last = want.face;
    f.at = t;
    static uint32_t lines = 0;   // game thread
    if (anim::show_face(c, g_base, actor, want) && (++lines <= 200 || lines % 100 == 0))
        NXLOG_I(kTag, "remote anim: %s %u has face %u with motion %u (holds %u, eye %u, line %u)", who, number, want.face, want.motion, want.face_holds, want.eye_mode, lines);
}

// Lines about creatures in a talk have their own limit: the general one is used up long before the first talk.
bool talk_line() {
    static uint32_t lines = 0;   // game thread
    return ++lines <= 600 || lines % 100 == 0;
}

}  // namespace

void start(uint64_t base) {
    g_base = base;
    g_res.clear();
    g_body.fill(BodyAnim{});
    g_res_motion_plays = g_res_motion_refused = 0;
}

void resident_gone(uint16_t chara) { g_res.erase(chara); }

void area_load() {
    g_res.clear();
    g_body.fill(BodyAnim{});
}

void resident(::Ctx* c, uint16_t chara, uint64_t a, const proto::Anim& want, bool talks, double t) {
    if (!g_base) return;
    ResAnim& r = g_res[chara];
    anim::show_carried(a, want.carried);
    bool loaded = false;
    const uint16_t have_m = anim::motion_index(c, g_base, a, &loaded);
    if (r.carried != want.carried || (anim::gathering(want.action) && r.action != want.action)) {
        float at[4] = {};
        players::position(a, at);
        NXLOG_I(kTag, "remote anim: resident %u at %.0f %.0f %.0f server action %u motion %u -> %u loaded %d carrying block %u object %u item %u",
                chara, at[0], at[1], at[2], want.action, have_m, want.motion, int(loaded), want.carried.block, want.carried.part, want.carried.item);
    }
    r.action = want.action;
    r.carried = want.carried;
    static uint32_t effect_lines = 0;   // game thread
    if (anim::show_effect(c, g_base, a, want, r.effect, t) && (++effect_lines <= 200 || effect_lines % 100 == 0))
        NXLOG_I(kTag, "remote anim: resident %u effect %u (loop %u, number %u; line %u)", chara, want.effect, want.effect_loop, want.effect_seq, effect_lines);
    if (!(want.held == r.held) || t - r.held_s >= kHeldRetrySeconds) {
        r.held = want.held;
        r.held_s = t;
        if (anim::show_held(c, g_base, a, want.held) && (++r.held_logs <= 60 || r.held_logs % 100 == 0))
            NXLOG_I(kTag, "remote anim: resident %u now holds kind %u slot %u id %u (change %u)",
                    chara, want.held.kind, want.held.slot, want.held.id, r.held_logs);
    }
    if (talks && (!r.talk_logged || have_m != r.talk_motion) && talk_line())
        NXLOG_I(kTag, "remote anim: creature %u in a talk: motion %u -> %u by this game (server %u, last one played from the server %u, %.2f s ago)",
                chara, r.talk_motion, have_m, want.motion, r.motion, r.motion_s > 0 ? t - r.motion_s : -1.0);
    r.talk_logged = talks;
    r.talk_motion = have_m;
    // The game unloads distant bodies. Accept the latest pose as soon as the movement component comes back.
    if (!loaded || !want.motion) {
        r.motion = 0;
        r.face.last = -1;
        return;
    }
    if (have_m == want.motion) {
        r.motion = want.motion;
        face(c, "resident", chara, a, r.face, want, t);
        return;
    }
    const bool fresh = want.motion != r.motion;
    if (talks && !fresh) return;   // keep client-triggered inline talk gestures (<$motion>) instead of replaying the server's unchanged idle
    if (!fresh && t - r.motion_s < kMotionReplaySeconds) return;
    r.motion = want.motion;
    r.motion_s = t;
    uint16_t chara_num = chara;
    if (guest::ok(a, 8)) {
        const uint64_t vt = guest::rd<uint64_t>(a);
        if (vt && guest::ok(vt + L::kActorCharaNumber, 8)) {
            if (const uint64_t fn = guest::rd<uint64_t>(vt + L::kActorCharaNumber))
                chara_num = static_cast<uint16_t>(guest::call(c, fn, a) & 0xffff);
        }
    }
    const bool ok = anim::play_motion(c, g_base, a, chara_num, want.motion);
    ++(ok ? g_res_motion_plays : g_res_motion_refused);
    if (ok) r.face.last = -1;
    face(c, "resident", chara, a, r.face, want, t);
    if (talks) {
        r.talk_motion = anim::motion_index(c, g_base, a);
        if (talk_line())
            NXLOG_I(kTag, "remote anim: creature %u in a talk: motion %u -> %u by the server's state (server %u, %s, %s)", chara, have_m, r.talk_motion,
                    want.motion, fresh ? "new" : "played again", ok ? "played" : "refused");
    }
    if (g_res_motion_plays + g_res_motion_refused <= 20 || (g_res_motion_plays + g_res_motion_refused) % 500 == 0)
        NXLOG_I(kTag, "remote anim: resident %u (chara_num %u) action %u motion %u -> %u: %s (now %u)",
                chara, chara_num, anim::action(a), have_m, want.motion, ok ? "played" : "refused", anim::motion_index(c, g_base, a));
}

// A bridge (#1270). A motion's own events hide and show the creature. In a talk the script that picks the next motion runs only on the server,
// so nothing here takes back a fade the server's creature does not have. The game's own fade function gets the server's value, once per
// difference. The game's timer for that fade is left alone.
void resident_fade(::Ctx* c, uint16_t chara, uint64_t a, bool hidden, bool talks, double t) {
    if constexpr (L::kBodyFades != 0) {
        if (!g_base) return;
        ResAnim& r = g_res[chara];
        if (r.fade_actor != a) {   // made again: its fades start over
            r.fade_actor = a;
            r.fade_logged = r.fade_differs = r.fade_ours = false;
        }
        const auto now_hidden = [a] { return (guest::rd<uint32_t>(a + L::kBodyFades) & (1u << L::kActorTimerFade)) != 0; };
        const bool here = now_hidden();
        if (!here) r.fade_ours = false;
        // After the talk only a fade that came from the server is still followed, or the creature would stay hidden here.
        if (!talks && !r.fade_ours) {
            r.fade_logged = r.fade_differs = false;
            return;
        }
        if ((!r.fade_logged || here != r.fade_here) && talk_line())
            NXLOG_I(kTag, "remote anim: creature %u in a talk %u: hidden by a motion %u -> %u by this game (server %u, motion here %u, timer %.2f s)",
                    chara, unsigned(talks), unsigned(r.fade_here), unsigned(here), unsigned(hidden), anim::motion_index(c, g_base, a),
                    guest::rd<float>(a + L::kActorOffFadeTimer));
        r.fade_logged = true;
        r.fade_here = here;
        if (here == hidden) {
            r.fade_differs = false;
            return;
        }
        if (!r.fade_differs) {
            r.fade_differs = true;
            r.fade_differs_s = t;
            return;
        }
        if (t - r.fade_differs_s < kFadeSettleSeconds) return;
        r.fade_differs = false;
        guest::call_nf<3, 1>(c, g_base + L::kActorFadeSet, {a, L::kActorTimerFade, hidden}, {0.25f});
        r.fade_here = now_hidden();
        r.fade_ours = hidden && r.fade_here;
        if (talk_line())
            NXLOG_I(kTag, "remote anim: creature %u in a talk %u: hidden by a motion %u -> %u from the server's state (motion here %u, timer %.2f s)",
                    chara, unsigned(talks), unsigned(here), unsigned(r.fade_here), anim::motion_index(c, g_base, a),
                    guest::rd<float>(a + L::kActorOffFadeTimer));
    }
}

void player(::Ctx* c, unsigned slot, uint16_t member, uint64_t ch, const proto::Anim& want, double t) {
    if (!g_base || slot >= players::kSlots) return;
    BodyAnim& b = g_body[slot];
    b.server_motion = want.motion;
    if (!b.logged) {
        b.logged = true;
        NXLOG_I(kTag, "remote anim: player member %u body 0x%llx (PM slot %u): movement index %u, motion now %u, form %u (wanted %u); server form "
                      "%u motion %u action %u",
                member, static_cast<unsigned long long>(ch), slot, anim::movement_index(c, g_base, ch), anim::motion_index(c, g_base, ch),
                guest::rd<uint16_t>(ch + L::kPlayerForm), guest::rd<uint16_t>(ch + L::kPlayerWantedForm), want.form, want.motion, want.action);
    }
    const uint16_t form_now = guest::rd<uint16_t>(ch + L::kPlayerForm);
    face(c, "player member", member, ch, b.face, want, t);
    if (anim::show_carried(ch, want.carried) && (++b.carried_logs <= 60 || b.carried_logs % 100 == 0))
        NXLOG_I(kTag, "remote anim: player member %u now shows block %u object %u item %u (action %u, change %u)", member, want.carried.block,
                want.carried.part, want.carried.item, want.action, b.carried_logs);
    if (anim::show_water(ch, want.water) && (++b.water_logs <= 60 || b.water_logs % 100 == 0))
        NXLOG_I(kTag, "remote anim: player member %u is %s water (bubble state %u, change %u)", member, want.water ? "in" : "out of",
                anim::bubble_state(ch), b.water_logs);
    // Which motion each of the other player's actions shows with.
    if (want.action != b.server_action) {
        b.server_action = want.action;
        if (++b.action_logs <= 60 || b.action_logs % 100 == 0)
            NXLOG_I(kTag, "remote anim: player member %u now does action %u with motion %u in form %u (change %u; the body: form %u, motion %u)",
                    member, want.action, want.motion, want.form, b.action_logs, form_now, anim::motion_index(c, g_base, ch));
    }
    // The motion this body shows next to the server's: how long a jump's or a fall's motion stays after the landing (#1646).
    const uint16_t shown = anim::motion_index(c, g_base, ch);
    if (shown != b.seen_motion || want.motion != b.seen_server) {
        if (++b.motion_logs <= 400 || b.motion_logs % 100 == 0)
            NXLOG_I(kTag, "remote anim: player member %u shows motion %u -> %u, server %u -> %u (form %u, in the air here %d, last one played from "
                          "the server %u, %.2f s ago; change %u)",
                    member, b.seen_motion, shown, b.seen_server, want.motion, form_now, int(players::airborne(ch)), b.motion,
                    b.motion_s > 0 ? t - b.motion_s : -1.0, b.motion_logs);
        b.seen_motion = shown;
        b.seen_server = want.motion;
    }
    if (want.form && want.form != form_now) {
        if (want.form != b.form || !b.changing) {
            const bool asked = anim::want_form(c, ch, want.form);
            b.changing = true;
            b.late = false;
            b.form_s = t;
            NXLOG_I(kTag, "remote anim: player member %u form %u -> %u %s (motion pack loaded %d)", member, form_now, want.form,
                    asked ? "asked for" : "is no form, not asked for", anim::form_pack_loaded(c, g_base, want.form));
        } else if (!b.late && t - b.form_s >= kFormLateSeconds) {
            b.late = true;
            NXLOG_W(kTag, "remote anim: player member %u is still in form %u %.1f s after form %u was asked for (wanted %u, motion pack loaded %d)",
                    member, form_now, t - b.form_s, want.form, guest::rd<uint16_t>(ch + L::kPlayerWantedForm),
                    anim::form_pack_loaded(c, g_base, want.form));
        }
        b.form = want.form;
        return;   // the other form's motions do not fit this body; the change takes a frame
    }
    if (b.changing) {
        b.changing = false;
        b.motion = 0;   // the body was made again: its motion starts over
        NXLOG_I(kTag, "remote anim: player member %u is in form %u after %.2f s (motion pack loaded %d)", member, form_now, t - b.form_s,
                anim::form_pack_loaded(c, g_base, form_now));
    }
    // A body that does not show it although it was asked to (its model still loading, the body made again) is asked once a second, not each frame.
    if (!(want.held == b.held) || t - b.held_s >= kHeldRetrySeconds) {
        b.held = want.held;
        b.held_s = t;
        if (anim::show_held(c, g_base, ch, want.held) && (++b.held_logs <= 60 || b.held_logs % 100 == 0))
            NXLOG_I(kTag, "remote anim: player member %u now holds kind %u slot %u id %u (change %u)", member, want.held.kind, want.held.slot,
                    want.held.id, b.held_logs);
    }
    b.form = want.form;
    if (!want.motion) return;
    const uint16_t form = want.form ? want.form : form_now;
    if (anim::motion_index(c, g_base, ch) == want.motion) {
        b.motion = want.motion;
        return;
    }
    const bool fresh = want.motion != b.motion;
    if (!fresh) {
        ++b.overridden;   // played, and the game has another one on now
        if (t - b.motion_s < kMotionReplaySeconds) return;
    }
    b.motion = want.motion;
    b.motion_s = t;
    const bool ok = anim::play_motion(c, g_base, ch, form, want.motion);
    ++(ok ? b.plays : b.refused);
    if (!ok && (b.refused == 1 || b.refused % 500 == 0))
        NXLOG_W(kTag, "remote anim: player member %u: motion %u of form %u refused (%llu; the body's form %u, movement index %u)", member, want.motion,
                form, static_cast<unsigned long long>(b.refused), guest::rd<uint16_t>(ch + L::kPlayerForm), anim::movement_index(c, g_base, ch));
}

void removed(::Ctx* c, unsigned slot) {
    if (slot >= players::kSlots) return;
    g_body[slot] = BodyAnim{};
}

std::string line(::Ctx* c, unsigned slot, uint64_t ch) {
    if (slot >= players::kSlots || !ch) return "no body";
    const BodyAnim& b = g_body[slot];
    char t[224];
    std::snprintf(t, sizeof t, "form %u (wanted %u, server %u), motion %u (server %u), action %u; motion plays %llu, refused %llu, overridden %llu",
                  guest::rd<uint16_t>(ch + L::kPlayerForm), guest::rd<uint16_t>(ch + L::kPlayerWantedForm), b.form, anim::motion_index(c, g_base, ch),
                  b.server_motion, anim::action(ch), static_cast<unsigned long long>(b.plays), static_cast<unsigned long long>(b.refused),
                  static_cast<unsigned long long>(b.overridden));
    return t;
}

std::string totals() {
    char t[160];
    std::snprintf(t, sizeof t, "resident motions played %llu, refused %llu",
                  static_cast<unsigned long long>(g_res_motion_plays), static_cast<unsigned long long>(g_res_motion_refused));
    return t;
}

}  // namespace nxrt::games::pkp::world::client::remote_anim
