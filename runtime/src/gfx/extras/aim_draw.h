// SPDX-License-Identifier: GPL-3.0-or-later
// Building with the controllers, as seen (nxrt/vr.h Aim): outlines and previews drawn over both eyes by the eyes' own thread (stereo_show.cpp), at the
// display's rate and in the world's place, whatever the game's rate is. The beam and the dot are the headset's own layers (os_android_xr.cpp).
#pragma once
#include <volk.h>

#include "extras/aim_held.h"

namespace nxrt::gfx { class Device; }

namespace nxrt::extras::aim {

struct EyeView {                        // one eye, for draw()
    double pos[3] = {};                 // where it is in the world; its right, up, forward there; world units in one of its own
    float axis[3][3] = {}, units = 1;
    float px[3] = {}, py[3] = {};       // its picture across = (x px[0] + z px[1] + px[2]) / z, 0..1; down the same with y and py
    float cam[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}, panel[3][4] = {};   // from its axes to the picture's camera, and to the HUD's panel
    float size[2] = {}, reach[2] = {}, jitter[2] = {};   // pixels; the picture's reach; the depth beside the picture
    float scale = 1, fade = 1;          // from the nearness image to 1 / one of its units; 0 dark
    bool inside = false, hud = false, apart = false;   // hud: the picture before the HUD is there; apart: `full` is the HUD alone, its cover in alpha
};

bool open(VkDevice d, VkFormat fmt);    // on the eyes' thread, like the rest; false (logged): nothing is drawn
void close(VkDevice d);                 // after a device wait
bool step(bool scene);                  // once a frame of the display; true: the eyes have to be drawn again
bool any();
void pin(const float head[3], bool on); // Over the character's head (world), seen through what hides them; before step()
void arrow(const float at[3], const float to[3], const float up[3], float half, bool on);   // in the pin's place, a flat arrow: its middle, the way it points and across that (both 1 long), half its size; world
void bind(VkDevice d, VkImageView full, VkImageView scene, VkImageView near_img);   // all GENERAL; no frame may be in flight
void draw(VkCommandBuffer cb, const EyeView& v);
// What the block under a hand looks like, off the picture without its HUD (4 bytes a pixel, RGBA) and its nearness (half floats), both GENERAL: a few
// times a second at most, and only when it is not known yet or an old answer. copy() records into the frame, taken() reads it after the frame's fence.
void copy(gfx::Device& dev, VkCommandBuffer cb, const Shot& s, VkImage pic, VkImage near_img);
void taken(gfx::Device& dev);

}  // namespace nxrt::extras::aim
