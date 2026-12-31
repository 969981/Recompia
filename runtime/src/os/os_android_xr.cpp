// SPDX-License-Identifier: GPL-3.0-or-later
// os_android_xr.cpp: the headset session behind os_android_xr.h. Android only; libopenxr_loader.so (Khronos, Apache-2.0) is in the APK
// and only dlopened from here, so nothing changes for a phone.
//
// The runtime hands out an android Surface (XR_KHR_android_surface_swapchain) and shows its newest frame on a quad at the display's own
// rate: the game keeps its frame rate and its own Vulkan driver, and never touches the session. The session needs a Vulkan device of
// its own, made here on the system driver, which draws nothing.
#include "xr_session.h"

#if defined(__ANDROID__)
namespace nxrt::os {
namespace {

std::atomic<bool> g_ready{false};
std::mutex g_tick_mu;
std::condition_variable g_tick_cv;
uint64_t g_tick = 0;
std::atomic<int> g_eyes_tid{0};
XrPose g_pose, g_ahead, g_shown;   // under g_tick_mu, like the next three
std::atomic<float> g_lag{0.0f};
bool g_have_pose = false, g_inside = false;
int g_shown_w = 0, g_shown_h = 0, g_shown_on = 0;
uint64_t g_shown_tick = 0, g_gone_tick = 0;   // gone: the last refresh whose frame did not wait any longer for its eyes
uint64_t g_named[kXrEyeSurfaces] = {};   // the last refresh whose frame named this Surface of the eyes, inside the world; under g_tick_mu, like the next
uint32_t g_again[5] = {};      // new eyes, by how many refreshes that was ago when they were drawn into it; the last: 4 and more
vr::Panel g_flat;              // the 2D's own layer, under g_tick_mu too
bool g_flat_on = false;
uint64_t g_fresh_ns = 0;       // the game's last new picture, 0: none yet; and what light it throws; both under g_tick_mu
float g_glow[2][3] = {};
ANativeWindow* g_panel_window = nullptr;   // set before g_ready, like the next
ANativeWindow* g_eye_window[kXrEyeSurfaces] = {};   // under g_tick_mu, like the next
std::condition_variable g_shown_cv;
std::atomic<float> g_head[3];
std::atomic<float> g_floor{NAN};
std::atomic<float> g_eyes[4] = {-0.01f, 0.0f, 0.01f, 0.0f};   // until the first tracked frame

}  // namespace

bool Session::open(JavaVM* vm, JNIEnv* env, jobject activity) {
    void* lib = dlopen("libopenxr_loader.so", RTLD_NOW);
    gipa = lib ? reinterpret_cast<PFN_xrGetInstanceProcAddr>(dlsym(lib, "xrGetInstanceProcAddr")) : nullptr;
    if (!gipa) { NXLOG_E(kTag, "no OpenXR loader: %s", dlerror()); return false; }
    XR_FN(XR_NULL_HANDLE, xrInitializeLoaderKHR);
    XrLoaderInitInfoAndroidKHR li{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR, nullptr, vm, activity};
    XR_TRY(xrInitializeLoaderKHR(reinterpret_cast<XrLoaderInitInfoBaseHeaderKHR*>(&li)));
    XR_FN(XR_NULL_HANDLE, xrCreateInstance);
    std::vector<const char*> ext = {XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME, XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME, XR_KHR_ANDROID_SURFACE_SWAPCHAIN_EXTENSION_NAME};
    XR_FN(XR_NULL_HANDLE, xrEnumerateInstanceExtensionProperties);
    uint32_t n = 0;
    XR_TRY(xrEnumerateInstanceExtensionProperties(nullptr, 0, &n, nullptr));
    std::vector<XrExtensionProperties> have(n, {XR_TYPE_EXTENSION_PROPERTIES});
    XR_TRY(xrEnumerateInstanceExtensionProperties(nullptr, n, &n, have.data()));
    const auto optional = [&](const char* name) {
        const bool on = std::any_of(have.begin(), have.end(), [&](const XrExtensionProperties& p) { return !std::strcmp(p.extensionName, name); });
        if (on) ext.push_back(name);
        return on;
    };
    thread_kinds = optional(XR_KHR_ANDROID_THREAD_SETTINGS_EXTENSION_NAME);
    optional(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
    optional(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);
    layer_settings = optional(XR_FB_COMPOSITION_LAYER_SETTINGS_EXTENSION_NAME);
    tint = optional(XR_KHR_COMPOSITION_LAYER_COLOR_SCALE_BIAS_EXTENSION_NAME);
    cylinder = config_get_bool("vr", "screen_curved", false) && optional(XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME);
    g_curved = cylinder;
    passthrough = optional(XR_FB_PASSTHROUGH_EXTENSION_NAME);
    pad.fb_near = optional(XR_FB_TOUCH_CONTROLLER_PROXIMITY_EXTENSION_NAME);
    pad.touch_plus = optional(XR_META_TOUCH_CONTROLLER_PLUS_EXTENSION_NAME);
    XrInstanceCreateInfoAndroidKHR ia{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR, nullptr, vm, activity};
    XrInstanceCreateInfo ic{XR_TYPE_INSTANCE_CREATE_INFO, &ia};
    std::snprintf(ic.applicationInfo.applicationName, sizeof ic.applicationInfo.applicationName, "Recompia");
    ic.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    ic.enabledExtensionCount = static_cast<uint32_t>(ext.size());
    ic.enabledExtensionNames = ext.data();
    XR_TRY(xrCreateInstance(&ic, &inst));
    XR_FN(inst, xrGetSystem);
    XrSystemGetInfo sg{XR_TYPE_SYSTEM_GET_INFO, nullptr, XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY};
    XrSystemId sys = XR_NULL_SYSTEM_ID;
    XR_TRY(xrGetSystem(inst, &sg, &sys));
    XrGraphicsBindingVulkan2KHR gb{XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR};
    if (!device(sys, gb)) return false;
    XR_FN(inst, xrCreateSession);
    XrSessionCreateInfo sc{XR_TYPE_SESSION_CREATE_INFO, &gb, 0, sys};
    XR_TRY(xrCreateSession(inst, &sc, &ses));
    if (!pad.open(gipa, inst, ses)) pad.sync = nullptr;   // the screen still works with a Bluetooth pad
    NXLOG_I(kTag, "%s screen; the player's room can be shown: %d", cylinder ? "curved" : "flat", passthrough);
    XR_FN(inst, xrCreateReferenceSpace);
    XrReferenceSpaceCreateInfo rs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO, nullptr, XR_REFERENCE_SPACE_TYPE_LOCAL, {{0, 0, 0, 1}, {0, 0, 0}}};
    XR_TRY(xrCreateReferenceSpace(ses, &rs, &local));
    XR_TRY(xrCreateReferenceSpace(ses, &rs, &space));
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    XR_TRY(xrCreateReferenceSpace(ses, &rs, &face));
    rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE;
    if (XR_FAILED(xrCreateReferenceSpace(ses, &rs, &ground))) ground = XR_NULL_HANDLE;
    XR_FN(inst, xrCreateSwapchainAndroidSurfaceKHR);
    XrSwapchainCreateInfo wi{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    wi.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    const XrSize room = xr_eye_room();
    wi.width = room.w * 2;
    wi.height = room.h;   // format, sample, face, array and mip counts must be 0 for a Surface
    jobject surface = nullptr;
    XR_TRY(xrCreateSwapchainAndroidSurfaceKHR(ses, &wi, &screen[0], &surface));
    window = g_eye_window[0] = ANativeWindow_fromSurface(env, surface);
    // Inside the world a frame names a Surface, not an image in it, so a new image could be shown with
    // the pose of the one before, and the world shook while the head turned. With several in turn a frame names the one that holds its own image.
    // Standard deviation of the world's shift from frame to frame, head at up to 47 degrees/s: 4.7 px with one, 0.6 to 1.1 with three.
    for (int i = 1; i < kXrEyeSurfaces && further_eyes(env, i); ++i) {}
    wi.width = static_cast<uint32_t>(xr_screen().w);
    wi.height = static_cast<uint32_t>(xr_panel_rows());
    const XrResult pr = xrCreateSwapchainAndroidSurfaceKHR(ses, &wi, &panel, &surface);
    if (XR_SUCCEEDED(pr)) g_panel_window = ANativeWindow_fromSurface(env, surface);
    else NXLOG_W(kTag, "no surface for the 2D (%d): it is drawn into the eyes", static_cast<int>(pr));
    if (!open_art(env, activity, xrCreateSwapchainAndroidSurfaceKHR)) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        art = XR_NULL_HANDLE;
        NXLOG_W(kTag, "no pointer and no picture of the controllers: they could not be drawn");
    }
    if (!draw_scene(env, xrCreateSwapchainAndroidSurfaceKHR)) {
        scene = XR_NULL_HANDLE;
        NXLOG_W(kTag, "no dark room and no sign of waiting: they could not be drawn");
    }
    wi.width = 3 * extras::aim::Tiles::kSide, wi.height = extras::aim::Tiles::kSide;
    if (art && config_get_bool("vr", "build", true) && XR_SUCCEEDED(xrCreateSwapchainAndroidSurfaceKHR(ses, &wi, &held, &surface))) held_window = ANativeWindow_fromSurface(env, surface);
    g_ready = window != nullptr;
    return window != nullptr;
}

// A session left behind would keep the headset waiting for its frames while the game is a flat window.
void Session::close() {
    PFN_xrDestroySession end = nullptr;
    PFN_xrDestroyInstance bye = nullptr;
    if (ses && XR_SUCCEEDED(gipa(inst, "xrDestroySession", reinterpret_cast<PFN_xrVoidFunction*>(&end)))) end(ses);
    if (inst && XR_SUCCEEDED(gipa(inst, "xrDestroyInstance", reinterpret_cast<PFN_xrVoidFunction*>(&bye)))) bye(inst);
    ses = XR_NULL_HANDLE, inst = XR_NULL_HANDLE;
}

// Surface i of the eyes, for the views inside the world
bool Session::further_eyes(JNIEnv* env, int i) {
    XR_FN(inst, xrCreateSwapchainAndroidSurfaceKHR);
    XrSwapchainCreateInfo wi{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    wi.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    const XrSize room = xr_eye_room(i);
    wi.width = room.w * 2;
    wi.height = room.h;
    jobject surface = nullptr;
    XR_TRY(xrCreateSwapchainAndroidSurfaceKHR(ses, &wi, &screen[i], &surface));
    ANativeWindow* const w = ANativeWindow_fromSurface(env, surface);
    std::lock_guard<std::mutex> lk(g_tick_mu);
    g_eye_window[i] = w;
    return w != nullptr;
}

// The player's room around the big screen ([vr] passthrough) and the Table view's model, as the headset's cameras see it; the picture never
// reaches the game.
bool Session::open_room() {
    XR_FN(inst, xrCreatePassthroughFB);
    XR_FN(inst, xrCreatePassthroughLayerFB);
    const XrPassthroughCreateInfoFB pi{XR_TYPE_PASSTHROUGH_CREATE_INFO_FB, nullptr, XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB};
    XR_TRY(xrCreatePassthroughFB(ses, &pi, &cameras));
    const XrPassthroughLayerCreateInfoFB li{XR_TYPE_PASSTHROUGH_LAYER_CREATE_INFO_FB, nullptr, cameras, XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB,
                                            XR_PASSTHROUGH_LAYER_PURPOSE_RECONSTRUCTION_FB};
    XR_TRY(xrCreatePassthroughLayerFB(ses, &li, &room_layer));
    return true;
}

bool Session::open_art(JNIEnv* env, jobject activity, PFN_xrCreateSwapchainAndroidSurfaceKHR make) {
    XrSwapchainCreateInfo wi{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    wi.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    wi.width = kCardW, wi.height = kArtH;
    jobject surface = nullptr;
    XR_TRY(make(ses, &wi, &art, &surface));
    const jmethodID draw = env->GetMethodID(env->GetObjectClass(activity), "drawArt", "(Landroid/view/Surface;)I");
    art_guide = env->GetMethodID(env->GetObjectClass(activity), "guide", "(JJJJ)J");
    art_tile = env->GetMethodID(env->GetObjectClass(activity), "tile", "(JFF)I");
    if (!draw || !art_guide || !art_tile) return false;
    const jint drawn = env->CallIntMethod(activity, draw, surface);
    if (env->ExceptionCheck() || !drawn) return false;
    art_env = env, art_owner = activity;
    lessons.done = vr::tips_done();
    NXLOG_I(kTag, "pointer and the sheet of all buttons drawn; first steps and hints done %llx", static_cast<unsigned long long>(lessons.done));
    return true;
}

bool Session::draw_scene(JNIEnv* env, PFN_xrCreateSwapchainAndroidSurfaceKHR make) {
    XrSwapchainCreateInfo wi{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    wi.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    wi.width = kFloorPx, wi.height = kFloorPx + kSignPx;
    jobject surface = nullptr;
    XR_TRY(make(ses, &wi, &scene, &surface));
    ANativeWindow* const w = ANativeWindow_fromSurface(env, surface);
    ANativeWindow_Buffer to;
    if (!w || ANativeWindow_setBuffersGeometry(w, kFloorPx, kFloorPx + kSignPx, WINDOW_FORMAT_RGBA_8888) || ANativeWindow_lock(w, &to, nullptr)) return false;
    scene_paint(static_cast<uint8_t*>(to.bits), to.stride);
    ANativeWindow_unlockAndPost(w);   // the window stays: its picture is shown for as long as the session is
    return true;
}

void Session::scene_paint(uint8_t* out, int stride) {
    const auto ease = [](float a, float b, float x) { const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return t * t * (3 - 2 * t); };
    uint32_t seed = 1;
    for (int y = 0; y < kFloorPx + kSignPx; ++y)
        for (int x = 0; x < kFloorPx; ++x) {
            float c[3] = {}, light = 0;
            if (y < kFloorPx) {
                const float u = (static_cast<float>(x) + 0.5f) * 2 / kFloorPx - 1, v = (static_cast<float>(y) + 0.5f) * 2 / kFloorPx - 1, far_off = std::sqrt(u * u + v * v);
                light = (0.25f + 0.75f * ease(0.1f, 0.9f, far_off)) * (1 - ease(0.62f, 0.99f, far_off));
                c[0] = 24 * light, c[1] = 27 * light, c[2] = 36 * light;
            } else if (x < kGlowW && y < kFloorPx + kGlowH) {   // two of them side by side, half over each other, are one even light
                const float u = (static_cast<float>(x) + 0.5f) / kGlowW * 2 - 1, v = (static_cast<float>(y - kFloorPx) + 0.5f) / kGlowH;
                const float across = std::pow(std::cos(u * 1.5707963f), 2 / 2.2f), along = ease(0.02f, 0.35f, v) * (1 - ease(0.3f, 0.98f, v));
                for (float& i : c) i = 46 * across * along;   // light adds up, stored values do not: hence the power
            } else if (x >= kGlowW && x < kGlowW + kSignPx) {
                for (int k = 0; k < 8; ++k) {   // the first is the brightest: it goes ahead
                    const float a = static_cast<float>(k) * 0.7853982f, dx = static_cast<float>(x - kGlowW) + 0.5f - kSignPx / 2 - 88 * std::sin(a), dy = static_cast<float>(y - kFloorPx) + 0.5f - kSignPx / 2 + 88 * std::cos(a);
                    const float r = 15.0f - static_cast<float>(k);
                    light = std::max(light, (1 - ease(r - 2, r + 2, std::sqrt(dx * dx + dy * dy))) * (0.85f - 0.1f * static_cast<float>(k)));
                }
                c[0] = 205 * light, c[1] = 214 * light, c[2] = 235 * light;
            }
            uint8_t* const p = out + 4 * (static_cast<size_t>(y) * static_cast<size_t>(stride) + static_cast<size_t>(x));
            seed = seed * 1664525u + 1013904223u;
            const float grain = static_cast<float>(seed >> 8) / 16777216.0f;   // so dark that whole steps would show as rings
            for (int i = 0; i < 3; ++i) p[i] = static_cast<uint8_t>(c[i] > 0 ? std::min(c[i] + grain, 255.0f) : 0.0f);
            p[3] = 0;
        }
}

void Session::load_step(uint64_t silent_ns, bool dark, float dt) {
    const auto is = [](const std::atomic<bool>& b) { return b.load(std::memory_order_relaxed); };
    const bool overlay = is(vr::overlay_up);   // our own prompts and settings are drawn on the game's picture and take the buttons: never hidden
    const int leg = load.step({is(vr::started), is(vr::loads_save), is(vr::in_world), vr::over.load(std::memory_order_relaxed) == vr::Over::Play, dark, overlay, is(g_away), static_cast<double>(silent_ns) * 1e-9}, dt);
    if (leg >= 0) {   // for the next time's bar
        const int ms = static_cast<int>(load.took * 1000), was = vr::load_ms(leg);
        NXLOG_I(kTag, "loading, part %d: %.1f s, the bar was made for %.1f s", leg + 1, ms * 1e-3, was * 1e-3);
        if (ms > 3000 && std::abs(ms - was) > was / 10) vr::set_load_ms(leg, ms);
    }
    card_up = load.up;
    cover = overlay ? 0.0f : std::clamp(cover + (card_up ? dt / 0.4f : -dt / 0.6f), 0.0f, 1.0f);
}

// Under the screen's picture, or in its place while it is dark. Returns how many; the sign is the last one when waiting > 0.
int Session::scene_layers(const XrPose& head, const vr::Screen& scr, bool inside, bool fresh_room, XrTime when, XrCompositionLayerQuad out[kSceneLayers]) {
    const float dt = scene_at ? std::clamp(static_cast<float>(when - scene_at) * 1e-9f, 0.0f, 0.1f) : 0.0f;
    constexpr uint64_t wait = 300'000'000;
    bool first, late, dark;
    uint64_t silent;
    float to[2][3];
    {
        std::lock_guard<std::mutex> lk(g_tick_mu);
        const uint64_t now = SDL_GetTicksNS();
        first = !g_fresh_ns, silent = now - std::min(g_fresh_ns, now), late = first || silent > wait;
        std::memcpy(to, g_glow, sizeof to);
        dark = std::max({to[1][0], to[1][1], to[1][2]}) < 0.02f;   // the right half alone: the frame rate counter shines on the left
    }
    load_step(silent, dark || silent > 300'000'000, dt);
    if (card_up) {   // the card's own light on the floor, green and violet, breathing slowly
        late = true;
        const float a = static_cast<float>(when % 9'000'000'000) / 9e9f * 6.2831853f;
        constexpr float kLight[2][3] = {{0.16f, 0.72f, 0.52f}, {0.42f, 0.34f, 0.95f}};
        for (int s = 0; s < 2; ++s) for (int i = 0; i < 3; ++i) to[s][i] = kLight[s][i] * (0.75f + 0.25f * std::sin(a + 2.0f * static_cast<float>(s)));
    }
    if (late && waiting == 0.0f) sign_yaw = std::atan2(head.fwd[0], -head.fwd[2]);
    waiting = std::clamp(waiting + (late ? dt / 0.5f : -dt / 0.25f), 0.0f, 1.0f);
    if ((fresh_room || !scene_at) && ground) {
        XR_FN(inst, xrLocateSpace);
        XrSpaceLocation at{XR_TYPE_SPACE_LOCATION};
        if (XR_SUCCEEDED(xrLocateSpace(ground, space, when, &at)) && (at.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)) floor_y = std::clamp(at.pose.position.y, -1.9f, -0.7f);
    }
    scene_at = when;
    if (!scene) return 0;
    for (int s = 0; s < 2; ++s) for (int i = 0; i < 3; ++i) glow[s][i] += (to[s][i] - glow[s][i]) * std::min(5.0f * dt, 1.0f);
    const bool room_too = !inside && !room_on;
    int n = 0;
    const auto add = [&](XrRect2Di part, XrQuaternionf turn, XrVector3f mid, float w, float h, const float* rgb, float light) {
        out[n] = {XR_TYPE_COMPOSITION_LAYER_QUAD, nullptr, XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT, space, XR_EYE_VISIBILITY_BOTH, {scene, part, 0}, {turn, mid}, {w, h}};
        if (tint && (rgb || light < 1)) {
            scene_tint[n] = {XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR, nullptr, {light * (rgb ? rgb[0] : 1), light * (rgb ? rgb[1] : 1), light * (rgb ? rgb[2] : 1), 1}, {0, 0, 0, 0}};
            out[n].next = &scene_tint[n];
        }
        ++n;
    };
    constexpr float kFlat = 0.70710678f;   // lying, its top away from the player
    const float y = inside ? floor_y : std::min(floor_y, scr.y - scr.h / 2 - 0.12f);
    // the room gets darker with the picture: a black screen would stand in a lit floor as a hole
    const float seen = std::max({glow[0][0], glow[0][1], glow[0][2], glow[1][0], glow[1][1], glow[1][2]}), own = std::max(0.2f + 0.8f * std::min(seen / 0.06f, 1.0f), waiting);
    if (room_too || (waiting > 0 && !room_on)) add({{0, 0}, {kFloorPx, kFloorPx}}, {-kFlat, 0, 0, kFlat}, {0, y, 0}, 2 * kFloorR, 2 * kFloorR, nullptr, room_too ? own : waiting);
    if (room_too && tint && (!first || cover > 0))   // the picture's light: from a little behind the screen up to the player's feet
        for (int s = 0; s < 2; ++s) add({{0, kFloorPx}, {kGlowW, kGlowH}}, {-kFlat, 0, 0, kFlat}, {(s ? 0.25f : -0.25f) * scr.w, y, -0.6f * scr.dist}, scr.w, 1.2f * scr.dist, glow[s], 1.0f);
    if (waiting > 0) {
        if (loading) sign_yaw = sheet_place.yaw;   // under the card that stands still
        else sign_yaw += std::remainder(std::atan2(head.fwd[0], -head.fwd[2]) - sign_yaw, 6.2831853f) * std::min(1.5f * dt, 1.0f);
        const float a = static_cast<float>(when % 2'400'000'000) / 2.4e9f * 3.1415927f;   // half its turn's angle, one turn in 2.4 s, with the clock
        const bool ahead = inside || first || loading;
        const XrQuaternionf spin = {0, 0, -std::sin(a), std::cos(a)}, facing = ahead ? XrQuaternionf{0, -std::sin(sign_yaw / 2), 0, std::cos(sign_yaw / 2)} : XrQuaternionf{0, 0, 0, 1};
        const XrVector3f mid = ahead ? XrVector3f{head.pos[0] + 2 * std::sin(sign_yaw), head.pos[1] - (loading ? 0.86f : 0.1f), head.pos[2] - 2 * std::cos(sign_yaw)} : XrVector3f{0, scr.y - scr.h / 2 - 0.1f, -scr.dist};
        add({{kGlowW, kFloorPx}, {kSignPx, kSignPx}}, xr::mul(facing, spin), mid, 0.2f, 0.2f, nullptr, waiting);
    }
    return n;
}

// A strip of light between two places, turned about its own length to face the head; none when the head looks along it. Returns how many.
int Session::beam_quad(const XrPose& head, const float from[3], const float to[3], XrRect2Di part, float wide, XrCompositionLayerQuad* out) {
    float y[3], to_head[3], mid[3], len = 0;
    for (int i = 0; i < 3; ++i) y[i] = to[i] - from[i], len += y[i] * y[i];
    len = std::max(std::sqrt(len), 0.01f);
    for (int i = 0; i < 3; ++i) y[i] /= len, mid[i] = from[i] + y[i] * len / 2, to_head[i] = head.pos[i] - mid[i];
    float x[3] = {y[1] * to_head[2] - y[2] * to_head[1], y[2] * to_head[0] - y[0] * to_head[2], y[0] * to_head[1] - y[1] * to_head[0]};
    const float l = std::sqrt(x[0] * x[0] + x[1] * x[1] + x[2] * x[2]);
    if (l <= 1e-4f) return 0;
    for (float& v : x) v /= l;
    *out = art_quad(part, mid, x, y, wide, len);
    return 1;
}

// Building with the controllers: from each hand that meets something a beam up to it, and a dot on it, both from where the
// hand is in this very frame (extras/aim_look.h spot). A ring in place of the dot: nothing can be done there.
int Session::aim_layers(const XrPose& head, XrCompositionLayerQuad* out) {
    namespace size = extras::aim::size;
    int n = 0;
    float dots[2][3];
    bool have_dot[2] = {};
    const extras::aim::Seen seen = extras::aim::seen();
    // A grip that found nothing to take is answered where the beam ends, the ring there grows for a moment
    const uint64_t now = SDL_GetTicksNS();
    if (const uint32_t count = vr::took_nothing; std::exchange(missed, count) != count) missed_ns = now;
    const float since = static_cast<float>(now - missed_ns) * 1e-9f / 0.35f;
    const float miss = missed_ns && since < 1 ? std::sin(3.14159f * since) : 0;
    for (int h = 0; h < 2; ++h) {
        vr::Aim a;
        XrHand hand;
        if (!vr::aim(h, a) || !xr_hand(h, hand) || !hand.point) continue;
        const bool nothing = a.kind == vr::Aim::Kind::None;
        if (nothing && (miss <= 0 || !seen.inside)) continue;
        float uv[2] = {}, on_screen[3] = {}, dot[3], away = 0;
        if (!seen.inside) {
            const xr::Panel front = Pad::panel_now();   // the big screen: flat or curved, where the player has it
            float right[3];
            if (!xr::meet(front, hand.from, hand.dir, uv) || std::min(uv[0], uv[1]) < 0 || std::max(uv[0], uv[1]) > 1) continue;
            xr::spot(front, uv[0], uv[1], on_screen, right);
        }
        if (nothing)
            for (int i = 0; i < 3; ++i) dot[i] = hand.from[i] + hand.dir[i] * 1.5f;   // metres: into the open
        else if (!extras::aim::spot(seen, a, hand.from, hand.dir, head.pos, uv, on_screen, dot)) continue;
        else std::copy(dot, dot + 3, dots[h]), have_dot[h] = true;
        for (int i = 0; i < 3; ++i) away += (dot[i] - head.pos[i]) * (dot[i] - head.pos[i]);
        away = std::sqrt(away);
        std::copy(dot, dot + 3, aim_dot[h]), aim_dot_at[h] = static_cast<double>(now) * 1e-9;
        const bool can = a.in_reach && (extras::aim::filled(a.put_lo, a.put_hi) ? a.can_put : a.can_take || a.can_put || vr::move_meant || vr::far_move);   // a ring: not from here
        if (rays() && pad.newest.held[h]) {
            n += ray_layers(head, h, hand.from, dot, &a, can, false, out + n);
            continue;
        }
        n += beam_quad(head, hand.from, dot, {{84, kCardH + 12}, {24, 48}}, extras::aim::size::kBeam, out + n);
        float z[3], up[3];   // the dot looks at the head
        for (int i = 0; i < 3; ++i) z[i] = (head.pos[i] - dot[i]) / std::max(away, 0.01f);
        const float l = std::sqrt(z[0] * z[0] + z[2] * z[2]);
        if (l < 0.05f) continue;
        const float x[3] = {z[2] / l, 0, -z[0] / l};
        up[0] = z[1] * x[2], up[1] = z[2] * x[0] - z[0] * x[2], up[2] = -z[1] * x[0];
        const float wide = away * size::kDot * (1 + 1.5f * miss);
        out[n++] = art_quad({{can && miss <= 0 ? 8 : 168, kCardH + 4}, {64, 64}}, dot, x, up, wide, wide);
    }
    for (int h = 0; h < 2; ++h) n += held_layers(h, head, have_dot[h] ? dots[h] : nullptr, seen, out + n);
    return n;
}

int Session::held_layers(int h, const XrPose& head, const float* dot, const extras::aim::Seen& seen, XrCompositionLayerQuad* out) {
    namespace size = extras::aim::size;
    vr::Aim a;
    XrHand hand;
    const uint64_t now = SDL_GetTicksNS();
    const float dt = std::min(static_cast<float>(now - std::exchange(carry_ns[h], now)) * 1e-9f, 0.05f);
    if (!vr::aim(h, a) || !xr_hand(h, hand)) return 0;
    int n = 0;
    constexpr float kLag = 0.045f;   // seconds what is held comes after the hand
    float from[3] = {hand.from[0], hand.from[1], hand.from[2]}, front[3];
    if (rays() && pad.newest.held[h] && hands_3d.tip(h, front)) extras::aim::beside(front, hand.dir, pad.newest.hold_at[h], head.pos, h ? 1 : -1, from);
    carry[h].step(a, from, hand.dir, head.pos, dot, seen.inside ? (a.hi[0] - a.lo[0]) / seen.stage.units : 0.12f, dt, !hand.point, kLag);
    if (carry[h].on && held_window) {
        if (held_id != a.held) held_id = a.held, held_version = ~0u;
        static extras::aim::Tiles tiles;
        if (extras::aim::look_of(a.held, held_version, tiles)) {
            constexpr int S = extras::aim::Tiles::kSide;
            ANativeWindow_Buffer to;
            ANativeWindow_setBuffersGeometry(held_window, 3 * S, S, WINDOW_FORMAT_RGBA_8888);
            if (ANativeWindow_lock(held_window, &to, nullptr) == 0) {
                for (int y = 0; y < std::min(S, to.height); ++y) std::memcpy(static_cast<uint8_t*>(to.bits) + size_t{4} * static_cast<size_t>(y * to.stride), tiles.at(0, 0, y), size_t{12} * S);
                held_drawn |= ANativeWindow_unlockAndPost(held_window) == 0;
            } else held_version = ~0u;
        }
        for (int f = 0; f < 3 && held_drawn; ++f) {
            float m[3], x[3], y[3];
            constexpr int S = extras::aim::Tiles::kSide;
            if (!carry[h].side(f, head.pos, m, x, y)) continue;
            out[n] = art_quad({{f * S + 1, 1}, {S - 2, S - 2}}, m, x, y, 2 * carry[h].half, 2 * carry[h].half);
            out[n].layerFlags = 0;
            out[n++].subImage.swapchain = held;
        }
    }
    const bool full = a.full != std::exchange(full_seen[h], a.full), stuck = a.stuck != std::exchange(stuck_seen[h], a.stuck);
    if (full || stuck) {
        full_ns[h] = now, word_stuck[h] = stuck;
        for (int i = 0; i < 3; ++i) word_at[h][i] = dot ? dot[i] : hand.from[i] + hand.dir[i];
    }
    if (full_ns[h] && now - full_ns[h] < static_cast<uint64_t>(size::kWordFor * 1e9f)) {
        const float t = static_cast<float>(now - full_ns[h]) * 1e-9f;
        float at[3], z[3], l = 0;
        for (int i = 0; i < 3; ++i) at[i] = word_at[h][i], l += (head.pos[i] - at[i]) * (head.pos[i] - at[i]);
        l = std::max(std::sqrt(l), 0.01f);
        // all of it before both eyes, also when the thing is at the edge of the view; it is as large to the eye near and far, and stands above the dot
        const float in_view[2] = {std::max(std::atan(std::min(-head.fov[1][0], head.fov[0][1])) - 2 * vr::BarRest::kDeg - std::atan(size::kLabel * 320 / 72), 0.0f),
                                  std::max(std::atan(std::min(-head.fov[0][2], head.fov[0][3])) - 2 * vr::BarRest::kDeg - std::atan(1.5f * size::kLabel + size::kDot), 0.0f)};
        vr::keep_in_view(head.pos, head.fwd, in_view, at);
        for (int i = 0; i < 3; ++i) z[i] = (head.pos[i] - at[i]) / l;
        const float flat = std::hypot(z[0], z[2]), big = l * size::kLabel * std::min({t / 0.1f, (size::kWordFor - t) / 0.15f, 1.f});
        if (flat > 0.05f && big > 0.001f) {
            const float x[3] = {z[2] / flat, 0, -z[0] / flat}, y[3] = {z[1] * x[2], z[2] * x[0] - z[0] * x[2], -z[1] * x[0]};
            for (int i = 0; i < 3; ++i) at[i] += y[i] * l * (size::kLabel + size::kDot);
            out[n++] = art_quad({{word_stuck[h] ? 640 : 0, kCardH + 80}, {640, 72}}, at, x, y, big * 640 / 72, big);
        }
    }
    return n;
}

int Session::art_layers(const XrPose& head, XrCompositionLayerQuad out[kArtLayers]) {
    beam_at = beam_end = 0;
    if (!art) return 0;
    int n = 0;
    const Pad::Beam& b = pad.beam;
    int by = 0;
    float spot[3];
    const bool sheet = pad.sheet.page != xr::Sheet::None;
    if (sheet) n = guide_layers(head, out);   // under the beam and the dot on it
    else if (XrHand hand; !b.on && vr::placing(&by, spot) && xr_hand(by, hand)) n = beam_quad(head, hand.from, spot, {{84, kCardH + 12}, {24, 48}}, 0.008f, out);
    else if (!b.on) n = aim_layers(head, out);
    beam_at = n;
    int ray_n = 0;
    if (b.on && rays() && pad.newest.held[b.hand]) ray_n = ray_layers(head, b.hand, b.from, b.to, nullptr, b.dot, b.down, out + n), no_ray = ray_n ? 0 : no_ray + 1, n += ray_n;
    if (b.on && !ray_n && (!rays() || !pad.newest.held[b.hand] || no_ray > 12)) {   // a menu is never without its beam; the drawn one comes with the next picture or two
        float away = 0;
        n += beam_quad(head, b.from, b.to, {{84, kCardH + 12}, {24, 48}}, extras::aim::size::kBeam, out + n);
        if (b.dot) {
            for (int i = 0; i < 3; ++i) away += (b.to[i] - head.pos[i]) * (b.to[i] - head.pos[i]);
            const float size = std::sqrt(away) * (b.down ? extras::aim::size::kMenuDotDown : extras::aim::size::kMenuDot);
            out[n++] = art_quad({{8, kCardH + 4}, {64, 64}}, b.to, b.right, b.panel.up, size, size);
        }
    }
    beam_end = n;
    n += spark_layers(head, out + n);
    return sheet ? n : n + guide_layers(head, out + n);
}

// The session's own device: the system's loader and driver, one queue; only draw_hands submits to it.
bool Session::device(XrSystemId sys, XrGraphicsBindingVulkan2KHR& gb) {
    XR_FN(inst, xrGetVulkanGraphicsRequirements2KHR);
    XR_FN(inst, xrCreateVulkanInstanceKHR);
    XR_FN(inst, xrGetVulkanGraphicsDevice2KHR);
    XR_FN(inst, xrCreateVulkanDeviceKHR);
    XrGraphicsRequirementsVulkan2KHR rq{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR};
    XR_TRY(xrGetVulkanGraphicsRequirements2KHR(inst, sys, &rq));   // the spec asks for the call before the instance is made
    void* lib = dlopen("libvulkan.so", RTLD_NOW);
    auto vk = lib ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(lib, "vkGetInstanceProcAddr")) : nullptr;
    if (!vk) return false;
    VkApplicationInfo ai{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    ai.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &ai;
    VkResult vr = VK_SUCCESS;
    XrVulkanInstanceCreateInfoKHR xi{XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR, nullptr, sys, 0, vk, &ici, nullptr};
    XR_TRY(xrCreateVulkanInstanceKHR(inst, &xi, &gb.instance, &vr));
    if (vr != VK_SUCCESS) { NXLOG_E(kTag, "Vulkan instance %d", static_cast<int>(vr)); return false; }
    XrVulkanGraphicsDeviceGetInfoKHR gi{XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR, nullptr, sys, gb.instance};
    XR_TRY(xrGetVulkanGraphicsDevice2KHR(inst, &gi, &gb.physicalDevice));
    const bool hands = config_get_bool("vr", "hand_model", true);
    const float prio[2] = {1, 1};
    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, 0, 1, prio};   // family 0 is the graphics one on Adreno
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qi;
    // [vr] hand_model = 1: the hands are drawn before what the game has waiting, where the driver allows it.
    const VkDeviceQueueGlobalPriorityCreateInfoEXT first{VK_STRUCTURE_TYPE_DEVICE_QUEUE_GLOBAL_PRIORITY_CREATE_INFO_EXT, nullptr, VK_QUEUE_GLOBAL_PRIORITY_HIGH_EXT};
    const char* const priority = VK_EXT_GLOBAL_PRIORITY_EXTENSION_NAME;
    const auto list = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(vk(gb.instance, "vkEnumerateDeviceExtensionProperties"));
    uint32_t count = 0;
    if (hands && list && list(gb.physicalDevice, nullptr, &count, nullptr) == VK_SUCCESS) {
        std::vector<VkExtensionProperties> have(count);
        list(gb.physicalDevice, nullptr, &count, have.data());
        if (std::any_of(have.begin(), have.end(), [&](const VkExtensionProperties& e) { return !std::strcmp(e.extensionName, priority); })) qi.pNext = &first, dci.enabledExtensionCount = 1, dci.ppEnabledExtensionNames = &priority;
    }
    if (hands) {   // a second queue for the hands: nothing they wait for holds up the session's frames
        VkQueueFamilyProperties family{};
        uint32_t families = 1;
        if (const auto ask = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(vk(gb.instance, "vkGetPhysicalDeviceQueueFamilyProperties"))) ask(gb.physicalDevice, &families, &family);
        if (family.queueCount > 1) qi.queueCount = 2, vk_two = true;
    }
    XrVulkanDeviceCreateInfoKHR xd{XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR, nullptr, sys, 0, vk, gb.physicalDevice, &dci, nullptr};
    XrResult made = xrCreateVulkanDeviceKHR(inst, &xd, &gb.device, &vr);
    if (qi.pNext) {
        const bool ok = XR_SUCCEEDED(made) && vr == VK_SUCCESS;
        NXLOG_I(kTag, "the hands' queue before the game's: %s (%d, %d); %u queues", ok ? "yes" : "refused", static_cast<int>(made), static_cast<int>(vr), qi.queueCount);
        if (!ok) qi.pNext = nullptr, dci.enabledExtensionCount = 0, vr = VK_SUCCESS, made = xrCreateVulkanDeviceKHR(inst, &xd, &gb.device, &vr);
    }
    XR_TRY(made);
    if (vr != VK_SUCCESS) { NXLOG_E(kTag, "Vulkan device %d", static_cast<int>(vr)); return false; }
    vk_get = vk, vk_instance = gb.instance, vk_gpu = gb.physicalDevice, vk_device = gb.device;
    return true;
}

// The room anew: `at` in the headset's own, which itself moved by `shift` when it was recentred. Between two frames only. What the player put
// somewhere stays there (vr::recentred).
void Session::settle(const XrPosef& at, const XrPosef& shift) {
    PFN_xrCreateReferenceSpace create = nullptr;
    PFN_xrDestroySpace destroy = nullptr;
    gipa(inst, "xrCreateReferenceSpace", reinterpret_cast<PFN_xrVoidFunction*>(&create));
    gipa(inst, "xrDestroySpace", reinterpret_cast<PFN_xrVoidFunction*>(&destroy));
    const XrReferenceSpaceCreateInfo rs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO, nullptr, XR_REFERENCE_SPACE_TYPE_LOCAL, at};
    XrSpace now = XR_NULL_HANDLE;
    if (!create || !destroy || XR_FAILED(create(ses, &rs, &now))) return;
    destroy(space);
    space = now;
    const vr::Level old = level(stands), in_old = old.inverse() * (level(shift) * level(at));
    stands = at;
    vr::table_recentred(in_old.yaw, in_old.at);
}

// The room's middle to where the player is and looks, level. False: that is not known yet, or they look straight up or down.
bool Session::settle_ahead(XrTime at) {
    XrSpaceLocation l{XR_TYPE_SPACE_LOCATION};
    constexpr XrSpaceLocationFlags both = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
    if (!pad.locate || XR_FAILED(pad.locate(face, local, at, &l)) || (l.locationFlags & both) != both) return false;
    const XrQuaternionf& q = l.pose.orientation;
    const float back[2] = {2 * (q.x * q.z + q.y * q.w), 1 - 2 * (q.x * q.x + q.y * q.y)};   // x, z of what is behind the head
    if (std::hypot(back[0], back[1]) < 0.5f) return false;
    const float yaw = std::atan2(back[0], back[1]);
    settle({{0, std::sin(yaw / 2), 0, std::cos(yaw / 2)}, l.pose.position});
    return true;
}

bool Session::loop(JNIEnv* env) {
    XR_FN(inst, xrPollEvent);
    XR_FN(inst, xrBeginSession);
    XR_FN(inst, xrEndSession);
    XR_FN(inst, xrWaitFrame);
    XR_FN(inst, xrBeginFrame);
    XR_FN(inst, xrEndFrame);
    XR_FN(inst, xrLocateViews);
    PFN_xrPassthroughStartFB room_start = nullptr;
    PFN_xrPassthroughPauseFB room_pause = nullptr;
    if (passthrough) {
        gipa(inst, "xrPassthroughStartFB", reinterpret_cast<PFN_xrVoidFunction*>(&room_start));
        gipa(inst, "xrPassthroughPauseFB", reinterpret_cast<PFN_xrVoidFunction*>(&room_pause));
    }
    const bool room_around = config_get_bool("vr", "passthrough", false);
    bool running = false, recentred = false;
    uint32_t frames = 0, not_ready = 0;              // since the last line about them
    double ahead_sum = 0, ahead_least = 0, ahead_most = 0;
    XR_FN(inst, xrLocateSpace);
    XrTime recentre_at = 0;
    XrSessionState state = XR_SESSION_STATE_UNKNOWN;
    bool begun = false, played = false, back = false, new_room = false, turn_ahead = false;   // back: put on again, the room is not in front of the player yet
    uint64_t back_ms = 0;
    int viewed = static_cast<int>(vr::view());
    xr::Refused refused;
    XrFrameState fs{XR_TYPE_FRAME_STATE};
    bool waited = false;   // fs is of a frame not begun yet: another xrWaitFrame would block until it is
    const auto give_up = [&refused](const char* what, XrResult r) {   // the runtime said no: said once, asked again 10 ms later, for 3 s
        if (refused.news(r, SDL_GetTicks())) NXLOG_W(kTag, "%s = %d: asked again", what, static_cast<int>(r));
        if (r == XR_ERROR_SESSION_LOST || r == XR_ERROR_INSTANCE_LOST || refused.too_long(SDL_GetTicks())) {
            NXLOG_E(kTag, "%s = %d: given up", what, static_cast<int>(r));
            return true;
        }
        usleep(10000);
        return false;
    };
    XrPosef shift{{0, 0, 0, 1}, {0, 0, 0}};   // the headset's coming room in its present one, when it says so
    for (;;) {
        XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
        XrResult polled;
        while ((polled = xrPollEvent(inst, &ev)) == XR_SUCCESS) {
            if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
                const XrSessionState st = reinterpret_cast<XrEventDataSessionStateChanged*>(&ev)->state;
                NXLOG_I(kTag, "session state %d", static_cast<int>(st));
                state = st;
                played |= st == XR_SESSION_STATE_FOCUSED;
                if (const bool away = played && st != XR_SESSION_STATE_FOCUSED; away != g_away.exchange(away)) NXLOG_I(kTag, "the game %s", away ? "stands still: the headset is off or its menu is open" : "goes on");
                if (st == XR_SESSION_STATE_STOPPING) {
                    xrEndSession(ses);
                    running = false;
                } else if (st == XR_SESSION_STATE_EXITING || st == XR_SESSION_STATE_LOSS_PENDING) {
                    return true;
                }
            } else if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
                return false;
            } else if (ev.type == XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {   // the headset's recentre was held: the room's middle moves
                const auto& c = *reinterpret_cast<XrEventDataReferenceSpaceChangePending*>(&ev);
                if (c.referenceSpaceType == XR_REFERENCE_SPACE_TYPE_LOCAL) {
                    recentre_at = std::max<XrTime>(c.changeTime, 1), new_room = true;
                    if (c.poseValid) shift = c.poseInPreviousSpace;
                }
            }
            ev = {XR_TYPE_EVENT_DATA_BUFFER};
        }
        if (XR_FAILED(polled)) {   // the headset's service may be gone: noticed here also while no frames run (the headset is off)
            if (give_up("xrPollEvent", polled)) return false;
            continue;
        }
        if (state == XR_SESSION_STATE_READY && !running) {
            XrSessionBeginInfo b{XR_TYPE_SESSION_BEGIN_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO};
            if (const XrResult r = xrBeginSession(ses, &b); XR_FAILED(r)) {
                if (give_up("xrBeginSession", r)) return false;
                continue;
            }
            running = true;
            back = std::exchange(begun, true);
            if (back) back_ms = SDL_GetTicks();
            // [vr] refresh_hz: the display's rate, not the game's; a rate the headset does not offer is refused and changes nothing
            const float hz = static_cast<float>(config_get_int("vr", "refresh_hz", 72));
            PFN_xrRequestDisplayRefreshRateFB rate = nullptr;
            gipa(inst, "xrRequestDisplayRefreshRateFB", reinterpret_cast<PFN_xrVoidFunction*>(&rate));
            if (rate) NXLOG_I(kTag, "display rate %.0f Hz asked: %d", static_cast<double>(hz), static_cast<int>(rate(ses, hz)));
            // [vr] power: an app can only name a level; which clock that is, the headset decides (heat, battery, charger).
            // Boost for the GPU alone: a Quest 3 holds it, for the CPU it gives it for 45 s only
            const bool low = config_get_str("vr", "power", "highest") == "low";
            PFN_xrPerfSettingsSetPerformanceLevelEXT level = nullptr;
            gipa(inst, "xrPerfSettingsSetPerformanceLevelEXT", reinterpret_cast<PFN_xrVoidFunction*>(&level));
            if (level) {
                const XrResult cpu = level(ses, XR_PERF_SETTINGS_DOMAIN_CPU_EXT, low ? XR_PERF_SETTINGS_LEVEL_SUSTAINED_LOW_EXT : XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT);
                const XrResult gpu = level(ses, XR_PERF_SETTINGS_DOMAIN_GPU_EXT, low ? XR_PERF_SETTINGS_LEVEL_SUSTAINED_LOW_EXT : XR_PERF_SETTINGS_LEVEL_BOOST_EXT);
                NXLOG_I(kTag, "power %s asked: CPU %d, GPU %d", low ? "low" : "highest", static_cast<int>(cpu), static_cast<int>(gpu));
            }
        }
        if (!running) { refused = {}, waited = false; usleep(100000); continue; }
        // one bad moment is no reason to close the game
        if (!waited) {
            fs = {XR_TYPE_FRAME_STATE};
            if (const XrResult r = xrWaitFrame(ses, nullptr, &fs); XR_FAILED(r)) {
                if (give_up("xrWaitFrame", r)) return false;
                continue;
            }
            waited = true;
        }
        if (const XrResult r = [&] { std::lock_guard<std::mutex> lk(hands_3d.session_queue); return xrBeginFrame(ses, nullptr); }(); XR_FAILED(r)) {
            if (give_up("xrBeginFrame", r)) return false;
            continue;
        }
        refused = {}, waited = false;
        {   // how far ahead the headset wants its frames: the poses are guessed for then
            const double ms = static_cast<double>(fs.predictedDisplayTime) * 1e-6 - std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
            ahead_least = frames ? std::min(ahead_least, ms) : ms, ahead_most = frames ? std::max(ahead_most, ms) : ms, ahead_sum += ms, ++frames;
        }
        static int eyes_tid = 0;
        if (const int t = g_eyes_tid.load(std::memory_order_relaxed); thread_kinds && t != eyes_tid) {   // the headset's own scheduling for the two threads its frames wait on
            XR_FN(inst, xrSetAndroidApplicationThreadKHR);
            eyes_tid = t;
            NXLOG_I(kTag, "threads: this one %d, the eyes' %d", static_cast<int>(xrSetAndroidApplicationThreadKHR(ses, XR_ANDROID_THREAD_TYPE_APPLICATION_MAIN_KHR, static_cast<uint32_t>(gettid()))),
                    static_cast<int>(xrSetAndroidApplicationThreadKHR(ses, XR_ANDROID_THREAD_TYPE_RENDERER_MAIN_KHR, static_cast<uint32_t>(t))));
        }
        const vr::Screen scr = vr::screen();
        if (const int v = static_cast<int>(vr::view()); v != std::exchange(viewed, v)) turn_ahead = true;   // every view opens straight ahead of the player and level
        if (turn_ahead && !back && !recentre_at && settle_ahead(fs.predictedDisplayTime)) turn_ahead = false, recentre_at = 1;
        if (std::exchange(front, false) && settle_ahead(fs.predictedDisplayTime)) recentre_at = 1;   // before recentred: the places and the room's number change together
        if (back && state == XR_SESSION_STATE_FOCUSED && settle_ahead(fs.predictedDisplayTime)) back = false, recentre_at = 1, new_room = false, turn_ahead = false;
        // From here on every place is in the new room. The screen stands in it by itself; what was kept from the old one starts again.
        recentred = recentre_at && fs.predictedDisplayTime >= recentre_at;
        if (recentred) {
            recentre_at = 0;
            if (std::exchange(new_room, false)) {
                settle({{0, 0, 0, 1}, {0, 0, 0}}, shift);
                shift = {{0, 0, 0, 1}, {0, 0, 0}};
                back |= back_ms && SDL_GetTicks() - back_ms < 5000;   // it only found its place again after it was put on
                if (!back) vr::view_home(true);
            }
            ++g_recentred;
            sheet_place.placed = line_place.placed = false;
            NXLOG_I(kTag, "recentred");
        }
        XrPose head;
        {
            std::lock_guard<std::mutex> lk(g_tick_mu);
            head = g_pose;
        }
        pad.poll(ses, space, fs.predictedDisplayTime, head);
        XrView view[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
        XrViewState vs{XR_TYPE_VIEW_STATE};
        const XrViewLocateInfo vl{XR_TYPE_VIEW_LOCATE_INFO, nullptr, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, fs.predictedDisplayTime, space};
        uint32_t views = 0;
        // The head's place is not always known (dark, a hand over the cameras). Then it stays at the last one that was and only turns, and when not even
        // the turning is known everything goes on from the last pose.
        const auto known = [&](XrResult r, uint32_t n, XrViewStateFlags flags) {
            if (XR_FAILED(r) || n != 2 || !(flags & XR_VIEW_STATE_ORIENTATION_VALID_BIT)) return false;
            if (flags & XR_VIEW_STATE_POSITION_VALID_BIT) return true;
            if (!g_have_pose) return false;
            float apart = 0;
            for (int i = 0; i < 3; ++i) apart += (head.eye[1][i] - head.eye[0][i]) * (head.eye[1][i] - head.eye[0][i]);
            const XrQuaternionf& q = view[0].pose.orientation;
            const float right[3] = {1 - 2 * (q.y * q.y + q.z * q.z), 2 * (q.x * q.y + q.z * q.w), 2 * (q.x * q.z - q.y * q.w)};
            for (int e = 0; e < 2; ++e) {
                const float to = (e ? 0.5f : -0.5f) * std::sqrt(apart);
                view[e].pose.position = {head.pos[0] + right[0] * to, head.pos[1] + right[1] * to, head.pos[2] + right[2] * to};
            }
            return true;
        };
        const XrResult located = xrLocateViews(ses, &vl, &vs, 2, &views, view);
        const bool valid = known(located, views, vs.viewStateFlags);
        if (valid) {
            const XrVector3f &l = view[0].pose.position, &r = view[1].pose.position;
            const float m[3] = {(l.x + r.x) / 2, (l.y + r.y) / 2, -(l.z + r.z) / 2};
            g_eyes[0] = (l.x - m[0]) / scr.w;
            g_eyes[1] = -(l.y - m[1]) / scr.h;
            g_eyes[2] = (r.x - m[0]) / scr.w;
            g_eyes[3] = -(r.y - m[1]) / scr.h;
            // where the head rests: it is pulled along once the head is further than the reach, and drifts after it over half a minute
            static float rest[3] = {m[0], m[1], m[2]};
            if (recentred) std::copy(m, m + 3, rest);
            for (int i = 0; i < 3; ++i) {
                const float reach = i == 0 ? 0.35f : 0.2f, off = m[i] - rest[i];
                rest[i] += off - std::clamp(off, -reach, reach) + off * 0.0004f;
                g_head[i] = m[i] - rest[i];
            }
        }
        if (XrSpaceLocation l{XR_TYPE_SPACE_LOCATION}; ground && XR_SUCCEEDED(xrLocateSpace(ground, space, fs.predictedDisplayTime, &l)) && (l.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT))
            g_floor = l.pose.position.y;
        XrPose now = valid ? XrPose{} : head, later = {};
        const auto fill = [&](XrPose& now) {
            const XrQuaternionf& q = view[0].pose.orientation;
            const float x = q.x, y = q.y, z = q.z, w = q.w;
            const float m[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w)}, {2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w)},
                                   {-2 * (x * z + y * w), -2 * (y * z - x * w), -1 + 2 * (x * x + y * y)}};
            std::copy(m[0], m[0] + 3, now.right), std::copy(m[1], m[1] + 3, now.up), std::copy(m[2], m[2] + 3, now.fwd);
            now.q[0] = x, now.q[1] = y, now.q[2] = z, now.q[3] = w;
            for (int e = 0; e < 2; ++e) {
                const XrVector3f& p = view[e].pose.position;
                const XrFovf& f = view[e].fov;
                const float at[3] = {p.x, p.y, p.z}, fov[4] = {std::tan(f.angleLeft), std::tan(f.angleRight), std::tan(f.angleDown), std::tan(f.angleUp)};
                std::copy(at, at + 3, now.eye[e]), std::copy(fov, fov + 4, now.fov[e]);
                for (int i = 0; i < 3; ++i) now.pos[i] += at[i] / 2;
            }
        };
        if (valid) fill(now);
        later = now;
        if (const float lag = g_lag.load(std::memory_order_relaxed); lag > 0 && valid) {   // the headset's own guess for that later moment
            XrViewLocateInfo ll = vl;
            ll.displayTime += static_cast<XrTime>(static_cast<double>(lag) * 1e9);
            XrViewState ls{XR_TYPE_VIEW_STATE};
            uint32_t n = 0;
            XrView keep[2] = {view[0], view[1]};
            const XrResult guessed = xrLocateViews(ses, &ll, &ls, 2, &n, view);
            if (known(guessed, n, ls.viewStateFlags)) later = {}, fill(later);
            view[0] = keep[0], view[1] = keep[1];
        }
        if (views == 2 && vr::hand_model()) {   // before the wait for the game's eyes, which it uses
            float light[2][3];
            {
                std::lock_guard<std::mutex> lk(g_tick_mu);
                std::memcpy(light, g_glow, sizeof light);
            }
            draw_hands(now, light);
        }
        struct { XrPose pose = {}; int w = 0, h = 0, on = 0; } last;   // the image, by its Surface, and the pose it was drawn for
        bool inside = false, stale = false, flat_on = false;
        vr::Panel at_panel;
        constexpr int wait = 7;   // milliseconds a frame waits at most for its eyes
        uint32_t again[5] = {};
        {
            std::unique_lock<std::mutex> lk(g_tick_mu);
            now.room = later.room = g_recentred.load(std::memory_order_relaxed);
            if (valid) g_pose = now, g_ahead = later, g_have_pose = true;
            ++g_tick;
            g_tick_cv.notify_one();
            // inside the world the picture must be shown where the head was when it was made: this frame's, when it is ready in time
            // or else the last eyes once more, their own Surface and pose
            if (g_inside) {
                if (!g_shown_cv.wait_for(lk, std::chrono::milliseconds(wait), [] { return g_shown_tick == g_tick; })) ++not_ready, g_gone_tick = g_tick;
                g_named[g_shown_on] = g_tick;
            } else {
                frames = not_ready = 0, ahead_sum = 0;
            }
            if (frames >= 720) std::swap(again, g_again);
            last = {g_shown, g_shown_w, g_shown_h, g_shown_on}, inside = g_inside, flat_on = g_inside && g_flat_on, at_panel = g_flat;
            stale = inside && g_shown.room != now.room;   // made for a head in the old room: dark for that frame
        }
        if (frames >= 720) {
            NXLOG_I(kTag, "frames: %u, %u went without the eyes begun for them; asked for %.1f ms ahead (%.1f to %.1f); a Surface drawn again after 1: %u, 2: %u, 3: %u, more: %u refreshes", frames, not_ready,
                    ahead_sum / frames, ahead_least, ahead_most, again[0] + again[1], again[2], again[3], again[4]);
            frames = not_ready = 0, ahead_sum = 0;
        }
        const XrPose& shown = last.pose;
        if (!inside) last.on = 0;   // the screen's; the others are too narrow for it
        XrCompositionLayerQuad quad[2];
        const XrSize screen_px = xr_screen(), room = xr_eye_room(last.on);
        for (int e = 0; e < 2; ++e)
            quad[e] = {XR_TYPE_COMPOSITION_LAYER_QUAD, nullptr, 0, space, e ? XR_EYE_VISIBILITY_RIGHT : XR_EYE_VISIBILITY_LEFT,
                       {screen[last.on], {{e * room.w, 0}, {screen_px.w, screen_px.h}}, 0}, {{0, 0, 0, 1}, {0, scr.y, -scr.dist}}, {scr.w, scr.h}};
        if (inside)   // far away, so that it only turns: each eye's picture in the direction and at the size it was made for
            for (int e = 0; e < 2; ++e) {
                constexpr float D = 50.0f;
                const float *f = shown.fov[e], cx = D * (f[0] + f[1]) / 2, cy = D * (f[2] + f[3]) / 2;
                float at[3];
                for (int i = 0; i < 3; ++i) at[i] = shown.eye[e][i] + shown.fwd[i] * D + shown.right[i] * cx + shown.up[i] * cy;
                quad[e].subImage.imageRect = {{e * room.w, 0}, {last.w, last.h}};
                quad[e].pose = {{shown.q[0], shown.q[1], shown.q[2], shown.q[3]}, {at[0], at[1], at[2]}};
                quad[e].size = {D * (f[1] - f[0]), D * (f[3] - f[2])};
            }
        // the compositor's light sharpening (its quality filters halved the headset's own frame rate beside a busy game)
        const XrCompositionLayerSettingsFB sharp{XR_TYPE_COMPOSITION_LAYER_SETTINGS_FB, nullptr,
                                                 XR_COMPOSITION_LAYER_SETTINGS_NORMAL_SHARPENING_BIT_FB};
        if (layer_settings) quad[0].next = quad[1].next = &sharp;
        // curved: around the player's place, every part as far as the middle; a very wide one bends less, never past 150 degrees
        const float radius = scr.radius();
        XrCompositionLayerCylinderKHR bent[2];
        for (int e = 0; e < 2; ++e)
            bent[e] = {XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR, quad[e].next, 0, space, quad[e].eyeVisibility, quad[e].subImage, {{0, 0, 0, 1}, {0, scr.y, radius - scr.dist}},
                       radius, scr.w / radius, scr.w / scr.h};
        // the cameras cost the GPU: off inside the world, where nothing shows them; the layer needs the room's handle, so it comes after
        const bool show_room = inside ? shown.clear : room_around;
        if (show_room && passthrough && !room_layer) {
            passthrough = room_on = open_room();
            NXLOG_I(kTag, "the player's room: %s", room_on ? "on" : "failed, black instead");
        } else if (room_layer && room_on != show_room) {
            room_on = show_room;
            if (const auto f = room_on ? room_start : room_pause) f(cameras);
        }
        if (inside && shown.clear) quad[0].layerFlags = quad[1].layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;   // colours come times alpha
        const XrCompositionLayerPassthroughFB around{XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB, nullptr, XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT, XR_NULL_HANDLE, room_layer};
        // the 2D over them, in the room itself, whole or in pieces: a turn by -yaw about the vertical, then the tilt
        XrCompositionLayerQuad flat{XR_TYPE_COMPOSITION_LAYER_QUAD, nullptr, XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT, space, XR_EYE_VISIBILITY_BOTH,
                                    {panel, {{0, 0}, {screen_px.w, screen_px.h}}, 0}, {{0, -std::sin(at_panel.yaw / 2), 0, std::cos(at_panel.yaw / 2)}, {at_panel.mid[0], at_panel.mid[1], at_panel.mid[2]}},
                                    {2 * at_panel.half[0], 2 * at_panel.half[1]}};
        const bool fine = layer_settings;
        if (fine) flat.next = &sharp;
        XrCompositionLayerQuad scenery[kSceneLayers];
        const int scenes = scene_layers(now, scr, inside, recentred, fs.predictedDisplayTime, scenery);
        bool shown_yet;
        {
            std::lock_guard<std::mutex> lk(g_tick_mu);
            shown_yet = g_shown_tick != 0;
        }
        const bool pictures = shown_yet && cover < (tint ? 1.0f : 0.5f) && !(inside && scene && waiting >= (tint ? 1.0f : 0.5f));   // an empty surface is black, over the room
        // The big screen steps back behind the sheet as well, its item bar shines past the lower tiles otherwise
        const float stand = 1 - 0.6f * sheet_dim;   // behind the sheet the world steps back
        const float lit = (1 - std::max(inside ? waiting : 0.0f, cover)) * stand;
        const XrCompositionLayerColorScaleBiasKHR dimmed{XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR, layer_settings ? &sharp : nullptr, {lit, lit, lit, 1}, {0, 0, 0, 0}};
        const XrCompositionLayerColorScaleBiasKHR gone{XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR, fine ? &sharp : nullptr, {lit, lit, lit, lit}, {0, 0, 0, 0}};   // the 2D's cover too
        if ((scene || !inside) && tint && lit < 1) quad[0].next = quad[1].next = bent[0].next = bent[1].next = &dimmed, flat.next = &gone;
        constexpr int kPieces = static_cast<int>(std::size(vr::Panel{}.piece));
        XrCompositionLayerQuad pieces[kPieces];
        XrCompositionLayerColorScaleBiasKHR thin[kPieces];
        const int flats = flat_on && pictures ? std::max(at_panel.pieces, 1) : 0;
        std::fill(std::begin(pieces), std::end(pieces), flat);
        for (int i = 0; i < at_panel.pieces; ++i) {
            const vr::Panel::Piece& of = at_panel.piece[i];
            const auto px = [](float at, int all) { return static_cast<int32_t>(std::lround(std::clamp(at, 0.0f, 1 + vr::kSignRows) * static_cast<float>(all))); };
            const int32_t x = px(of.from[0], screen_px.w), y = px(of.from[1], screen_px.h);   // rows from the top
            pieces[i].subImage.imageRect = {{x, y}, {std::max(px(of.from[2], screen_px.w) - x, 1), std::max(px(of.from[3], screen_px.h) - y, 1)}};
            pieces[i].pose = {xr::mul({0, -std::sin(of.yaw / 2), 0, std::cos(of.yaw / 2)}, {std::sin(of.tilt / 2), 0, 0, std::cos(of.tilt / 2)}), {of.mid[0], of.mid[1], of.mid[2]}};
            pieces[i].size = {2 * of.half[0], 2 * of.half[1]};
            if (const float c = lit * of.cover; tint && of.cover < 0.999f) thin[i] = {XR_TYPE_COMPOSITION_LAYER_COLOR_SCALE_BIAS_KHR, fine ? &sharp : nullptr, {c, c, c, of.cover}, {0, 0, 0, 0}}, pieces[i].next = &thin[i];
        }
        const XrCompositionLayerBaseHeader* layers[4 + kPieces + kArtLayers + HandModel::kQuads + kSceneLayers];
        uint32_t count = 0;
        if (room_layer && room_on) layers[count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&around);
        for (int i = 0; i < scenes; ++i) layers[count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&scenery[i]);
        if (pictures) for (int e = 0; e < 2; ++e)
            layers[count++] = cylinder && !inside ? reinterpret_cast<const XrCompositionLayerBaseHeader*>(&bent[e]) : reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad[e]);
        XrCompositionLayerQuad drawn[kArtLayers + HandModel::kQuads];
        int arts = art_layers(now, drawn), cards = arts;
        if (hands_3d_open == 1 && vr::hand_model()) arts += hands_3d.layers(space, drawn + arts);   // over the beam and the cards: nearer than those
        // too many: the cards go first, then the signs far from the middle; never the pointer and the controllers
        bool kept[kPieces];
        vr::keep_pieces(at_panel.piece, flats, static_cast<int>(kMostLayers) - static_cast<int>(count) - arts, kept);
        for (int i = 0; i < flats; ++i) if (kept[i]) layers[count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&pieces[i]);
        for (static int told = 0; static_cast<int>(count) + arts > static_cast<int>(kMostLayers) && cards > beam_end - beam_at;) {   // the last card goes, never the hands behind them nor a menu's beam
            const int gone = cards > beam_end ? cards - 1 : beam_at - 1;
            if (told++ < 5) NXLOG_W(kTag, "layers: one too many, a card less");
            std::copy(drawn + gone + 1, drawn + arts, drawn + gone);
            if (gone < beam_at) --beam_at, --beam_end;
            --cards, --arts;
        }
        for (int i = 0; i < arts && count < kMostLayers; ++i) layers[count++] = reinterpret_cast<XrCompositionLayerBaseHeader*>(&drawn[i]);
        XrFrameEndInfo fe{XR_TYPE_FRAME_END_INFO, nullptr, fs.predictedDisplayTime, XR_ENVIRONMENT_BLEND_MODE_OPAQUE, fs.shouldRender && !stale ? count : 0u, layers};
        std::lock_guard<std::mutex> queue(hands_3d.session_queue);
        if (const XrResult r = xrEndFrame(ses, &fe); XR_FAILED(r)) {   // one bad frame (a place not known yet) is no reason to stay dark for good
            static XrResult told = XR_SUCCESS;
            if (r != told) NXLOG_W(kTag, "frame refused: %d", static_cast<int>(r));
            told = r;
            if (r == XR_ERROR_SESSION_LOST || r == XR_ERROR_INSTANCE_LOST) return false;
            fe.layerCount = 0;
            xrEndFrame(ses, &fe);
        }
    }
}

