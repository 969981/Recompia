// SPDX-License-Identifier: GPL-3.0-or-later
// The Touch controllers of the headset session (xr_session.h) as the game's gamepad, and what they and the renderer tell each other.
#pragma once
#if defined(__ANDROID__)
#define VK_NO_PROTOTYPES
#define XR_NO_PROTOTYPES
#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_VULKAN
#include "os_android_xr.h"
#include "xr_controls.h"
#include "xr_buttons.h"
#include "xr_sounds.h"
#include "xr_pulse.h"
#include <limits>

#include "xr_tips.h"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <android/native_window_jni.h>
#include <dlfcn.h>
#include <jni.h>
#include <unistd.h>
#include <SDL3/SDL.h>
#include <vulkan/vulkan.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <future>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "nxrt/audio_sink.h"
#include "../gfx/extras/aim_held.h"
#include "nxrt/config.h"
#include "nxrt/input.h"
#include "nxrt/qpc.h"
#include "nxrt/vr.h"
#include "nxrt/vr_signs.h"
#include "nxrt/vr_room.h"
#include "nxrt/log.h"

namespace nxrt::os {
namespace xr {
// The turn that takes x, y, z to these axes.
inline XrQuaternionf turned(const float x[3], const float y[3], const float z[3]) {
    const float w = std::sqrt(std::max(0.f, 1 + x[0] + y[1] + z[2])) / 2, a = std::sqrt(std::max(0.f, 1 + x[0] - y[1] - z[2])) / 2;
    const float b = std::sqrt(std::max(0.f, 1 - x[0] + y[1] - z[2])) / 2, c = std::sqrt(std::max(0.f, 1 - x[0] - y[1] + z[2])) / 2;
    return {std::copysign(a, y[2] - z[1]), std::copysign(b, z[0] - x[2]), std::copysign(c, x[1] - y[0]), w};
}
inline XrQuaternionf mul(const XrQuaternionf& a, const XrQuaternionf& b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
}  // namespace xr

constexpr const char* kTag = "xr";
#define XR_TRY(x) do { const XrResult r_ = (x); if (XR_FAILED(r_)) { NXLOG_E(kTag, "%s = %d", #x, static_cast<int>(r_)); return false; } } while (0)
#define XR_FN(inst, f) PFN_##f f = nullptr; XR_TRY(gipa(inst, #f, reinterpret_cast<PFN_xrVoidFunction*>(&f)))

// What the controllers and the renderer's thread tell each other (os_android_xr.h xr_panel, xr_touch, xr_touches, xr_rumble).
inline std::mutex g_point_mu;
inline xr::Panel g_panel, g_low;      // under g_point_mu, like the next two
inline bool g_have_panel = false, g_have_low = false;
inline std::atomic<bool> g_curved{false};   // the big screen is a part of a cylinder
inline std::vector<XrTouch> g_touches;
inline XrHand g_hand[2];              // the same, and which of them are there
inline bool g_have_hand[2] = {};
inline std::atomic<bool> g_touches_wanted{false};
inline std::atomic<float> g_rumble[2];
inline std::atomic<uint32_t> g_pad_id{0};
inline std::atomic<uint32_t> g_recentred{0};
inline std::atomic<bool> g_away{false};   // xr_away

// The Touch controllers as one ordinary gamepad: an SDL virtual joystick with a Switch pad's identity, so the game shows its own icons
// and the letters match the controllers' (A is A). The menu button is the shift for what the controllers lack: with it held the right
// stick is the D-pad, B is Minus, A the next view, and the right stick pressed in our own menu; pressed and released alone it is Plus. The camera stick pressed in and pushed is
// the D-pad too (xr_controls.h PressedStick). Held for a third of a second it opens the sheet of all buttons instead (xr_tips.h Sheet), and until that is closed
// the game gets nothing. [vr] left_handed = 1 swaps the hands:
// sticks, triggers, grips, and A B with X Y; the shift stays as it is, its button is on the left controller only.
// Over a menu that takes touches the controller is also a finger on the picture (xr_controls.h Pointer): its trigger is the tap.
struct Pad {
    enum Act { LSTICK, RSTICK, LTRIG, RTRIG, LGRIP, RGRIP, A, B, X, Y, LCLICK, RCLICK, MENU, LAIM, RAIM, LHAPTIC, RHAPTIC, LTOUCH, RTOUCH, LHOLD, RHOLD, LREST, RREST, LNEAR, RNEAR, COUNT };
    struct Input {   // by hand, left first
        bool there[2] = {}, aimed[2] = {}, placed[2] = {}, down[COUNT] = {};   // aimed: a direction; placed: also where the hand is
        bool feels[2] = {}, up[2] = {};   // the trigger tells where the index finger is; it is lifted off it
        float stick[2][2] = {}, trigger[2] = {}, grip[2] = {}, from[2][3] = {}, dir[2][3] = {};
        // for vr::hand_model() only: the grip pose, whether it is known, and the thumb on its rest
        bool held[2] = {}, rests[2] = {};
        float hold_at[2][3] = {}, hold_q[2][4] = {};
    };
    XrActionSet set = XR_NULL_HANDLE;
    XrAction act[COUNT]{};
    XrSpace aim[2] = {}, hold[2] = {};
    bool fb_near = false;      // XR_FB_touch_controller_proximity is on
    bool touch_plus = false;   // XR_META_touch_controller_plus is on
    PFN_xrSyncActions sync = nullptr;
    PFN_xrGetActionStateVector2f vec = nullptr;
    PFN_xrGetActionStateFloat flt = nullptr;
    PFN_xrGetActionStateBoolean boolean = nullptr;
    PFN_xrApplyHapticFeedback haptic = nullptr;
    PFN_xrStopHapticFeedback haptic_stop = nullptr;
    PFN_xrLocateSpace locate = nullptr;
    PFN_xrStringToPath to_path = nullptr;
    PFN_xrGetCurrentInteractionProfile current = nullptr;
    PFN_xrPathToString to_string = nullptr;
    XrInstance instance = XR_NULL_HANDLE;
    SDL_JoystickID id = 0;
    xr::Analog trigger[2], grip[2];
    xr::Pointer pointer;
    bool stick_kept = false, shift_was = false, shift_in_menu = false;
    xr::PressedStick pressed;
    xr::Steps bar;                  // of the item bar
    xr::Analog fly_grip;            // the walking hand's grip as it is, before it waits for the other one
    xr::Push fly_push;
    bool fly_armed = false;         // it was open since it last could not fly
    bool here = false;                                 // a controller is awake
    xr::Sheet sheet;                                   // the sheet of all buttons; the session says where it is and whether there is one:
    bool sheet_may = false, sheet_here = false;
    xr::Panel sheet_at;
    xr::Pointer on_sheet;                              // the finger on it
    bool sheet_pressed = false;                        // its trigger was pulled now
    int send = -1;                                     // a button the sheet presses for the player, until then
    uint64_t send_until = 0;
    bool jumps = false, bags = false;                  // what the game gets for jumping and for the bag
    Input newest;                                      // the last poll, as the hands have it
    int dpad = -1;                                     // the D-pad's direction while the shift is held: up, down, left, right
    xr::Shift shifts;                                  // the menu button, over every other one (bits of Act)
    xr::Press presses[SDL_GAMEPAD_BUTTON_COUNT + 2];   // the last two are the triggers
    float buzz[2] = {};
    uint64_t buzz_ns[2] = {};

