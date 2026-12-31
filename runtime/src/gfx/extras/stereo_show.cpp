// SPDX-License-Identifier: GPL-3.0-or-later
// The eyes' own thread (stereo_show.h): it draws both eyes and the 2D's layer, at the display's rate.
#include "extras/stereo_show.h"

#if defined(__ANDROID__)
namespace nxrt::extras::stereo {
bool Show::open_eyes(Layer& l, VkSurfaceKHR surface) {
    VkSurfaceCapabilitiesKHR caps;
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(dev.physical(), surface, &caps) != VK_SUCCESS) return false;
    room = os::xr_eye_room(turns);
    ext = {static_cast<uint32_t>(room.w) * 2, static_cast<uint32_t>(room.h)};
    VkSwapchainCreateInfoKHR ci = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    ci.surface = surface;
    ci.minImageCount = std::max(caps.minImageCount, os::xr_eye_window(1) ? 2u : 3u);
    ci.imageFormat = fmt;
    ci.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    ci.imageExtent = ext;
    ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    ci.preTransform = caps.currentTransform;
    ci.compositeAlpha = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    ci.presentMode = VK_PRESENT_MODE_MAILBOX_KHR;   // paced by the headset's clock, never held back by its queue
    ci.clipped = VK_TRUE;
    if (vkCreateSwapchainKHR(d, &ci, nullptr, &l.sc) != VK_SUCCESS) return false;
    uint32_t n = 0;
    vkGetSwapchainImagesKHR(d, l.sc, &n, nullptr);
    l.images.resize(n);
    vkGetSwapchainImagesKHR(d, l.sc, &n, l.images.data());
    const VkSemaphoreCreateInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (VkImage im : l.images) {
        VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = im;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = fmt;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (vkCreateImageView(d, &vi, nullptr, &l.views.emplace_back()) != VK_SUCCESS || vkCreateSemaphore(d, &si, nullptr, &l.drawn.emplace_back()) != VK_SUCCESS) return false;
    }
    if (vkCreateSemaphore(d, &si, nullptr, &l.acquired) != VK_SUCCESS) return false;
    NXLOG_I(kTag, "the eyes' surface %d: %u images of %ux%u, %.0f MB", turns, n, ext.width, ext.height, static_cast<double>(n) * ext.width * ext.height * 4 / 1048576.0);
    return true;
}

void Show::close_layer(Layer& l) {
    for (VkImageView v : l.views) vkDestroyImageView(d, v, nullptr);
    for (VkSemaphore x : l.drawn) vkDestroySemaphore(d, x, nullptr);
    vkDestroySemaphore(d, l.acquired, nullptr);
    vkDestroySwapchainKHR(d, l.sc, nullptr);
    if (l.surface) vkDestroySurfaceKHR(dev.instance(), l.surface, nullptr);
    l = {};
}

// The further surfaces have images (83 MB each) only while a view inside the world is on: one surface a frame, about 20 ms, and gone 5 s after the last
// such view, when the headset has long been showing the first one again.
void Show::more_eyes() {
    const auto now = std::chrono::steady_clock::now();
    if (inside) {
        was_inside = now;
        ANativeWindow* const w = turns < most_turns ? os::xr_eye_window(turns) : nullptr;
        if (!w || !maker()) return;
        VkAndroidSurfaceCreateInfoKHR wi = {VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
        wi.window = w;
        if (maker()(dev.instance(), &wi, nullptr, &eyes[turns].surface) == VK_SUCCESS && open_eyes(eyes[turns], eyes[turns].surface)) ++turns;
        else close_layer(eyes[turns]), most_turns = turns;   // the ones before are enough
    } else if (turns > 1 && at == 0 && now - was_inside > std::chrono::seconds(5)) {
        while (turns > 1) close_layer(eyes[--turns]);
        NXLOG_I(kTag, "the eyes' further surfaces: let go");
    }
}

bool Show::open() {
    if (!open_eyes(eyes[0], dev.surface())) return false;
    turns = 1;
    const VkFenceCreateInfo fi = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    const VkCommandPoolCreateInfo pi = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_TRANSIENT_BIT, dev.queue_family()};
    if (vkCreateFence(d, &fi, nullptr, &fence) != VK_SUCCESS || vkCreateCommandPool(d, &pi, nullptr, &pool) != VK_SUCCESS) return false;
    const VkCommandBufferAllocateInfo ai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    VkQueryPoolCreateInfo qi = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
    qi.queryCount = 4;
    if (vkCreateQueryPool(d, &qi, nullptr, &ts) != VK_SUCCESS) return false;
    open_hud(hud, os::xr_panel_window());
    return vkAllocateCommandBuffers(d, &ai, &cb) == VK_SUCCESS && eyes_pipeline(dev, fmt) && (aim::open(d, fmt), true);
}

void Show::close() {   // after a device wait
    aim::close(d);
    vkDestroyFence(d, fence, nullptr);
    vkDestroyQueryPool(d, ts, nullptr);
    vkDestroyCommandPool(d, pool, nullptr);
    for (Layer& l : eyes) close_layer(l);
    close_layer(hud);
}

// nearest, metres (not 0): the lean may go as far as it does not show on what stands there (stereo_lean.h)
bool Show::still(float nearest) const {
    float d2 = 0.0f, turned = 1.0f, moved = 0.0f, eased = std::fabs(closing - held.closing);
    for (int e = 0; e < 2; ++e) {
        float x = 0.0f;
        for (int i = 0; i < 3; ++i) x += (pose.eye[e][i] - held.pose.eye[e][i]) * (pose.eye[e][i] - held.pose.eye[e][i]);
        d2 = std::max(d2, x);
    }
    turned = std::min(dot(pose.fwd, held.pose.fwd), dot(pose.up, held.pose.up));
    for (int i = 0; i < 3; ++i) moved = std::max({moved, std::fabs(static_cast<float>(stage.at[i] - held.stage.at[i])) / stage.units, std::fabs(panel.mid[i] - held.panel.mid[i])});
    moved = std::max({moved, std::fabs(stage.fx - held.stage.fx), std::fabs(stage.fz - held.stage.fz), std::fabs(panel.yaw - held.panel.yaw), std::fabs(panel.half[0] - held.panel.half[0])});
    for (int i = 0; i < 4; ++i) eased = std::max(eased, std::fabs(around[i] - held.around[i]));
    const float pixel = (pose.fov[0][1] - pose.fov[0][0]) / static_cast<float>(size.width);
    if (!(moved < pixel / 4.0f && eased < 0.004f && stage.units == held.stage.units)) return false;
    constexpr Lean limit = {0.5f};
    if (nearest != 0.0f) return limit.stays(std::sqrt(d2), turned, nearest, pixel);
    return d2 < pixel * pixel / 16.0f && turned > 0.99999f;   // 0.26 degrees
}

