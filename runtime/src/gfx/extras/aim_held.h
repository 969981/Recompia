// SPDX-License-Identifier: GPL-3.0-or-later
// What the hand holds while building, as seen: the look of a block read off the game's own picture while a hand is on it (Tiles, read), and the
// small cube at the controller (Carry). Plain arithmetic, no Vulkan, no OpenXR.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <utility>

#include "aim_look.h"

namespace nxrt::extras::aim {

// The three sides of a cube one can see: the one across x, the top, the one across z.
struct Tiles {
    static constexpr int kSide = 48;
    std::array<uint8_t, size_t{3} * kSide * kSide * 4> px{};   // RGBA, the three in one row
    float ink[3] = {.62f, .84f, 1};                            // their mean
    int seen = 0;                                              // which were really read
    uint8_t* at(int face, int x, int y) { return &px[(size_t{static_cast<unsigned>(y)} * 3 * kSide + static_cast<unsigned>(face * kSide + x)) * 4]; }
};

// The game's picture without its 2D: its camera (world units), how large it and its nearness image (1000 / distance) are.
struct Shot { double pos[3], right[3], up[3], fwd[3], tan[2], jitter[2]; int w, h, near_w, near_h; };
struct Part { int x = 0, y = 0, w = 0, h = 0; };

inline bool project(const Shot& s, const double p[3], double& u, double& v, double& z) {
    double d[3], x = 0, y = 0;
    z = 0;
    for (int i = 0; i < 3; ++i) d[i] = p[i] - s.pos[i], x += d[i] * s.right[i], y += d[i] * s.up[i], z += d[i] * s.fwd[i];
    if (z < 10) return false;
    u = .5 + .5 * x / (z * s.tan[0]), v = .5 - .5 * y / (z * s.tan[1]);
    return true;
}

// The parts of both images that hold the box. False: it is not wholly in the picture, or fills more than `most` pixels of it on a side.
inline bool parts(const Shot& s, const Box& b, int most, Part& pic, Part& close_by) {
    double lo[2] = {1e9, 1e9}, hi[2] = {-1e9, -1e9};
    for (int n = 0; n < 8; ++n) {
        const double p[3] = {n & 1 ? b.hi[0] : b.lo[0], n & 2 ? b.hi[1] : b.lo[1], n & 4 ? b.hi[2] : b.lo[2]};
        double q[2], z;
        if (!project(s, p, q[0], q[1], z)) return false;
        for (int i = 0; i < 2; ++i) lo[i] = std::min(lo[i], q[i]), hi[i] = std::max(hi[i], q[i]);
    }
    if (lo[0] < 0 || lo[1] < 0 || hi[0] > 1 || hi[1] > 1) return false;
    const auto part = [&](int w, int h, double du, double dv) {
        const int x = std::max(static_cast<int>((lo[0] + du) * w) - 2, 0), y = std::max(static_cast<int>((lo[1] + dv) * h) - 2, 0);
        return Part{x, y, std::min(static_cast<int>((hi[0] + du) * w) + 3, w) - x, std::min(static_cast<int>((hi[1] + dv) * h) + 3, h) - y};
    };
    pic = part(s.w, s.h, 0, 0), close_by = part(s.near_w, s.near_h, s.jitter[0], s.jitter[1]);
    return pic.w > 6 && pic.h > 6 && pic.w <= most && pic.h <= most && close_by.w > 0 && close_by.h > 0;
}

inline float half_float(uint16_t v) {
    const int e = v >> 10 & 31, m = v & 1023;
    const float f = e == 0 ? std::ldexp(static_cast<float>(m), -24) : std::ldexp(static_cast<float>(m | 1024), e - 25);
    return v & 0x8000 ? -f : f;
}

// Reads the box's sides off the two parts. whole: it is a block and its sides are flat; else only the mean colour of what stands in the box counts.
// A side counts when most of it is really there in the picture, not hidden behind something. What was read before stays for the others.
inline bool read(const Shot& s, const Box& b, bool whole, const uint8_t* pic, const Part& pp, const uint16_t* close_by, const Part& np, Tiles& t) {
    constexpr int N = Tiles::kSide;
    const auto pixel = [&](double u, double v, float out[3]) {   // between the pixels
        const double x = std::clamp(u * s.w - .5 - pp.x, 0.0, pp.w - 1.001), y = std::clamp(v * s.h - .5 - pp.y, 0.0, pp.h - 1.001);
        const int ix = static_cast<int>(x), iy = static_cast<int>(y);
        const float fx = static_cast<float>(x - ix), fy = static_cast<float>(y - iy);
        for (int c = 0; c < 3; ++c) {
            const auto px = [&](int i, int j) { return static_cast<float>(pic[(size_t{static_cast<unsigned>(iy + j)} * static_cast<unsigned>(pp.w) + static_cast<unsigned>(ix + i)) * 4 + static_cast<unsigned>(c)]); };
            out[c] = (px(0, 0) * (1 - fx) + px(1, 0) * fx) * (1 - fy) + (px(0, 1) * (1 - fx) + px(1, 1) * fx) * fy;
        }
    };
    const auto depth = [&](double u, double v) {   // how far what is seen there is
        const int x = std::clamp(static_cast<int>((u + s.jitter[0]) * s.near_w) - np.x, 0, np.w - 1), y = std::clamp(static_cast<int>((v + s.jitter[1]) * s.near_h) - np.y, 0, np.h - 1);
        const float n = half_float(close_by[size_t{static_cast<unsigned>(y)} * static_cast<unsigned>(np.w) + static_cast<unsigned>(x)]);
        return n > 0 ? 1000. / static_cast<double>(n) : 1e9;
    };
    const auto put = [&](int f, int x, int y, const float c[3]) {
        for (int i = 0; i < 3; ++i) t.at(f, x, y)[i] = static_cast<uint8_t>(std::clamp(c[i], 0.f, 255.f) + .5f);
        t.at(f, x, y)[3] = 255;
    };
    float mean[3][3] = {};
    int now = 0;
    if (whole) {
        for (int f = 0; f < 3; ++f) {
            const bool far_off = f == 1 || s.pos[f] > (b.lo[f] + b.hi[f]) / 2;
            if (far_off ? s.pos[f] <= b.hi[f] : s.pos[f] >= b.lo[f]) continue;   // it looks away
            const int across = f == 0 ? 2 : 0, down = f == 1 ? 2 : 1;
            std::array<float, size_t{N} * N * 4> got;
            int n = 0;
            for (int y = 0; y < N; ++y)
                for (int x = 0; x < N; ++x) {
                    float* const g = &got[static_cast<size_t>(y * N + x) * 4];
                    double p[3], u, v, z;
                    // a little inside its borders: the neighbours' colours stay out
                    p[f] = far_off ? b.hi[f] : b.lo[f];
                    const double k = .03 + .94 * (x + .5) / N, l = .03 + .94 * (y + .5) / N;
                    p[across] = b.lo[across] + (b.hi[across] - b.lo[across]) * k, p[down] = f == 1 ? b.lo[down] + (b.hi[down] - b.lo[down]) * l : b.hi[down] - (b.hi[down] - b.lo[down]) * l;
                    g[3] = 0;
                    if (!project(s, p, u, v, z) || std::fabs(depth(u, v) / z - 1) > .035) continue;
                    pixel(u, v, g), g[3] = 1, ++n;
                    for (int i = 0; i < 3; ++i) mean[f][i] += g[i];
                }
            if (n < N * N * 7 / 10) continue;
            for (float& m : mean[f]) m /= static_cast<float>(n);
            for (int y = 0; y < N; ++y)
                for (int x = 0; x < N; ++x) put(f, x, y, got[static_cast<size_t>(y * N + x) * 4 + 3] > 0 ? &got[static_cast<size_t>(y * N + x) * 4] : mean[f]);
            now |= 1 << f;
        }
        if (!now) return false;
        t.seen |= now;
        for (int f = 0; f < 3; ++f) {   // one never seen: as another one, a side a little darker than the top
            if (t.seen >> f & 1) continue;
            const int from = f != 1 && t.seen >> (2 - f) & 1 ? 2 - f : t.seen & 2 ? 1 : t.seen & 1 ? 0 : 2;
            const float shade = from == 1 ? (f == 0 ? .72f : .84f) : f == 1 ? 1.15f : 1.f;
            for (int y = 0; y < N; ++y)
                for (int x = 0; x < N; ++x) {
                    const uint8_t* const a = t.at(from, x, y);
                    const float c[3] = {static_cast<float>(a[0]) * shade, static_cast<float>(a[1]) * shade, static_cast<float>(a[2]) * shade};
                    put(f, x, y, c);
                }
        }
    } else {
        int n = 0;
        float sum[3] = {};
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 32; ++x) {
                const double u = (pp.x + pp.w * (x + .5) / 32) / s.w, v = (pp.y + pp.h * (y + .5) / 32) / s.h, z = depth(u, v);
                bool in = true;
                for (int i = 0; i < 3 && in; ++i) {
                    const double p = s.pos[i] + z * (s.fwd[i] + s.right[i] * (2 * u - 1) * s.tan[0] + s.up[i] * (1 - 2 * v) * s.tan[1]);
                    in = p > b.lo[i] + (i == 1 ? 8 : -4) && p < b.hi[i] + 4;   // not the ground it stands on
                }
                if (!in) continue;
                float c[3];
                pixel(u, v, c), ++n;
                for (int i = 0; i < 3; ++i) sum[i] += c[i];
            }
        if (n < 40) return false;
        for (int f = 0; f < 3; ++f) {
            const float shade = f == 1 ? 1.12f : f == 0 ? .82f : .95f, c[3] = {sum[0] / static_cast<float>(n) * shade, sum[1] / static_cast<float>(n) * shade, sum[2] / static_cast<float>(n) * shade};
            for (int y = 0; y < N; ++y)
                for (int x = 0; x < N; ++x) put(f, x, y, c);
        }
        t.seen = 7;
    }
    float all[3] = {};
    for (size_t i = 0; i < t.px.size(); i += 4)
        for (size_t c = 0; c < 3; ++c) all[c] += static_cast<float>(t.px[i + c]);
    for (int c = 0; c < 3; ++c) t.ink[c] = all[c] / (255.f * 3 * N * N);
    return true;
}