    bool open(PFN_xrGetInstanceProcAddr gipa, XrInstance inst, XrSession ses) {
        XR_FN(inst, xrCreateActionSet);
        XR_FN(inst, xrCreateAction);
        XR_FN(inst, xrStringToPath);
        XR_FN(inst, xrSuggestInteractionProfileBindings);
        XR_FN(inst, xrAttachSessionActionSets);
        XR_FN(inst, xrCreateActionSpace);
        pointer.side = on_sheet.side = vr::left_handed() ? 0 : 1;
        XR_TRY(gipa(inst, "xrGetActionStateVector2f", reinterpret_cast<PFN_xrVoidFunction*>(&vec)));
        XR_TRY(gipa(inst, "xrGetActionStateFloat", reinterpret_cast<PFN_xrVoidFunction*>(&flt)));
        XR_TRY(gipa(inst, "xrGetActionStateBoolean", reinterpret_cast<PFN_xrVoidFunction*>(&boolean)));
        XR_TRY(gipa(inst, "xrApplyHapticFeedback", reinterpret_cast<PFN_xrVoidFunction*>(&haptic)));
        XR_TRY(gipa(inst, "xrStopHapticFeedback", reinterpret_cast<PFN_xrVoidFunction*>(&haptic_stop)));
        XR_TRY(gipa(inst, "xrLocateSpace", reinterpret_cast<PFN_xrVoidFunction*>(&locate)));
        instance = inst;
        to_path = xrStringToPath;
        XR_TRY(gipa(inst, "xrGetCurrentInteractionProfile", reinterpret_cast<PFN_xrVoidFunction*>(&current)));
        XR_TRY(gipa(inst, "xrPathToString", reinterpret_cast<PFN_xrVoidFunction*>(&to_string)));
        XrActionSetCreateInfo si{XR_TYPE_ACTION_SET_CREATE_INFO, nullptr, "pad", "Gamepad", 0};
        XR_TRY(xrCreateActionSet(inst, &si, &set));
        constexpr XrActionType V = XR_ACTION_TYPE_VECTOR2F_INPUT, F = XR_ACTION_TYPE_FLOAT_INPUT, BT = XR_ACTION_TYPE_BOOLEAN_INPUT, P = XR_ACTION_TYPE_POSE_INPUT, H = XR_ACTION_TYPE_VIBRATION_OUTPUT;
        const struct { const char* name; XrActionType type; const char* path; } defs[COUNT] = {
            {"lstick", V, "/user/hand/left/input/thumbstick"},      {"rstick", V, "/user/hand/right/input/thumbstick"},
            {"zl", F, "/user/hand/left/input/trigger/value"},       {"zr", F, "/user/hand/right/input/trigger/value"},
            {"l", F, "/user/hand/left/input/squeeze/value"},        {"r", F, "/user/hand/right/input/squeeze/value"},
            {"a", BT, "/user/hand/right/input/a/click"},            {"b", BT, "/user/hand/right/input/b/click"},
            {"x", BT, "/user/hand/left/input/x/click"},             {"y", BT, "/user/hand/left/input/y/click"},
            {"lclick", BT, "/user/hand/left/input/thumbstick/click"}, {"rclick", BT, "/user/hand/right/input/thumbstick/click"},
            {"menu", BT, "/user/hand/left/input/menu/click"},
            {"laim", P, "/user/hand/left/input/aim/pose"},          {"raim", P, "/user/hand/right/input/aim/pose"},
            {"lrumble", H, "/user/hand/left/output/haptic"},        {"rrumble", H, "/user/hand/right/output/haptic"},
            {"ltouch", BT, "/user/hand/left/input/trigger/touch"},  {"rtouch", BT, "/user/hand/right/input/trigger/touch"},
            {"lhold", P, "/user/hand/left/input/grip/pose"},        {"rhold", P, "/user/hand/right/input/grip/pose"},
            {"lrest", BT, "/user/hand/left/input/thumbrest/touch"}, {"rrest", BT, "/user/hand/right/input/thumbrest/touch"},
            {"lnear", BT, nullptr},                                 {"rnear", BT, nullptr},   // each profile has its own name for it
        };
        XrActionSuggestedBinding b[COUNT];
        const auto bind = [&](int i, const char* path) { return xrStringToPath(inst, path, &b[i].binding); };
        for (int i = 0; i < COUNT; ++i) {
            XrActionCreateInfo ci{XR_TYPE_ACTION_CREATE_INFO};
            std::snprintf(ci.actionName, sizeof ci.actionName, "%s", defs[i].name);
            std::snprintf(ci.localizedActionName, sizeof ci.localizedActionName, "%s", defs[i].name);
            ci.actionType = defs[i].type;
            XR_TRY(xrCreateAction(set, &ci, &act[i]));
            b[i].action = act[i];
            if (defs[i].path) XR_TRY(bind(i, defs[i].path));
        }
        // the Touch Plus controllers where the runtime knows them; every headset of the family takes the older profile, also for them
        XrInteractionProfileSuggestedBinding sb{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING, nullptr, XR_NULL_PATH, COUNT, b};
        if (touch_plus) {
            XR_TRY(xrStringToPath(inst, "/interaction_profiles/meta/touch_controller_plus", &sb.interactionProfile));
            XR_TRY(bind(LNEAR, "/user/hand/left/input/trigger/proximity_meta"));
            XR_TRY(bind(RNEAR, "/user/hand/right/input/trigger/proximity_meta"));
            XrResult r = xrSuggestInteractionProfileBindings(inst, &sb);
            const bool close_by = XR_SUCCEEDED(r);
            if (!close_by) sb.countSuggestedBindings = LNEAR, r = xrSuggestInteractionProfileBindings(inst, &sb);
            NXLOG_I(kTag, "Touch Plus controllers' own profile: %d, a finger near the trigger %d", static_cast<int>(r), close_by);
        }
        XR_TRY(xrStringToPath(inst, "/interaction_profiles/oculus/touch_controller", &sb.interactionProfile));
        sb.countSuggestedBindings = LNEAR;
        if (fb_near) {
            XR_TRY(bind(LNEAR, "/user/hand/left/input/trigger/proximity_fb"));
            XR_TRY(bind(RNEAR, "/user/hand/right/input/trigger/proximity_fb"));
            sb.countSuggestedBindings = COUNT;
        }
        if (XrResult r = xrSuggestInteractionProfileBindings(inst, &sb); XR_FAILED(r)) {
            NXLOG_W(kTag, "Touch controllers' profile: %d, again without the finger near the trigger", static_cast<int>(r));
            sb.countSuggestedBindings = LNEAR;
            XR_TRY(xrSuggestInteractionProfileBindings(inst, &sb));
        }
        for (int h = 0; h < 2; ++h) {
            const XrActionSpaceCreateInfo ai{XR_TYPE_ACTION_SPACE_CREATE_INFO, nullptr, act[LAIM + h], XR_NULL_PATH, {{0, 0, 0, 1}, {0, 0, 0}}};
            XR_TRY(xrCreateActionSpace(ses, &ai, &aim[h]));
            XrActionSpaceCreateInfo gi = ai;
            gi.action = act[LHOLD + h];
            XR_TRY(xrCreateActionSpace(ses, &gi, &hold[h]));
        }
        XrSessionActionSetsAttachInfo ai{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO, nullptr, 1, &set};
        XR_TRY(xrAttachSessionActionSets(ses, &ai));
        XR_TRY(gipa(inst, "xrSyncActions", reinterpret_cast<PFN_xrVoidFunction*>(&sync)));   // last: poll() does nothing without it
        return true;
    }

    // SDL's two motors are not used: the game's own left and right come with xr_rumble. The callback makes this a pad that can rumble.
    static bool SDLCALL on_rumble(void*, Uint16, Uint16) { return true; }

    SDL_Joystick* joystick() {
        if (SDL_Joystick* j = id ? SDL_GetJoystickFromID(id) : nullptr) return j;   // gone after the runtime restarted SDL's pads
        SDL_VirtualJoystickDesc d;
        SDL_INIT_INTERFACE(&d);
        d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        d.naxes = SDL_GAMEPAD_AXIS_COUNT;
        d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        d.vendor_id = 0x057E;
        d.product_id = 0x2009;
        d.name = "Touch controllers";
        d.userdata = this;
        d.Rumble = on_rumble;
        id = SDL_AttachVirtualJoystick(&d);
        g_pad_id = id;
        SDL_Joystick* j = id ? SDL_OpenJoystick(id) : nullptr;
        NXLOG_I(kTag, "Touch controllers: %s", j ? "gamepad added" : SDL_GetError());
        return j;
    }