// First and Third: the room goes on moving since the picture was new, so a walk at the game's frame rate is even at the display's.
// Along the cameras the game has set since, for as long as the picture stays (stereo_path.h).
void Show::glide(State::Picture& p) {
    using clk = std::chrono::steady_clock;
    const auto now = clk::now();
    const bool fresh = p.seq != glide_seq;
    if (fresh) glide_seq = p.seq, glide_from = now;
    vr::Stage& s = p.stage;
    const float t = std::min(std::chrono::duration<float>(now - glide_from).count(), 0.04f);
    const float tick = std::min(std::chrono::duration<float>(now - ticked).count(), 0.5f);
    ticked = now, dt = std::min(dt + tick, 0.05f);   // not every tick looks (run)
    closing = std::clamp(closing + std::clamp((p.inside ? s.rush : 0.0f) - closing, -2.2f * tick, (s.strict ? 9.0f : 4.4f) * tick), 0.0f, 1.0f);
    os::XrPose h;
    on_way = false;
    if (!p.inside || !os::xr_pose(h)) return;
    if (p.read > 0) {
        Seat known[State::kUsed];
        {
            State& st_ = st();
            std::lock_guard<std::mutex> lk(st_.mu);
            for (int i = 0; i < State::kUsed; ++i) {
                const State::Used& u = st_.used[i];
                known[i] = {u.set && u.inside && u.read > 0, u.frame, u.read, u.stage};
            }
        }
        s = way_on.step({true, p.frame, p.read, s}, known, State::kUsed, h.pos, clock_s(), fresh);
        on_way = way_on.moves;
        return;
    }
    for (int i = 0; i < 3; ++i) s.at[i] += s.vel[i] * t;
    if (s.spin == 0.0f) return;
    float a[3], b[3];
    s.turn(h.pos, a);
    const float r = std::atan2(s.fx, s.fz) - s.spin * t;   // about the head
    s.fx = std::sin(r), s.fz = std::cos(r);
    s.turn(h.pos, b);
    for (int i = 0; i < 3; ++i) s.at[i] += (a[i] - b[i]) * s.units;
}

