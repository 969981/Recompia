// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: what a photo for the gallery knows about itself (pkp_photo_shot.h): where and when it was taken, and which creatures are in it.
#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "nxrt/scene_depth.h"
#include "render/pkp_view_projection.h"

struct Ctx;

namespace nxrt::games::pkp::photo_details {

struct Creature {
    uint16_t id = 0;
    std::string name;
    float feet[3] = {};
    float away = 0;         // from the camera
    bool clear = false;     // no block between it and the camera
};
struct Shot {
    std::string facts;      // the JSON object's keys but who
    std::vector<Creature> creatures;   // in front of the camera, nearest first
    view_projection::View view;
    std::shared_ptr<scene_depth::Picture> depth;
};

// The game thread, as the photo's frame is drawn. What cannot be read is left out.
Shot read(::Ctx* c, uint64_t base);

// Not on the game thread: waits up to a second for the depth. A JSON object in UTF-8 ("{}" at the least). Keys:
//   who     [[number, "name"], ...]   the creatures in the picture, nearest first, one entry for each number
//   area    [number, "name"]          town "name" (the player's own name for it), level (the area's)
//   day     the game's day count      weather (1 clear, 2 cloudy, 3 rain)
//   player  "name"                    played (seconds), coins
//   at      [x, y, z]                 the player's cell
// Names are the game's own, in the language it runs in.
std::string json(const Shot& shot);

}  // namespace nxrt::games::pkp::photo_details
