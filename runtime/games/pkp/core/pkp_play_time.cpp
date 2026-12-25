// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer, play time for the launcher (pkp_play_time.h). The save data's play time is read only while play mode says the game is
// in play: before the player loads a save the save data holds no save's time. The file is written off the frame, a thread per write a
// minute apart (so the one before has always ended); write_file_atomic means a process that ends mid-write leaves the old file whole. The
// path is UTF-8, which pkp.exe's manifest makes the process code page (game-build/res/pkp.manifest), so a save folder with accents works.
#include "core/pkp_play_time.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_save_files.h"
#include "nxrt/file_write.h"
#include "nxrt/ini_edit.h"
#include "nxrt/log.h"

namespace nxrt::games::pkp {
namespace {

constexpr const char* kTag = "pkp";
constexpr const char* kFileName = "play_time.ini";   // the launcher reads it under this name (play_time.rs FILE)
constexpr const char* kSection = "play_time";
using Clock = std::chrono::steady_clock;
constexpr auto kEvery = std::chrono::seconds(60);
constexpr double kMaxSeconds = 1e9;   // about 31 years: a larger value is not a play time

struct State {
    uint64_t base = 0;
    std::string path, key;     // the file, and this save's key in it (the account folder's name, save_files::account_key)
    double seconds = -1;       // the play time read last while in the game (-1: none yet)
    int64_t written = -1;      // the whole seconds handed to a write last
    Clock::time_point next{};
    std::thread writer;
    // for the log (#1308): what the save's count gained against the time really spent in the game since the line before
    double logged = -1;        // the count at that line (-1: no line yet)
    double played = 0;         // real seconds in the game since then (the wall clock, not the game's frame step)
    Clock::time_point seen{};  // the last frame, while in the game
    uint32_t skip_frames = 0;  // of them, with the game's fast forward running (kSaveFastForward 1 or 2)
    float skip_rate = 0;       // the highest fast forward rate among those
} g;

// The clock tick adds frame time times the fast forward rate to the save's count while a scripted time skip runs, so the count can
// gain hours in seconds. Noted every frame: a skip is over long before the next line.
void note_fast_forward() {
    const uint64_t save = guest::deref(g.base + layout::kSaveRoot);
    uint8_t state = 0;
    float rate = 0;
    if (!guest::read(save + layout::kSaveFastForward, state) || (state != 1 && state != 2)) return;
    ++g.skip_frames;
    if (guest::read(save + layout::kSaveFastForwardRate, rate) && rate > g.skip_rate) g.skip_rate = rate;
}

// One line with each write (a minute apart): enough to tell time played before from time skipped or a wrong count.
void log_count() {
    if (g.logged < 0)
        NXLOG_I(kTag, "play time: the save counts %.0f s at the first read", g.seconds);
    else
        NXLOG_I(kTag, "play time: the save counts %.0f s, %+.0f s in %.0f s of play; fast forward in %u frames, rate up to %.0f", g.seconds,
                g.seconds - g.logged, g.played, g.skip_frames, static_cast<double>(g.skip_rate));
    g.logged = g.seconds;
    g.played = 0;
    g.skip_frames = 0;
    g.skip_rate = 0;
}

// The save data's play time in seconds, or -1 while there is none to read.
double read_play_time() {
    if (!guest::ok(g.base + layout::kSaveRoot, sizeof(uint64_t))) return -1;
    const uint64_t save = guest::rd<uint64_t>(g.base + layout::kSaveRoot);
    if (!guest::ok(save + layout::kSavePlayTime, sizeof(double))) return -1;
    const double s = guest::rd<double>(save + layout::kSavePlayTime);
    return std::isfinite(s) && s >= 0 && s < kMaxSeconds ? s : -1;
}

// Sets this save's line; the other saves' lines stay. A failure is logged once per run.
void write_line(const std::string& path, const std::string& key, int64_t seconds) {
    static std::atomic<bool> warned{false};
    std::string text;
    if (std::ifstream in{save_files::from_u8(path), std::ios::binary}) text.assign(std::istreambuf_iterator<char>(in), {});
    std::string err;
    if (!write_file_atomic(path, ini_set_value(text, kSection, key, std::to_string(seconds)), &err) && !warned.exchange(true))
        NXLOG_W(kTag, "play time: not written: %s", err.c_str());
}

// Writes the play time read last, on a thread, when its whole seconds changed.
void flush() {
    if (g.seconds < 0 || g.key.empty()) return;
    const int64_t whole = static_cast<int64_t>(g.seconds);
    if (whole == g.written) return;
    g.written = whole;
    if (g.writer.joinable()) g.writer.join();
    g.writer = std::thread(&write_line, g.path, g.key, whole);
}

void install(const FeatureInstall& in) {
    g.base = in.base;
    g.path = save_files::u8(save_files::save_dir() / kFileName);
    g.key = save_files::account_key();
}

void remove() {
    if (g.writer.joinable()) g.writer.join();
    g = State{};
}

void frame(bool in_game, double, play::GameFrame*) {
    if (!in_game) {
        g.seen = {};
        return;
    }
    const auto now = Clock::now();
    // one frame counts a second at most: a machine that slept was not played
    if (g.seen != Clock::time_point{}) g.played += std::min(std::chrono::duration<double>(now - g.seen).count(), 1.0);
    g.seen = now;
    note_fast_forward();
    const double s = read_play_time();
    if (s < 0) return;
    g.seconds = s;
    if (now < g.next) return;
    g.next = now + kEvery;
    log_count();
    flush();
}

}  // namespace

const Feature kPlayTimeFeature = {.name = "play_time", .install = &install, .remove = &remove, .frame = &frame};

}  // namespace nxrt::games::pkp