void Show::open_hud(Layer& hud, ANativeWindow* w) {
    const auto make = maker();
    if (!w || !make) return;
    VkAndroidSurfaceCreateInfoKHR ai = {VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
    ai.window = w;
    VkSurfaceCapabilitiesKHR caps;
    if (make(dev.instance(), &ai, nullptr, &hud.surface) != VK_SUCCESS || vkGetPhysicalDeviceSurfaceCapabilitiesKHR(dev.physical(), hud.surface, &caps) != VK_SUCCESS) return;
    VkSwapchainCreateInfoKHR ci = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    ci.surface = hud.surface;
    ci.minImageCount = std::max(caps.minImageCount, 3u);
    ci.imageFormat = fmt;
    ci.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    ci.imageExtent = {static_cast<uint32_t>(screen.w), static_cast<uint32_t>(os::xr_panel_rows())};
    ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    ci.preTransform = caps.currentTransform;
    ci.compositeAlpha = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR) ? VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    ci.presentMode = VK_PRESENT_MODE_MAILBOX_KHR;
    ci.clipped = VK_TRUE;
    const bool can = (caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) && (caps.supportedCompositeAlpha & ci.compositeAlpha);
    const VkResult r = can ? vkCreateSwapchainKHR(d, &ci, nullptr, &hud.sc) : VK_ERROR_FEATURE_NOT_PRESENT;
    uint32_t n = 0;
    if (r == VK_SUCCESS) vkGetSwapchainImagesKHR(d, hud.sc, &n, nullptr);
    hud.images.resize(n);
    if (n) vkGetSwapchainImagesKHR(d, hud.sc, &n, hud.images.data());
    const VkSemaphoreCreateInfo si = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    hud.on = n && vkCreateSemaphore(d, &si, nullptr, &hud.acquired) == VK_SUCCESS;
    for (VkImage im : hud.images) {
        VkImageViewCreateInfo vi = {VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = im;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = fmt;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        hud.on = vkCreateImageView(d, &vi, nullptr, &hud.views.emplace_back()) == VK_SUCCESS && vkCreateSemaphore(d, &si, nullptr, &hud.drawn.emplace_back()) == VK_SUCCESS && hud.on;
    }
    NXLOG_I(kTag, "the HUD's own layer: %s, %u images, %ux%u (%d, alpha modes %x, usage %x)", hud.on ? "on" : "off, it is drawn into the eyes", n, ci.imageExtent.width, ci.imageExtent.height, static_cast<int>(r), caps.supportedCompositeAlpha, caps.supportedUsageFlags);
}

// Where the eyes are now for this picture; true when that moves something in it by a quarter of a pixel or more. wait: inside the world, by a lean that shows.
bool Show::look(const State::Picture& p, bool wait) {
    bool was = inside;
    inside = p.inside && p.have_scene && os::xr_pose(pose);
    if (inside) {
        const float *a = pose.fov[0], *b = pose.fov[1];
        static const uint32_t w = static_cast<uint32_t>(std::clamp<int64_t>(config_get_int("vr", "eye_width", 1600), 800, os::xr_eye_room().w)) & ~7u;
        size = {w, std::min<uint32_t>(static_cast<uint32_t>(static_cast<float>(w) * (a[3] - a[2]) / std::max(a[1] - a[0], b[1] - b[0])) & ~7u, static_cast<uint32_t>(room.h))};
        // In the Stage: all of the view is dark for kDark at a change of place, not the rim alone, and it opens round the character
        constexpr double kDark = 0.1, kTrial = 0.45;
        const double clock = clock_s();
        all_dark = p.stage.who_known && !(p.stage.half > 0.0f);
        if (p.stage.id != stage_id) stage_id = p.stage.id, fade = 0.0f, dark_until = clock + kDark, dark_most = clock + kTrial;   // a jump: out of the dark at once, but not with a flash
        if (pose.room != recentred) recentred = pose.room, fade = 0.0f, was = false;   // the panel goes ahead of the player again
        if (!was) fade = 0.0f;                          // out of a menu on the screen too
        // dark just before the first picture from the new place is due, not from the moment the game decided it
        const double gone = clock - g_left_at.load(std::memory_order_relaxed);
        const bool leaving = stage_id == g_leaving.load(std::memory_order_acquire) && gone > lag - (all_dark ? 0.1 : 0.06) && gone < lag + kDarkMost;
        if (all_dark) fade = leaving ? std::max(fade - 14.0f * dt, 0.0f) : clock < dark_until || (p.stage.trial && covered >= vr::kCoveredNew && clock < dark_most) ? 0.0f : std::min(fade + 6.0f * dt, 1.0f);
        else fade = leaving ? std::max(fade - 18.0f * dt, 0.0f) : std::min(fade + 14.0f * dt, 1.0f);   // in time: slow eyes are not dark for longer
        g_screen_left_at = 0.0;
        if (fade < 1.0f) faded += dt;
        else if (faded > 0.0f) NXLOG_I(kTag, "the view was darkened for %.2f s", static_cast<double>(std::exchange(faded, 0.0f)));
        stage = p.stage.movable ? vr::with(p.stage, vr::room(p.stage)) : p.stage;
        pose.clear = p.stage.half > 0.0f;
        const float lit = dim;
        place_panel(p, !was);
        const float near_m = wait ? nearest(p) : 0.0f;
        const bool moved = !was || fade < 1.0f || dim != lit || !(near_m > 0.0f && still(near_m));
        if (!moved) pose = held.pose;   // the surface keeps the picture made for that one
        return moved;
    }
    if (was) os::xr_panel(nullptr, nullptr, nullptr, 0, 0);
    size = {static_cast<uint32_t>(screen.w), static_cast<uint32_t>(screen.h)};
    const bool dark = was || fade < 1.0f || screen_goes();
    fade = was ? 0.0f : screen_goes() ? std::max(fade - 12.0f * dt, 0.0f) : std::min(fade + 8.0f * dt, 1.0f);
    float now[4];
    screen_eyes(p.head_known ? p.head : nullptr, now);
    bool moved = dark;
    for (int i = 0; i < 4; ++i) moved |= std::fabs(now[i] - eye[i]) * static_cast<float>(i & 1 ? size.height : size.width) * 1.5f > 0.25f;   // 1.5: the nearest things (kStereoEyesFrag R)
    if (moved) std::copy(std::begin(now), std::end(now), eye);
    return moved;
}

// of the eye e
void Show::push(const State::Picture& p, int e, EyesPush& pc) {
    const Camera& from = p.eye.cam;
    for (int i = 0; i < 2; ++i) {
        pc.eye[i] = eye[e * 2 + i];
        pc.jitter[i] = static_cast<float>(from.jitter[i]);
    }
    pc.width = static_cast<float>(size.width);
    pc.fade = fade;
    if (!inside) {
        // A screen narrower than about 2.8 m (at 50 %, 4 m at 71 %) costs no more than a wide one (kStereoEyesFrag blocks()).
        // Snapdragon XR2 Gen 2, a town, 2.7 m wide: the eyes 10.2 -> 6.2 ms, at 50 % 26.0 -> 28.6 fps, at 71 % 21.1 -> 22.8
        pc.unit = 1.0f;
        return;
    }
    pc.inside = p.soft ? kInWorldSoft : kInWorld;
    // the vignette starts at this tangent from the middle: out of sight at rest, 20 degrees at full strength
    const float asked = static_cast<float>(std::clamp<int64_t>(config_get_int("vr", "vignette", 50), 0, 100)) / 100.0f, strength = stage.strict && asked > 0.0f ? 1.0f : asked;
    pc.open = closing * strength > 0.0f ? 1.5f + (0.36f - 1.5f) * closing * strength : 9.0f;
    std::copy(pose.fov[e], pose.fov[e] + 4, pc.fov);
    pc.width *= 2.0f * static_cast<float>(from.tan[0]) / (pc.fov[1] - pc.fov[0]);   // as many as the whole picture would have
    pc.reach[0] = static_cast<float>(from.tan[0]), pc.reach[1] = static_cast<float>(from.tan[1]);
    // Very near things keep their shape when the eye is far from the picture's camera (kStereoEyesFrag blocks())
    pc.cols = -1.0f;
    pc.unit = 1000.0f / stage.units;
    std::copy(std::begin(around), std::end(around), pc.around);
    pc.dim = dim;
    pc.dark_rim = 1.0f;
    const float* axis[3] = {pose.right, pose.up, pose.fwd};
    float world[3][3], at[3];
    for (int k = 0; k < 3; ++k) stage.turn(axis[k], world[k]);
    stage.turn(pose.eye[e], at);
    for (int i = 0; i < 3; ++i) at[i] = at[i] * stage.units + static_cast<float>(stage.at[i] - from.pos[i]);
    const double* cam[3] = {from.right, from.up, from.fwd};
    const float low = pc.hud < 0.5f ? panel.low : 1.0f;   // what a fade covers around the 2D begins under the rows that are on the panel
    const float s = std::sin(panel.yaw), c = std::cos(panel.yaw), st = std::sin(panel.tilt), ct = std::cos(panel.tilt);
    float half[3] = {panel.half[0], low * panel.half[1], 1.0f};
    if (all_dark) {
        float to[3], at_who[3];
        for (int i = 0; i < 3; ++i) to[i] = stage.who[i] - static_cast<float>(from.pos[i]) - at[i];   // from this eye
        for (int k = 0; k < 3; ++k) at_who[k] = dot(world[k], to);
        const float z = std::max(at_who[2], 0.3f * stage.units);
        pc.iris()[0] = std::clamp(at_who[0] / z, -1.0f, 1.0f), pc.iris()[1] = std::clamp(at_who[1] / z, -1.0f, 1.0f), pc.iris()[2] = 1.0f;
    }
    if (veil > 0.0f && pc.hud < 0.5f) half[0] = 1e-4f;   // a veil: all of the view is past the panel

    const float mid[3] = {panel.mid[0], panel.mid[1] + (1 - low) * panel.half[1], panel.mid[2]};
    const float pax[3][3] = {{c, 0, s}, {-st * s, ct, st * c}, {ct * s, st, -ct * c}};
    const float beside[3] = {pose.eye[e][0] - mid[0], pose.eye[e][1] - mid[1], pose.eye[e][2] - mid[2]};
    for (int i = 0; i < 3; ++i) {
        const float ax[3] = {static_cast<float>(cam[i][0]), static_cast<float>(cam[i][1]), static_cast<float>(cam[i][2])};
        for (int k = 0; k < 3; ++k) pc.cam[i][k] = dot(ax, world[k]), pc.panel[i][k] = dot(pax[i], axis[k]) / half[i];
        pc.cam[i][3] = dot(ax, at) / stage.units;
        pc.panel[i][3] = dot(pax[i], beside) / half[i];
    }
    pc.panel[2][3] = -pc.panel[2][3];
    if (p.stage.half > 0.0f) {   // the model's box: x and z from -1 to 1, y in blocks from its foot
        pc.inside = kAtModel, pc.open = vr::table_ghost();
        float from_mid[3];
        stage.turn(pose.eye[e], from_mid);
        for (int i = 0; i < 3; ++i) {
            const float size = i == 1 ? p.stage.block : p.stage.half;
            for (int k = 0; k < 3; ++k) pc.cut[i][k] = world[k][i] * stage.units / size;
            pc.cut[i][3] = (from_mid[i] * stage.units + stage.at[i] - p.stage.at[i]) / size;
        }
    }
}

// Outlines and previews of building, over both eyes at the same places as the picture's own things (kStereoEyesFrag).
// hud: the 2D is in these eyes and has to stay over them.
void Show::draw_aim(const State::Picture& p, bool hud) {
    const State::Picture::Eye& v0 = p.eye;
    aim::bind(d, p.view, hud ? p.before_hud() : p.shown(), v0.near_img.view);
    for (int e = 0; e < 2; ++e) {
        const VkRect2D half = area(e);
        set_area(half);
        EyesPush pc = {};
        push(p, e, pc);
        aim::EyeView v = aim_view(p, e, pc, hud);
        v.size[0] = static_cast<float>(half.extent.width), v.size[1] = static_cast<float>(half.extent.height);
        aim::draw(cb, v);
    }
}

aim::EyeView Show::aim_view(const State::Picture& p, int e, const EyesPush& pc, bool hud) {
    const Camera& from = p.eye.cam;
    aim::EyeView v;
    v.inside = inside, v.hud = hud, v.apart = p.apart;
    v.size[0] = static_cast<float>(size.width), v.size[1] = static_cast<float>(size.height);
    for (int i = 0; i < 2; ++i) v.reach[i] = static_cast<float>(from.tan[i]), v.jitter[i] = pc.jitter[i];
    if (inside) {
        const float *f = pc.fov, *ax[3] = {pose.right, pose.up, pose.fwd};
        float at[3];
        stage.turn(pose.eye[e], at);
        for (int k = 0; k < 3; ++k) stage.turn(ax[k], v.axis[k]), v.pos[k] = static_cast<double>(stage.at[k]) + static_cast<double>(at[k] * stage.units);
        v.units = stage.units, v.scale = stage.units / 1000.0f, v.fade = fade;
        v.px[0] = 1.0f / (f[1] - f[0]), v.px[1] = -f[0] * v.px[0];
        v.py[0] = -1.0f / (f[3] - f[2]), v.py[1] = -f[3] * v.py[0];
        std::memcpy(v.cam, pc.cam, sizeof v.cam);
        std::memcpy(v.panel, pc.panel, sizeof v.panel);
    } else {   // the picture's camera is the eye, and a thing moves by e * (1 - its nearness in the screen plane's)
        const double* ax[3] = {from.right, from.up, from.fwd};
        for (int k = 0; k < 3; ++k) {
            v.pos[k] = from.pos[k];
            for (int i = 0; i < 3; ++i) v.axis[k][i] = static_cast<float>(ax[k][i]);
        }
        const float plane = focus();
        v.scale = 0.001f;
        v.px[0] = 0.5f / v.reach[0], v.py[0] = -0.5f / v.reach[1];
        v.px[1] = 0.5f, v.py[1] = 0.5f;
        if (plane > 0.0f) v.px[1] += pc.eye[0], v.py[1] += pc.eye[1], v.px[2] = -pc.eye[0] * 1000.0f / plane, v.py[2] = -pc.eye[1] * 1000.0f / plane;
    }
    return v;
}

// A new picture for the headset's thread, with the mean colours of the lower half's left and right (RIM).
void Show::told_new(const State::Picture& p) {
    State& s = st();
    dev.invalidate_buffer(s.focus);
    covered = who_seen(p);
    vr::who_covered.store(uint64_t{p.stage.id} << 8 | covered, std::memory_order_relaxed);
    const float* const rim = static_cast<const float*>(s.focus.mapped) + 4;
    float glow[2][3] = {};
    for (int y = 3; y < 6; ++y)
        for (int x = 0; x < 6; ++x)
            for (int i = 0; i < 3; ++i) glow[x / 3][i] += rim[4 * (6 * y + x) + i] / 9;
    os::xr_fresh(glow);
}

// For the dot on the target, which the headset's thread places (os_android_xr.cpp).
void Show::tell_seen(const State::Picture& p) {
    const Camera& from = p.eye.cam;
    aim::Seen n;
    n.there = p.have_scene, n.inside = inside, n.stage = inside ? stage : p.stage;
    for (int i = 0; i < 3; ++i) n.pos[i] = from.pos[i], n.right[i] = from.right[i], n.up[i] = from.up[i], n.fwd[i] = from.fwd[i];
    n.tan[0] = from.tan[0], n.tan[1] = from.tan[1];
    if (!inside) {
        n.screen = vr::screen(), n.focus = focus(), n.depth = screen_depth();
        n.shift[0] = (eye[0] + eye[2]) / 2, n.shift[1] = (eye[1] + eye[3]) / 2;
    }
    aim::seen(n);
}

// The 2D's own layer: the renderer's picture as it is.
void Show::draw_hud(const State::Picture& p, VkImageView dst) {
    State& s = st();
    const VkDescriptorSet set = s.sets[1][s.next[1]++ % kRing];
    const bool differs = p.whole && !p.covered;   // masks in its 2D over a whole world: the 2D by what it changed
    const VkDescriptorImageInfo im = {s.linear, p.view, VK_IMAGE_LAYOUT_GENERAL}, ii[6] = {im, im, im, im, {s.linear, differs ? p.before_hud() : p.view, VK_IMAGE_LAYOUT_GENERAL}, im};
    write(dev, set, ii, 6, 99);
    EyesPush pc = {};
    pc.hud = differs ? kHudOwnDiffers : kHudOwn, pc.on = differs && menu ? 2.0f : p.whole ? 1.0f : 0.0f;
    VkRenderingAttachmentInfo att = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    att.imageView = dst;
    att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{0, 0}, {static_cast<uint32_t>(screen.w), static_cast<uint32_t>(os::xr_panel_rows())}};
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &att;
    vkCmdBeginRendering(cb, &ri);
    if (wipe.on) return vkCmdEndRendering(cb);
    const VkViewport vp = {0, 0, static_cast<float>(screen.w), static_cast<float>(screen.h), 0, 1};
    const VkRect2D picture = {{0, 0}, {static_cast<uint32_t>(screen.w), static_cast<uint32_t>(screen.h)}};
    if (veil > 0.0f) std::copy(std::begin(around), std::end(around), pc.around);
    vkCmdSetViewport(cb, 0, 1, &vp);
    vkCmdSetScissor(cb, 0, 1, &picture);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, eyes_for(dev, pc, false));
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s.pl[1], 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cb, s.pl[1], kStages, 0, sizeof pc, &pc);
    const auto px = [](float at, float all) { return static_cast<int32_t>(std::lround(at * all)); };
    // Only the boxes of what is drawn are shown (extras/hud_tight.h); two pixels more, for the filter at their edges.
    if (p.parts && panel.pieces) {
        for (const vr::Panel::Piece* q = panel.piece; q != panel.piece + panel.pieces; ++q) {
            if (q->from[3] > 1.0f) continue;   // a sign's, drawn below the picture
            const int32_t x0 = std::clamp(px(q->from[0], vp.width) - 2, 0, screen.w), y0 = std::clamp(px(q->from[1], vp.height) - 2, 0, screen.h);
            const int32_t x1 = std::clamp(px(q->from[2], vp.width) + 2, x0, screen.w), y1 = std::clamp(px(q->from[3], vp.height) + 2, y0, screen.h);
            const VkRect2D box = {{x0, y0}, {static_cast<uint32_t>(x1 - x0), static_cast<uint32_t>(y1 - y0)}};
            vkCmdSetScissor(cb, 0, 1, &box);
            vkCmdDraw(cb, 3, 1, 0, 0);
        }
    } else {
        vkCmdDraw(cb, 3, 1, 0, 0);
    }
    // The signs' parts of the picture go below it, and out of it.
    for (int i = 0; i < hung_n; ++i) {
        const Hung& n = hung[i];
        if (!n.on) continue;
        const float* f = n.sign.from;
        const VkExtent2D part_size = {static_cast<uint32_t>(px(f[2] - f[0], vp.width)), static_cast<uint32_t>(px(f[3] - f[1], vp.height))};
        const int32_t x = px(f[0], vp.width), y = px(f[1], vp.height), tx = px(n.to[0], vp.width), ty = px(n.to[1], vp.height);
        VkViewport moved = vp;
        moved.x = static_cast<float>(tx - x), moved.y = static_cast<float>(ty - y);
        const VkRect2D part = {{tx, ty}, part_size};
        vkCmdSetViewport(cb, 0, 1, &moved);
        vkCmdSetScissor(cb, 0, 1, &part);
        // The place's card covers about two thirds; over the world, nearer than what shows through it, it is hard to read
        if (const float gain = n.sign.stand == vr::Stand::Rim ? 1.6f : 0.0f; gain != pc.dim) {
            pc.dim = gain;
            vkCmdPushConstants(cb, s.pl[1], kStages, 0, sizeof pc, &pc);
        }
        vkCmdDraw(cb, 3, 1, 0, 0);
    }
    // Whether cut out or not: a sign without a place is not there.
    const auto wide = static_cast<int32_t>(picture.extent.width), high = static_cast<int32_t>(picture.extent.height);
    for (int i = 0; i < p.waits; ++i) {
        const int32_t x = std::clamp(px(p.waiting[i].x0, vp.width), 0, wide), y = std::clamp(px(p.waiting[i].y0, vp.height), 0, high);
        const VkClearAttachment none = {VK_IMAGE_ASPECT_COLOR_BIT, 0, {}};
        const VkClearRect gone = {{{x, y}, {static_cast<uint32_t>(std::clamp(px(p.waiting[i].x1, vp.width), x, wide) - x), static_cast<uint32_t>(std::clamp(px(p.waiting[i].y1, vp.height), y, high) - y)}}, 0, 1};
        if (gone.rect.extent.width && gone.rect.extent.height) vkCmdClearAttachments(cb, 1, &none, 1, &gone);
    }
    vkCmdEndRendering(cb);
}

