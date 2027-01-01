// SPDX-License-Identifier: GPL-3.0-or-later
// Our frame generation (framegen.h): its Vulkan objects. The splat, mask and resolve shaders are specialized once on the mode (constant 0,
// SMOOTH): the driver drops every path the mode does not take (on Snapdragon 8 Gen 3 / Adreno 750 half the GPU time of reading the mode
// from push constants, gen_framegen_shaders.py).
#include "extras/framegen.h"
#include "extras/framegen_internal.h"

#include <algorithm>
#include <cstring>
#include <initializer_list>

#include "extras/vk_make.h"
#include "nxrt/log.h"

namespace nxrt::extras::framegen::detail {
namespace {
#include "extras/framegen_shaders.inc"

// the mode as specialization constant 0 (a VkBool32)
struct Spec {
    VkBool32 smooth;
    VkSpecializationMapEntry me{0, 0, sizeof(VkBool32)};
    VkSpecializationInfo si{1, &me, sizeof(VkBool32), &smooth};
    Spec() : smooth(interpolated() ? VK_TRUE : VK_FALSE) {}
    Spec(const Spec&) = delete;
};

VkPipeline make_compute(VkDevice d, VkShaderModule m, VkPipelineLayout pl, const VkSpecializationInfo* si) {
    VkComputePipelineCreateInfo cp = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cp.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, m, "main", si};
    cp.layout = pl;
    VkPipeline p = VK_NULL_HANDLE;
    if (vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &cp, nullptr, &p) != VK_SUCCESS) return VK_NULL_HANDLE;
    vk_gauge_pipelines().add(1);
    return p;
}
}  // namespace

