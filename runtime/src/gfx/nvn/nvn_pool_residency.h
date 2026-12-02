// SPDX-License-Identifier: GPL-3.0-or-later
// Pool residency ([nvn] pool_residency = auto (default) | on | off; nvn_pool_residency.cpp): draws read the game's vertex, index and
// uniform data only from the device-local copy of its memory pools, never from the pools themselves (host memory, over PCIe). For
// discrete cards without resizable BAR and with little video memory, where every host read crosses the bus. auto keeps the copies as
// they are (the residency is off); the detector (nvn_pool_residency_detect.h) only logs what auto would choose.
#pragma once

#include <cstdint>

#include "nvn_gpu_internal.h"

namespace nxrt::nvn::be::gpu {
struct Mirror;

namespace pool_detail {

// Decided once, at the first call (the first pool copy), and logged with the reason. Every hook below is a no-op when it is false; the copies
// of nvn_gpu_pool.cpp then run exactly as without this module.
bool residency_on();

// The copies' cap while the residency is on: the granule blocks allocated plus what the driver's memory budget (VK_EXT_memory_budget) has
// left over a reserve for the game's textures and render targets; without that extension, half the video memory. Re-read once a present.
uint64_t residency_cap_bytes();

// The copies' sparse buffers are used on every discrete GPU that can bind them while the residency is on (not only under 8 GB).
bool residency_wants_sparse();

// resolve_read while the residency is on: true when the draw reads the copy (out set to it): granules taken now and bound before the
// submission reaches the queue, pages the copy does not hold copied by the submission's prologue (Frame::prologue). False: out is left as
// it is, the copies' own logic decides (reads the pool), and the reason is counted.
bool residency_read(PoolGpu* pg, MemoryPool* mp, uint64_t poff, uint64_t size, int use, BufRef* out);

// The submission being recorded (mirror_begin_submit / mirror_end_submit). End: the prologue's closing barrier, then every granule taken
// for it is bound and waited for.
void residency_begin_submit(Frame& f);
void residency_end_submit(Frame& f);

// note_gpu_write: a GPU write into pool pages [first, last] of m was recorded in this submission. Its prologue copied them before that write
// runs, so draws of the rest of the submission read those pages from the pool.
void residency_note_gpu_write(Mirror& m, uint64_t first, uint64_t last);

}  // namespace pool_detail
}  // namespace nxrt::nvn::be::gpu
