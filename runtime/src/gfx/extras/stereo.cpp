// SPDX-License-Identifier: GPL-3.0-or-later
// The headset's two eyes (stereo.h).
#include "extras/stereo_show.h"

namespace nxrt::extras::stereo {
namespace {
#include "extras/stereo_shaders.inc"

// cur is the next frame's from here on: not shown any more. Under mu.
void take_next(gfx::Device& dev) {
    State& s = st();
    State::Picture& n = s.pic[s.cur];   // still as it was a round ago
    // what a view needed that is not on any more goes back after some 64 turns of a picture (10 s with five): an image a picture each, and a menu over a view asks for them again at once
    const auto rest = [&](int k, bool used, std::initializer_list<gfx::Image*> of) {
        if (used || ++n.unused[k] < 64) { if (used) n.unused[k] = 0; return; }
        n.unused[k] = 0;
        for (gfx::Image* i : of) if (*i) dev.destroy_image(*i);
    };
    rest(0, n.have_capture && !n.lean, {&n.eye.hudless});
    rest(1, n.have_sharp, {&n.sharp, &n.edged});
    n.seq = 0;          // not shown any more
    n.have_scene = n.have_capture = n.have_sharp = n.lean = n.apart = n.whole = n.covered = false;
}

// The picture the game's frame goes into: the next one is free as soon as one is done (publish).
State::Picture& mine() { return st().pic[st().cur]; }

// ponytail: the objects live as long as the process, like the headset session; a shutdown() when the renderer can be made twice in one
bool init(gfx::Device& dev) {
    State& s = st();
    if (s.tried) return s.ok;
    s.tried = true;
    VkDevice d = dev.device();
    constexpr VkDescriptorType T = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, I = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, B = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    const auto layout = [&](int i, std::initializer_list<VkDescriptorType> types, VkShaderStageFlags stage, uint32_t push) {
        VkDescriptorSetLayoutBinding b[9] = {};
        uint32_t n = 0;
        for (VkDescriptorType t : types) { b[n] = {n, t, 1, stage, nullptr}; ++n; }
        VkDescriptorSetLayoutCreateInfo li = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        li.bindingCount = n;
        li.pBindings = b;
        if (vkCreateDescriptorSetLayout(d, &li, nullptr, &s.dsl[i]) != VK_SUCCESS) return false;
        const VkPushConstantRange r = {stage, 0, push};
        VkPipelineLayoutCreateInfo pi = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pi.setLayoutCount = 1;
        pi.pSetLayouts = &s.dsl[i];
        pi.pushConstantRangeCount = 1;
        pi.pPushConstantRanges = &r;
        return vkCreatePipelineLayout(d, &pi, nullptr, &s.pl[i]) == VK_SUCCESS;
    };
    const auto make = [&] {
        if (!make_clamp_sampler(d, VK_FILTER_NEAREST, &s.nearest) || !make_clamp_sampler(d, VK_FILTER_LINEAR, &s.linear)) return false;
        if (!layout(0, {T, I, B, T}, VK_SHADER_STAGE_COMPUTE_BIT, sizeof(DepthPush)) || !layout(1, {T, T, T, T, T, T, B, B}, kStages, sizeof(EyesPush))) return false;
        const VkDescriptorPoolSize ps[] = {{T, 20 * kRing + 12 * kPictures}, {I, kRing}, {B, 7 * kRing + 4 * kPictures}};
        VkDescriptorPoolCreateInfo di = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        di.maxSets = 4 * kRing + 2 * kPictures;
        di.poolSizeCount = 3;
        di.pPoolSizes = ps;
        if (vkCreateDescriptorPool(d, &di, nullptr, &s.pool) != VK_SUCCESS) return false;
        for (int i = 0; i < 2; ++i)
            for (VkDescriptorSet& x : s.sets[i]) {
                VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, s.pool, 1, &s.dsl[i]};
                if (vkAllocateDescriptorSets(d, &ai, &x) != VK_SUCCESS) return false;
            }
        const auto more = [&](VkDescriptorSet& x) {
            VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, s.pool, 1, &s.dsl[1]};
            return vkAllocateDescriptorSets(d, &ai, &x) == VK_SUCCESS;
        };
        for (VkDescriptorSet& x : s.up_sets) if (!more(x)) return false;
        for (VkDescriptorSet& x : s.edge_sets) if (!more(x)) return false;
        for (VkDescriptorSet& x : s.cut_sets) if (!more(x)) return false;
        VkShaderModule cs = make_module(d, kStereoDepthComp, sizeof kStereoDepthComp);
        s.vs = make_module(d, kStereoVert, sizeof kStereoVert);
        s.fs = make_module(d, kStereoEyesFrag, sizeof kStereoEyesFrag);
        if (!cs || !s.vs || !s.fs) return false;
        VkShaderModule ts = make_module(d, kStereoTilesComp, sizeof kStereoTilesComp);
        VkShaderModule ls = make_module(d, kStereoLookComp, sizeof kStereoLookComp);
        if (!ts || !ls) return false;
        VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, cs, "main", nullptr};
        ci.layout = s.pl[0];
        if (vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &ci, nullptr, &s.depth) != VK_SUCCESS) return false;
        ci.stage.module = ts;
        if (vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &ci, nullptr, &s.tiles) != VK_SUCCESS) return false;
        ci.stage.module = ls;
        if (vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &ci, nullptr, &s.look) != VK_SUCCESS) return false;
        if (!(ci.stage.module = make_module(d, kStereoRimComp, sizeof kStereoRimComp)) || vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &ci, nullptr, &s.rim) != VK_SUCCESS) return false;
        if (dev.create_buffer(kPartsAt + kPartsEach * kPictures, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, gfx::MemoryUse::Readback, &s.seen, "stereo hud") != VK_SUCCESS || !s.seen.mapped) return false;
        std::memset(s.seen.mapped, 0, kPartsAt + kPartsEach * kPictures);
        if (!(ci.stage.module = make_module(d, kStereoPartsComp, sizeof kStereoPartsComp)) || vkCreateComputePipelines(d, VK_NULL_HANDLE, 1, &ci, nullptr, &s.parts) != VK_SUCCESS) s.parts = VK_NULL_HANDLE;
        if (dev.create_buffer(4 * kPictures, VK_BUFFER_USAGE_TRANSFER_DST_BIT, gfx::MemoryUse::Readback, &s.done, "stereo done") != VK_SUCCESS || !s.done.mapped) return false;
        std::memset(s.done.mapped, 0, 4 * kPictures);
        if (dev.create_buffer(kFocusBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, gfx::MemoryUse::Upload, &s.focus, "stereo focus") != VK_SUCCESS || !s.focus.mapped) return false;
        std::memset(s.focus.mapped, 0, kFocusBytes);
        if (dev.create_buffer(kSidesBytes * kSideSlots, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, gfx::MemoryUse::Upload, &s.sides, "stereo table sides") != VK_SUCCESS || !s.sides.mapped) return false;
        std::memset(s.sides.mapped, 0, kSidesBytes * kSideSlots);
        dev.flush_buffer(s.sides);
        dev.flush_buffer(s.focus);
        return true;
    };
    s.ok = make();
    if (s.ok) NXLOG_I(kTag, "two eyes from one picture and its depth");
    else NXLOG_E(kTag, "the two-eye pass could not be made: both eyes see the flat picture");
    return s.ok;
}