// own: the 2D is on its own layer, not in the eyes
void Show::draw(const State::Picture& p, VkImageView dst, bool own) {
    State& s = st();
    const bool on = p.have_scene, hud = p.have_capture && (on || p.apart);
    constexpr VkImageLayout G = VK_IMAGE_LAYOUT_GENERAL;
    EyesPush pc = {};
    pc.hud = own ? kHudAbove : !hud ? kHudNone : p.apart || (p.whole && p.covered && inside) ? kHudCover : kHudDiffers;
    pc.on = !on ? 0.0f : 1.0f;
    VkRenderingAttachmentInfo att = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    att.imageView = dst;
    att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = {{0, 0}, {ext.width, size.height}};
    ri.layerCount = 1;
    ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &att;
    if (inside && p.stage.half > 0.0f) take_sides(dev);
    const bool coarse = inside && !(p.stage.half > 0.0f) && (own || !hud) && s.eyes_wide;
    vkCmdBeginRendering(cb, &ri);
    for (int e = 0; e < 2; ++e) {
        const State::Picture::Eye& v = p.eye;
        const VkDescriptorSet set = s.sets[1][s.next[1]++ % kRing];
        const VkDescriptorImageInfo ii[6] = {{s.linear, p.shown(), G}, {s.linear, hud ? p.before_hud() : p.shown(), G}, {s.linear, on ? v.near_img.view : p.view, G},
                                             {s.nearest, on ? v.tiles.view : p.view, G}, {s.linear, hud ? p.before_hud() : p.shown(), G},
                                             {s.linear, !hud ? p.shown() : inside && p.have_sharp ? p.sharp.view : p.before_hud(), G}};
        write(dev, set, ii, 6, 99);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s.pl[1], 0, 1, &set, 0, nullptr);
        const VkRect2D half = area(e);
        set_area(half);
        push(p, e, pc);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, eyes_for(dev, pc, false));
        vkCmdPushConstants(cb, s.pl[1], kStages, 0, sizeof pc, &pc);
        const int w = static_cast<int>(size.width), h = static_cast<int>(size.height);
        const auto rect = [&](int x0, int y0, int x1, int y1) {
            if (x1 <= x0 || y1 <= y0) return;
            const VkRect2D sc = {{half.offset.x + x0, y0}, {static_cast<uint32_t>(x1 - x0), static_cast<uint32_t>(y1 - y0)}};
            vkCmdSetScissor(cb, 0, 1, &sc);
            vkCmdDraw(cb, 3, 1, 0, 0);
        };
        if (coarse) {   // the full-rate middle, then the four parts around it
            const float t = std::tan(static_cast<float>(kEyesCoarse) * 0.0174533f), *f = pose.fov[e];
            const auto at = [](float v, float lo, float hi, uint32_t n) { return std::clamp(static_cast<int>((v - lo) / (hi - lo) * static_cast<float>(n)), 0, static_cast<int>(n)) & ~7; };
            const int x0 = at(-t, f[0], f[1], size.width), x1 = t >= f[1] ? w : at(t, f[0], f[1], size.width), y0 = at(t, f[3], f[2], size.height), y1 = -t <= f[2] ? h : at(-t, f[3], f[2], size.height);
            static bool said[2] = {};
            if (!std::exchange(said[e], true)) NXLOG_I(kTag, "eye %d of %dx%d: full rate in %d..%d x %d..%d (%d degrees), %.0f percent of it; sees %.1f %.1f %.1f %.1f degrees left, right, down, up", e, w, h, x0, x1, y0, y1, kEyesCoarse,
                                                       100.0 * (x1 - x0) * (y1 - y0) / (w * h), std::atan(double{f[0]}) * 57.2958, std::atan(double{f[1]}) * 57.2958, std::atan(double{f[2]}) * 57.2958, std::atan(double{f[3]}) * 57.2958);
            const int part[5][4] = {{x0, y0, x1, y1}, {0, 0, w, y0}, {0, y1, w, h}, {0, y0, x0, y1}, {x1, y0, w, y1}};
            for (int k = 0; k < 5; ++k) {
                const int* r = part[k];
                if (k == 1) vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, eyes_for(dev, pc, true));
                rect(r[0], r[1], r[2], r[3]);
            }
            vkCmdSetScissor(cb, 0, 1, &half);
            continue;
        }
        rect(0, 0, w, h);
    }
    if (on && aim::any() && !(p.whole && p.covered)) draw_aim(p, hud && !own);
    vkCmdEndRendering(cb);
}

