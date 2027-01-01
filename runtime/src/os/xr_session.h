// SPDX-License-Identifier: GPL-3.0-or-later
// The headset session (os_android_xr.cpp); what it explains to the player is in xr_guide.cpp.
#pragma once
#include "xr_pad.h"
#include "os_android_hands.h"

#if defined(__ANDROID__)
namespace nxrt::os {
struct Session {
    // the optional extensions this headset has
    bool layer_settings = false, cylinder = false, passthrough = false, tint = false, thread_kinds = false;
    XrPassthroughFB cameras = XR_NULL_HANDLE;
    bool room_on = false;               // they run
    XrPassthroughLayerFB room_layer = XR_NULL_HANDLE;
    PFN_xrGetInstanceProcAddr gipa = nullptr;
    XrInstance inst = XR_NULL_HANDLE;
    XrSession ses = XR_NULL_HANDLE;
    XrSpace space = XR_NULL_HANDLE, face = XR_NULL_HANDLE;   // the room; what moves with the head
    XrSpace local = XR_NULL_HANDLE;     // the headset's own idea of the room, which `space` stands in (settle)
    XrSpace ground = XR_NULL_HANDLE;    // the room's floor
    XrSwapchain scene = XR_NULL_HANDLE;   // the dark room and the sign of waiting (draw_scene)
    XrSwapchain screen[kXrEyeSurfaces] = {}, panel = XR_NULL_HANDLE;
    ANativeWindow* window = nullptr;
    Pad pad;
    XrSwapchain held = XR_NULL_HANDLE;  // the sides of the cube at the hand (extras/aim_held.h Tiles)
    ANativeWindow* held_window = nullptr;
    bool held_drawn = false;            // a layer may name it only once it has a picture
    XrSwapchain art = XR_NULL_HANDLE;   // the beam, the dot and the picture of the controllers (VrActivity.drawArt)
    JNIEnv* art_env = nullptr;          // VrActivity.guide, on the session's own thread
    jobject art_owner = nullptr;
    jmethodID art_guide = nullptr, art_tile = nullptr;
    xr::Lessons lessons;

    bool open(JavaVM* vm, JNIEnv* env, jobject activity);
    void close();                       // after an open() that failed on its way

    bool further_eyes(JNIEnv* env, int i);

    bool open_room();

    // Drawn by the app with the phone's own fonts and languages, again whenever something on it changes (VrGuide.kt); the compositor shows parts
    // of it: the sheet, its two hands also alone; below it the line to do, the view's name and the two controllers; under that the pointer's
    // dot, beam and ring, and the words for a full bag and for what cannot be taken. 1600 x 1562 pixels, 10 MB an image.
    static constexpr int kHand = 800, kHandH = 460, kCardW = 2 * kHand, kSheetH = 1010, kLineW = 1000, kLineH = 200, kPadW = 300, kPadH = 400, kCardH = kSheetH + kPadH, kArtH = kCardH + 152;
    bool open_art(JNIEnv* env, jobject activity, PFN_xrCreateSwapchainAndroidSurfaceKHR make);

    // Drawn once, light only (cover 0, so it adds to what is there): a round floor that runs out softly, a patch of light, a ring of dots.
    static constexpr int kFloorPx = 1024, kGlowW = 512, kGlowH = 256, kSignPx = 256;
    static constexpr float kFloorR = 9.0f;   // metres
    bool draw_scene(JNIEnv* env, PFN_xrCreateSwapchainAndroidSurfaceKHR make);
    static void scene_paint(uint8_t* out, int stride);

    // The loading card (xr_controls.h Loading). cover: 0..1, how far it is there and the game's picture is not.
    xr::Loading load;
    bool card_up = true;
    float cover = 1.0f;
    void load_step(uint64_t silent_ns, bool dark, float dt);
    float loaded() const { return !card_up ? 1.0f : load.bar(vr::load_ms(std::min(load.leg, 1)) * 1e-3); }   // 0..1

    // The game's pictures stay away (loading): 0..1, how far the sign has come. Its picture inside the world goes dark by as much: it would stand still about the head.
    float waiting = 0.0f, sign_yaw = 0.0f, floor_y = -1.3f, glow[2][3] = {};
    XrTime scene_at = 0;
    static constexpr int kSceneLayers = 4;
    XrCompositionLayerColorScaleBiasKHR scene_tint[kSceneLayers];
    int scene_layers(const XrPose& head, const vr::Screen& scr, bool inside, bool fresh_room, XrTime when, XrCompositionLayerQuad out[kSceneLayers]);

    // A part of the drawn picture as a rectangle in the room: its middle, its axes (unit length) and size.
    XrCompositionLayerQuad art_quad(XrRect2Di part, const float mid[3], const float x[3], const float y[3], float w, float h) {
        const float z[3] = {x[1] * y[2] - x[2] * y[1], x[2] * y[0] - x[0] * y[2], x[0] * y[1] - x[1] * y[0]};
        return {XR_TYPE_COMPOSITION_LAYER_QUAD, nullptr, XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT, space, XR_EYE_VISIBILITY_BOTH, {art, part, 0},
                {xr::turned(x, y, z), {mid[0], mid[1], mid[2]}}, {w, h}};
    }

    int beam_quad(const XrPose& head, const float from[3], const float to[3], XrRect2Di part, float wide, XrCompositionLayerQuad* out);

    uint32_t missed = 0;       // vr::took_nothing as last seen, and when it grew
    uint64_t missed_ns = 0;
    int aim_layers(const XrPose& head, XrCompositionLayerQuad* out);

