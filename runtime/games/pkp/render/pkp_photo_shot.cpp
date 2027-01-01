// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: photos for the phone's gallery (pkp_photo_shot.h).
//
// The shutter is read from the game's capture manager, not hooked: the capture request (3.0.0 0x1243600) is no hook site, and a new site
// would make every player build the game library again. A request sets the manager's busy byte and the number the photo is kept under; the
// shutter's photo comes under one fixed number on 3.0.0 (a second, smaller copy follows under the next). 2.0.1a gives each photo a number of
// its own, so there the request's kind and the photo camera tell it from the security cameras and the creature book.
//
// The shot: for kFrames frames the scene is drawn at its targets' full size with the 2D left out (nxrt/ui_layer.h), so the frame that is
// read back (nxrt/screenshot.h photo) holds the picture alone. The scene goes on during the game's own shutter, so this is the framed view.
#include "render/pkp_photo_shot.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "../../../src/os/os_photo.h"
#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_settings.h"
#include "input/pkp_play.h"
#include "nxrt/log.h"
#include "nxrt/platform_facts.h"
#include "nxrt/screenshot.h"
#include "nxrt/ui_layer.h"
#include "render/pkp_photo_details.h"

namespace nxrt::games::pkp::photo_shot {
namespace {

constexpr const char* kTag = "photo";
constexpr int kFrames = 2;        // frames drawn for the shot before the one that is read back (the frames in flight still show the 2D)
constexpr int kGiveUp = 60;       // frames until a shot nobody read back ends (the window went away)

std::atomic<uint32_t> g_shot{0};  // the running shot's number, 0 none
uint32_t g_count = 0;             // shots so far (game thread)
int g_age = 0;                    // frames of the running shot (game thread)
bool g_busy = false;              // the manager's busy byte last frame (game thread)

// The 2D back and the player's resolution again. Any thread; only the first call for a shot does something.
bool finish(uint32_t shot) {
    if (!g_shot.compare_exchange_strong(shot, 0)) return false;
    ui_layer::leave_out(false);
    return true;
}

bool shutter(uint64_t base) {
    uint64_t view = 0;
    uint8_t busy = 0;
    uint32_t slot = 0, kind = 0;
    if (!guest::read(base + layout::kRenderViewMgr, view) || !view) return false;
    const uint64_t m = view + layout::kCaptureMgr;
    if (!guest::read(m + layout::kCaptureBusy, busy)) return false;
    const bool rose = busy && !g_busy;
    g_busy = busy != 0;
    if (!rose || !guest::read(m + layout::kCaptureNumber, slot) || !guest::read(m + layout::kCaptureKind, kind)) return false;
    if constexpr (layout::kCaptureShutterNumber != 0) return slot == layout::kCaptureShutterNumber;
    return kind <= 1 && play_photo_live();
}

void take(uint32_t shot, photo_details::Shot&& details) {
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    screenshot::Photo p;
    auto good = std::make_shared<std::atomic<bool>>(false);
    p.taken = [shot, good] { good->store(finish(shot)); };   // false: given up before, the frame may show the 2D again
    p.picture = [now, good, details = std::move(details)](std::vector<uint8_t>&& px, uint32_t w, uint32_t h) {
        if (px.empty() || !good->load()) {
            NXLOG_W(kTag, "photo not kept: %s", px.empty() ? "the frame could not be read back" : "the shot was given up");
            return;
        }
        const bool kept = os::photo::save(px.data(), w, h, now, photo_details::json(details));
        NXLOG_I(kTag, "photo %ux%u %s", w, h, kept ? "in the gallery" : "not kept by the app");
    };
    if (screenshot::photo(std::move(p))) return;
    NXLOG_W(kTag, "photo not kept: another picture is being read back");
    finish(shot);
}

}  // namespace

bool active() { return g_shot.load(std::memory_order_relaxed) != 0; }

void frame(::Ctx* c, uint64_t base) {
    if constexpr (!facts::kPhone) return;
    const bool pressed = shutter(base);
    if (const uint32_t shot = g_shot.load(); shot) {
        if (pressed) NXLOG_I(kTag, "shutter during a shot: this photo is only in the game's album");
        ++g_age;
        if (g_age == kFrames) take(shot, photo_details::read(c, base));
        else if (g_age > kGiveUp && finish(shot)) NXLOG_W(kTag, "photo not kept: no frame was shown for it");
        return;
    }
    if (!pressed || !ui_layer::supported() || !settings::get_bool(settings::Key::PhotoGallery)) return;
    g_age = 0;
    ui_layer::leave_out(true);
    g_shot.store(++g_count ? g_count : ++g_count);
}

}  // namespace nxrt::games::pkp::photo_shot
