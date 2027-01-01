// SPDX-License-Identifier: GPL-3.0-or-later
// The small sounds of the player's own hands in a headset (xr_pad.h feel), made here, none is the game's: when a hand first finds
// something, takes it, puts it down, cannot, and when the bag is full. Quiet, a tenth of a second at most but
// for the last one, from the side the hand is on.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace nxrt::os::xr {

enum class Sound : int { Found, Took, Put, Refused, Full, kCount };

struct Note { float at, long_, from, to, loud; };   // seconds, hertz at its start and its end, 0..1 of full scale
inline std::vector<Note> notes(Sound s) {
    switch (s) {
    case Sound::Found: return {{0, .016f, 1900, 1900, .030f}};
    case Sound::Took: return {{0, .075f, 300, 640, .085f}};
    case Sound::Put: return {{0, .090f, 250, 130, .110f}};
    case Sound::Refused: return {{0, .045f, 170, 140, .090f}, {.090f, .045f, 170, 140, .090f}};   // with the two pulses
    case Sound::Full: return {{0, .080f, 520, 520, .060f}, {.090f, .080f, 415, 415, .060f}, {.180f, .120f, 330, 330, .060f}};
    default: return {};
    }
}

// 48000 Hz stereo. side: -1 left .. 1 right; loud: 1 as it is meant.
inline std::vector<int16_t> pcm(Sound s, float side, float loud) {
    constexpr float kRate = 48000, kTurn = 6.2831853f;
    const std::vector<Note> all = notes(s);
    float end = 0;
    for (const Note& n : all) end = std::max(end, n.at + n.long_);
    std::vector<float> mono(static_cast<size_t>(end * kRate));
    for (const Note& n : all) {
        const auto first = static_cast<size_t>(n.at * kRate), len = static_cast<size_t>(n.long_ * kRate);
        float turn = 0;
        for (size_t i = 0; i < len && first + i < mono.size(); ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(len), in = std::min(static_cast<float>(i) / (.002f * kRate), 1.f);
            turn += (n.from + (n.to - n.from) * t) / kRate;
            mono[first + i] += n.loud * in * (1 - t) * (1 - t) * (std::sin(kTurn * turn) + .2f * std::sin(2 * kTurn * turn)) / 1.2f;
        }
    }
    const float p = std::clamp(side, -.8f, .8f), ear[2] = {std::sqrt((1 - p) / 2) * loud * 32767, std::sqrt((1 + p) / 2) * loud * 32767};
    std::vector<int16_t> out(mono.size() * 2);
    for (size_t i = 0; i < out.size(); ++i) out[i] = static_cast<int16_t>(std::clamp(mono[i / 2] * ear[i & 1], -32767.f, 32767.f));
    return out;
}

// A hand finds something: true once when there was nothing at it for a while. A hand that wanders from one thing to the next says nothing.
struct Finds {
    static constexpr double kEmpty = .5, kRest = 1.5;   // seconds
    double seen = -1e9, said = -1e9;
    bool step(bool there, double now) {
        const bool first = there && now - seen > kEmpty && now - said > kRest;
        if (there) seen = now;
        if (first) said = now;
        return first;
    }
};

}  // namespace nxrt::os::xr