struct EyesOnly { int32_t hud = 99, inside = 99, on = 99; };   // kStereoEyesFrag's constants; 99: EyesPush says it

bool full_pipeline(gfx::Device& dev, VkFormat fmt, VkShaderModule fs, VkPipeline* out, EyesOnly only = {}, bool wide = false, bool over = false) {   // wide: one shaded pixel for 2 x 2; over: over a layer whose alpha is how much still shows
    State& s = st();
    VkPipelineShaderStageCreateInfo stages[2] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, s.vs, "main", nullptr},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", nullptr}};
    const VkSpecializationMapEntry me[3] = {{0, 0, 4}, {1, 4, 4}, {2, 8, 4}};
    const VkSpecializationInfo si = {3, me, sizeof only, &only};
    if (fs == s.fs || only.hud != 99) stages[1].pSpecializationInfo = &si;
    VkPipelineVertexInputStateCreateInfo vi = {VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia = {VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp = {VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = {VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState cba = {};
    cba.colorWriteMask = 0xF;
    cba.blendEnable = over;
    cba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE, cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    cba.dstColorBlendFactor = cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    VkPipelineColorBlendStateCreateInfo bs = {VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    bs.attachmentCount = 1;
    bs.pAttachments = &cba;
    const VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds = {VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    ds.dynamicStateCount = 2;
    ds.pDynamicStates = dyn;
    VkPipelineRenderingCreateInfo ri = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
    ri.colorAttachmentCount = 1;
    ri.pColorAttachmentFormats = &fmt;
    const VkPipelineFragmentShadingRateStateCreateInfoKHR two = {VK_STRUCTURE_TYPE_PIPELINE_FRAGMENT_SHADING_RATE_STATE_CREATE_INFO_KHR, nullptr, {2, 2},
                                                                 {VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR, VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR}};
    if (wide) ri.pNext = &two;
    VkGraphicsPipelineCreateInfo gi = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &ri};
    gi.stageCount = 2;
    gi.pStages = stages;
    gi.pVertexInputState = &vi;
    gi.pInputAssemblyState = &ia;
    gi.pViewportState = &vp;
    gi.pRasterizationState = &rs;
    gi.pMultisampleState = &ms;
    gi.pColorBlendState = &bs;
    gi.pDynamicState = &ds;
    gi.layout = s.pl[1];
    if (vkCreateGraphicsPipelines(dev.device(), VK_NULL_HANDLE, 1, &gi, nullptr, out) != VK_SUCCESS) {
        *out = VK_NULL_HANDLE;
        NXLOG_E(kTag, "the two-eye pipeline for format %d failed", static_cast<int>(fmt));
    }
    return *out != VK_NULL_HANDLE;
}

// Each use of the eyes' shader has a pipeline with that use's paths alone. The same picture for less: at a heavy
// place in Stage 18.2 fps instead of 15.7.
void only_pipelines(gfx::Device& dev) {   // about half a second for all of them: together, before the first eyes (eyes_pipeline)
    State& s = st();
    if (std::exchange(s.only_tried, true)) return;
    const auto from = std::chrono::steady_clock::now();
    int n = 0;
    const auto add = [&](int32_t h, int32_t i, int32_t only, bool w) { n += full_pipeline(dev, s.eyes_fmt, s.fs, &s.eyes_only[w][i][h + 3], {h, i, only}, w); };
    for (int32_t i : {1, 2, 4}) for (int w = 0; w < (s.eyes_wide ? 2 : 1); ++w) add(-1, i, 1, w);                // the eyes inside the world
    for (int32_t h = -3; h <= -2; ++h) add(h, 0, 99, false);                                            // the 2D's own layer: pc.on means something else there
    for (int32_t h : {0, 1, 3}) add(h, 0, 1, false);                                // the big screen
    NXLOG_I(kTag, "eyes_only: %d pipelines in %.0f ms", n, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count());
}

}  // namespace

bool eyes_pipeline(gfx::Device& dev, VkFormat fmt) {
    State& s = st();
    if (s.eyes_fmt == fmt) return s.eyes != VK_NULL_HANDLE;
    if (s.eyes) {
        dev.wait_idle();
        for (VkPipeline& p : std::span(&s.eyes_only[0][0][0], sizeof s.eyes_only / sizeof(VkPipeline))) vkDestroyPipeline(dev.device(), p, nullptr), p = VK_NULL_HANDLE;
        s.only_tried = false;
        for (VkPipeline* p : {&s.eyes, &s.eyes_wide}) vkDestroyPipeline(dev.device(), *p, nullptr), *p = VK_NULL_HANDLE;
    }
    s.eyes_fmt = fmt;
    if (dev.features().shading_rate) full_pipeline(dev, fmt, s.fs, &s.eyes_wide, {}, true);
    only_pipelines(dev);
    return full_pipeline(dev, fmt, s.fs, &s.eyes);
}

VkPipeline eyes_for(gfx::Device& dev, const EyesPush& pc, bool wide) {   // a use without one of its own takes the one for all
    State& s = st();
    const VkPipeline all = wide ? s.eyes_wide : s.eyes;
    const int hud = static_cast<int>(pc.hud), in = static_cast<int>(pc.inside);
    if (in < 0 || in > 4 || hud < -3 || hud > 3 || (hud > -2 && pc.on < 0.5f)) return all;   // on 0: no scene
    const VkPipeline one = s.eyes_only[wide][in][hud + 3];
    return one ? one : all;
}

void write(gfx::Device& dev, VkDescriptorSet set, const VkDescriptorImageInfo* img, uint32_t images, uint32_t storage_at) {
    const VkDescriptorBufferInfo bi = {st().focus.buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet w[8] = {};
    for (uint32_t i = 0; i <= images; ++i) {
        w[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, i, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &img[i], nullptr, nullptr};
        if (i == storage_at) w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        if (i == images) { w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w[i].pImageInfo = nullptr; w[i].pBufferInfo = &bi; }
    }
    const VkDescriptorBufferInfo cut = {st().sides.buffer, st().sides_at * kSidesBytes, sizeof(vr::TableSides)};
    if (images == 6) w[7] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 7, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &cut, nullptr};   // the eyes
    vkUpdateDescriptorSets(dev.device(), images == 6 ? 8 : images + 1, w, 0, nullptr);
}

void take_sides(gfx::Device& dev) {   // the eyes' thread
    State& s = st();
    std::lock_guard<std::mutex> lk(g_sides_mu);
    if (!std::exchange(g_sides_new, false)) return;
    s.sides_at = (s.sides_at + 1) % kSideSlots;
    std::memcpy(static_cast<uint8_t*>(s.sides.mapped) + s.sides_at * kSidesBytes, &g_sides, sizeof g_sides);
    dev.flush_buffer(s.sides);
}

#if defined(__ANDROID__)
float screen_depth() { return static_cast<float>(vr::tune(vr::Tune::Depth)) / 100.0f; }
// Where the eyes are beside the middle of the screen, in its widths and heights; head: the one the game's camera was moved for (null: none).
void screen_eyes(const float* head, float now[4]) {
    os::xr_eyes(now);
    if (float h[3]; head && vr::head(h)) {   // the head moved on since the game's camera was set: the rest of the way
        const vr::Screen scr = vr::screen();
        const float x = std::clamp(h[0] - head[0], -.1f, .1f) / scr.w, y = -std::clamp(h[1] - head[1], -.1f, .1f) / scr.h;
        now[0] += x, now[2] += x, now[1] += y, now[3] += y;
    }
    for (int i = 0; i < 4; ++i) now[i] *= screen_depth();
}
#endif

namespace {
// The head this camera was moved for: the last ones the game used are kept (it runs a frame or two ahead of the drawing). Under mu.
void match_head(State::Picture& p, const Camera& camera) {
    State& s = st();
    static int64_t behind = -1;
    SetCamera c[State::kUsed];
    p.head_known = p.inside = false, p.frame = ~uint64_t{0};
    for (int k = 0; k < State::kUsed; ++k) {
        const State::Used& u = s.used[k];
        if (!u.set) continue;
        double d2 = 0;             // world units squared
        for (int i = 0; i < 3; ++i) d2 += (camera.pos[i] - u.eye[i]) * (camera.pos[i] - u.eye[i]);
        if (u.inside && d2 < 4.0)   // the same place, turned: the picture that looks that way
            for (int i = 0; i < 3; ++i) d2 += 100.0 * (camera.fwd[i] - u.fwd[i]) * (camera.fwd[i] - u.fwd[i]);
        c[k].off = d2, c[k].frame = u.frame, c[k].when = u.when;
    }
    if (const int k = pick_camera(c, State::kUsed, 4.0, g_drawn_frame.load(std::memory_order_relaxed), behind); k >= 0) {
        const State::Used& u = s.used[k];
        p.inside = u.inside;
        p.head_known = !u.inside;
        if (u.inside) p.stage = u.stage;
        p.when = u.when, p.read = u.read, p.frame = u.frame;
        std::copy(std::begin(u.head), std::end(u.head), p.head);
    }
    if (p.inside) s.reach[0] = static_cast<float>(camera.tan[0]), s.reach[1] = static_cast<float>(camera.tan[1]);
}
}  // namespace

bool active() {
#if defined(__ANDROID__)
    return os::xr_ready();
#else
    return false;
#endif
}

// Where the character's head is in this picture and what is nearer than it, for kStereoTilesComp.
static void who_push(const State::Picture& pic, const Camera& cam, DepthPush& pc) {
    const game::Person& body = person();
    if (!pic.inside || !pic.stage.who_known) return;
    const float* const who = pic.stage.who;
    double v[3] = {};
    const double* axis[3] = {cam.right, cam.up, cam.fwd};
    for (int k = 0; k < 3; ++k)
        for (int i = 0; i < 3; ++i) v[k] += axis[k][i] * (static_cast<double>(who[i]) - (i == 1 ? body.down : 0) - cam.pos[i]);
    if (v[2] < 2 * body.before || !(body.before > 0)) return;
    const double x = 0.5 + 0.5 * v[0] / (v[2] * cam.tan[0]), y = 0.5 - 0.5 * v[1] / (v[2] * cam.tan[1]), w = 0.5 * body.half / (v[2] * cam.tan[0]), h = 0.5 * body.tall * std::max(std::fabs(cam.up[1]), 0.3) / (v[2] * cam.tan[1]);
    if (x < w || x > 1 - w || y < h || y > 1 - h) return;   // past the picture's border: not known
    pc.before = static_cast<float>(1000 / (v[2] - body.before));
    const double at[4] = {x, y, w, h};
    for (int i = 0; i < 4; ++i) pc.who[i] = static_cast<float>(at[i]);
}

// How much of the character something covers in a picture that is done (Stage::who), as vr::who_covered has it.
uint32_t who_seen(const State::Picture& p) {
    if (!p.inside || !p.stage.who_known) return 0;
    uint32_t n = 0;
    std::memcpy(&n, static_cast<const char*>(st().focus.mapped) + kNearestAt + kNearEach * (p.index + 1) - 4, 4);
    return n;
}

void scene(gfx::Device& dev, VkCommandBuffer cb, VkImageView depth, VkImageLayout layout, VkExtent2D render, const float zmap[2], const float ab[2], const Camera& camera) {
    if (!active() || !depth || ab[1] == 0.0f || !init(dev)) return;
    State& s = st();
    State::Picture& pic = mine();
    State::Picture::Eye& p = pic.eye;
    namespace fg = framegen::detail;
    if (!fg::ensure(dev, p.near_img, p.near_ready, VK_FORMAT_R16_SFLOAT, render, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, "stereo nearness")) return;
    fg::make_general(cb, p.near_img, p.near_ready);
    const VkDescriptorSet set = s.sets[0][s.next[0]++ % kRing];
    const VkDescriptorImageInfo ii[2] = {{s.nearest, depth, layout}, {VK_NULL_HANDLE, p.near_img.view, VK_IMAGE_LAYOUT_GENERAL}};
    write(dev, set, ii, 2, 1);
    pic.soft = vr::inside() && vr::stage_clear();
    {
        std::lock_guard<std::mutex> lk(s.mu);
        match_head(pic, camera);
    }
    // undot: a thing the game fades near the camera to a pattern of dots is taken out of the depth, or closed there when over half of it is
    // left. One picture for two eyes would tear everything behind the dots apart. The colours keep the dots.
    DepthPush pc = {{zmap[0], zmap[1]}, {ab[0], ab[1]}, {static_cast<int32_t>(render.width), static_cast<int32_t>(render.height)}, pic.soft, static_cast<int32_t>(s.cur), vr::inside()};
    pc.quick = 1;   // the blocks in two steps: 0.5 reads a texel, not 3.75, for the same numbers
    who_push(pic, camera, pc);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.depth);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.pl[0], 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cb, s.pl[0], VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    vkCmdDispatch(cb, (render.width + 7) / 8, (render.height + 7) / 8, 1);
    // the blocks (kStereoTilesComp) from what was just written
    const VkExtent2D blocks = {(render.width + 7) / 8, (render.height + 7) / 8};
    if (!fg::ensure(dev, p.tiles, p.tiles_ready, VK_FORMAT_R16G16_SFLOAT, blocks, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, "stereo blocks")) return;
    fg::make_general(cb, p.tiles, p.tiles_ready);
    fg::barrier(cb, p.near_img.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
    const VkMemoryBarrier2 begun = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, nullptr, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_WRITE_BIT,
                                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT};   // the picture's greatest nearness starts at 0
    VkDependencyInfo after = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    after.memoryBarrierCount = 1, after.pMemoryBarriers = &begun;
    vkCmdPipelineBarrier2(cb, &after);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.tiles);
    const auto step = [&](const gfx::Image& from, const gfx::Image& to) {
        const VkDescriptorSet ts = s.sets[0][s.next[0]++ % kRing];
        const VkDescriptorImageInfo ti[2] = {{s.nearest, from.view, VK_IMAGE_LAYOUT_GENERAL}, {VK_NULL_HANDLE, to.view, VK_IMAGE_LAYOUT_GENERAL}};
        write(dev, ts, ti, 2, 1);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.pl[0], 0, 1, &ts, 0, nullptr);
        vkCmdPushConstants(cb, s.pl[0], VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(cb, (blocks.width + 7) / 8, (blocks.height + 7) / 8, 1);
    };
    if (fg::ensure(dev, p.own_tiles, p.own_ready, VK_FORMAT_R16G16_SFLOAT, blocks, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, "stereo own blocks")) {
        fg::make_general(cb, p.own_tiles, p.own_ready);
        step(p.near_img, p.own_tiles);
        fg::barrier(cb, p.own_tiles.image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
        pc.quick = 2;
        step(p.own_tiles, p.tiles);
    } else {
        pc.quick = 0;
        step(p.near_img, p.tiles);
    }
    p.cam = camera;
    pic.have_scene = true;   // publish() has the barrier
}

bool needs_capture() { return active() && !st().pic[st().cur].have_capture; }

void capture(gfx::Device& dev, VkCommandBuffer cb, VkImage image, VkFormat format, VkExtent3D extent) {
    State::Picture& pic = mine();
    State::Picture::Eye& p = pic.eye;
    static const bool build = config_get_bool("vr", "build", true);
    if (build) framegen::detail::ensure(dev, p.hudless, p.hudless_ready, format, {extent.width, extent.height}, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, "stereo scene");
    pic.have_capture = framegen::detail::copy_picture(dev, cb, image, format, extent, p.hudless, p.hudless_ready, "stereo scene");
}

static uint32_t inside_rows() {   // the scene enlarged to so many rows for the eyes, in Stage and Third
    return vr::stage_clear() || vr::view() == vr::View::Third ? 1592u : 0u;
}

bool wants_enlarge() { return active() && inside_rows() && vr::inside() && st().ok; }

// Outlines, trims and tile borders without stairs, small patterns as sharp as they are (kStereoEdgeFrag). Only with inside_rows or stage_clear.
void enlarge(gfx::Device& dev, VkCommandBuffer cb, VkImageView src, VkImageLayout layout, bool srgb, VkExtent2D part, VkExtent2D whole) {
    State& s = st();
    State::Picture& p = mine();
    namespace fg = framegen::detail;
    constexpr VkFormat fmt = VK_FORMAT_R8G8B8A8_UNORM;
    if (!s.up_tried) {
        s.up_tried = true;
        VkShaderModule fs = make_module(dev.device(), kStereoUpFrag, sizeof kStereoUpFrag);
        if (fs) full_pipeline(dev, fmt, fs, &s.up);
        if ((fs = make_module(dev.device(), kStereoEdgeFrag, sizeof kStereoEdgeFrag))) full_pipeline(dev, fmt, fs, &s.edge);
    }
    const uint32_t now = inside_rows(), rows = now ? now : 1592u;   // 0: the view changed since wants_enlarge
    const VkExtent2D e = {static_cast<uint32_t>(std::lround(static_cast<float>(rows) * vr::kViewTanX / vr::kViewTanY)) & ~7u, rows};
    if (!s.up || !fg::ensure(dev, p.sharp, p.sharp_ready, fmt, e, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, "stereo sharp")) return;
    // One pass over the whole of `to`; its set is the picture's own: free again when the picture is.
    const auto pass = [&](VkPipeline pipe, VkDescriptorSet set, VkImageView from, VkImageLayout in, const gfx::Image& to, VkExtent2D size, const float (&pc)[3]) {
        const VkDescriptorImageInfo ii[2] = {{s.linear, from, in}, {s.nearest, p.have_scene ? p.eye.near_img.view : from, p.have_scene ? VK_IMAGE_LAYOUT_GENERAL : in}};
        const VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii[0], nullptr, nullptr},
                                           {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 2, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii[1], nullptr, nullptr}};
        vkUpdateDescriptorSets(dev.device(), 2, w, 0, nullptr);
        fg::barrier(cb, to.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        VkRenderingAttachmentInfo att = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
        att.imageView = to.view;
        att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        att.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
        ri.renderArea.extent = size;
        ri.layerCount = ri.colorAttachmentCount = 1;
        ri.pColorAttachments = &att;
        vkCmdBeginRendering(cb, &ri);
        const VkViewport vp = {0, 0, static_cast<float>(size.width), static_cast<float>(size.height), 0, 1};
        vkCmdSetViewport(cb, 0, 1, &vp);
        vkCmdSetScissor(cb, 0, 1, &ri.renderArea);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s.pl[1], 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cb, s.pl[1], kStages, 0, sizeof pc, pc);
        vkCmdDraw(cb, 3, 1, 0, 0);
        vkCmdEndRendering(cb);
        fg::barrier(cb, to.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
    };
    const float pc[3] = {static_cast<float>(part.width) / static_cast<float>(whole.width), static_cast<float>(part.height) / static_cast<float>(whole.height), srgb ? 1.0f : 0.0f};
    if (s.edge && p.have_scene && fg::ensure(dev, p.edged, p.edged_ready, fmt, part, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, "stereo outlines")) {
        constexpr float all[3] = {1.0f, 1.0f, 0.0f};   // it holds the stored values
        pass(s.edge, s.edge_sets[s.cur], src, layout, p.edged, part, pc);
        pass(s.up, s.up_sets[s.cur], p.edged.view, VK_IMAGE_LAYOUT_GENERAL, p.sharp, e, all);
    } else pass(s.up, s.up_sets[s.cur], src, layout, p.sharp, e, pc);
    p.have_sharp = true;
}

VkImageView cut_out(gfx::Device& dev, VkCommandBuffer cb, VkExtent3D extent) {
    State& s = st();
    if (!s.ok || !framegen::detail::ensure(dev, s.cut, s.cut_ready, kCutOutFormat, {extent.width, extent.height}, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, "stereo cut-out")) return VK_NULL_HANDLE;
    framegen::detail::barrier(cb, s.cut.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    return s.cut.view;
}

void cut_out_over(gfx::Device& dev, VkCommandBuffer cb, VkImageView to, VkFormat format, VkExtent3D extent, const VkRect2D& area) {
    State& s = st();
    if (!s.cut_tried) {   // the presented textures have one format
        s.cut_tried = true;
        if (VkShaderModule fs = make_module(dev.device(), kStereoCutFrag, sizeof kStereoCutFrag)) full_pipeline(dev, format, fs, &s.cut_over, {}, false, true);
    }
    framegen::detail::barrier(cb, s.cut.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
    if (!s.cut_over || !to) return;
    const VkDescriptorSet set = s.cut_sets[s.cut_next++ % std::size(s.cut_sets)];
    const VkDescriptorImageInfo ii = {s.nearest, s.cut.view, VK_IMAGE_LAYOUT_GENERAL};
    const VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii, nullptr, nullptr};
    vkUpdateDescriptorSets(dev.device(), 1, &w, 0, nullptr);
    VkRenderingAttachmentInfo att = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    att.imageView = to;
    att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo ri = {VK_STRUCTURE_TYPE_RENDERING_INFO};
    ri.renderArea = area;
    ri.layerCount = ri.colorAttachmentCount = 1;
    ri.pColorAttachments = &att;
    vkCmdBeginRendering(cb, &ri);
    const VkViewport vp = {0, 0, static_cast<float>(extent.width), static_cast<float>(extent.height), 0, 1};
    vkCmdSetViewport(cb, 0, 1, &vp);
    vkCmdSetScissor(cb, 0, 1, &ri.renderArea);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s.cut_over);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s.pl[1], 0, 1, &set, 0, nullptr);
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRendering(cb);
}

