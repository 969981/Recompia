// Inside the world, with no new picture from the game: may the eyes that are on the display stay? The headset itself turns them with the head;
// what it cannot do is move near things against far ones when the head moves from its place. No dependencies.
#pragma once
#include <cmath>
#include <cstdint>

namespace nxrt::extras::stereo {

// The blocks of a picture's depth by the greatest nearness in them (1000 / view distance), 32 steps of a quarter of an octave from 1/4 up.
constexpr int kNearBins = 32;

// Metres to the near things: the distance under which one block in a hundred lies (a block takes in what is beside it: a thing of some 60 x 110 of 1296 x 728
// texels is that much). A sliver nearer than that, the tip of a leaf, may move twice as far. The near side of a step counts. 0: not known.
inline float near_things(const uint32_t blocks[kNearBins], float units, float* least = nullptr) {
    uint32_t all = 0, so_far = 0;
    float first = 0.0f;
    for (int i = 0; i < kNearBins; ++i) all += blocks[i];
    if (!all || blocks[kNearBins - 1]) return 0.0f;   // nearer than the steps go
    for (int i = kNearBins - 1; i >= 0; --i) {
        if (!blocks[i]) continue;
        const float at = 1000.0f / (std::exp2(static_cast<float>(i - 7) / 4.0f) * units);
        if (first == 0.0f) {
            first = at;
            if (least) *least = at;
        }
        if ((so_far += blocks[i]) * 100ull >= all) return std::fmin(at, 2.0f * first);
    }
    return 0.0f;
}

struct Lean {
    float px = 0.5f;       // how far near things may be off their place, in pixels of an eye
    float turn = 1.0f;     // how far the head may have turned since, in degrees: past the picture's border there is nothing
    // moved: metres an eye went since they were drawn; turned: the cosine of the angle since; nearest: metres to them (near_things), 0 = not known; pixel: one pixel's tangent
    bool stays(float moved, float turned, float nearest, float pixel) const {
        return nearest > 0.0f && moved <= px * pixel * nearest && turned >= std::cos(turn * 0.0174533f);
    }
};

}  // namespace nxrt::gfx::extras
