// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer, the developer teleport (pkp_dev_teleport.h). Read once at install. Off, the per-frame check returns at once and no file
// is looked at. On, every 2 s in game, on the game thread:
//   testpos: session bits 0x01, stage 3 at <x> <y> <z> heading <h>     (world position, Y up; heading in radians, atan2(x, z))
// then warp.txt (relative to the working directory: the game folder on a PC, the data folder on Android) is checked by its write time.
// A new time reads "x y z heading" (four numbers, blanks between them), moves the player there with the game's own warp, turns the
// character to the heading and logs "WARPED to x y z heading h" (the layout names are in pkp_layout.h). A file that does not hold
// four finite numbers is skipped until it changes again. The file is not deleted: its time is remembered, and the first check after a start also
// warps when the file is there.
#include "core/pkp_dev_teleport.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_save_files.h"
#include "core/pkp_settings.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"

namespace nxrt::games::pkp {
namespace {

constexpr const char* kTag = "testpos";
constexpr const char* kFile = "warp.txt";
constexpr double kEvery = 2.0;

struct State {
    uint64_t base = 0;
    bool on = false;
    std::atomic<bool> in_game{false};   // play mode's, from its frame (main thread), for the game-frame poll
    double next = 0;                    // game thread from here on
    std::filesystem::file_time_type seen{};
} g;

void install(const FeatureInstall& in) {
    g.base = in.base;
    g.on = settings::get_bool(settings::Key::DevTeleport);
    if (!g.on) return;
    std::error_code ec;
    NXLOG_I(kTag, "dev_teleport on: position every %.0f s, warp file %s", kEvery, save_files::u8(std::filesystem::absolute(kFile, ec)).c_str());
}

void remove() {
    g.base = 0;
    g.on = false;
    g.in_game.store(false);
    g.next = 0;
    g.seen = {};
}

void frame(bool in_game, double, play::GameFrame*) { g.in_game.store(in_game, std::memory_order_relaxed); }

void game_frame(::Ctx* c) {
    if (!g.on || !g.in_game.load(std::memory_order_relaxed)) return;
    const double now = qpc::seconds();
    if (now < g.next) return;
    g.next = now + kEvery;
    const uint64_t m = guest::deref(g.base + layout::kPlayerManager);
    const uint64_t ch = m ? guest::deref(m + layout::kManagerPlayer) : 0;
    if (!ch || !guest::ok(ch, layout::kHeading + 4) || !guest::ok(guest::rd<uint64_t>(ch), layout::kActorSetHeading + 8)) return;
    const uint64_t gm = guest::deref(g.base + layout::kGameState);
    uint8_t bits = 0, stage = 0;
    if (gm) {
        guest::read(gm + layout::kStateSession, bits);
        guest::read(gm + layout::kStateStage, stage);
    }
    float p[3] = {};
    std::memcpy(p, reinterpret_cast<const void*>(ch + layout::kPosition), sizeof p);
    NXLOG_I(kTag, "session bits 0x%02x%s, stage %u at %.2f %.2f %.2f heading %.3f", bits,
            bits & layout::kSessionVisitor ? " (visitor)" : "", stage, p[0], p[1], p[2], guest::rd<float>(ch + layout::kHeading));

    std::error_code ec;
    const auto t = std::filesystem::last_write_time(kFile, ec);
    if (ec || t == g.seen) return;
    g.seen = t;
    float to[4] = {0, 0, 0, 1.f}, h = 0;   // vec4 with w = 1
    FILE* f = std::fopen(kFile, "r");
    const int n = f ? std::fscanf(f, "%f %f %f %f", &to[0], &to[1], &to[2], &h) : 0;
    if (f) std::fclose(f);
    if (n != 4) {
        NXLOG_W(kTag, "%s: expected \"x y z heading\", read %d numbers; not warped", kFile, n < 0 ? 0 : n);
        return;
    }
    if (!std::isfinite(to[0]) || !std::isfinite(to[1]) || !std::isfinite(to[2]) || !std::isfinite(h)) {
        NXLOG_W(kTag, "%s: a number is not finite; not warped", kFile);
        return;
    }
    const uint64_t sp = guest::scratch(c);
    guest::wr<uint64_t>(sp, 0);   // the warp's stack byte
    std::memcpy(reinterpret_cast<void*>(sp + 0x10), to, sizeof to);
    guest::call_n<8>(c, g.base + layout::kWarpPlayer, {ch, sp + 0x10, 0, 1, 1, 1, 0, 0}, sp);
    guest::call_nf<1, 1>(c, guest::rd<uint64_t>(guest::rd<uint64_t>(ch) + layout::kActorSetHeading), {ch}, {h}, nullptr, sp);
    NXLOG_I(kTag, "WARPED to %.2f %.2f %.2f heading %.3f", to[0], to[1], to[2], h);
}

}  // namespace

const Feature kDevTeleportFeature = {
    .name = "dev_teleport",
    .install = &install,
    .remove = &remove,
    .frame = &frame,
    .game_frame = &game_frame,
};

}  // namespace nxrt::games::pkp
