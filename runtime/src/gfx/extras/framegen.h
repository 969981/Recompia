// SPDX-License-Identifier: GPL-3.0-or-later
// Our frame generation ([upscale] frame_generation on a phone, where DLSS-G does not run): one picture made between every two real frames
// from the scene depth and the camera motion. Two modes ([upscale] frame_generation_smooth):
//   Fast (0)    the newest real frame moved half a frame ahead (extrapolation): no frame is held back, no latency is added.
//   Smooth (1)  the picture halfway between the last two real frames (interpolation), shown before the newer one: what the motion
//               uncovers comes from the frame that shows it, so edges stay clean; each real frame is shown about half a frame later.
//
// Per real frame, all in the frame's own command buffer (render thread):
//   scene()    at the temporal pass or the tone map (temporal.cpp, nvn_replay_upscale.cpp): the scene depth is splatted along the camera
//              motion into a key image at the render size (nearest surface wins); Smooth also splats the previous frame's depth.
//   capture()  before the first UI draw (nvn_replay_ui.cpp): a copy of the HUD-less picture.
//   picture()  at the present (nvn_present.cpp): a copy of the real picture, with the HUD.
//   generate() at the present, after the real picture's output pass: takes a generated frame slot (Renderer::begin_extra) and records
//              the generated picture into it: a still mask (what stays put on screen: the character the camera follows), Smooth's
//              residual motion of it, then each pixel takes the HUD-less picture where its surface was; pixels where the real picture
//              differs from the HUD-less copy (the HUD) stay as they are; then the same output pass as the real frame.
// The Renderer submits it on its own queue (Device::frame_queue) and FramePacer (frame_pacer.h) presents it between the real frames.
// While the pacer's GPU guard or a memory warning pauses frame generation (paused()), none of this runs: paused_frame() replaces generate()
// and frees the images.
// Images rotate over four sets, so a frame never writes what a queued generation reads.
#pragma once
#include <volk.h>

#include <cstdint>

#include "nxrt/gfx.h"

namespace nxrt::extras {
struct OutputParams;
namespace framegen {
// [upscale] frame_generation is on and DLSS-G does not run it (decided once, at the first call).
bool wanted();
// with wanted(): the generated frame lies halfway between the last two real frames and is shown before the newer one ([upscale]
// frame_generation_smooth); else it moves the newest one ahead. Decided once.
bool interpolated();
bool needs_capture();
// the GPU guard paused frame generation (Renderer::extras_paused; known from the first generate() on), or Android warned of low memory
// (held 60 s after the last warning): this frame records nothing of it
bool paused();
// this frame has a 3D scene (the guard judges it, paused_frame); true: paused(), scene() would record nothing
bool scene_skipped();
void capture(gfx::Device& dev, VkCommandBuffer cb, VkImage image, VkFormat format, VkExtent3D extent);   // image in TRANSFER_SRC_OPTIMAL
// reproj / jitter / zmap: as the temporal input pass (current jittered NDC -> previous unjittered clip; NDC z = depth * zmap[0] + zmap[1]).
// reset: a camera cut or no history: nothing is generated after this frame.
void scene(gfx::Device& dev, VkCommandBuffer cb, VkImageView depth, VkImageLayout depth_layout, VkExtent2D render, const float reproj[16],
           const float jitter[2], const float zmap[2], bool reversed, bool reset);
void picture(gfx::Device& dev, VkCommandBuffer cb, VkImage image, VkFormat format, VkExtent3D extent);   // image in TRANSFER_SRC_OPTIMAL
// After the real frame's picture is recorded and before Renderer::end_frame. again: the game showed the same picture again (nothing new).
void generate(gfx::Device& dev, gfx::Renderer& rend, const OutputParams& prm, bool again);
// Instead of generate() while paused(): the guard judges the frame (a frame with a 3D scene, not shown again), the next frame after
// the pause starts with no previous one, and the images are freed once the GPU is done with them. value: this frame's real timeline
// value (FrameInfo::frame_number + 1).
void paused_frame(gfx::Device& dev, gfx::Renderer& rend, uint64_t value, bool again);
void shutdown(gfx::Device& dev);
}  // namespace framegen
}  // namespace nxrt::extras