Show::Drew Show::frame(const State::Picture& p) {
    using clk = std::chrono::steady_clock;
    const auto ms = [](clk::time_point x, clk::time_point y) { return std::chrono::duration<double, std::milli>(y - x).count(); };
    const auto c0 = clk::now();
    const int next = inside && turns > 1 ? (at + 1) % turns : 0;
    Layer& l = eyes[next];
    room = os::xr_eye_room(next);
    ext.width = static_cast<uint32_t>(room.w) * 2;
    const auto image = [&](Layer& of, uint64_t ns, uint32_t& at) {
        if (of.got >= 0) return at = static_cast<uint32_t>(std::exchange(of.got, -1)), VK_SUCCESS;
        return vkAcquireNextImageKHR(d, of.sc, ns, of.acquired, VK_NULL_HANDLE, &at);
    };
    uint32_t i = 0;
    const VkResult a = image(l, 100'000'000, i);
    if (a == VK_TIMEOUT || a == VK_NOT_READY) return Drew::Not;
    if (a != VK_SUCCESS && a != VK_SUBOPTIMAL_KHR) return failed("the image", a);
    vkResetCommandPool(d, pool, 0);
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    // Not ONE_TIME_SUBMIT: with this flag Turnip draws straight to memory (tu_autotune get_optimal_mode). A pass of five draws or more (the outlines of
    // building) it else also tries in tiles, and that on this queue, which goes ahead of the game's own tiles, came with a hung GPU (Adreno 740, twice).
    bi.flags = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;
    vkBeginCommandBuffer(cb, &bi);
    const bool own = inside && hud.on && (p.apart || p.whole);
    uint32_t h = 0;
    bool fresh_hud = own && p.seq != hud.seq;
    if (fresh_hud) {
        const VkResult ha = image(hud, 5'000'000, h);
        fresh_hud = ha == VK_SUCCESS || ha == VK_SUBOPTIMAL_KHR;
    }
    const auto c1 = clk::now();
    std::unique_lock<std::mutex> hold(queue_mu);   // until the submit: nobody destroys an image of this picture meanwhile (State::pic)
    {
        std::lock_guard<std::mutex> lk(st().mu);
        if (st().pic[p.index].seq != p.seq) {   // the game has it again: the newest one instead, on the same images
            l.got = static_cast<int>(i);
            if (fresh_hud) hud.got = static_cast<int>(h);
            return Drew::Gone;
        }
    }
    vkCmdResetQueryPool(cb, ts, 0, 4);
    vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, ts, 0);
    to(l.images[i], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    draw(p, l.views[i], own);
    vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, ts, 2);
    if (fresh_hud) {
        hud.seq = p.seq;
        to(hud.images[h], VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        draw_hud(p, hud.views[h]);
        to(hud.images[h], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    }
    vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, ts, 3);
    hud_drawn = fresh_hud;
    hud.shown = own && hud.seq && !vr::sheet_up.load(std::memory_order_relaxed);
    if (const gfx::Image& pic = p.lean ? p.sharp : p.eye.hudless; p.have_scene && p.have_capture && !p.covered && pic.format == VK_FORMAT_R8G8B8A8_UNORM) {
        const State::Picture::Eye& v = p.eye;
        aim::Shot s = {{}, {}, {}, {}, {v.cam.tan[0], v.cam.tan[1]}, {v.cam.jitter[0], v.cam.jitter[1]}, static_cast<int>(pic.extent.width), static_cast<int>(pic.extent.height),
                       static_cast<int>(v.near_img.extent.width), static_cast<int>(v.near_img.extent.height)};
        for (int k = 0; k < 3; ++k) s.pos[k] = v.cam.pos[k], s.right[k] = v.cam.right[k], s.up[k] = v.cam.up[k], s.fwd[k] = v.cam.fwd[k];
        aim::copy(dev, cb, s, pic.image, v.near_img.image);
    }
    to(l.images[i], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, ts, 1);
    vkEndCommandBuffer(cb);
    const uint32_t both = fresh_hud ? 2 : 1;
    const VkPipelineStageFlags stage[2] = {VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT};
    const VkSemaphore waits[2] = {l.acquired, hud.acquired}, signals[2] = {l.drawn[i], fresh_hud ? hud.drawn[h] : VK_NULL_HANDLE};
    const VkSwapchainKHR chains[2] = {l.sc, hud.sc};
    const uint32_t index[2] = {i, h};
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, both, waits, stage, 1, &cb, both, signals};
    VkPresentInfoKHR pi = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, nullptr, both, signals, both, chains, index, nullptr};
    VkResult r = vkQueueSubmit(queue, 1, &si, fence);
    if (r == VK_SUCCESS) vkQueuePresentKHR(queue, &pi);
    hold.unlock();
    if (r != VK_SUCCESS) return failed("the submit", r);
    at = next;
    const auto c2 = clk::now();
    r = vkWaitForFences(d, 1, &fence, VK_TRUE, UINT64_MAX);
    t_acquire += ms(c0, c1), t_submit += ms(c1, c2), t_wait += ms(c2, clk::now());
    if (uint64_t q[4]; vkGetQueryPoolResults(d, ts, 0, 4, sizeof q, q, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
        const double tick = static_cast<double>(dev.timestamp_period_ns()) * 1e-6;
        t_gpu += static_cast<double>(q[1] - q[0]) * tick, t_eyes += static_cast<double>(q[2] - q[0]) * tick, t_flat += static_cast<double>(q[3] - q[2]) * tick;
    }
    vkResetFences(d, 1, &fence);
    if (r == VK_SUCCESS) aim::taken(dev);
    return r == VK_SUCCESS ? Drew::Yes : failed("the wait", r);
}