bool init_gpu(gfx::Device& dev) {
    State& s = st();
    if (s.tried) return s.ok;
    s.tried = true;
    VkDevice d = dev.device();
    const bool smooth = interpolated();
    auto fail = [&](const char* what) {
        NXLOG_E(kTag, "%s failed: frame generation off", what);
        return false;
    };
    if (!make_clamp_sampler(d, VK_FILTER_NEAREST, &s.nearest) || !make_clamp_sampler(d, VK_FILTER_LINEAR, &s.linear)) return fail("samplers");
    constexpr VkDescriptorType S = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, I = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, B = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    auto layout = [&](std::initializer_list<VkDescriptorType> types, VkShaderStageFlags stage, VkDescriptorSetLayout* out) {
        std::vector<VkDescriptorSetLayoutBinding> v;
        for (VkDescriptorType t : types) v.push_back({static_cast<uint32_t>(v.size()), t, 1, stage, nullptr});
        VkDescriptorSetLayoutCreateInfo li = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        li.bindingCount = static_cast<uint32_t>(v.size());
        li.pBindings = v.data();
        const bool ok = vkCreateDescriptorSetLayout(d, &li, nullptr, out) == VK_SUCCESS;
        if (ok) vk_gauge_descriptor_set_layouts().add(1);
        return ok;
    };
    constexpr VkShaderStageFlags C = VK_SHADER_STAGE_COMPUTE_BIT, F = VK_SHADER_STAGE_FRAGMENT_BIT;
    // bindings as gen_framegen_shaders.py's HEADER
    if (!layout({S, I, I, I}, C, &s.splat_dsl) || !layout({S, S, S, I}, C, &s.mask_dsl) || !layout({S, S, S, I, S, I, S}, C, &s.rf_dsl) ||
        !layout({S, S, S, S, S, B, S, S, S, S, S}, F, &s.res_dsl))
        return fail("descriptor set layouts");
    auto pipe_layout = [&](VkDescriptorSetLayout sl, VkShaderStageFlags stage, uint32_t push, VkPipelineLayout* out) {
        const VkPushConstantRange r = {stage, 0, push};
        VkPipelineLayoutCreateInfo li = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        li.setLayoutCount = 1;
        li.pSetLayouts = &sl;
        li.pushConstantRangeCount = 1;
        li.pPushConstantRanges = &r;
        const bool ok = vkCreatePipelineLayout(d, &li, nullptr, out) == VK_SUCCESS;
        if (ok) vk_gauge_pipeline_layouts().add(1);
        return ok;
    };
    if (!pipe_layout(s.splat_dsl, C, sizeof(SplatPush), &s.splat_pl) || !pipe_layout(s.mask_dsl, C, sizeof(MaskPush), &s.mask_pl) ||
        !pipe_layout(s.rf_dsl, C, sizeof(ResidualPush), &s.rf_pl) || !pipe_layout(s.res_dsl, F, sizeof(ResolvePush), &s.res_pl))
        return fail("pipeline layouts");
    s.splat_m = make_module(d, kFramegenSplatComp, sizeof kFramegenSplatComp);
    s.mask_m = make_module(d, kFramegenMaskComp, sizeof kFramegenMaskComp);
    s.vert_m = make_module(d, kFramegenVert, sizeof kFramegenVert);
    s.res_m = make_module(d, kFramegenResolveFrag, sizeof kFramegenResolveFrag);
    if (!s.splat_m || !s.mask_m || !s.vert_m || !s.res_m) return fail("shader modules");
    const Spec spec;
    s.splat = make_compute(d, s.splat_m, s.splat_pl, &spec.si);
    s.mask = make_compute(d, s.mask_m, s.mask_pl, &spec.si);
    if (!s.splat || !s.mask) return fail("splat / mask pipelines");
    if (smooth) {   // the still region's residual motion
        s.rf_lum_m = make_module(d, kFramegenRfLumComp, sizeof kFramegenRfLumComp);
        s.rf_flow_m = make_module(d, kFramegenRfFlowComp, sizeof kFramegenRfFlowComp);
        s.rf_ref_m = make_module(d, kFramegenRfRefComp, sizeof kFramegenRfRefComp);
        if (!s.rf_lum_m || !s.rf_flow_m || !s.rf_ref_m) return fail("residual motion shader modules");
        s.rf_lum = make_compute(d, s.rf_lum_m, s.rf_pl, nullptr);
        s.rf_flow = make_compute(d, s.rf_flow_m, s.rf_pl, nullptr);
        s.rf_ref = make_compute(d, s.rf_ref_m, s.rf_pl, nullptr);
        if (!s.rf_lum || !s.rf_flow || !s.rf_ref) return fail("residual motion pipelines");
    }
    // per ring slot: splat 1 sampler + 3 storage images (and the backward splat's in Smooth), mask 3 + 1, residual 5 + 2, resolve 10
    // samplers + 1 storage buffer
    const VkDescriptorPoolSize ps[3] = {{S, kRing * 20}, {I, kRing * 9}, {B, kRing}};
    VkDescriptorPoolCreateInfo dpi = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpi.maxSets = kRing * 5;
    dpi.poolSizeCount = 3;
    dpi.pPoolSizes = ps;
    if (vkCreateDescriptorPool(d, &dpi, nullptr, &s.pool) != VK_SUCCESS) return fail("descriptor pool");
    vk_gauge_descriptor_pools().add(1);
    VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    ai.descriptorPool = s.pool;
    ai.descriptorSetCount = kRing;
    for (auto [l, out] : {std::pair{s.splat_dsl, s.splat_sets}, std::pair{s.mask_dsl, s.mask_sets}, std::pair{s.res_dsl, s.res_sets},
                          std::pair{smooth ? s.splat_dsl : VK_NULL_HANDLE, s.back_sets}, std::pair{smooth ? s.rf_dsl : VK_NULL_HANDLE, s.rf_sets}}) {
        if (!l) continue;
        VkDescriptorSetLayout ls[kRing];
        std::fill(ls, ls + kRing, l);
        ai.pSetLayouts = ls;
        if (vkAllocateDescriptorSets(d, &ai, out) != VK_SUCCESS) return fail("descriptor sets");
        vk_gauge_descriptor_sets().add(kRing);
        s.pool_sets += kRing;
    }
    for (gfx::Buffer& b : s.stats) {
        if (dev.create_buffer(32, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, gfx::MemoryUse::Readback, &b, "framegen stats") != VK_SUCCESS)
            return fail("stats buffer");
        std::memset(b.mapped, 0, 32);
    }
    if (!s.op.init(dev)) return fail("output pass");
    if (dev.properties().limits.timestampComputeAndGraphics && dev.properties().limits.timestampPeriod > 0.0f) {
        VkQueryPoolCreateInfo qi = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qi.queryCount = kRing * 4 + kSets * 4;
        if (vkCreateQueryPool(d, &qi, nullptr, &s.ts) != VK_SUCCESS) s.ts = VK_NULL_HANDLE;
    }
    NXLOG_I(kTag, "%s: pipelines made (%s)", smooth ? "Smooth" : "Fast",
            smooth ? "backward splat of the previous frame, background keys, residual motion of the still region" : "forward splat, camera damping");
    s.ok = true;
    return true;
}