    // At a hand: the thing it holds as a small cube; above its dot, for a moment, why a press could not take the thing.
    extras::aim::Carry carry[2];
    uint32_t held_id = 0, held_version = ~0u, full_seen[2] = {};
    uint64_t carry_ns[2] = {}, full_ns[2] = {};
    uint32_t stuck_seen[2] = {};
    bool word_stuck[2] = {};   // the word: cannot be taken, else the bag is full
    float word_at[2][3] = {};  // where the dot was at the press: the word stays with the thing when the hand moves on
    int held_layers(int h, const XrPose& head, const float* dot, const extras::aim::Seen& seen, XrCompositionLayerQuad* out);

    static int64_t button_code(unsigned bits);
    void button_map(int view, int doing, int64_t& map, int64_t& held) const;

    // What is explained now (xr_tips.h): the sheet, the loading card, the labels at a controller one looks at, the line to do. Everything but the
    // labels is placed ahead of the player once and then stands still. The app draws on its own thread; a part is shown once the picture it
    // needs is there. Returns how many.
    uint64_t drawn_ns = 0, name_until = 0, dim_ns = 0, opened_ns = 0;
    int64_t drawn = -1;
    int does = 0, named = -1, page_was = 0, line_was = -1, tile_was = 0;
    static constexpr int kTips = 4;        // VrGuide.kt TIPS
    bool loading = false, front = false;   // the loading card is up; the player wants everything ahead of them
    int sign = 0;                          // while both grips hold the view and a moment longer, in the name's place: how far, in 10 cm, and from bit 7 how big, in tenths
    uint64_t sign_until = 0, asked_ns = 0;
    int64_t drawn_map = 0, drawn_held = 0, asked_touch = 0;
    float sheet_dim = 0;                   // 0..1, how far the world steps back behind the sheet
    xr::Glance glance[2];
    xr::Turned turned;
    xr::Still sheet_place, line_place, name_place;
    int line_told = -1;
    vr::MenuSettle sheet_settle;
    float sheet_turn = 0, yaw_was = 0;     // the head's speed, radians a second

    void act(int tile);

    void learn(int view, bool help);

    float hands_lit[2] = {};            // how much of each controller is seen in play
    uint64_t hands_ns = 0;
    XrCompositionLayerColorScaleBiasKHR hands_tint[2];   // the quads point at it until the frame has ended
    int guide_layers(const XrPose& head, XrCompositionLayerQuad* out);

    // The beam from the controller to the panel, the dot on it, what the hands hold, and the cards. Returns how many.
    static constexpr int kArtLayers = 2 * 2 + 3 + 3 + 6 + 1, kMostLayers = 16;   // 16: what every runtime takes
    int art_layers(const XrPose& head, XrCompositionLayerQuad out[kArtLayers]);

    // [vr] hand_model (os_android_hands.h). Opened when it is first wanted: one long frame.
    PFN_vkGetInstanceProcAddr vk_get = nullptr;
    VkInstance vk_instance = VK_NULL_HANDLE;
    VkPhysicalDevice vk_gpu = VK_NULL_HANDLE;
    VkDevice vk_device = VK_NULL_HANDLE;
    bool vk_two = false;                // it has a second queue
    HandModel hands_3d;
    int hands_3d_open = 0;              // 1 yes, 2 soon, -1 it cannot be
    std::future<bool> hands_3d_opening;
    float hands_there[2] = {};          // 0..1, softly: the one rule is in draw_hands
    int beam_at = 0, beam_end = 0;      // which of art_layers' the menu's beam and its mark are
    int no_ray = 0;                     // frames in a row a menu's beam was not to be had
    xr::Volt volt[2];
    double volt_at = 0;
    float volt_seen[2][3] = {}, volt_turned[2][4] = {};   // where each hand was when it last moved, how it was held
    bool volt_rests[2] = {};            // a finger on its trigger
    float aim_dot[2][3] = {};           // where its beam ended, and when that was
    double aim_dot_at[2] = {-1, -1};
    // [vr] hand_model: what each beam does. It grows and goes in moments, a drop runs home along it at a take and out at a placing, a refusal closes the ring to a cross
    struct Ray {
        float shown = 0, much = 0, refused = 0, waves = 1;
        double seen = -1, step = -1, sent = -10, no = -10;
        bool out = false, known = false;
        uint32_t took = 0, put = 0, nos = 0;
    } ray[2];
    bool rays() const { return hands_3d_open == 1 && vr::hand_model() && hands_3d.works(); }
    int ray_layers(const XrPose& head, int h, const float aimed[3], const float to[3], const vr::Aim* a, bool can, bool down, XrCompositionLayerQuad* out);
    double touch_at = -1, felt_at = -10;
    int spark_layers(const XrPose& head, XrCompositionLayerQuad* out);
    void ray_look(int h, const float col[3], float pull, HandsIn::Hand::Beam& b);
    xr::Spirit::In feelings(int h);
    float keys_in[2][4] = {};
    void draw_hands(const XrPose& now, const float light[2][3]);   // light: what the game's picture throws, left and right

    bool device(XrSystemId sys, XrGraphicsBindingVulkan2KHR& gb);

    void settle(const XrPosef& at, const XrPosef& shift = {{0, 0, 0, 1}, {0, 0, 0}});

    XrPosef stands{{0, 0, 0, 1}, {0, 0, 0}};   // `space` in `local`
    static vr::Level level(const XrPosef& p) { return {2 * std::atan2(p.orientation.y, p.orientation.w), {p.position.x, p.position.y, p.position.z}}; }

    bool settle_ahead(XrTime at);

    bool loop(JNIEnv* env);
};
}  // namespace nxrt::os
#endif