namespace {

ANativeWindow* start(JavaVM* vm, jobject activity) {
    static std::promise<ANativeWindow*> ready;
    std::thread([vm, activity] {
        Session& s = *new Session;   // never destroyed: an exit waits for none of its threads (the hands' may wait for the headset or the GPU) and takes nothing from under them
        JNIEnv* env = nullptr;
        vm->AttachCurrentThread(&env, nullptr);
        const bool ok = s.open(vm, env, activity);
        if (!ok) s.close();
        NXLOG_I(kTag, ok ? "virtual screen %dx%d ready" : "no virtual screen (%dx%d): the activity's window is used", xr_screen().w, xr_screen().h);
        ready.set_value(ok ? s.window : nullptr);
        if (ok) {   // it ends for good only: nobody would ever see the game again, so back to the app
            const bool asked = s.loop(env);
            NXLOG_E(kTag, "the headset session is over%s", asked ? "" : " after an error");
            g_away = false;
            if (const jmethodID finish = env->GetMethodID(env->GetObjectClass(activity), "finish", "()V")) env->CallVoidMethod(activity, finish);
            if (env->ExceptionCheck()) env->ExceptionClear();
        }
        vm->DetachCurrentThread();
    }).detach();
    return ready.get_future().get();
}

}  // namespace

