// SPDX-License-Identifier: GPL-3.0-or-later
// The thread that shows the headset the newest picture for both eyes (stereo_show.cpp), and where the 2D is in the room (stereo_panel.cpp).
#pragma once
#include "extras/stereo_internal.h"

#if defined(__ANDROID__)
namespace nxrt::extras::stereo {
// The thread's side: one frame per frame of the display, its GPU work waited for before the next.
struct Show {
    gfx::Device& dev;
    VkDevice d = dev.device();
    VkQueue queue = dev.frame_queue() ? dev.frame_queue() : dev.queue();
    std::mutex& queue_mu = dev.frame_queue() ? dev.frame_queue_mutex() : dev.queue_mutex();
    VkFormat fmt = VK_FORMAT_R8G8B8A8_UNORM;
    const os::XrSize screen = os::xr_screen();
    os::XrSize room = os::xr_eye_room();             // of the surface drawn to, like the next
    VkExtent2D ext = {};
    struct Layer {
        VkSurfaceKHR surface = VK_NULL_HANDLE;       // made here
        VkSwapchainKHR sc = VK_NULL_HANDLE;
        std::vector<VkImage> images;
        std::vector<VkImageView> views;
        std::vector<VkSemaphore> drawn;
        VkSemaphore acquired = VK_NULL_HANDLE;
        uint32_t seq = 0;                            // the HUD's: the picture it shows
        int got = -1;                                // an image acquired for a picture that was gone by then: for the next one
        bool on = false, shown = false;              // the HUD's; shown: with the last eyes
    };
    Layer eyes[os::kXrEyeSurfaces];                  // both eyes side by side, `turns` surfaces in turn; `at` holds the last ones
    int turns = 0, at = 0, most_turns = os::kXrEyeSurfaces;
    std::chrono::steady_clock::time_point was_inside{};
    // The panel's own surface: the headset samples it at its display's full sharpness, the eyes' pictures hold about 17 pixels a degree.
    Layer hud;
    bool hud_drawn = false;                          // with the last eyes
    uint32_t hud_images = 0, hud_parts = 0, hud_cuts = 0, hud_torn = 0;   // for the log line
    double hud_share = 0;
    VkFence fence = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    VkQueryPool ts = VK_NULL_HANDLE;
    double t_acquire = 0, t_submit = 0, t_wait = 0, t_gpu = 0, t_eyes = 0, t_flat = 0;   // ms, summed for the log line; of t_gpu: the eyes' pictures, the 2D's own layer

    PFN_vkCreateAndroidSurfaceKHR maker() const { return reinterpret_cast<PFN_vkCreateAndroidSurfaceKHR>(vkGetInstanceProcAddr(dev.instance(), "vkCreateAndroidSurfaceKHR")); }

    bool open_eyes(Layer& l, VkSurfaceKHR surface);

    void close_layer(Layer& l);

    void more_eyes();

    bool open();

    void close();

    void to(VkImage im, VkImageLayout from, VkImageLayout dst) { framegen::detail::barrier(cb, im, from, dst); }

    float eye[4] = {};                               // on the screen
    os::XrPose pose = {};                            // inside the world
    VkExtent2D size = {};                            // one eye's part of the surface
    uint32_t stage_id = 0, glide_seq = 0, recentred = 0;
    std::chrono::steady_clock::time_point glide_from{};
    std::chrono::steady_clock::time_point ticked{};
    double lag = 0.0;                                // seconds from a camera set to its picture seen
    float dt = 0.0f, faded = 0.0f;                   // since the last look, 50 ms at most (light does not jump after a stall); how long the view has not been at full light
    uint32_t covered = 0;                            // who_seen of the newest picture
    bool hidden = false;                             // the Table's character, for its pin
    vr::Astray astray;                               // the Stage's, for the arrow towards them
    double dark_until = 0.0, dark_most = 0.0;        // in the Stage: no light before the first, and none for a place on trial with the character covered before the second
    float closing = 0.0f;                            // how far the vignette has come in, 0..1
    vr::Stage stage;                                 // the picture's, with what the player's hands did to it since

    // Inside the world: the headset itself turns the picture with the head, so a new one is needed only when the head moved from its place
    // (a quarter of a pixel for what stands 1 m away), turned so far that the picture's border could show, or something else in it moved.
    struct Drawn { os::XrPose pose = {}; vr::Stage stage; vr::Panel panel; float closing = 0.0f, around[4] = {}; } held;   // what the surface holds
    bool still(float nearest = 0.0f) const;

    RoomWay way_on;
    bool on_way = false;                             // the room moves now

    void glide(State::Picture& p);

    bool all_dark = false;                           // a new place opens out of the dark everywhere, not at the rim alone (the Stage)
    float fade = 1.0f, dim = 1.0f, menu_left = 0.0f, around[4] = {};
    bool told = false;                               // the menu was one by the game's word (vr::Signs::menu)
    bool opened = false;                             // a menu or another screen of the game's is up: the panel stands where it opened
    bool menu = false;                               // the panel holds a menu; dim: the world's light behind it; around: what is seen past the panel, and how much of it
    vr::Panel panel;
    bool inside = false;

    static bool same_cuts(const vr::Panel& a, const vr::Panel& b);

    void open_hud(Layer& hud, ANativeWindow* w);