// The look of what is held (vr::Aim::held), from any thread: the newest version of it; false when it is the one the caller has.
bool look_of(uint32_t held, uint32_t& version, Tiles& out);   // aim_draw.cpp

// Where the cube hangs at a controller with a face ([vr] hand_model): at its front, on the side the eyes see free, neither over the beam nor behind the controller, which is drawn over all.
// front: its foremost point, dir: the way it points, grip: where it is held, outer: 1 for the right hand, -1 for the left. from: what Carry::step is to be told.
inline void beside(const float front[3], const float dir[3], const float grip[3], const float head[3], float outer, float from[3]) {
    float e[3], l = 0, w[3], long_ = 0;
    for (int i = 0; i < 3; ++i) e[i] = front[i] - head[i], l += e[i] * e[i];
    for (float& v : e) v /= std::max(std::sqrt(l), .01f);
    const float flat = std::max(std::hypot(e[0], e[2]), .05f), right[3] = {-e[2] / flat, 0, e[0] / flat};
    for (int i = 0; i < 3; ++i) w[i] = .35f * outer * right[i];
    for (const bool beam : {true, false}) {   // away from both, as they are seen
        float p[3], along = 0, n = 0;
        for (int i = 0; i < 3; ++i) p[i] = beam ? dir[i] : grip[i] - front[i], along += p[i] * e[i];
        for (int i = 0; i < 3; ++i) p[i] -= along * e[i], n += p[i] * p[i];
        for (int i = 0; i < 3; ++i) w[i] -= p[i] / (std::sqrt(n) + (beam ? .15f : .02f));
    }
    for (const float v : w) long_ += v * v;
    for (int i = 0; i < 3; ++i) from[i] = front[i] + w[i] / std::max(std::sqrt(long_), .1f) * .064f - dir[i] * size::kCubeAhead - (i == 1 ? size::kCubeUp : 0);
}

