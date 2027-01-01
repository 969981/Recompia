// SPDX-License-Identifier: GPL-3.0-or-later
// The one open request for the scene's depth (nxrt/scene_depth.h).
#include "nxrt/scene_depth.h"

#include <mutex>
#include <utility>

namespace nxrt::scene_depth {

namespace {
std::mutex g_mu;
std::shared_ptr<Picture> g_open;
std::atomic<bool> g_wanted{false};
}  // namespace

std::shared_ptr<Picture> request() {
    auto p = std::make_shared<Picture>();
    std::lock_guard lk(g_mu);
    g_open = p;
    g_wanted.store(true, std::memory_order_relaxed);
    return p;
}

bool wanted() { return g_wanted.load(std::memory_order_relaxed); }

std::shared_ptr<Picture> take() {
    std::lock_guard lk(g_mu);
    g_wanted.store(false, std::memory_order_relaxed);
    return std::exchange(g_open, nullptr);
}

}  // namespace nxrt::scene_depth
