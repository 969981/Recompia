// SPDX-License-Identifier: GPL-3.0-or-later
// [vr] hand_model: the controllers in the hands, with the face and the colours of the player's own game files (nxrt/hand_art.h). Drawn by the headset session itself (os_android_xr.cpp) on its own Vulkan device at the
// display's rate, one small picture for each hand and eye, which goes with the hand. Drawn anew only when the eyes see the hand from another side or its look changed; until
// a picture is ready the one before goes on, at the hand's newest place.
#pragma once
#if defined(__ANDROID__) || defined(HANDS_TEST)
#include <cstdint>
#include <memory>
#include <mutex>

#include <vulkan/vulkan.h>
#include <openxr/openxr.h>

#include "nxrt/hand_art.h"
#include "xr_volt.h"

namespace nxrt::os {
struct HandsIn {
    struct Hand {
        bool on = false;
        float lit = 1;                         // how much of it is there
        float at[3] = {}, q[4] = {0, 0, 0, 1}; // the grip pose in the room: metres, x y z w
        float stick[2] = {}, trigger = 0, grip = 0, upper = 0, lower = 0, system = 0, press = 0;   // 0..1
        const xr::VoltLook* look = nullptr;
        float time = 0;
        uint32_t seed = 0;
        struct Beam { float col[3] = {1, 1, 1}, much = 0, pull = 0, drop = -1, refused = 0, waves = 1; } beam;   // what it points with looks like; much 0: none
    } hand[2];
    double now = 0;                            // seconds
    bool always = false;                       // tests: new pictures in every frame
    bool thread = false, own_queue = false;    // drawn on the hands' own thread; given to their own queue, if the device has it
    int test = 0;                // what a drawing costs without: 1 the outline, 2 the glow, 4 a half of its pixels; 8: carried no further than 0.4 degrees
    float eye[2][3] = {};                      // in the room, metres
    float sun[3] = {-.45f, .75f, .5f}, soft = 0, tint[3] = {1, 1, 1};   // the way to the light, in the room; how soft its edge is
};

class HandModel {
public:
    static constexpr int kQuads = 4;
    std::mutex session_queue;   // the device's first queue: the session holds it while the runtime may use it (xrBeginFrame, xrEndFrame)
    HandModel();
    ~HandModel();   // out of line: Vk is only known there
    // False: it cannot be drawn here, and why is in the log. Waits for the GPU once. mesh: hands.bin. own_queue: the device has a second one in family 0
    bool open(PFN_vkGetInstanceProcAddr vk, VkInstance vi, VkPhysicalDevice gpu, VkDevice dev, PFN_xrGetInstanceProcAddr gipa, XrInstance inst, XrSession ses, const void* mesh, size_t size, const vr::HandArt& art, int density, int samples, bool own_queue);
    bool works() const;                        // false: drawing failed for good, and why is in the log
    void draw(const HandsIn& in);              // in every frame: where the hands are; begins new pictures when the last ones no longer show them as they are
    bool tip(int h, float out[3]) const;       // the place before a hand's controller its beam starts from: metres in the room
    // Where the eyes of hand h (0 left), held so, go to look at a point of the room: right, up, -1..1
    void gaze(int h, const float at[3], const float q[4], const float point[3], float out[2]) const;
    // Just before the frame ends: the newest pictures that are done, as layers of `space`, where the hands are now. Waits 8 ms from their beginning at most.
    int layers(XrSpace space, XrCompositionLayerQuad* out);
    // Hand h's beam between two places of the room and the ring at its end, as they are drawn in the newest picture; wide, ring: metres, 0: none of it. Returns how many.
    int beam(XrSpace space, int h, const float from[3], const float to[3], const float head[3], float wide, float ring, XrCompositionLayerQuad* out) const;

private:
    struct Vk;
    std::unique_ptr<Vk> d;
};
}  // namespace nxrt::os
#endif