    // Controllers that sleep: the player is told which until they answer (Session::guide_layers). Whether another gamepad is there says nothing: the headset
    // always lists one of its own. Only one that is played counts.
    xr::Asleep asleep;
    void look_missing(bool focused, const Input& in, uint64_t now) {
        const int was = asleep.who;
        if (asleep.step(!focused || !vr::touch_pad.load(std::memory_order_relaxed), in.there[0], in.there[1], now) != was)
            NXLOG_I(kTag, "controllers asleep: %s", asleep.who == 3 ? "both, the player is told" : asleep.who == 1 ? "the left one, the player is told" : asleep.who ? "the right one, the player is told" : "none");
    }

    void read(XrSession ses, XrSpace room, XrTime at, const XrPose& head, Input& in) {
        for (int i = 0; i <= RAIM; ++i) {
            const XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO, nullptr, act[i], XR_NULL_PATH};
            const int h = i & 1;   // the pairs above are left, right
            if (i <= RSTICK) {
                XrActionStateVector2f v{XR_TYPE_ACTION_STATE_VECTOR2F};
                if (XR_SUCCEEDED(vec(ses, &gi, &v)) && v.isActive) in.there[h] = true, in.stick[h][0] = v.currentState.x, in.stick[h][1] = v.currentState.y;
            } else if (i <= RGRIP) {
                XrActionStateFloat f{XR_TYPE_ACTION_STATE_FLOAT};
                if (XR_SUCCEEDED(flt(ses, &gi, &f)) && f.isActive) (i <= RTRIG ? in.trigger : in.grip)[h] = f.currentState;
            } else if (i <= MENU) {
                XrActionStateBoolean b{XR_TYPE_ACTION_STATE_BOOLEAN};
                if (XR_SUCCEEDED(boolean(ses, &gi, &b))) in.down[i] = b.isActive && b.currentState;
            } else {
                XrSpaceLocation l{XR_TYPE_SPACE_LOCATION};
                const int a = i - LAIM;
                if (!in.there[a] || XR_FAILED(locate(aim[a], room, at, &l)) || !(l.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)) continue;
                const XrQuaternionf& q = l.pose.orientation;
                in.placed[a] = l.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT;
                float from[3] = {l.pose.position.x, l.pose.position.y, l.pose.position.z};
                if (!in.placed[a])   // only its direction is known: from where a hand would be, a little below the head and to its side
                    for (int k = 0; k < 3; ++k) from[k] = head.pos[k] + head.right[k] * (a ? 0.2f : -0.2f) + head.fwd[k] * 0.25f - (k == 1 ? 0.35f : 0.0f);
                const float dir[3] = {-2 * (q.x * q.z + q.y * q.w), -2 * (q.y * q.z - q.x * q.w), -1 + 2 * (q.x * q.x + q.y * q.y)};
                std::copy(from, from + 3, in.from[a]), std::copy(dir, dir + 3, in.dir[a]);
                in.aimed[a] = true;
            }
        }
        for (int h = 0; h < 2 && vr::hand_model(); ++h) {
            const XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO, nullptr, act[LREST + h], XR_NULL_PATH};
            XrActionStateBoolean b{XR_TYPE_ACTION_STATE_BOOLEAN};
            in.rests[h] = XR_SUCCEEDED(boolean(ses, &gi, &b)) && b.isActive && b.currentState;
            XrSpaceLocation l{XR_TYPE_SPACE_LOCATION};
            constexpr XrSpaceLocationFlags both = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
            if (!in.there[h] || XR_FAILED(locate(hold[h], room, at, &l)) || (l.locationFlags & both) != both) continue;
            const XrVector3f& p = l.pose.position;
            const XrQuaternionf& q = l.pose.orientation;
            const float to[3] = {p.x, p.y, p.z}, is[4] = {q.x, q.y, q.z, q.w};
            in.held[h] = true, std::copy(to, to + 3, in.hold_at[h]), std::copy(is, is + 4, in.hold_q[h]);
        }
    }

    static xr::Panel panel_now() {   // the HUD's panel inside the world, else the big screen
        std::lock_guard<std::mutex> lk(g_point_mu);
        if (g_have_panel) return g_panel;
        const vr::Screen scr = vr::screen();
        return {{0, scr.y, -scr.dist}, {1, 0, 0}, {0, 1, 0}, {scr.w / 2, scr.h / 2}, g_curved.load(std::memory_order_relaxed) ? scr.radius() : 0.f};
    }

    // The same with a talk's text at its own place. low: on it, which is then the panel; the rows it took are nowhere else.
    static bool low_panel(xr::Panel& low) {
        std::lock_guard<std::mutex> lk(g_point_mu);
        low = g_low;
        return g_have_panel && g_have_low;
    }
    static bool is_low(const float uv[2]) { return uv[1] >= (uv[0] < vr::kAnswers[0] ? vr::kBarFrom : vr::answers_from.load(std::memory_order_relaxed)); }
    static bool meet_now(const float from[3], const float dir[3], float uv[2]) {
        xr::Panel low;
        const bool apart = low_panel(low);
        if (apart && xr::meet(low, from, dir, uv) && is_low(uv) && uv[1] <= 1 && uv[0] >= 0 && uv[0] <= 1) return true;
        return xr::meet(panel_now(), from, dir, uv) && !(apart && is_low(uv));
    }
    static xr::Panel panel_at(float u, float v) {
        xr::Panel low;
        const float uv[2] = {u, v};
        return low_panel(low) && is_low(uv) ? low : panel_now();
    }

    // What the pointer looks like now, for the compositor (Session::art_layers).
    struct Beam { bool on = false, dot = false, down = false; int hand = 1; float from[3], to[3], right[3]; xr::Panel panel; };   // right: the picture's, at the dot
    Beam beam;

    // The hand points at blocks while its index finger is lifted clear of the trigger; all the time where a runtime does not say where the finger is.
    xr::Pointing pointing;
    void read_fingers(XrSession ses, Input& in) {
        for (int h = 0; h < 2; ++h) {
            XrActionStateBoolean touch{XR_TYPE_ACTION_STATE_BOOLEAN}, close_by{XR_TYPE_ACTION_STATE_BOOLEAN};
            const XrActionStateGetInfo t{XR_TYPE_ACTION_STATE_GET_INFO, nullptr, act[LTOUCH + h], XR_NULL_PATH}, n{XR_TYPE_ACTION_STATE_GET_INFO, nullptr, act[LNEAR + h], XR_NULL_PATH};
            const bool has_touch = XR_SUCCEEDED(boolean(ses, &t, &touch)) && touch.isActive, has_near = XR_SUCCEEDED(boolean(ses, &n, &close_by)) && close_by.isActive;
            in.feels[h] = has_touch || has_near;
            in.up[h] = in.feels[h] && !(has_touch && touch.currentState) && !(has_near && close_by.currentState);
        }
    }
    static bool does_moves() { const int d = doing(); return d != Menu && d != Talk; }
    void choose_hand(const Input& in) {
        const int first = vr::left_handed() ? 0 : 1;
        xr::Pointing::Hand h[2];
        for (int i = 0; i < 2; ++i) h[i].aimed = in.aimed[i], h[i].up = in.up[i], h[i].pull = trigger[i].on, std::copy(in.dir[i], in.dir[i] + 3, h[i].dir);
        // A move goes where the hand points from the first bit of its trigger on, also when the finger lay there before
        const bool begins = in.trigger[first] > 0.2f && does_moves();
        h[first].begins = begins;
        // And it stays there while the finger lies on the trigger, until the hand hangs down, lies still or the player walks on
        const double at = static_cast<double>(SDL_GetTicksNS()) * 1e-9;
        const float* walk = in.stick[1 - first];
        if (std::hypot(walk[0], walk[1]) < 0.5f) walk_since = at;
        if (in.dir[first][1] > -0.9f) hangs_since = at;
        const int now_does = doing();
        h[first].ready = (now_does == Walk || now_does == Point) && at - walk_since < 1 && at - hangs_since < 0.3;
        const bool always = here && !in.feels[0] && !in.feels[1];
        using xr::Buttons;
        const int view = static_cast<int>(vr::view());
        const auto works = [&](int input) { return buttons.gives(input, view, Buttons::Point, kOutY) || buttons.gives(input, view, Buttons::Hold, kOutY | kOutA); };
        const bool grab = works(Buttons::LGrip) || works(Buttons::RGrip);
        const int does = now_does;
        for (int i = 0; i < 2; ++i) {
            steady[i].step(in.from[i], in.dir[i], in.grip[i], grip[i].on, at);
            pull[i].step(in.from[i], in.dir[i], in.trigger[i], trigger[i].on, at);
            takes[i] = does != Menu && does != Talk && buttons.gives(i == first ? Buttons::RGrip : Buttons::LGrip, view, does, kOutY);
            h[i].closes = takes[i] && steady[i].closes && !vr::holding();
        }   // the hand that holds a thing goes on pointing
        const int was = pointing.side;
        if (pointing.step(h, in.down[A] || in.down[B] || in.down[X] || in.down[Y] || (grab && (grip[0].on || grip[1].on)), always, first, static_cast<double>(SDL_GetTicksNS()) * 1e-9, vr::out_to_place) != was)
            NXLOG_I(kTag, "pointing at the world: %s hand (finger: left %s, right %s%s%s)", pointing.side < 0 ? "no" : pointing.side ? "right" : "left", in.up[0] ? "up" : "on the trigger", in.up[1] ? "up" : "on the trigger", always ? ", always" : "", pointing.quiet ? ", without the finger" : "");
        vr::move_meant = !vr::out_to_place && does_moves() && (begins || pointing.quiet);
    }