// The Stage's arrow towards a character who is out of the picture. It hangs 1.5 m away and never past the edge of the view.
void Show::stray_arrow(const State::Picture& p) {
    const vr::Stage f = p.stage.movable ? vr::with(p.stage, vr::room(p.stage)) : p.stage;
    float at[3], h[3], fwd[3], ax[3][3];
    f.turn(pose.pos, h), f.turn(pose.fwd, fwd), f.turn(pose.right, ax[0]), f.turn(pose.up, ax[1]), std::copy(fwd, fwd + 3, ax[2]);
    const float eye[3] = {f.at[0] + h[0] * f.units, f.at[1] + h[1] * f.units, f.at[2] + h[2] * f.units};
    constexpr float kRoom[2] = {0.5f, 0.35f};
    const float from[3] = {eye[0], eye[1], -eye[2]}, ahead[3] = {fwd[0], fwd[1], -fwd[2]};   // keep_in_view goes by a room, where ahead is -z
    const bool away = vr::who_away.load(std::memory_order_relaxed) && vr::over.load(std::memory_order_relaxed) == vr::Over::Play && inside && p.stage.who_known;
    // An arrow, and only while no part of them is in either eye's picture and nothing of ours or the game's is open
    float least = 1e3f;
    for (int e = 0; e < 2; ++e) {
        float to_eye[3];
        f.turn(pose.eye[e], to_eye);
        for (const float down : person().body) {
            float v[3] = {};
            for (int a = 0; a < 3; ++a) for (int i = 0; i < 3; ++i) v[a] += ax[a][i] * ((p.stage.who[i] - (i == 1 ? down : 0.0f) - f.at[i]) / f.units - to_eye[i]);
            least = std::min(least, vr::Astray::outside(v, pose.fov[e]));
        }
    }
    const bool open = vr::sheet_up.load(std::memory_order_relaxed) || vr::overlay_up.load(std::memory_order_relaxed) || vr::menu_fills.load(std::memory_order_relaxed);
    const bool on = astray.step(least, away && !open, clock_s());
    const float who[3] = {p.stage.who[0], p.stage.who[1], -p.stage.who[2]}, far_off = 1.5f * f.units;
    float to[3], over[3];
    astray.point(from, ahead, kRoom, who, far_off, at, to), at[2] = -at[2], to[2] = -to[2];
    const float s[3] = {(at[0] - eye[0]) / far_off, (at[1] - eye[1]) / far_off, (at[2] - eye[2]) / far_off};
    for (int i = 0; i < 3; ++i) over[i] = s[(i + 1) % 3] * to[(i + 2) % 3] - s[(i + 2) % 3] * to[(i + 1) % 3];
    aim::arrow(at, to, over, 0.03f * far_off, on);   // 3 degrees of the view
}