bool lean_next() {
    State& s = st();
    State::Picture& p = mine();
    return p.lean = p.have_sharp && !s.want_whole;
}

bool take_lean() {
    State::Picture& p = mine();
    if (p.lean) p.have_capture = true;
    return p.lean;
}

bool take_apart(bool masks, bool covered) {
    State::Picture& p = mine();
    masks = masks && !p.lean;                       // there is no picture under the 2D then: this frame's masks are left out
    const bool whole = !p.lean && st().want_whole.exchange(false, std::memory_order_relaxed);
    p.covered = p.have_capture && covered;
    p.whole = p.have_capture && masks;
    return p.apart = p.have_capture && !masks && !whole;
}

bool apart() { return st().pic[st().cur].apart; }

bool whole_next() {
    if (!apart()) return false;
    st().want_whole = true;
    return true;
}

void publish(gfx::Device& dev, VkCommandBuffer cb, uint32_t index, VkImage image, VkImageView view, VkExtent2D extent, VkImageLayout layout) {
#if defined(__ANDROID__)
    State& s = st();
    if (!init(dev)) return;
    // the frame's images, ready for the other queue; then the mark that says so
    framegen::detail::barrier(cb, image, layout, VK_IMAGE_LAYOUT_GENERAL);
    const bool parts = s.parts && s.pic[s.cur].inside && s.pic[s.cur].apart && !s.pic[s.cur].whole;
    if (const State::Picture& p = s.pic[s.cur]; p.apart || p.whole) {   // what the 2D covers, for the eyes' thread (place_panel)
        const VkDescriptorSet set = s.sets[0][s.next[0]++ % kRing];
        const VkDescriptorImageInfo ii = {s.linear, view, VK_IMAGE_LAYOUT_GENERAL};
        const VkDescriptorBufferInfo bi = {s.seen.buffer, 0, VK_WHOLE_SIZE};
        const VkDescriptorImageInfo before = {s.linear, p.whole ? p.before_hud() : view, VK_IMAGE_LAYOUT_GENERAL};
        const VkWriteDescriptorSet w[3] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii, nullptr, nullptr},
                                           {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 2, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &bi, nullptr},
                                           {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 3, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &before, nullptr, nullptr}};
        vkUpdateDescriptorSets(dev.device(), 3, w, 0, nullptr);
        const DepthPush pc = {{}, {}, {static_cast<int32_t>(s.cur), p.whole}};
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.look);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.pl[0], 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(cb, s.pl[0], VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
        vkCmdDispatch(cb, 1, 1, 1);
        if (parts) {
            const DepthPush first = {{}, {}, {static_cast<int32_t>((kPartsAt + kPartsEach * s.cur) / 4), 0}};
            vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.parts);
            vkCmdPushConstants(cb, s.pl[0], VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof first, &first);
            vkCmdDispatch(cb, HudTight::kCols / 64, HudTight::kRows, 1);
        }
    }
    if (const State::Picture& p = s.pic[s.cur]; !p.inside || p.have_scene) {   // the big screen: for the light it throws. An eye still on the picture before gets these colours too: they are only a blur
        const VkDescriptorSet set = s.sets[0][s.next[0]++ % kRing];
        const VkDescriptorImageInfo ii = {s.linear, p.lean || p.have_capture ? p.before_hud() : view, VK_IMAGE_LAYOUT_GENERAL};
        const VkDescriptorBufferInfo bi = {s.focus.buffer, 0, VK_WHOLE_SIZE};
        const VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii, nullptr, nullptr},
                                           {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, 2, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &bi, nullptr}};
        vkUpdateDescriptorSets(dev.device(), 2, w, 0, nullptr);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.rim);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.pl[0], 0, 1, &set, 0, nullptr);
        vkCmdDispatch(cb, 1, 1, 1);
    }
    VkMemoryBarrier2 mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER_2, nullptr, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT,
                           VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT};
    VkDependencyInfo di = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.memoryBarrierCount = 1;
    di.pMemoryBarriers = &mb;
    vkCmdPipelineBarrier2(cb, &di);
    {
        std::lock_guard<std::mutex> lk(s.mu);
        State::Picture& p = s.pic[s.cur];
        p.view = view;
        const uint64_t f = g_drawn_frame.load(std::memory_order_relaxed) % 16;
        p.way[0] = g_called_at[f].load(std::memory_order_relaxed), p.way[1] = g_begun_at[f].load(std::memory_order_relaxed), p.way[2] = clock_s();
        p.index = s.cur, p.parts = parts;
        const uint64_t drawn = g_drawn_frame.load(std::memory_order_relaxed);
        const vr::Signs* list = p.inside ? s.signs.of(drawn) : nullptr;
        p.signs = s.said, p.signs.count = 0;
        if (list) p.signs = *list;
        p.waits = s.signs.waiting(drawn, p.waiting);
        s.said = p.inside ? p.signs : vr::Signs{};
        p.seq = ++s.seq;
        vkCmdFillBuffer(cb, s.done.buffer, 4 * s.cur, 4, p.seq);
        s.cur = (s.cur + 1) % kPictures;
        take_next(dev);
    }
    (void)index;                       // both rings have kPictures and move one per frame
    mb.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
    mb.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
    vkCmdPipelineBarrier2(cb, &di);
    if (!s.th.joinable() && !s.quit) {
        s.th = std::thread([&dev] {
            for (int failures = 0; failures < 5;) {   // run() ends by itself only on an error: then everything is made anew
                Show show{dev};
                const auto from = clock_s();
                const bool ok = show.open();
                NXLOG_I(kTag, "the eyes' own thread: %s, %s", ok ? "on" : "failed", dev.frame_queue() ? "a queue of its own" : "the game's queue");
                if (ok) show.run();
                dev.wait_idle();
                show.close();
                State& s = st();
                if (s.quit || dev.device_lost()) return;
                failures = clock_s() - from > 30.0 ? 1 : failures + 1;
                for (int i = 0; i < 5 && !s.quit; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
                if (s.quit) return;
            }
            os::xr_shown(nullptr, 0, 0, nullptr, 0);   // the session waits for no eyes any more, and what it draws itself stays
            NXLOG_E(kTag, "the eyes' thread failed five times: the headset keeps the last picture");
        });
    }
#else
    (void)dev, (void)cb, (void)index, (void)image, (void)view, (void)extent, (void)layout;
#endif
}

void pads_polled() { g_polled.store(clock_s(), std::memory_order_relaxed); }
void game_read() { g_read.store(g_polled.load(std::memory_order_relaxed), std::memory_order_relaxed); }

void game_presented() {
    g_called_at[g_set_frame.load(std::memory_order_relaxed) % 16].store(clock_s(), std::memory_order_relaxed);
    g_set_frame.fetch_add(1, std::memory_order_relaxed);
}
void render_presenting() { g_begun_at[g_drawn_frame.load(std::memory_order_relaxed) % 16].store(clock_s(), std::memory_order_relaxed); }
void render_presented() {
    g_drawn_frame.fetch_add(1, std::memory_order_relaxed);
}

void forget() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    for (State::Picture& p : s.pic) p.seq = 0;
}

void stop(gfx::Device&) {
    State& s = st();
    s.quit = true;
    if (s.th.joinable()) s.th.join();
}
}  // namespace nxrt::extras::stereo