    // The controllers' rays on the panel; what the pointer does with them goes out as the touches of a finger.
    void point(const Input& in) {
        {
            std::lock_guard<std::mutex> lk(g_point_mu);
            for (int h = 0; h < 2; ++h) {
                g_have_hand[h] = in.aimed[h];
                const xr::Steady& p = pull[h].frozen && vr::move_meant ? pull[h] : steady[h];   // a move goes to what was shown as the finger began to pull
                g_hand[h] = {{p.from[0], p.from[1], p.from[2]}, {p.dir[0], p.dir[1], p.dir[2]}, trigger[h].on, grip[h].on, h == pointing.side, pointing.quiet};
            }
        }
        const bool open = sheet.page != xr::Sheet::None, wanted = !open && g_touches_wanted.load(std::memory_order_relaxed);
        xr::Pointer::Hand hand[2];
        for (int h = 0; h < 2; ++h) {
            float uv[2];
            hand[h].trigger = trigger[h].on;
            if (in.aimed[h] && meet_now(in.from[h], in.dir[h], uv)) hand[h].there = true, hand[h].u = uv[0], hand[h].v = uv[1];
        }
        const xr::Pointer::Touch t = pointer.step(wanted, hand);
        for (int h = 0; h < 2; ++h) {
            float uv[2];
            hand[h].there = in.aimed[h] && xr::meet(sheet_at, in.from[h], in.dir[h], uv);
            if (hand[h].there) hand[h].u = uv[0], hand[h].v = uv[1];
        }
        sheet_pressed = on_sheet.step(open && sheet_here, hand).kind == 'd';
        const xr::Pointer& pointer = open ? on_sheet : this->pointer;
        const int h = in.aimed[pointer.side] ? pointer.side : 1 - pointer.side;
        beam.on = (wanted || (open && sheet_here)) && in.aimed[h];
        beam.dot = beam.on && pointer.shown && h == pointer.side;
        beam.down = pointer.down, beam.hand = h;
        for (int i = 0; i < 3; ++i) {
            beam.from[i] = in.from[h][i];
            beam.to[i] = in.from[h][i] + in.dir[h][i] * 0.8f;   // past the picture: a short one, so the way back is easy
        }
        const auto part = [](float v) { return static_cast<uint64_t>(std::clamp(v, 0.f, 1.f) * 65535.f); };
        vr::menu_point.store(!open && beam.dot && !pointer.down ? (part(pointer.u) + 1) << 16 | part(pointer.v) : 0, std::memory_order_relaxed);
        const xr::Panel& panel = beam.panel = open ? sheet_at : panel_at(pointer.u, pointer.v);
        if (beam.dot) xr::spot(panel, pointer.u, pointer.v, beam.to, beam.right);
        if (t.kind) {
            std::lock_guard<std::mutex> lk(g_point_mu);
            if (t.kind == 'm' && !g_touches.empty() && g_touches.back().kind == 'm') g_touches.pop_back();   // the newest place is enough
            const uint64_t at = SDL_GetTicksNS();
            if (t.kind == 'd') landed_ns = at;
            // a trigger is pulled and let go more slowly than a finger taps, and the game takes 300 ms at most for a tap
            g_touches.push_back({t.kind, t.u, t.v, t.kind == 'u' && t.still ? std::min(at, landed_ns + 280'000'000) : at});
        }
        if (t.kind && t.kind != 'm') NXLOG_I(kTag, "pointer: %c at %.3f,%.3f (%s hand)", t.kind, t.u, t.v, pointer.side ? "right" : "left");
        // every change of what a pointer needs, twice a second at most
        const int state = wanted | (in.aimed[0] ? in.placed[0] ? 2 : 1 : 0) << 1 | (in.aimed[1] ? in.placed[1] ? 2 : 1 : 0) << 3 | pointer.shown << 5;
        if (const uint64_t now = SDL_GetTicksNS(); state != told && now - told_ns > 500'000'000) {
            told = state, told_ns = now;
            NXLOG_I(kTag, "pointer: menu takes touches %d; aim (0 none, 1 direction only, 2 full) left %d, right %d; on the picture %d (%s hand at %.2f,%.2f)", wanted, state >> 1 & 3, state >> 3 & 3,
                    pointer.shown, h ? "right" : "left", static_cast<double>(hand[h].u), static_cast<double>(hand[h].v));
        }
    }
    bool building[2] = {};   // what takes, what places: down
    bool closed[2] = {};     // the grips as buttons of the game: not those a new panel leaves out
    xr::Fresh fresh;
    uint64_t asked_ns = 0;   // the last A in the world with nothing to place in the hand: it may begin a talk
    xr::Steady steady[2], pull[2];    // where the hands point; the same for the finger that pulls
    double walk_since = 0, hangs_since = 0;   // the last time the player did not walk, the hand of the moves did not hang down
    bool takes[2] = {};      // this grip takes
    int told = -1;
    uint64_t told_ns = 0, landed_ns = 0;

