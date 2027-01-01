// SPDX-License-Identifier: GPL-3.0-or-later
// Internal helpers shared between nvn_pipeline.cpp and nvn_pipeline_compute.cpp.
#pragma once

#include <cstdint>
#include <vector>

#include "nvn_pipeline.h"

namespace nxrt::nvn::be::gpu {

// Shared with nvn_pipeline_compute.cpp (implemented in nvn_pipeline.cpp).
VkShaderModule pipeline_create_module(const std::vector<uint32_t>& words, const char* what);
void pipeline_forget_module_id(VkShaderModule m);
void pipeline_note_compute_created(bool mark_cache_dirty);
bool pipeline_aw_push_compute(const ShaderInfo* cs, const ProgLayout* layout, bool hot_front);

// Implemented in nvn_pipeline_compute.cpp.
bool compute_build_bg(const ShaderInfo* cs, const ProgLayout& layout, bool prewarm);
void compute_shutdown();

}  // namespace nxrt::nvn::be::gpu