// A frame's way: the game's picture is finished (publish, State::pic) -> the head as it is now (os::xr_pose) -> both eyes from the picture and its
// depth, here -> the headset's layer, with the head it was drawn for (os::xr_shown).
// Not every tick of the display gets new eyes:
//   the game has a new picture                       always
//   the big screen, at full light                    only then
//   inside the world, the room moves on (glide)      every tick
//   Stage, Behind: the head hardly leaned            not until it did (Show::still)
//   inside the world else, and there once it leaned  every second tick
void Show::run() {
    State& s = st();
    using clk = std::chrono::steady_clock;
    const auto ms = [](clk::duration t) { return std::chrono::duration<double, std::milli>(t).count(); };
    const auto t0 = clk::now();
    auto told = t0;
    uint32_t frames = 0, fresh = 0, same = 0, last = 0, rested = 0;
    double worst = 0, sum = 0, gap = 0, shown_at = 0, off = 0, off_most = 0;   // off: degrees between the eyes and the picture's camera
    double old = 0, old_most = 0;                    // seconds, of the new pictures inside the world, as they are
    uint32_t offs = 0, olds = 0, missed = 0, ways = 0;
    double way[6] = {};                              // of the new pictures: how long each stage from the camera to the eyes took, summed
    bool owed = false;                               // a box moved and no eyes were drawn since
    bool again = false;                              // the picture was gone before it was drawn: the newest one at once
    while (!s.quit && !dev.device_lost()) {
        if (!std::exchange(again, false) && !os::xr_wait_tick()) continue;
        State::Picture p;
        {   // the newest picture the GPU has finished
            dev.invalidate_buffer(s.done);
            std::lock_guard<std::mutex> lk(s.mu);
            const State::Picture* best = nullptr;
            for (uint32_t i = 0; i < kPictures; ++i)
                if (finished(s, i) && (!best || s.pic[i].seq > best->seq)) best = &s.pic[i];
            if (!best) continue;
            p = *best;
        }
        // Inside the world: with no new picture from the game, only every second frame of the display gets new eyes.
        // Snapdragon XR2 Gen 2, a town: 20.7 -> 24.2 fps. The world still moves evenly with the head turning (Third, First: 0.42, 0.93 px off its even way, standard deviation; 0.3, 0.8 to 1.5
        // without; with one surface only it goes forth and back); what comes from leaning, near things against far ones, then comes at half the display's rate.
        // On the big screen the eyes are drawn once for each picture of the game. The screen hangs in the room as the
        // headset's own layer, which follows the head at the display's rate; only the depth's shift from leaning comes with the game's pictures.
        // Snapdragon XR2 Gen 2, a town, 1620 rows, the head swaying 4 cm and turning: 18.1 -> 28.4 fps, and the screen moves evenly (0.13 px off, 1.05 without)
        const bool once = !inside && !(p.inside && p.have_scene) && fade >= 1.0f && !screen_goes();   // out of the dark at the display's rate
        // Not while the room itself moves (a walk, a smooth turn): the headset evens out only the head's turning.
        const double seen_at = clock_s();
        if (p.seq != last) told_new(p);
        glide(p);
        const bool rest = (p.seq == last && (once || (inside && !rested && !on_way && held.pose.room == os::xr_recentred())));
        // In Stage and Third, with no new picture from the game the eyes stay for as long as the head's lean since they were drawn would move the
        // near things by less than half a pixel, a mere sliver nearer than those by less than twice that (near_things); turning is the headset's own work. A faster lean gets new eyes at every second frame of the display at most, no more than
        // without this. Not while the room moves: glide() draws then.
        // Snapdragon XR2 Gen 2, a town, Stage: standing 18.2 -> 19.2 fps, walking 19.2 -> 21.0; a head leaning 5 cm in 6 s 18.4 -> 18.9.
        // Third: standing 30.3 -> 31.6, walking and leaning the same
        const bool wait = !rest && p.seq == last && inside && !on_way && (vr::view() == vr::View::Stage || vr::view() == vr::View::Third);
        const bool moved = !rest && look(p, wait), stays = rest || (wait && !moved);
        if (!rest) dt = 0.0f;
        if (rest) pose = held.pose;
        // The boxes round a block wait for the next eyes there are, and do not ask for eyes of their own while these rest
        // (the cases above). A player's hand is on another block all the time: 46 instead of 28 eyes a second. The beam and its dot are layers of their own.
        if (const uint32_t n = who_seen(p); !(p.stage.half > 0.0f) || !p.stage.who_known) hidden = false;
        else if (n) hidden = n >= (hidden ? 5u : 7u);   // 1 + how many of nine points: most of the character to begin, half of them to go on
        if (vr::view() == vr::View::Stage) stray_arrow(p);
        else aim::pin(p.stage.who, hidden && vr::table_ghost() <= 0.0f);
        owed |= aim::step(p.have_scene);
        const bool marks = owed && !stays;
        tell_seen(p);
        rested = stays;
        if (!(moved || marks || p.seq != last)) {   // the last ones are still on the screen
            os::xr_shown(inside ? &pose : nullptr, static_cast<int>(size.width), static_cast<int>(size.height), hud.shown ? &panel : nullptr, at);
            ++same;
            continue;
        }
        const auto a = clk::now();
        more_eyes();
        const Drew drew = frame(p);
        if (drew == Drew::Failed) break;                 // publish() starts the thread's work again
        if ((again = drew == Drew::Gone)) continue;
        if (drew == Drew::Not) {
            if (++missed % 100 == 1) NXLOG_W(kTag, "no image for the eyes in 100 ms (%u times so far): the last one stays", missed);
            continue;
        }
        const bool in_time = os::xr_shown(inside ? &pose : nullptr, static_cast<int>(size.width), static_cast<int>(size.height), hud.shown ? &panel : nullptr, at);
        if (hud_drawn && hud.shown) {
            const bool cut = !same_cuts(panel, held.panel);
            for (int i = 0; i < panel.pieces; ++i) if (const float* f = panel.piece[i].from; f[3] <= 1.0f) hud_share += static_cast<double>((f[2] - f[0]) * (f[3] - f[1]));
            ++hud_images, hud_parts += panel.pieces, hud_cuts += cut, hud_torn += cut && !in_time;
        }
        held = {pose, stage, panel, closing};
        owed = false;
        std::copy(std::begin(around), std::end(around), held.around);
        const auto b = clk::now();
        ++frames;
        if (inside && p.seq != last && p.when > 0) {   // how old its camera is when it is first seen: the next ones are made for that much later, and half the time it stays
            const double now = clock_s();
            lag += (std::clamp(now - p.when, 0.0, 0.5) - lag) * 0.1;
            old += now - p.when, ++olds, old_most = std::max(old_most, now - p.when);
            gap += (std::clamp(now - shown_at, 0.0, 0.1) - gap) * 0.1;
            shown_at = now;
            const double made = std::min(lag + gap / 2, 0.12);
            os::xr_lag(static_cast<float>(made));
        }
        if (inside) {
            float w[3];
            stage.turn(pose.fwd, w);
            const double by = std::acos(std::clamp(w[0] * p.eye.cam.fwd[0] + w[1] * p.eye.cam.fwd[1] + w[2] * p.eye.cam.fwd[2], -1.0, 1.0)) * 57.29578;
            off += by, ++offs, off_most = std::max(off_most, by);
        }
        if (p.seq != last && p.have_scene && (p.inside || p.head_known) && p.way[0] > p.when && p.read > 0) {
            const double now = clock_s(), at[7] = {p.read, p.when, p.way[0], p.way[1], p.way[2], seen_at, now};
            for (int i = 0; i < 6; ++i) way[i] += at[i + 1] - at[i];
            ++ways;
        }
        fresh += p.seq != last;
        last = p.seq;
        sum += ms(b - a);
        worst = std::max(worst, ms(b - a));
        if (ms(b - told) >= 10000.0) {
            NXLOG_I(kTag, "eyes: %.1f per second (%.1f more not needed), %.1f new pictures; %.2f ms from start to drawn, worst %.2f (acquire %.2f, submit %.2f, wait %.2f, on the GPU %.2f); depth %d, HUD apart %d (layer %d, whole %d, border cover %.2f, menu %d, light %.2f), head in the camera %d (%.3f %.3f %.3f), inside the world %d (2: soft edges), building shown %d; of the GPU's time the eyes %.2f, the 2D %.2f", frames * 1000.0 / ms(b - told), same * 1000.0 / ms(b - told),
                    fresh * 1000.0 / ms(b - told), sum / frames, worst, t_acquire / frames, t_submit / frames, t_wait / frames, t_gpu / frames, p.have_scene, p.have_capture, p.apart, p.whole, around[3], menu, dim, p.head_known, p.head[0], p.head[1], p.head[2], inside ? p.soft ? 2 : 1 : 0, aim::any(), t_eyes / frames, t_flat / frames);
            float least = 0.0f;
            const float near_m = inside ? nearest(p, &least) : 0.0f;
            if (offs) NXLOG_I(kTag, "the picture's camera: %.0f ms old when first seen, %.0f at most, a new one every %.0f ms, %.2f degrees off the eyes, %.2f at most; the nearest thing %.2f m away, for resting eyes %.2f", old * 1e3 / std::max(olds, 1u), old_most * 1e3, gap * 1e3, off / offs, off_most, static_cast<double>(least), static_cast<double>(near_m));
            if (ways) NXLOG_I(kTag, "from the buttons read to the eyes: %.0f ms to the camera, %.0f to the game's present call, %.0f until the render thread was there, %.0f to its end, %.0f for the GPU (the pictures before it too), %.0f to look and draw the eyes; %u pictures",
                              way[0] * 1e3 / ways, way[1] * 1e3 / ways, way[2] * 1e3 / ways, way[3] * 1e3 / ways, way[4] * 1e3 / ways, way[5] * 1e3 / ways, ways);
            std::fill(std::begin(way), std::end(way), 0.0), ways = 0;
            if (hud_images) NXLOG_I(kTag, "the 2D's layer: %u images, %u cut otherwise than the one before, %u of these shown with the old pieces for a frame at least; on average %.1f parts with %.2f of the picture", hud_images, hud_cuts, hud_torn,
                                    static_cast<double>(hud_parts) / hud_images, hud_share / hud_images);
            hud_images = hud_parts = hud_cuts = hud_torn = 0, hud_share = 0;
            off = off_most = old = old_most = 0, offs = olds = 0;
            told = b;
            frames = fresh = same = 0;
            sum = worst = t_acquire = t_submit = t_wait = t_gpu = t_eyes = t_flat = 0;
        }
    }
}
}  // namespace nxrt::extras::stereo
#endif
