// SPDX-License-Identifier: GPL-3.0-or-later
// The depth of the game's 3D picture for one frame, for code that asks what can be seen in it (a photo's details). A game layer without a
// renderer asks; the NVN replay copies it after the G-buffer's draws and hands it over at the tone map (nvn_replay_upscale.cpp).
// Nothing is copied while nobody asked. Any thread.
#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace nxrt::scene_depth {

struct Picture {
    std::vector<float> z;             // clip-space z / w as the game's projection gives it, rows as the image holds them
    uint32_t width = 0, height = 0;
    std::atomic<bool> ready{false};   // set last; never when no 3D frame follows
};

std::shared_ptr<Picture> request();   // of the next 3D frame; a request nobody answered yet is dropped
bool wanted();                        // one relaxed atomic load: the replay asks it at every draw
std::shared_ptr<Picture> take();      // the replay: the request it answers (null: none any more)

}  // namespace nxrt::scene_depth
