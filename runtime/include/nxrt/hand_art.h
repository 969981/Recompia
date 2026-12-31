// SPDX-License-Identifier: GPL-3.0-or-later
// [vr] hand_model: what the controllers in the hands wear. The runtime has the controller's shape with a round head on it, and where a face and the pictures round it go; their face and colours are pictures the game layer reads from the
// player's own game files while the game runs. Without them the controllers stay as they are drawn everywhere else.
#pragma once
#include <atomic>
#include <cstdint>
#include <vector>

namespace nxrt::vr {
struct HandArt {
    enum Place { Eye, Mouth, Bar, Crest, Bolt, SparkWide, SparkSlim, Note, kPlaces };   // Eye: the right one; Bar: one cell of a level meter
    static constexpr int kSize = 512;
    std::vector<uint8_t> rgba;     // kSize x kSize. Alpha: of the first three how much covers what is below, of the others the way to the edge: 1/2 on it, more inside
    float skin[3] = {};            // the shell's colour, as shown
    struct { float u0 = 0, v0 = 0, u1 = 0, v1 = 0, pad = 0; } place[kPlaces];   // u1 0: there is none. pad: texels of room round it, and what alpha goes from 1/2 to 0 over
};
// The game layer's reader: any thread, may take a second; false: the files do not have it. Null: this game has none.
inline std::atomic<bool (*)(HandArt&)> hand_art{nullptr};
}  // namespace nxrt::vr