XrSize xr_screen() {
    static const XrSize s = [] {
        const int h = static_cast<int>(std::clamp<int64_t>(config_get_int("vr", "picture_height", 1620), 720, 2160)) / 18 * 18;   // whole pixels at 16:9
        return XrSize{h / 9 * 16, h};
    }();
    return s;
}

XrSize xr_eye_room(int surface) {
    static const int eye = static_cast<int>(std::clamp<int64_t>(config_get_int("vr", "eye_width", 1600), 800, 2560)) & ~7;
    static const XrSize s = [] {
        return XrSize{std::max({xr_screen().w, 1920, eye}), std::max(xr_screen().h, eye * 16 / 15)};   // an eye's view is a little higher than wide, the big screen is not
    }();
    return surface ? XrSize{eye, s.h} : s;
}

bool xr_active() {
    static const bool on = config_get_bool("vr", "active", false);
    return on;
}

bool xr_away() { return g_away.load(std::memory_order_relaxed); }

bool xr_ready() { return g_ready.load(std::memory_order_relaxed); }

bool xr_wait_tick() {
    static uint64_t seen = 0;
    if (!g_eyes_tid) g_eyes_tid = gettid();
    std::unique_lock<std::mutex> lk(g_tick_mu);
    if (!g_tick_cv.wait_for(lk, std::chrono::milliseconds(100), [] { return g_tick != seen; })) return false;
    seen = g_tick;
    return true;
}

