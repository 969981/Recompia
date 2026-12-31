// SPDX-License-Identifier: GPL-3.0-or-later
// The headset blends every part of the 2D's layer over the eyes at each of its refreshes, the empty ones too, and in play nearly all
// of the picture above the item bar is empty. Here: the box round what is drawn in a part, from the cells kStereoPartsComp found. Plain logic for
// stereo_panel.cpp.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "nxrt/vr_signs.h"

namespace nxrt::extras {

class HudTight {
public:
    static constexpr int kCols = 64, kRows = 36, kSteps = 10;   // kStereoPartsComp's; each cell is looked at in kSteps x kSteps places

    void next() {   // before a picture's parts
        std::erase_if(held_, [](const Held& h) { return !h.used; });
        for (Held& h : held_) h.used = false;
    }

    // cells: 0 nothing there, else 1 | the first and last column and row of its places that show something, 4 bits each from bit 4 on. from: the
    // part (left, top, right, bottom, 0..1 of the picture), becomes the box; gone: what the layer leaves out. It grows at once and shrinks after half a
    // second, so that a small movement does not cut it anew each time. False: nothing to show.
    bool fit(const uint32_t* cells, const vr::Box* gone, int n_gone, float dt, float from[4]) {
        constexpr float kX = 1.0f / (kCols * kSteps), kY = 1.0f / (kRows * kSteps);
        const vr::Box part = {from[0], from[1], from[2], from[3]};
        vr::Box b = {2, 2, -1, -1};
        const auto cell = [](float at, int all) { return std::clamp(static_cast<int>(at * static_cast<float>(all)), 0, all - 1); };
        for (int y = cell(part.y0, kRows); y <= cell(part.y1, kRows); ++y)
            for (int x = cell(part.x0, kCols); x <= cell(part.x1, kCols); ++x) {
                const uint32_t c = cells[y * kCols + x];
                if (!(c & 1)) continue;
                const auto at = [&](int bit, int i) { return static_cast<float>(i * kSteps + static_cast<int>(c >> bit & 15)); };
                const vr::Box hit = {at(4, x) * kX, at(12, y) * kY, (at(8, x) + 1) * kX, (at(16, y) + 1) * kY};
                if (std::any_of(gone, gone + n_gone, [&](const vr::Box& g) { return hit.x0 > g.x0 - kX && hit.y0 > g.y0 - kY && hit.x1 < g.x1 + kX && hit.y1 < g.y1 + kY; })) continue;
                const vr::Box in = {std::max(hit.x0, part.x0), std::max(hit.y0, part.y0), std::min(hit.x1, part.x1), std::min(hit.y1, part.y1)};
                if (in.x1 - in.x0 < 0.5f * kX || in.y1 - in.y0 < 0.5f * kY) continue;   // its neighbour's
                b = {std::min(b.x0, in.x0), std::min(b.y0, in.y0), std::max(b.x1, in.x1), std::max(b.y1, in.y1)};
            }
        const bool some = b.x1 > b.x0;
        if (some)   // two places more, then to whole cells
            b = {std::max(std::floor((b.x0 - 2 * kX) * kCols) / kCols, part.x0), std::max(std::floor((b.y0 - 2 * kY) * kRows) / kRows, part.y0),
                 std::min(std::ceil((b.x1 + 2 * kX) * kCols) / kCols, part.x1), std::min(std::ceil((b.y1 + 2 * kY) * kRows) / kRows, part.y1)};
        const auto same = [](const vr::Box& p, const vr::Box& q) { return std::max({std::fabs(p.x0 - q.x0), std::fabs(p.y0 - q.y0), std::fabs(p.x1 - q.x1), std::fabs(p.y1 - q.y1)}) < 1e-3f; };
        auto h = std::find_if(held_.begin(), held_.end(), [&](const Held& o) { return !o.used && same(o.part, part); });
        if (h == held_.end()) h = held_.insert(h, {part, b, 0, true});
        h->used = true;
        const vr::Box all = {std::min(h->box.x0, b.x0), std::min(h->box.y0, b.y0), std::max(h->box.x1, b.x1), std::max(h->box.y1, b.y1)};
        h->smaller = same(all, b) ? 0.0f : h->smaller + dt;
        h->box = h->smaller > 0.5f ? b : all;
        if (h->box.x1 <= h->box.x0) return false;
        from[0] = h->box.x0, from[1] = h->box.y0, from[2] = h->box.x1, from[3] = h->box.y1;
        return true;
    }

private:
    struct Held { vr::Box part, box; float smaller; bool used; };
    std::vector<Held> held_;
};

// The part of a piece that shows `to` (of the picture) instead of all it showed, at the same place in the room.
inline void cut_piece(vr::Panel::Piece& q, const float to[4]) {
    const float w = q.from[2] - q.from[0], h = q.from[3] - q.from[1];
    const float x = (to[0] + to[2] - q.from[0] - q.from[2]) / w * q.half[0], y = (q.from[1] + q.from[3] - to[1] - to[3]) / h * q.half[1];
    const float s = std::sin(q.yaw), c = std::cos(q.yaw), st = std::sin(q.tilt), ct = std::cos(q.tilt);
    q.mid[0] += x * c - y * st * s, q.mid[1] += y * ct, q.mid[2] += x * s + y * st * c;
    q.half[0] *= (to[2] - to[0]) / w, q.half[1] *= (to[3] - to[1]) / h;
    std::copy(to, to + 4, q.from);
}

}  // namespace nxrt::extras