    // Building with the controllers, in the hand: a faint tick when another block is met, a firm one when it is taken, a longer and softer one
    // when it is placed, two short ones when the press could not do it. The firm and the soft one come with the press itself; the game's word for it is
    // some of its frames later. Over a menu the faintest of all for every entry the pointer comes upon. [vr] haptics = 0 turns them off, not the game's own rumble.
    vr::Aim felt[2];
    bool felt_any[2] = {};
    float felt_dir[2][3] = {};   // where the hand pointed at the last tick
    uint64_t early_ns[2] = {};   // a press was already answered, then
    uint32_t pressed_seen[2] = {}, met_seen = 0;
    uint64_t met_ns = 0;
    uint32_t used_up_seen = 0;
    uint64_t second_ns[2] = {};  // when the other one of the two short ones is due, 0: none
    // [vr] hand_model: rows of pulses instead of single ones, each with its name in the log
    xr::Pulses row[2];
    xr::Notches notch[2];
    uint64_t far_ns[2] = {};
    std::atomic<bool> alive{false};   // the controllers with a face are drawn: only then their own pulses
    void feels(int h, const char* what, std::initializer_list<xr::Pulse> pulses) {
        row[h].start(pulses, SDL_GetTicksNS());
        NXLOG_I(kTag, "%s hand feels: %s", h ? "right" : "left", what);
    }
    void feel(XrSession ses, const Input& in, const XrPose& head) {
        static const bool on = config_get_bool("vr", "haptics", true);
        const bool menu_up = g_touches_wanted.load(std::memory_order_relaxed), rows = alive.load(std::memory_order_relaxed);
        const uint64_t at = SDL_GetTicksNS();
        const uint32_t met = vr::menu_met.load(std::memory_order_relaxed);
        const bool new_entry = std::exchange(met_seen, met) != met && menu_up && at - met_ns > 45'000'000;
        const uint32_t used = vr::used_up.load(std::memory_order_relaxed);
        const bool out = std::exchange(used_up_seen, used) != used && !menu_up;   // nothing left to place
        bool down[2];   // Y, A
        for (int b = 0; b < 2; ++b) {
            const uint32_t n = vr::presses[b].load(std::memory_order_relaxed);
            down[b] = std::exchange(pressed_seen[b], n) != n;
        }
        const auto can = [&](int h, int b) { return felt_any[h] && felt[h].in_reach && (b ? felt[h].can_put : felt[h].can_take); };
        for (int h = 0; h < 2; ++h) {
            vr::Aim now;
            const bool any = vr::aim(h, now);
            const vr::Aim was = std::exchange(felt[h], now);
            const bool new_hand = !std::exchange(felt_any[h], any);
            const bool held = extras::aim::filled(now.put_lo, now.put_hi);
            const auto cell = [&](const vr::Aim& a) { return held ? a.put_lo : a.lo; };
            const bool moved = now.kind != vr::Aim::Kind::None && (held || extras::aim::filled(now.lo, now.hi)) && !std::equal(cell(now), cell(now) + 3, cell(was));
            const auto play = [&](float strength, int64_t ms) { if (on) tick(ses, h, strength, ms); };
            const auto say = [&](xr::Sound s) { sound(s, h, in.from[h], head); };
            const auto took = [&] { rows ? feels(h, "take", {{0, .35f, 10}, {300, .7f, 25}}) : play(0.7f, 25); };
            const auto put = [&] { rows ? feels(h, "place", {{0, .25f, 10}, {260, .5f, 55}}) : play(0.5f, 55); };
            if (rows) {
                const int in_ = notch[h].step(in.trigger[h]);
                if (in_ && !menu_up && row[h].idle()) in_ > 1 ? feels(h, "full pull", {{0, .55f, 20}, {60, .25f, 60}}) : feels(h, "half pull", {{0, .15f, 8}});
                if (menu_up || !in.there[h]) row[h].stop();
            }
            int by = 0;
            if (static uint32_t puts = 0; vr::placing(&by), h == by && vr::table_puts() != puts) puts = vr::table_puts(), play(0.8f, 40);   // the Table is down
            if (menu_up) {
                second_ns[h] = 0;
                if (new_entry && h == pointer.side) met_ns = at, play(0.09f, 6);
                continue;
            }
            for (int b = 0; b < 2; ++b)
                if (down[b] && h == (can(1, b) ? 1 : 0) && can(h, b)) early_ns[h] = at, b ? put() : took(), say(b ? xr::Sound::Put : xr::Sound::Took);
            const bool told = early_ns[h] && at - early_ns[h] < 800'000'000;
            if (second_ns[h] && SDL_GetTicksNS() >= second_ns[h]) second_ns[h] = 0, second_full[h] ? play(0.45f, 90) : play(0.6f, 18);
            if (out && h == pointer.side) play(0.6f, 18), second_ns[h] = at + 90'000'000, second_full[h] = false;
            const bool found = finds[h].step(any && now.in_reach && (now.can_take || now.can_put), static_cast<double>(at) * 1e-9);
            if (new_hand || !any) continue;
            if (found && now.took == was.took && now.put == was.put) say(xr::Sound::Found);
            if (now.took != was.took) told ? void() : (took(), say(xr::Sound::Took)), early_ns[h] = 0;
            else if (now.put != was.put) told ? void() : (put(), say(xr::Sound::Put)), early_ns[h] = 0;
            else if (now.refused != was.refused) row[h].stop(), play(0.6f, 18), early_ns[h] = 0, second_ns[h] = SDL_GetTicksNS() + 90'000'000, second_full[h] = now.full != was.full, say(second_full[h] ? xr::Sound::Full : xr::Sound::Refused);
            else if (moved && now.in_reach && !second_ns[h]) {   // the hand found it: no ticks for every block a walk brings under a hand at rest
                float turned = 0;
                for (int i = 0; i < 3; ++i) turned += (in.dir[h][i] - felt_dir[h][i]) * (in.dir[h][i] - felt_dir[h][i]);
                if (turned < 0.02f * 0.02f) continue;
                std::copy(in.dir[h], in.dir[h] + 3, felt_dir[h]);
                play(0.18f, 8);
            } else if (rows && was.in_reach && !now.in_reach && now.kind != vr::Aim::Kind::None && row[h].idle() && at - far_ns[h] > 600'000'000) far_ns[h] = at, feels(h, "too far", {{0, .12f, 12}});
        }
        for (int h = 0; h < 2; ++h)
            if (const xr::Pulse* p = row[h].due(SDL_GetTicksNS()); p && on) tick(ses, h, p->strength, p->ms);
    }

    // One of the hand's own sounds, from where that hand is beside the head. [vr] hand_sounds: percent, 0 none.
    // ponytail: the last two of the eight extra voices; mods get them from the first on, a seventh one with sound would share
    xr::Finds finds[2];
    bool second_full[2] = {};
    static void sound(xr::Sound s, int h, const float at[3], const XrPose& head) {
        static const float loud = static_cast<float>(std::clamp<int64_t>(config_get_int("vr", "hand_sounds", 100), 0, 300)) / 100;
        if (loud <= 0) return;
        const int voice = audio::kExtraVoices - 2 + h;
        if (audio::extra_voice_queued(voice)) {
            if (s == xr::Sound::Found) return;
            audio::extra_voice_clear(voice);
        }
        float away = 0, side = 0;
        for (int i = 0; i < 3; ++i) side += (at[i] - head.pos[i]) * head.right[i], away += (at[i] - head.pos[i]) * (at[i] - head.pos[i]);
        const std::vector<int16_t> pcm = xr::pcm(s, side / std::max(std::sqrt(away), .1f), loud > 0 ? loud : 1);
        audio::extra_voice_write(voice, pcm.data(), static_cast<uint32_t>(pcm.size() / 2));
        NXLOG_D(kTag, "sound: %d at the %s hand", static_cast<int>(s), h ? "right" : "left");
    }

    void tick(XrSession ses, int h, float strength, int64_t ms) {
        const XrHapticActionInfo hi{XR_TYPE_HAPTIC_ACTION_INFO, nullptr, act[LHAPTIC + h], XR_NULL_PATH};
        const XrHapticVibration v{XR_TYPE_HAPTIC_VIBRATION, nullptr, ms * 1'000'000, XR_FREQUENCY_UNSPECIFIED, strength};
        haptic(ses, &hi, reinterpret_cast<const XrHapticBaseHeader*>(&v));
        NXLOG_D(kTag, "tick: %s hand %.2f for %d ms", h ? "right" : "left", static_cast<double>(strength), static_cast<int>(ms));
    }

