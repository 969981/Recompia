// SPDX-License-Identifier: GPL-3.0-or-later
// Compute pipelines of the NVN back end (see nvn_pipeline.h). Split out of nvn_pipeline.cpp.
#include "nvn_pipeline_internal.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <mutex>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "nxrt/config.h"
#include "nxrt/ftrace.h"
#include "nxrt/game.h"
#include "nxrt/game_render.h"
#include "nxrt/gauge.h"
#include "nxrt/log.h"
#include "nvn_fnv.h"
#include "nvn_gpu_internal.h"
#include "nvn_spirv_patch.h"

namespace nxrt::nvn::be::gpu {
namespace {

constexpr const char* kTag = "nvn.pipe";

// Compute pipelines, by the shader's content (its cache hash, so the key file's stand-in shader and the game's own find the same entry; the
// pointer for a shader without one) and the shared pipeline layout. Background threads (prewarm, async jobs) insert, the render thread
// looks up and builds: every access holds g_compute_mu; g_compute_cv is signalled when an entry becomes done.
struct ComputeEntry {
    int state = 0;                                   // 0 queued for an async thread, 1 being built, 2 done (pipe null: the build failed)
    VkPipeline pipe = VK_NULL_HANDLE;
};
struct ComputeVariantEntry {
    int state = 0;                                   // 0 not started, 1 being built, 2 done
    VkPipeline pipe = VK_NULL_HANDLE;
    uint32_t fx = 1, fy = 1;
};
using ComputeKey = std::pair<uint64_t, VkPipelineLayout>;
using ComputeVariantKey = std::tuple<uint64_t, VkPipelineLayout, int, uint32_t, uint32_t>;
std::mutex g_compute_mu;
std::condition_variable g_compute_cv;
std::map<ComputeKey, ComputeEntry> g_compute;      // node based: an entry stays where it is while others are added
std::map<ComputeVariantKey, ComputeVariantEntry> g_compute_variants;   // guarded by g_compute_mu, signalled via g_compute_cv
std::atomic<uint64_t> g_cs_skipped{0}, g_cs_at_dispatch{0}, g_cs_prewarmed{0}, g_cs_background{0};
nxrt::GaugeCounter g_compute_keys{"nvn.compute_pipeline_keys"};  // entries in g_compute

uint64_t compute_code_id(const ShaderInfo* cs) {
    uint64_t v = 0;
    for (char ch : cs->hash) {
        uint64_t d;
        if (ch >= '0' && ch <= '9') d = static_cast<uint64_t>(ch - '0');
        else if (ch >= 'a' && ch <= 'f') d = static_cast<uint64_t>(ch - 'a' + 10);
        else if (ch >= 'A' && ch <= 'F') d = static_cast<uint64_t>(ch - 'A' + 10);
        else { v = 0; break; }
        v = (v << 4) | d;
    }
    return v ? v : reinterpret_cast<uint64_t>(cs);
}

// Any thread, no lock held. Counters as before; the hitch phase only on the render thread.
VkPipeline create_compute(const ShaderInfo* cs, const ProgLayout& layout) {
    const VkPipelineCache cache = pipeline_cache_handle();
    VkShaderModule m = shader_module(cs);
    if (!m) return VK_NULL_HANDLE;
    VkPipeline pipe = VK_NULL_HANDLE;
    VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    ci.stage.pNext = subgroup32_info(VK_SHADER_STAGE_COMPUTE_BIT,
                                     uint64_t{cs->local_size[0]} * cs->local_size[1] * cs->local_size[2]);
    ci.stage.module = m;
    ci.stage.pName = "main";
    ci.layout = layout.layout;
    const uint64_t tp0 = nxrt::hitch_ticks();
    const VkResult cr = vkCreateComputePipelines(vkdev(), cache, 1, &ci, nullptr, &pipe);
    if (nxrt::hitch_on_render_thread()) nxrt::hitch_phase_add(nxrt::kHpRenderPipeline, nxrt::hitch_ticks() - tp0);
    if (cr != VK_SUCCESS) {
        NXLOG_E(kTag, "compute pipeline failed for %s", cs->hash.c_str());
        return VK_NULL_HANDLE;
    }
    pipeline_note_compute_created(true);
    return pipe;
}

// The entry of (cs, layout), made (state 0) when absent. g_compute_mu held.
ComputeEntry& compute_entry_locked(const ShaderInfo* cs, const ProgLayout& layout) {
    auto [it, fresh] = g_compute.try_emplace(ComputeKey{compute_code_id(cs), layout.layout});
    if (fresh) g_compute_keys.add(1);
    return it->second;
}

bool cs_vote_on() {
    static const bool on = config_get_bool("nvn", "cs_vote", device().limits_ext().subgroup_size >= 32);
    return on;
}

// Build a VoteAllFalse compute variant ahead of play so the first dispatch never stalls.
void compute_build_variant_ahead(const ShaderInfo* cs, const ProgLayout& layout) {
    if (!cs || !cs_vote_on()) return;
    const game::Render* gr = game::info().render;
    if (!gr) return;
    for (uint32_t i = 0; i < gr->cs_variant_count; ++i) {
        if (cs->hash == gr->cs_variants[i].shader &&
            gr->cs_variants[i].kind == game::ComputeVariantKind::VoteAllFalse) {
            uint32_t fx = 1, fy = 1;
            compute_variant_pipeline(cs, layout, static_cast<int>(game::ComputeVariantKind::VoteAllFalse), 0, 0, &fx, &fy);
            return;
        }
    }
}

}  // namespace

// A background build (async thread or prewarm worker): only when nobody built it or is building it. True: this call built it.
bool compute_build_bg(const ShaderInfo* cs, const ProgLayout& layout, bool prewarm) {
    ComputeEntry* e;
    {
        std::lock_guard<std::mutex> lk(g_compute_mu);
        e = &compute_entry_locked(cs, layout);
        if (e->state != 0) return false;
        e->state = 1;
    }
    VkPipeline p;
    {
        NXFT("cs.build");
        p = create_compute(cs, layout);
        if (p) compute_build_variant_ahead(cs, layout);
    }
    {
        std::lock_guard<std::mutex> lk(g_compute_mu);
        e->pipe = p;
        e->state = 2;
    }
    g_compute_cv.notify_all();
    (prewarm ? g_cs_prewarmed : g_cs_background).fetch_add(1, std::memory_order_relaxed);
    if (p && !prewarm) prewarm_record_compute(cs, compute_layout_key(layout));     // the key file's record: built at boot next time
    return true;
}

void compute_shutdown() {
    VkDevice d = vkdev();
    {
        std::lock_guard<std::mutex> lk(g_compute_mu);   // the async and prewarm threads are stopped: nothing else holds an entry
        for (auto& [k, e] : g_compute)
            if (e.pipe) vkDestroyPipeline(d, e.pipe, nullptr);
        g_compute.clear();
        for (auto& [k, e] : g_compute_variants)
            if (e.pipe) vkDestroyPipeline(d, e.pipe, nullptr);
        g_compute_variants.clear();
    }
    g_compute_keys.sub(g_compute_keys.get());
}

uint64_t compute_layout_key(const ProgLayout& layout) {
    uint64_t h = kFnvBasisShort;
    auto mix = [&h](uint64_t v) { for (int i = 0; i < 8; ++i) h = fnv_step(h, (v >> (8 * i)) & 0xff); };
    for (const BindingDesc& d : layout.bindings) {
        mix(d.set);
        mix(d.binding);
        mix(static_cast<uint64_t>(d.type));
        mix(d.stages);
    }
    mix(layout.push_stages);
    mix(layout.push_bytes);
    return h;
}

// Render thread: the pipeline, built here when nobody has it. One a background thread is building is waited for (`cs.wait`; the old path
// built it here, which takes at least as long); one still queued is taken over.
VkPipeline compute_pipeline(const ShaderInfo* cs, const ProgLayout& layout) {
    std::unique_lock<std::mutex> lk(g_compute_mu);
    ComputeEntry& e = compute_entry_locked(cs, layout);
    if (e.state == 2) return e.pipe;
    if (e.state == 1) {
        NXFT("cs.wait");
        g_compute_cv.wait(lk, [&] { return e.state == 2; });
        return e.pipe;
    }
    e.state = 1;
    lk.unlock();
    const auto t0 = std::chrono::steady_clock::now();
    VkPipeline p = create_compute(cs, layout);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    lk.lock();
    e.pipe = p;
    e.state = 2;
    lk.unlock();
    g_compute_cv.notify_all();
    g_cs_at_dispatch.fetch_add(1, std::memory_order_relaxed);
    NXLOG_I(kTag, "compute built at the dispatch %s (%.1f ms%s)", cs->hash.c_str(), ms, gpl_gate_open() ? "" : ", loading");
    if (p) prewarm_record_compute(cs, compute_layout_key(layout));
    return p;
}

VkPipeline compute_variant_pipeline(const ShaderInfo* cs, const ProgLayout& layout, int kind, uint32_t tx, uint32_t ty, uint32_t* fx, uint32_t* fy) {
    if (!cs) {
        if (fx) *fx = 1;
        if (fy) *fy = 1;
        return VK_NULL_HANDLE;
    }
    const ComputeVariantKey key = std::make_tuple(compute_code_id(cs), layout.layout, kind, tx, ty);
    ComputeVariantEntry* e = nullptr;
    {
        std::unique_lock<std::mutex> lk(g_compute_mu);
        e = &g_compute_variants[key];
        if (e->state == 2) {
            if (fx) *fx = e->fx;
            if (fy) *fy = e->fy;
            return e->pipe;
        }
        if (e->state == 1) {
            NXFT("cs.wait");
            g_compute_cv.wait(lk, [&] { return e->state == 2; });
            if (fx) *fx = e->fx;
            if (fy) *fy = e->fy;
            return e->pipe;
        }
        e->state = 1;
    }
    VkPipeline pipe = VK_NULL_HANDLE;
    uint32_t vfx = 1, vfy = 1;
    const SpirvWords w = shader_words(cs);
    std::vector<uint32_t> patched, nz_words;
    bool ok = false;
    const char* label = "vote";
    if (w) {
        if (kind == static_cast<int>(game::ComputeVariantKind::Retile)) {
            label = "retile";
            ok = spirv_retile(*w, tx, ty, patched, &vfx, &vfy);
        } else {
            const bool vote_ok = spirv_vote_all_false(*w, patched);
            const std::vector<uint32_t>& src = vote_ok ? patched : *w;
            const bool nz_ok = device().properties().vendorID == 0x5143 && spirv_atomic_nonzero_guard(src, nz_words);
            if (nz_ok) {
                patched = std::move(nz_words);
                label = "vote_nz";
            }
            ok = vote_ok || nz_ok;
        }
    }
    VkShaderModule m = ok ? pipeline_create_module(patched, cs->hash.c_str()) : VK_NULL_HANDLE;
    if (m) {
        const VkPipelineCache cache = pipeline_cache_handle();
        VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        ci.stage.pNext = subgroup32_info(VK_SHADER_STAGE_COMPUTE_BIT, kind == static_cast<int>(game::ComputeVariantKind::Retile)
                                                                         ? uint64_t{tx} * ty : uint64_t{cs->local_size[0]} * cs->local_size[1] * cs->local_size[2]);
        ci.stage.module = m;
        ci.stage.pName = "main";
        ci.layout = layout.layout;
        const uint64_t tp0 = nxrt::hitch_ticks();
        const VkResult cr = vkCreateComputePipelines(vkdev(), cache, 1, &ci, nullptr, &pipe);
        if (nxrt::hitch_on_render_thread()) nxrt::hitch_phase_add(nxrt::kHpRenderPipeline, nxrt::hitch_ticks() - tp0);
        pipeline_forget_module_id(m);
        vkDestroyShaderModule(vkdev(), m, nullptr);
        if (cr != VK_SUCCESS) pipe = VK_NULL_HANDLE;
        else pipeline_note_compute_created(true);
    }
    NXLOG_I(kTag, "compute variant %s of %s (%ux%u): %s", label, cs->hash.c_str(), tx, ty,
            pipe ? "built" : ok ? "pipeline failed" : "module not of the expected shape");
    {
        std::lock_guard<std::mutex> lk(g_compute_mu);
        e->pipe = pipe;
        e->fx = vfx;
        e->fy = vfy;
        e->state = 2;
    }
    g_compute_cv.notify_all();
    if (fx) *fx = vfx;
    if (fy) *fy = vfy;
    return pipe;
}

bool compute_pipeline_done(const ShaderInfo* cs, const ProgLayout& layout) {
    std::lock_guard<std::mutex> lk(g_compute_mu);
    auto it = g_compute.find(ComputeKey{compute_code_id(cs), layout.layout});
    return it != g_compute.end() && it->second.state == 2;
}

bool compute_queue_front(const ShaderInfo* cs, const ProgLayout& layout) {
    {
        std::lock_guard<std::mutex> lk(g_compute_mu);
        auto [it, fresh] = g_compute.try_emplace(ComputeKey{compute_code_id(cs), layout.layout});
        if (!fresh) return true;                  // queued by an earlier dispatch, being built, or done meanwhile
        g_compute_keys.add(1);
    }
    return pipeline_aw_push_compute(cs, &layout, true);
}

void compute_program_set(const ShaderInfo* cs) {
    if (!cs || !async_compute_on()) return;
    static std::mutex mu;
    static std::unordered_map<const ShaderInfo*, bool> seen;           // queued once per shader
    {
        std::lock_guard<std::mutex> lk(mu);
        if (!seen.emplace(cs, true).second) return;
    }
    pipeline_aw_push_compute(cs, nullptr, false);
}

bool compute_build_ahead(const ShaderInfo* cs, uint64_t layout_key) {
    const ShaderInfo* st6[6] = {nullptr, nullptr, nullptr, nullptr, nullptr, cs};
    const ProgLayout* pl = cs ? prog_layout(st6) : nullptr;
    if (!pl || compute_layout_key(*pl) != layout_key) return false;    // the shader's descriptors changed since it was recorded
    compute_build_bg(cs, *pl, true);
    compute_build_variant_ahead(cs, *pl);
    return true;
}

ComputeStats compute_stats() {
    ComputeStats s;
    s.skipped = g_cs_skipped.load(std::memory_order_relaxed);
    s.at_dispatch = g_cs_at_dispatch.load(std::memory_order_relaxed);
    s.prewarmed = g_cs_prewarmed.load(std::memory_order_relaxed);
    s.background = g_cs_background.load(std::memory_order_relaxed);
    return s;
}

void compute_note_skipped() { g_cs_skipped.fetch_add(1, std::memory_order_relaxed); }

bool async_compute_on() {
    static const bool on = [] {
        const bool v = nxrt::config_get_bool("nvn", "async_compute", true);
        NXLOG_I(kTag, "async_compute %s", v ? "on: compute pipelines are built in the background when a program is set, a dispatch that "
                                              "only GPU memory sees is skipped while its pipeline builds" : "off");
        return v;
    }();
    return on;
}

bool compute_prewarm_on() {
    static const bool on = nxrt::config_get_bool("nvn", "compute_prewarm", true);
    return on;
}

}  // namespace nxrt::nvn::be::gpu