VkPipeline resolve_pipeline(gfx::Device& dev, VkFormat fmt) {
    State& s = st();
    for (const auto& [f, p] : s.resolves)
        if (f == fmt) return p;
    const Spec spec;
    VkPipelineShaderStageCreateInfo stages[2] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, s.vert_m, "main", nullptr},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, s.res_m, "main", &spec.si}};
    VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState ba = {};
    ba.colorWriteMask = 0xF;
    VkPipelineColorBlendStateCreateInfo cb = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1;
    cb.pAttachments = &ba;
    const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    ds.dynamicStateCount = 2;
    ds.pDynamicStates = dyn;
    VkPipelineRenderingCreateInfo rci = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    rci.colorAttachmentCount = 1;
    rci.pColorAttachmentFormats = &fmt;
    VkGraphicsPipelineCreateInfo gi = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rci};
    gi.stageCount = 2;
    gi.pStages = stages;
    gi.pVertexInputState = &vi;
    gi.pInputAssemblyState = &ia;
    gi.pViewportState = &vp;
    gi.pRasterizationState = &rs;
    gi.pMultisampleState = &ms;
    gi.pColorBlendState = &cb;
    gi.pDynamicState = &ds;
    gi.layout = s.res_pl;
    VkPipeline p = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(dev.device(), VK_NULL_HANDLE, 1, &gi, nullptr, &p) == VK_SUCCESS) vk_gauge_pipelines().add(1);
    else {
        p = VK_NULL_HANDLE;
        NXLOG_E(kTag, "resolve pipeline (format %d) failed", static_cast<int>(fmt));
    }
    s.resolves.emplace_back(fmt, p);
    return p;
}

namespace {
template <typename F>
void each_image(F&& f) {
    State& s = st();
    for (Set& set : s.sets) {
        f(set.key, set.key_ready);
        f(set.scene, set.scene_ready);
        f(set.final, set.final_ready);
        f(set.dep, set.dep_ready);
        f(set.key2, set.key2_ready);
        f(set.keyp, set.keyp_ready);
    }
    bool gen_ready = false;   // (the picture out is moved into COLOR_ATTACHMENT every use)
    f(s.gen, gen_ready);
    f(s.still, s.still_ready);
    f(s.rf_lum_img, s.rf_lum_ready);
    f(s.rf_raw, s.rf_raw_ready);
}
}  // namespace

VkDeviceSize free_images(gfx::Device& dev) {
    VkDeviceSize bytes = 0;
    each_image([&](gfx::Image& img, bool& ready) {
        bytes += dev.memory_size(img);
        if (img) dev.destroy_image(img);
        ready = false;
    });
    for (Set& set : st().sets) set.have_scene = set.have_capture = set.have_picture = set.ts_armed = false;
    return bytes;
}

VkDeviceSize image_bytes(gfx::Device& dev) {
    VkDeviceSize bytes = 0;
    each_image([&](gfx::Image& img, bool&) { bytes += dev.memory_size(img); });
    return bytes;
}

void destroy_gpu(gfx::Device& dev) {
    State& s = st();
    VkDevice d = dev.device();
    s.op.shutdown();
    free_images(dev);
    for (gfx::Buffer& b : s.stats)
        if (b) dev.destroy_buffer(b);
    if (s.ts) vkDestroyQueryPool(d, s.ts, nullptr);
    for (const auto& [f, p] : s.resolves)
        if (p) { vkDestroyPipeline(d, p, nullptr); vk_gauge_pipelines().sub(1); }
    for (VkPipeline p : {s.splat, s.mask, s.rf_lum, s.rf_flow, s.rf_ref})
        if (p) { vkDestroyPipeline(d, p, nullptr); vk_gauge_pipelines().sub(1); }
    for (VkShaderModule m : {s.splat_m, s.mask_m, s.vert_m, s.res_m, s.rf_lum_m, s.rf_flow_m, s.rf_ref_m})
        if (m) { vkDestroyShaderModule(d, m, nullptr); vk_gauge_shader_modules().sub(1); }
    if (s.pool) { vkDestroyDescriptorPool(d, s.pool, nullptr); vk_gauge_descriptor_pools().sub(1); vk_gauge_descriptor_sets().sub(s.pool_sets); }
    for (VkPipelineLayout l : {s.splat_pl, s.mask_pl, s.rf_pl, s.res_pl})
        if (l) { vkDestroyPipelineLayout(d, l, nullptr); vk_gauge_pipeline_layouts().sub(1); }
    for (VkDescriptorSetLayout l : {s.splat_dsl, s.mask_dsl, s.rf_dsl, s.res_dsl})
        if (l) { vkDestroyDescriptorSetLayout(d, l, nullptr); vk_gauge_descriptor_set_layouts().sub(1); }
    for (VkSampler x : {s.nearest, s.linear})
        if (x) { vkDestroySampler(d, x, nullptr); vk_gauge_samplers().sub(1); }
}
}  // namespace nxrt::extras::framegen::detail