bool xr_floor(float& y) {
    y = g_floor.load(std::memory_order_relaxed);
    return y == y;
}

bool xr_pose(XrPose& out) {
    std::lock_guard<std::mutex> lk(g_tick_mu);
    out = g_pose;
    return g_have_pose;
}

bool xr_pose_ahead(XrPose& out) {
    std::lock_guard<std::mutex> lk(g_tick_mu);
    out = g_ahead;
    return g_have_pose;
}

void xr_lag(float seconds) { g_lag = seconds; }

int xr_panel_rows() {
    static const int rows = static_cast<int>(static_cast<float>(xr_screen().h) * (1 + vr::kSignRows));
    return rows;
}

ANativeWindow* xr_panel_window() { return g_panel_window; }

ANativeWindow* xr_eye_window(int i) {
    std::lock_guard<std::mutex> lk(g_tick_mu);
    return g_eye_window[i];
}

bool xr_shown(const XrPose* pose, int w, int h, const vr::Panel* panel, int surface) {
    bool in_time;
    {
        std::lock_guard<std::mutex> lk(g_tick_mu);
        g_inside = pose != nullptr;
        if (pose) g_shown = *pose, g_shown_w = w, g_shown_h = h;
        if ((g_flat_on = pose && panel)) g_flat = *panel;
        if (pose && surface != g_shown_on) ++g_again[std::min<uint64_t>(g_tick - g_named[surface], 4)];
        g_shown_on = surface;
        g_shown_tick = g_tick;
        in_time = g_gone_tick != g_tick;
    }
    g_shown_cv.notify_one();
    return in_time;
}

