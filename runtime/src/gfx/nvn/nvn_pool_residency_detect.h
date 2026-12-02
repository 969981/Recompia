// SPDX-License-Identifier: GPL-3.0-or-later
// Pool residency detector (nvn_pool_residency_detect.cpp): decides, for [nvn] pool_residency = auto, whether this machine would be better
// off with the residency (nvn_pool_residency.h), so players who never open the settings get it. Today it only logs its verdict and writes
// it to a small state file; nothing reads that file yet and auto keeps the copies as before.
//   1. hardware gate, once at start: a discrete GPU without resizable BAR, at most 8 GiB of video memory, sparse buffers, the copies on, no
//      gpu_split, not a phone or a Mac. Anything else: "not eligible: <why>" and nothing more runs.
//   2. evidence gate, during play: over at least 3 minutes of in-world periods with free frames, GPU-bound at least half the time, a median
//      under 55 fps, and the draws reading host memory a lot (pool reads over a tenth of the copies' eligible reads, hot pages left in host
//      memory, or the cap used up).
//   3. the verdict goes to the state file, for the next start (never the current session).
//   4. self-check (wired, not reached yet): a session that runs the residency from an applied verdict compares its GPU busy time with
//      the verdict's baseline and sets the verdict back to off without a gain, after a fallback, or after a session that died.
// An explicit on or off skips it all: the player's setting wins.
#pragma once

#include <cstdint>
#include <string>

namespace nxrt::nvn::be::gpu::pool_detail {

struct DetectHw {
    std::string gpu;
    bool discrete = false, rebar = false, sparse = false, copies_on = false, split = false;
    uint64_t vram = 0, bar = 0;
};

// Once, when the residency is decided (setting = [nvn] pool_residency as read; residency_running: it runs this session). Logs the hardware
// gate's verdict; registers the evidence gate only when it passed. With an applied verdict and the residency running, the self-check
// replaces the evidence gate (never yet: auto does not run the residency).
void detect_start(const DetectHw& hw, const std::string& setting, bool residency_running);
// The residency fell back for the session (why: a granule bind failed). The self-check turns an applied verdict off from it.
void detect_note_fallback(const char* why);

// The evidence gate runs (the hardware gate passed under auto). The two notes below cost nothing else.
bool detect_active();
// Render thread, at each submission: whether the game is loading (replay_loading) rather than in the world.
void detect_note_submit(bool loading);
// Render thread, with the copies' summary line: binds served by the copies and read from the pools so far, hot bytes now, and granules
// or chunks released for new ones so far plus whether the last bind batch found no memory (the cap used up).
void detect_note_pool(int64_t copy_binds, int64_t pool_binds, uint64_t hot_bytes, uint64_t released, bool starved);

}  // namespace nxrt::nvn::be::gpu::pool_detail