// The cube at a controller: it comes flying from the block it was, stays above the hand, and pops up anew when one was placed and more are left.
class Carry {
public:
    bool on = false;
    float mid[3] = {}, axis[3][3] = {}, half = 0;   // axis: across x, up, across z, in the room

    // held, took, put: the hand's Aim; dot: where it points, nullptr: nowhere; block: how large a block is there, metres. quiet: the hand does
    // not point, the cube is small and close to it. lag: it has weight and comes after a moving hand by so many seconds, 0: it is fixed to it.
    void step(const vr::Aim& a, const float from[3], const float dir[3], const float head[3], const float* dot, float block, float dt, bool quiet = false, float lag = 0) {
        if (known_ && a.took != took_ && dot_) std::copy(at_, at_ + 3, start_), big_ = std::min(block_, size::kFlyMost), flies_ = true;
        if (known_ && a.put != put_) flies_ = false, t_ = 0, big_ = 0;
        if (a.held && a.held != held_) t_ = 0, big_ = flies_ ? big_ : 0;
        else if (a.held && a.took != took_ && known_) t_ = 0;
        took_ = a.took, put_ = a.put, held_ = a.held, known_ = true;
        dot_ = dot != nullptr;
        if (dot) std::copy(dot, dot + 3, at_), block_ = block;
        const bool was = std::exchange(on, a.held != 0);
        if (!on) return;
        calm_ = std::clamp(calm_ + (quiet ? dt : -dt) * 6, 0.f, 1.f);
        const float whole = size::kCube * (1 - calm_ * (1 - size::kCubeQuiet)), above = size::kCubeUp * (1 - .3f * calm_);
        t_ = std::min(t_ + dt / (flies_ ? .16f : .1f), 1.f);
        const float k = 1 - (1 - t_) * (1 - t_) * (1 - t_);
        float look[3], home_at[3], behind[3], far_off = 0;
        for (int i = 0; i < 3; ++i) {
            home_at[i] = from[i] + dir[i] * size::kCubeAhead + (i == 1 ? above : 0);
            behind[i] = (follow_[i] - home_at[i]) * (lag > 0 ? std::exp(-dt / lag) : 0.f), far_off += behind[i] * behind[i];
        }
        far_off = std::sqrt(far_off);
        const float keep = !was || far_off > .5f ? 0.f : far_off > size::kCubeLag ? size::kCubeLag / far_off : 1.f;   // new in the hand, or the room was turned
        for (int i = 0; i < 3; ++i) {
            const float home = follow_[i] = home_at[i] + behind[i] * keep;
            mid[i] = flies_ ? start_[i] + (home - start_[i]) * k : home, look[i] = home - head[i];
        }
        half = (big_ + (whole - big_) * k) / 2;
        // an edge towards the eyes, so that two sides and the top are seen; it turns half as far as the hand does
        const float away = std::atan2(look[2], look[0]);
        if (std::hypot(dir[0], dir[2]) > .2f) turn_ = std::remainder(std::atan2(dir[2], dir[0]) - away, 6.2831853f);
        const float at = away + std::clamp(turn_ / 2, -.5f, .5f) + .7853982f + 1.5707963f, x = std::cos(at), z = std::sin(at);
        const float ax[3][3] = {{x, 0, z}, {0, 1, 0}, {-z, 0, x}};
        std::copy(&ax[0][0], &ax[0][0] + 9, &axis[0][0]);
        if (t_ >= 1) flies_ = false;
    }

    // One of its sides for a head: the middle and the two axes of a rectangle that faces outward. False: it looks away.
    bool side(int f, const float head[3], float m[3], float x[3], float y[3]) const {
        float d = 0;
        for (int i = 0; i < 3; ++i) d += (head[i] - mid[i]) * axis[f][i];
        const float way = d < 0 ? -1.f : 1.f;
        if (std::fabs(d) <= half || (f == 1 && way < 0)) return false;
        float n[3];
        for (int i = 0; i < 3; ++i) n[i] = axis[f][i] * way, m[i] = mid[i] + n[i] * half, y[i] = f == 1 ? -axis[2][i] : axis[1][i];
        x[0] = y[1] * n[2] - y[2] * n[1], x[1] = y[2] * n[0] - y[0] * n[2], x[2] = y[0] * n[1] - y[1] * n[0];
        return true;
    }

private:
    bool known_ = false, dot_ = false, flies_ = false;
    uint32_t took_ = 0, put_ = 0, held_ = 0;
    float t_ = 1, big_ = 0, block_ = .1f, at_[3] = {}, start_[3] = {}, follow_[3] = {}, turn_ = 0, calm_ = 0;
};

}  // namespace nxrt::extras::aim