    void place_panel(const State::Picture& p, bool first);
    // In play the Table's 2D belongs to the model: what is at the picture's bottom leans on the edge next to the player, on their side of it, like the label of a model,
    // the rest stands behind the far edge. When the player walks round it, it goes along to the next side.
    struct { bool on = false; float yaw = 0, turn = 0, edge[3] = {}, away = 1, over = 0, up = 0; } table;   // turn: the side it goes to, about the model; over: how high in the room what belongs to a place in it hangs at least; up: how far the rest is raised for somebody who leans down
    void beside_table(const State::Picture& p, bool first);
    vr::Wipe wipe;
    float veil = 0.0f;
    vr::SignWall wall;
    struct Hung { vr::Sign sign; float to[2]; bool on; } hung[vr::kSigns] = {};   // this picture's signs: where each one is in the layer
    int hung_n = 0;
    bool speaks = false;                             // a talk's text is at the one who speaks; how far off their direction, eased
    float speaks_off[2] = {};
    float counter_side = 1;                          // the frame rate counter: 1 right, -1 left

    float seen_by_both() const { return std::atan(std::min(-pose.fov[1][0], pose.fov[0][1])) - 2 * vr::BarRest::kDeg; }   // so far aside, from straight ahead

    // A place of the game's world in the room.
    void in_room(const float w[3], float out[3]) const {
        const float d[3] = {(w[0] - stage.at[0]) / stage.units, (w[1] - stage.at[1]) / stage.units, (w[2] - stage.at[2]) / stage.units};
        out[0] = -stage.fz * d[0] + stage.fx * d[2], out[1] = d[1], out[2] = -stage.fx * d[0] - stage.fz * d[2];
    }

    void hang_signs(const State::Picture& p, bool on);
    bool bar_in_hand(float out[3]);
    // The bar keeps clear of the player's character (vr::BarRest). from: what its place is counted from; at: yaw, pitch and
    // distance of its middle, half: its half size, radians. Seen from their own eyes there is no character. Returned: how much it is out of the way.
    vr::BarRest rest;
    vr::WheelRest wheel_rest;
    vr::MenuSettle settle;
    float opened_at = 0;                             // for the log
    bool came_along = false;
    float head_turn = 0, yaw_was = 0;                // how fast the head turns, radians a second
    static constexpr float kFront = 1.0f;            // metres to the 2D of play then: nearer than nearly all it is painted over
    float closer = 1;                                // that, as a part of the distance it has without
    float keep_clear(const State::Picture& p, const float from[3], const float half[2], float at[3]);
    // While the pointing hand's beam goes through the bar it is mostly clear, so that what lies behind can be built on: the bar itself takes no beam in play.
    float bar_cover = 1;
    void see_through(const float mid[3], float yaw, float tilt, float half_w, float half_h);
    float in_hand[3] = {}, held_for = 0;             // the bar's place, eased; for how long it has been there

    bool card(const vr::Sign& g, vr::SignWall::At& at);
    struct Card { uint32_t id = 0; float seen = -9, since = 0, yaw = 0, pitch = 0; } cards[4];
    float now_s = 0;                                 // seconds of this thread's inside views
    float stand[3] = {};                             // where the panel's distance is counted from: about where the head is
    float text_size = 1;                             // [vr] panel_size, 1: as it was drawn for
    bool following = false;                          // the panel is on its way to where the player looks

    void cut_panel(const State::Picture& p, bool talk);

    void tighten(const State::Picture& p);
    HudTight tight;

    // The player chose a view inside the world: the screen goes dark at once and stays so until that view's first picture is there.
    static bool screen_goes() {
        const double from = g_screen_left_at.load(std::memory_order_relaxed);
        return from > 0 && clock_s() - from < kDarkMost;
    }

    // Metres to the near things of the picture, as large as the room is now, by what shows of them (near_things); 0: not known. least: to the very nearest.
    float nearest(const State::Picture& p, float* least = nullptr) {
        State& s = st();
        dev.invalidate_buffer(s.focus);
        uint32_t blocks[kNearBins];
        std::memcpy(blocks, static_cast<const char*>(s.focus.mapped) + kNearestAt + kNearEach * p.index, sizeof blocks);
        return near_things(blocks, stage.units, least);
    }

    bool look(const State::Picture& p, bool wait = false);

    static float dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

    void push(const State::Picture& p, int e, EyesPush& pc);

    void draw_aim(const State::Picture& p, bool hud);

    aim::EyeView aim_view(const State::Picture& p, int e, const EyesPush& pc, bool hud);

    float focus() {   // the GPU's; one frame old is near enough, it moves slowly
        State& s = st();
        dev.invalidate_buffer(s.focus);
        return *static_cast<const volatile float*>(s.focus.mapped);
    }

    void told_new(const State::Picture& p);

    void tell_seen(const State::Picture& p);

    void draw_hud(const State::Picture& p, VkImageView dst);

    // Where on the surface the eye e is drawn.
    VkRect2D area(int e) const { return {{e * room.w, 0}, size}; }
    void set_area(const VkRect2D& r) {
        const VkViewport vp = {static_cast<float>(r.offset.x), static_cast<float>(r.offset.y), static_cast<float>(r.extent.width), static_cast<float>(r.extent.height), 0, 1};
        vkCmdSetViewport(cb, 0, 1, &vp);
        vkCmdSetScissor(cb, 0, 1, &r);
    }

    void draw(const State::Picture& p, VkImageView dst, bool own);

    void stray_arrow(const State::Picture& p);

    enum class Drew { Yes, Not, Gone, Failed };      // Not: no image came in time, the last one stays with its own pose; Gone: the game has the picture again
    Drew frame(const State::Picture& p);
    static Drew failed(const char* what, VkResult r) {
        NXLOG_E(kTag, "the eyes could not be shown: %s failed (%d)", what, static_cast<int>(r));
        return Drew::Failed;
    }

    void run();
};
}  // namespace nxrt::extras::stereo
#endif