    // Moving the view, in the hand that does it: soft as a grip gets hold of the room, faint for every notch it goes on, one for each step of
    // the camera stick (`look`: its hand), two short ones when there is none.
    uint32_t felt_grip = 0, felt_notch = 0, felt_back = 0, felt_step = 0, felt_refused = 0;
    int nothing[2] = {};            // ticks still due in the hand whose press did nothing
    uint32_t vain[2] = {};          // how many such presses
    uint64_t nothing_ns[2] = {};    // when
    uint32_t was_out = 0, was_held = 0;
    bool was_x = false;
    uint64_t bag_ns = 0;            // X went to the game in the world and no bag is up yet: since then
    uint64_t refused_ns = 0;
    void feel_view(XrSession ses, int look) {
        static const bool on = config_get_bool("vr", "haptics", true);
        const uint32_t grip = vr::grips.load(std::memory_order_relaxed), notch = vr::notches.load(std::memory_order_relaxed);
        const bool gripped = std::exchange(felt_grip, grip) != grip, notched = std::exchange(felt_notch, notch) != notch;
        for (int h = 0; h < 2 && on && (gripped || notched); ++h) tick(ses, h, gripped ? 0.4f : 0.15f, gripped ? 20 : 8);
        const uint32_t step = vr::did.turned.load(std::memory_order_relaxed) + vr::did.zoomed.load(std::memory_order_relaxed), no = vr::did.refused.load(std::memory_order_relaxed);
        if (std::exchange(felt_step, step) != step && on) tick(ses, look, 0.3f, 12);
        if (std::exchange(felt_refused, no) != no && on) tick(ses, look, 0.5f, 15), refused_ns = SDL_GetTicksNS() + 90'000'000;
        if (refused_ns && SDL_GetTicksNS() >= refused_ns) refused_ns = 0, tick(ses, look, 0.5f, 15);
        for (int h = 0; h < 2; ++h)
            if (const uint64_t at = SDL_GetTicksNS(); nothing[h] && at >= nothing_ns[h]) {
                if (on) tick(ses, h, 0.5f, 15);
                --nothing[h], nothing_ns[h] = at + 90'000'000;
            }
        const uint32_t back = vr::did.behind.load(std::memory_order_relaxed) + vr::did.home.load(std::memory_order_relaxed);
        if (std::exchange(felt_back, back) != back && on)
            for (int h = 0; h < 2; ++h) tick(ses, h, 0.4f, 25);
    }

    std::string profile(XrSession ses) {   // which controllers the headset has in the right hand, by its own name
        XrPath hand = XR_NULL_PATH;
        XrInteractionProfileState st{XR_TYPE_INTERACTION_PROFILE_STATE};
        char name[XR_MAX_PATH_LENGTH] = "none";
        uint32_t n = 0;
        if (to_path && current && to_string && XR_SUCCEEDED(to_path(instance, "/user/hand/right", &hand)) && XR_SUCCEEDED(current(ses, hand, &st)) && st.interactionProfile)
            to_string(instance, st.interactionProfile, sizeof name, &n, name);
        return name;
    }

    // Both controllers for the Stage view's grips.
    static vr::Hands hands(const Input& in) {
        const int walk = vr::left_handed() ? 1 : 0;
        vr::Hands out;
        out.walks = std::hypot(in.stick[walk][0], in.stick[walk][1]) > 0.4f;
        for (int h = 0; h < 2; ++h) out.tracked[h] = in.placed[h], out.squeeze[h] = in.grip[h], std::copy(in.from[h], in.from[h] + 3, out.pos[h]);
        return out;
    }

    enum Doing { Walk, Point, Hold, Menu, Talk, Food = xr::Buttons::Food, Water };   // as xr::Buttons has them
    static int doing() {
        const vr::Over over = vr::over.load(std::memory_order_relaxed);
        if (over == vr::Over::Talk && !vr::overlay_up.load(std::memory_order_relaxed)) return Talk;
        if (over == vr::Over::Screen || vr::overlay_up.load(std::memory_order_relaxed) || g_touches_wanted.load(std::memory_order_relaxed)) return Menu;
        if (const vr::InHand has = vr::in_hand.load(std::memory_order_relaxed); has != vr::InHand::Nothing) return has == vr::InHand::ToPlace ? Hold : Food;
        return vr::body.load(std::memory_order_relaxed) == vr::Body::Water ? Water : takeable() ? Point : Walk;
    }
    static bool takeable() {   // a hand points at a block that can be taken
        for (int h = 0; h < 2; ++h)
            if (vr::Aim a; vr::aim(h, a) && a.kind != vr::Aim::Kind::None && (a.can_take || a.refuses) && a.in_reach) return true;
        return false;
    }
    static bool offers() {   // something is there to be picked up, also by the game's own prompt
        const uint64_t at = vr::offers_y.load(std::memory_order_relaxed);
        return takeable() || (at && qpc::now_ns() - at < 300'000'000);
    }

    static constexpr uint32_t kOutA = 1, kOutX = 1 << 2, kOutR = 1 << 7, kOutY = 1 << 3, kL3 = 1 << 4, kR3 = 1 << 5, kZL = 1 << 8, kPlus = 1 << 10, kMinus = 1 << 11;
    static constexpr uint32_t kPad[4] = {1 << 13, 1 << 15, 1 << 12, 1 << 14};   // xr::direction: up, down, left, right
    xr::Buttons buttons = [] { xr::Buttons b; b.set(""); return b; }();   // the table (xr_buttons.h)