void xr_fresh(const float glow[2][3]) {
    std::lock_guard<std::mutex> lk(g_tick_mu);
    if (g_fresh_ns && SDL_GetTicksNS() - g_fresh_ns > 300'000'000) NXLOG_I(kTag, "no new picture for %.2f s", static_cast<double>(SDL_GetTicksNS() - g_fresh_ns) * 1e-9);
    g_fresh_ns = SDL_GetTicksNS();
    if (glow) std::memcpy(g_glow, glow, sizeof g_glow);
}

uint32_t xr_recentred() { return g_recentred.load(std::memory_order_relaxed); }

void xr_panel(const float* mid, const float* right, const float* up, float half_w, float half_h) {
    std::lock_guard<std::mutex> lk(g_point_mu);
    g_have_panel = mid != nullptr;
    if (!mid) return;
    std::copy(mid, mid + 3, g_panel.mid), std::copy(right, right + 3, g_panel.right), std::copy(up, up + 3, g_panel.up);
    g_panel.half[0] = half_w, g_panel.half[1] = half_h;
}

void xr_panel_low(const float* mid, const float* right, const float* up, float half_w, float half_h) {
    std::lock_guard<std::mutex> lk(g_point_mu);
    g_have_low = mid != nullptr;
    if (!mid) return;
    std::copy(mid, mid + 3, g_low.mid), std::copy(right, right + 3, g_low.right), std::copy(up, up + 3, g_low.up);
    g_low.half[0] = half_w, g_low.half[1] = half_h;
}

