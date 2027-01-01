// SPDX-License-Identifier: GPL-3.0-or-later
// The headset's two eyes ([vr] active, os/os_android_xr.h) from the one picture the game draws: each eye's view is built from the picture and
// the scene's depth, so the virtual screen becomes a window into the scene. The renderer draws offscreen (vk_renderer.cpp eyes_on) at the
// game's rate; a thread of its own shows the newest finished picture on the headset's surface, both eyes side by side, at the display's rate,
// on Device::frame_queue where the driver has a second queue.
//   scene()    at the tone map (temporal.cpp temporal_camera_only): the G-buffer depth as nearness, at the render size
//   capture()  before the first UI draw (nvn_replay_ui.cpp): the picture without the HUD, which stays on the screen plane
//   take_apart()  then: true when the 2D that follows goes into a layer of its own (the presented texture, cleared; its alpha: hud_layer_blend)
//   publish()  at the end of the frame's command buffer (vk_renderer.cpp end_frame): the finished picture goes to the thread
#pragma once
#include <volk.h>

#include <cstdint>

#include "nxrt/gfx.h"

namespace nxrt::extras::stereo {
constexpr uint32_t kPictures = 5;                // the renderer's images: the newest finished one is on show while the game fills others
bool active();                                   // the headset session runs: everything below is a no-op otherwise
struct Camera { double pos[3], right[3], up[3], fwd[3], tan[2], jitter[2]; };   // in the world; half the picture's reach; how far the depth lies beside the picture, in its widths and heights (y down)
// ndc z = depth * zmap[0] + zmap[1] = ab[0] + ab[1] / view distance
void scene(gfx::Device& dev, VkCommandBuffer cb, VkImageView depth, VkImageLayout layout, VkExtent2D render, const float zmap[2], const float ab[2],
           const Camera& camera);
void capture(gfx::Device& dev, VkCommandBuffer cb, VkImage image, VkFormat format, VkExtent3D extent);   // image in TRANSFER_SRC_OPTIMAL
bool needs_capture();
bool take_apart(bool masks, bool covered);       // covered: the game left the scene behind this 2D unfinished, nothing of it shows; masks: this frame's 2D needs the alpha for itself, so the finished picture stays whole
// A part of that 2D that is cut out with a mask (nvn_replay_ui.cpp hud_layer_draw): the image it is made in, begun anew (undefined, a colour attachment);
// then that image over the layer `to`: its colours are times its cover (alpha) already, below 0 = nothing was drawn there. Render thread.
constexpr VkFormat kCutOutFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
VkImageView cut_out(gfx::Device& dev, VkCommandBuffer cb, VkExtent3D extent);
void cut_out_over(gfx::Device& dev, VkCommandBuffer cb, VkImageView to, VkFormat format, VkExtent3D extent, const VkRect2D& area);
bool apart();                                    // the frame being recorded has a HUD layer. Render thread, like the next
bool whole_next();                               // a screenshot is due: true when this frame cannot give one, the next will
// The views inside the world: the scene part of `src` (before the game's own enlarging) with SGSR 1 to more rows of square pixels; the
// picture of the frame spans 105 x 95 degrees there, which 16:9 pixels serve badly. False: off, or not inside (then nothing was recorded).
bool wants_enlarge();
void enlarge(gfx::Device& dev, VkCommandBuffer cb, VkImageView src, VkImageLayout layout, bool srgb, VkExtent2D part, VkExtent2D whole);
// After enlarge() the game's own enlarging and the copy before the 2D are left out, nobody would read them: the
// 2D goes on a cleared picture (take_apart). lean_next: at the game's stretch, true when it can be left out; take_lean: at the first 2D draw, in
// place of capture(), true when this frame is one.
bool lean_next();
bool take_lean();
void publish(gfx::Device& dev, VkCommandBuffer cb, uint32_t index, VkImage image, VkImageView view, VkExtent2D extent, VkImageLayout layout);
void pads_polled();                              // the pads were read (main thread, at every turn of its loop, more often than frames begin)
void game_read();                                // the game takes what was read last for the frame it works on (its thread)
void game_presented();                           // the game called present (its thread)
void render_presenting();                        // the render thread starts on that present
void render_presented();                         // and is through with it: which frame a camera is of, and what its picture waited for
void forget();                                   // before the renderer makes its images anew: the pictures shown so far have the old ones
void stop(gfx::Device& dev);                     // before the renderer's images go
}  // namespace nxrt::extras::stereo