    bool paired = false;   // both sticks were pressed, and the walking one still is
    uint32_t was_used = 0;   // the buttons and sticks in use at the poll before
    void poll(XrSession ses, XrSpace room, XrTime at, const XrPose& head) {
        if (!sync) return;
        const XrActiveActionSet active{set, XR_NULL_PATH};
        const XrActionsSyncInfo si{XR_TYPE_ACTIONS_SYNC_INFO, nullptr, 1, &active};
        const XrResult synced = sync(ses, &si);
        const bool focused = synced == XR_SUCCESS;   // XR_SESSION_NOT_FOCUSED (the headset's menu is open): everything released
        Input in;
        if (focused) read(ses, room, at, head, in), read_fingers(ses, in);
        static int last = -1;
        if (const int now = static_cast<int>(synced) * 4 + in.there[0] + 2 * in.there[1]; now != last) {
            last = now;
            NXLOG_I(kTag, "controllers: sync %d, left %d, right %d, %s", static_cast<int>(synced), in.there[0], in.there[1], profile(ses).c_str());
        }
        here = in.there[0] || in.there[1];
        newest = in;   // while the game loads they can be tried already
        if (!SDL_WasInit(SDL_INIT_GAMEPAD)) return;
        const uint64_t now = SDL_GetTicksNS();
        const bool swap = vr::left_handed();
        const bool bag = vr::plus_drops.load(std::memory_order_relaxed), was_open = sheet.page != xr::Sheet::None;
        sheet.step(in.down[MENU], in.down[swap ? Y : B], shifts.used, sheet_may, now, bag);
        if (sheet.closes || sheet.drops) NXLOG_I(kTag, "menu button in the bag: %s", sheet.drops ? "held, the game's" : "tapped, back");
        const bool open = sheet.page != xr::Sheet::None, play = focused && !open;
        bool tap[2];
        const bool holds = vr::grab(open ? vr::Hands{} : hands(in), tap);   // both grips together hold the Stage's room or the big screen, one alone is the button
        look_missing(focused, in, now);
        if (asleep.who == 3) sheet.page = xr::Sheet::None;   // nothing could close it
        if (!id && !here) return;   // hands or a Bluetooth pad only: no second gamepad
        SDL_Joystick* j = joystick();
        if (!j) return;
        static const float press = std::clamp(static_cast<float>(config_get_double("pad", "trigger_threshold", 0.35)), 0.05f, 0.95f);
        for (int h = 0; h < 2; ++h) {
            trigger[h].step(in.trigger[h], press, press * 0.6f);
            grip[h].step(in.grip[h], 0.5f, 0.35f);
            if (holds) grip[h].on = tap[h];
        }
        constexpr double wait = 0.4;
        unsigned pressing = 0;
        for (int i = A; i <= RCLICK; ++i) pressing |= in.down[i] ? 1u << i : 0u;
        for (int h = 0; h < 2; ++h) pressing |= (trigger[h].on ? 1u << (LTRIG + h) : 0u) | (grip[h].on ? 1u << (LGRIP + h) : 0u);
        uint32_t used = pressing;
        for (int h = 0; h < 2; ++h) used |= std::hypot(in.stick[h][0], in.stick[h][1]) > 0.4f ? 1u << (30 + h) : 0u;
        if (used & ~std::exchange(was_used, used)) vr::pressed_new.fetch_add(1, std::memory_order_relaxed);
        const vr::Over over = vr::over.load(std::memory_order_relaxed);
        const bool talks = over == vr::Over::Talk;
        const bool panel_up = !buttons.wheel(doing()) && (over != vr::Over::Play || g_touches_wanted.load(std::memory_order_relaxed) || vr::overlay_up.load(std::memory_order_relaxed));   // the wheel is the player's own doing
        const bool sudden = talks && now - asked_ns > 1'200'000'000;   // a talk the player did not begin
        const unsigned early = fresh.step(!panel_up ? 0 : talks ? 2 : 1, pressing, static_cast<double>(now) * 1e-9, sudden ? std::max(wait, 1.5) : wait, sudden ? 0.5 : 0);
        for (int i = A; i <= RCLICK; ++i) in.down[i] = in.down[i] && !(early & 1u << i);
        for (int h = 0; h < 2; ++h) trigger[h].on = trigger[h].on && !(early & 1u << (LTRIG + h)), closed[h] = grip[h].on && !(early & 1u << (LGRIP + h));
        if (open) pointing.side = -1;
        else choose_hand(in);
        point(in);
        if (vr::placing())   // the press that puts the Table down is not the game's
            for (int h = 0; h < 2; ++h) pointer.eaten[h] |= trigger[h].on;

        // the shift
        const bool shift = in.down[MENU];
        const float rx = in.stick[1][0], ry = in.stick[1][1], ax = std::fabs(rx), ay = std::fabs(ry);
        unsigned down = 0;
        for (int i = A; i <= RCLICK; ++i) down |= in.down[i] ? 1u << i : 0u;
        for (int h = 0; h < 2; ++h) down |= (trigger[h].on ? 1u << (LTRIG + h) : 0u) | (in.grip[h] >= 0.5f || grip[h].on ? 1u << (LGRIP + h) : 0u);
        stick_kept = shift || (stick_kept && std::max(ax, ay) > 0.3f);   // no turn of the camera when the shift is let go first
        dpad = shift ? xr::direction(rx, ry, dpad) : -1;
        shifts.step(shift, down, dpad >= 0);
        if (open || was_open) shifts.kept = down;   // and what closes it is the game's only once it was let go
        const unsigned kept = shifts.kept;
        if (shift && !shift_was) shift_in_menu = over == vr::Over::Screen;
        shift_was = shift;
        // with B it is the photo in the world but "Save & Quit" in the main menu: there only when it was pressed in the menu
        const bool minus = shift && (kept & 1u << B) && (over != vr::Over::Screen || shift_in_menu);
        if (shifts.begun & 1u << A) {   // the next view, also when the menu button was held so long that the sheet came
            if (open) sheet.page = xr::Sheet::None;
            vr::next_view();
        }
        if (!open && shifts.begun & 1u << RCLICK) vr::settings_asked = true;
        if (now >= send_until) send = -1;

        // a press stays for at least 130 ms: a game frame of up to 130 ms (inside views at 15 fps have such) cannot miss it
        const auto hold = [&](int k, bool on, uint64_t ms = 130) {
            if (!play) presses[k] = {};
            return play && presses[k].step(on, now, ms * 1'000'000, vr::game_frames.load(std::memory_order_relaxed));
        };
        const auto button = [&](SDL_GamepadButton b, bool on, uint64_t ms = 130) { const bool is = hold(b, on || send == b, ms); SDL_SetJoystickVirtualButton(j, b, is); return is; };
        const auto axis = [&](SDL_GamepadAxis a, float v) { SDL_SetJoystickVirtualAxis(j, a, static_cast<Sint16>(std::lround(std::clamp(v, -1.f, 1.f) * 32767.f))); };
        const auto stick = [&](SDL_GamepadAxis a, float v) { axis(a, open ? 0.f : v); };
        const auto own = [&](Act i) { return in.down[i] && !(kept & 1u << i); };
        const auto pulls = [&](int h) { return trigger[h].on && !pointer.eaten[h] && !(kept & 1u << (LTRIG + h)); };
        const int l = swap ? 1 : 0, r = 1 - l;   // the hand that plays each side
        const Act walk = swap ? RCLICK : LCLICK, look = swap ? LCLICK : RCLICK;
        pressed.step(own(look) && !shift && !open, in.stick[r][0], in.stick[r][1]);
        const float tx = in.stick[r][0], ty = in.stick[r][1];
        // That grip held alone in the Stage, where the table has nothing for a held one, and both sticks are the player's (vr_room.h Fly).
        // The hand itself pulls the world too.
        const int what = doing();
        const xr::Buttons::To& own_use = buttons.to[static_cast<int>(vr::View::Stage)][what][xr::Buttons::LGrip];
        const bool may_fly = play && vr::view() == vr::View::Stage && vr::inside() && vr::in_world.load(std::memory_order_relaxed) && over == vr::Over::Play && !panel_up && !shift &&
                             !buttons.wheel(what) && vr::body.load(std::memory_order_relaxed) != vr::Body::Glide && !(own_use.two ? own_use.lasting : own_use.brief);
        const bool squeezes = fly_grip.step(in.grip[l], 0.5f, 0.35f);
        fly_armed = may_fly && !vr::holding() && !(own(look) && own(walk)) && (fly_armed || !squeezes);   // both sticks pressed: back to the character, and the hand has to open first
        const bool flies = fly_armed && closed[l], looks = !pressed.held;
        static const float snap = static_cast<float>(std::clamp<int64_t>(config_get_int("vr", "turn_speed", 90), 20, 360)) * 0.0174533f;
        vr::FlyIn fly{.closes = fly_armed && squeezes, .on = flies, .walk = {in.stick[l][0], in.stick[l][1]}, .look = {looks ? tx : 0.f, looks ? ty : 0.f}, .more = in.trigger[l],
                      .turn = config_get_int("vr", "snap_turn", 30) == 0 ? snap : 0.f, .placed = in.placed[l], .yaw = std::atan2(head.right[2], head.right[0])};
        std::copy(in.from[l], in.from[l] + 3, fly.hand), std::copy(head.pos, head.pos + 3, fly.head);
        const vr::FlyOut flown = vr::fly(fly);
        if (const int step = fly_push.step(flown.look && flies ? tx : 0.f, flown.look && flies ? ty : 0.f); fly.turn == 0 && looks && (step == xr::Push::Left || step == xr::Push::Right)) vr::fly_turns += step, tick(ses, r, 0.3f, 12);
        const bool ask[2] = {vr::holding() || flown.walk || (l == 1 && stick_kept), (r == 1 && stick_kept) || pressed.held || flown.look};
        stick(SDL_GAMEPAD_AXIS_LEFTX, ask[0] ? 0.f : in.stick[l][0]);
        stick(SDL_GAMEPAD_AXIS_LEFTY, ask[0] ? 0.f : -in.stick[l][1]);
        stick(SDL_GAMEPAD_AXIS_RIGHTX, ask[1] ? 0.f : in.stick[r][0]);
        stick(SDL_GAMEPAD_AXIS_RIGHTY, ask[1] ? 0.f : -in.stick[r][1]);
        // the table: from here on by what a button is, not where
        using xr::Buttons;
        const bool both = own(look) && own(walk);   // both together turn the view (play_events.cpp)
        paired = both || (paired && own(walk));   // the one let go last is no press of its own
        const bool role[Buttons::kIns] = {own(swap ? X : A), own(swap ? Y : B) || sheet.closes, own(swap ? A : X), own(swap ? B : Y), own(walk) && !paired, pressed.click && !both, pulls(l), pulls(r),
                                          closed[l] && !(kept & 1u << (LGRIP + l)) && !(flies && what != Hold), closed[r] && !(kept & 1u << (LGRIP + r)), sheet.tapped || sheet.drops};
        uint32_t held = 0;
        for (int i = 0; i < Buttons::kIns; ++i) held |= role[i] ? 1u << i : 0u;
        Buttons::Around around{.offers = offers(), .air = vr::body_air.load(std::memory_order_relaxed), .glides = vr::body.load(std::memory_order_relaxed) == vr::Body::Glide};
        for (const auto& s : in.stick) around.push = std::max(around.push, std::hypot(s[0], s[1]));
        if (paired) around.ended |= 1u << Buttons::LStick;   // the view was meant, not a run
        if (flies && flown.moved) around.ended |= 1u << Buttons::LGrip;   // and letting go turns it no further
        if (flies) around.ended |= 1u << Buttons::LTrig | 1u << Buttons::LStick;   // its trigger makes the flight faster, and no run is meant
        around.walks = !ask[0] && std::hypot(in.stick[l][0], in.stick[l][1]) > 0.5f;
        if (vr::holding()) around.ended = 1u << Buttons::LGrip | 1u << Buttons::RGrip;
        if (const int h = pointing.side; h >= 0 && takes[h] && steady[h].closes && takeable()) around.blank = 1u << (h == r ? Buttons::RTrig : Buttons::LTrig);   // the fist is closing on it: the finger that comes along is no trigger
        uint32_t out = buttons.step(play ? held : 0, static_cast<int>(vr::view()), doing(), static_cast<double>(now) * 1e-9, around);
        if (out & kOutA && over == vr::Over::Play && vr::in_hand != vr::InHand::ToPlace) asked_ns = now;
        uint64_t signs[2] = {};
        for (int b = 0, is = doing(); b < Buttons::kOuts; ++b)   // a talk tells about the play: only A and B are its own
            signs[b / 8] |= static_cast<uint64_t>(buttons.sign(b, static_cast<int>(vr::view()), buttons.wheel(is) ? Buttons::Wheel : is == Talk && b > 1 ? Walk : is)) << b % 8 * 8;
        if (bag) signs[1] = (signs[1] & ~uint64_t{0xff0000}) | uint64_t{(Buttons::Menu + 1) | Buttons::kHeld} << 16;   // plus
        for (int i = 0; i < 2; ++i) vr::button_signs[i].store(signs[i], std::memory_order_relaxed);
        vr::focus_sign.store(buttons.sign(8, static_cast<int>(vr::view()), doing() == Talk ? Walk : doing(), true), std::memory_order_relaxed);   // ZL
        const auto takes_by = [&](int i) { return held >> i & 1 && buttons.now[i].brief & kOutY; };
        vr::grip_takes = takes_by(Buttons::LGrip) || takes_by(Buttons::RGrip);
        jumps = out & kOutR, bags = out & kOutX;   // whatever button that is
        // The game opens the bag for a short X only: in the world one press is one pulse, however long the finger stays. What sorts and searches in menus is held there.
        const bool world = over == vr::Over::Play && doing() != Menu && doing() != Talk, x = out & kOutX;
        if (world && x) {
            if (!was_x) bag_ns = now;
            else out &= ~kOutX;
        }
        was_x = x;
        if (over != vr::Over::Play) bag_ns = 0;
        const bool no_bag = bag_ns && now - bag_ns > 1'000'000'000;
        if (no_bag) {
            bag_ns = 0;
            NXLOG_I(kTag, "no bag came up: %s", vr::body_air.load(std::memory_order_relaxed) ? "in the air" : "on the ground");
        }
        // what did nothing is felt in the hand that did it, twice
        constexpr uint32_t kLefts = 1u << Buttons::X | 1u << Buttons::Y | 1u << Buttons::LStick | 1u << Buttons::LTrig | 1u << Buttons::LGrip | 1u << Buttons::Menu;
        if (const uint32_t e = buttons.empty; e || no_bag) {
            ++vr::did.refused, ++felt_refused;   // and not in the hand of the camera
            if (e & kLefts || no_bag) nothing[l] = 2, nothing_ns[l] = now, ++vain[l];
            if (e & ~kLefts) nothing[r] = 2, nothing_ns[r] = now, ++vain[r];
        }
        // The picture answers 0.2 s later, so the hand does with the press. Taking and placing have their own.
        static const bool ticks = config_get_bool("vr", "haptics", true);
        const uint32_t rises = out & ~std::exchange(was_out, out);
        uint32_t told = rises & (world ? kOutX | kOutR | kZL | Buttons::kWheel : over == vr::Over::Talk ? kOutA : 0u);
        if (world && does_moves()) told |= rises & (kZL << 1);
        if (world && vr::in_hand != vr::InHand::Nothing) told |= rises & Buttons::kB;   // put away
        if (world && vr::near_one && vr::in_hand != vr::InHand::ToPlace) told |= rises & kOutA;
        if (told && ticks)
            for (int h = 0; h < 2; ++h) {
                const uint32_t mine = h == l ? kLefts : ~kLefts;
                bool by = false;
                for (int i = 0; i < Buttons::kIns; ++i) by |= mine >> i & 1 && (held | was_held) >> i & 1 && (buttons.now[i].brief | buttons.now[i].lasting | buttons.now[i].first | buttons.now[i].later) & told;
                if (by) tick(ses, h, 0.25f, 10);
            }
        was_held = held;
        if (both) out |= kL3 | kR3;
        if (minus) out |= kMinus;
        uint32_t ways = 0;
        for (int d = 0; d < 4; ++d) ways |= dpad == d || pressed.dpad == d ? kPad[d] : 0;
        const uint32_t sides = kPad[2] | kPad[3], steps = bar.step(world ? ways & sides : 0, now);
        out |= world ? (ways & ~sides) | steps : ways;   // in a menu the game's own repeat is right
        const auto trig = [&](int k) { return hold(SDL_GAMEPAD_BUTTON_COUNT + k, out & (kZL << k)) ? 1.f : -1.f; };   // a virtual trigger rests at the axis minimum
        axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER, trig(0));
        axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, trig(1));
        constexpr SDL_GamepadButton kButtons[] = {SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK,
                                                  SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_BACK,
                                                  SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_RIGHT, SDL_GAMEPAD_BUTTON_DPAD_DOWN};   // positions of a Switch pad: A east, B south, X north, Y west
        for (int b = 0; b < Buttons::kOuts; ++b)
            if (kButtons[b] != SDL_GAMEPAD_BUTTON_INVALID) button(kButtons[b], out >> b & 1, 1u << b == kPlus ? 180 : world && 1u << b & sides ? 80 : 130);   // a step of the bar ends before the game's own repeat
        if (steps) vr::bar_stepped = now;

        for (int b = 0; b < 2; ++b) {   // as the game's button that takes and its A, but at once
            const bool on = out & (b ? kOutA : kOutY);
            if (on && !std::exchange(building[b], on)) vr::presses[b].fetch_add(1, std::memory_order_relaxed);
            building[b] = on;
        }
        if (focused) feel(ses, in, head), feel_view(ses, r);
        for (int h = 0; h < 2; ++h) {   // told again before it runs out, not every frame: each call starts the motor anew
            const float want = focused ? g_rumble[swap ? 1 - h : h].load(std::memory_order_relaxed) : 0.f;
            const XrHapticActionInfo hi{XR_TYPE_HAPTIC_ACTION_INFO, nullptr, act[LHAPTIC + h], XR_NULL_PATH};
            if (want == 0.f && buzz[h] == 0.f) continue;
            if (want == 0.f) haptic_stop(ses, &hi);
            else if (std::fabs(want - buzz[h]) > 0.04f || now - buzz_ns[h] > 60'000'000) {
                const XrHapticVibration v{XR_TYPE_HAPTIC_VIBRATION, nullptr, 120'000'000, XR_FREQUENCY_UNSPECIFIED, want};
                haptic(ses, &hi, reinterpret_cast<const XrHapticBaseHeader*>(&v));
            } else continue;
            if ((want == 0.f) != (buzz[h] == 0.f)) NXLOG_D(kTag, "rumble %s %.2f", h ? "right" : "left", want);
            buzz[h] = want, buzz_ns[h] = now;
        }
    }
};

}  // namespace nxrt::os
#endif