void xr_touches(bool wanted) { g_touches_wanted.store(wanted, std::memory_order_relaxed); }

size_t xr_touch(XrTouch* out, size_t max) {
    std::lock_guard<std::mutex> lk(g_point_mu);
    const size_t n = std::min(max, g_touches.size());
    std::copy(g_touches.begin(), g_touches.begin() + static_cast<std::ptrdiff_t>(n), out);
    g_touches.erase(g_touches.begin(), g_touches.begin() + static_cast<std::ptrdiff_t>(n));
    return n;
}

bool xr_hand(int side, XrHand& out) {
    std::lock_guard<std::mutex> lk(g_point_mu);
    out = g_hand[side & 1];
    return g_have_hand[side & 1];
}

bool xr_on_panel(int side, float uv[2]) {
    XrHand h;
    return xr_hand(side, h) && Pad::meet_now(h.from, h.dir, uv) && uv[0] >= 0 && uv[0] <= 1 && uv[1] >= 0 && uv[1] <= 1;
}

void xr_rumble(float left, float right) { g_rumble[0] = left, g_rumble[1] = right; }

uint32_t xr_pad() { return g_pad_id.load(std::memory_order_relaxed); }

void xr_head(float out[3]) {
    for (int i = 0; i < 3; ++i) out[i] = g_head[i].load(std::memory_order_relaxed);
}

void xr_eyes(float out[4]) {
    for (int i = 0; i < 4; ++i) out[i] = g_eyes[i].load(std::memory_order_relaxed);
}

ANativeWindow* xr_window(void* vm, void* activity) {
    if (!xr_active() || !vm || !activity) return nullptr;
    static ANativeWindow* const w = start(static_cast<JavaVM*>(vm), static_cast<jobject>(activity));
    return w;
}

}  // namespace nxrt::os
#endif  // __ANDROID__
