// SPDX-License-Identifier: GPL-3.0-or-later
// Our frame generation (framegen.h): the recorded passes. The splat runs in the real frame's command buffer; the still mask, the residual
// motion (Smooth) and the resolve run in the generated frame's.
#include "extras/framegen.h"
#include "extras/framegen_internal.h"

#include <string>

#include "nxrt/extras.h"
#include "nxrt/log.h"

namespace nxrt::extras::framegen::detail {
namespace {
VkWriteDescriptorSet write(VkDescriptorSet set, uint32_t binding, VkDescriptorType type, const VkDescriptorImageInfo* ii) {
    VkWriteDescriptorSet w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set;
    w.dstBinding = binding;
    w.descriptorCount = 1;
    w.descriptorType = type;
    w.pImageInfo = ii;
    return w;
}
// the images of one descriptor set, binding i = ii[i]; storage: the bindings (bit i) that are STORAGE_IMAGE, the rest COMBINED_IMAGE_SAMPLER
template <uint32_t N>
void write_images(gfx::Device& dev, VkDescriptorSet set, const VkDescriptorImageInfo (&ii)[N], uint32_t storage) {
    VkWriteDescriptorSet w[N];
    for (uint32_t i = 0; i < N; ++i)
        w[i] = write(set, i, (storage >> i) & 1 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii[i]);
    vkUpdateDescriptorSets(dev.device(), N, w, 0, nullptr);
}
void general(VkCommandBuffer cb, VkImage img) { barrier(cb, img, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL); }
}  // namespace

void barrier(VkCommandBuffer cb, VkImage img, VkImageLayout from, VkImageLayout to) {
    VkImageMemoryBarrier2 b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask = b.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    b.srcAccessMask = b.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.oldLayout = from;
    b.newLayout = to;
    b.image = img;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkDependencyInfo di = {VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    di.imageMemoryBarrierCount = 1;
    di.pImageMemoryBarriers = &b;
    vkCmdPipelineBarrier2(cb, &di);
}

bool ensure(gfx::Device& dev, gfx::Image& img, bool& ready, VkFormat fmt, VkExtent2D e, VkImageUsageFlags usage, const char* name) {
    if (img && img.format == fmt && img.extent.width == e.width && img.extent.height == e.height) return true;
    if (img) {   // a size or format change (rare): no generated frame still queued or on the GPU may read it
        if (st().rend) st().rend->drain_extras();
        dev.wait_idle();
        dev.destroy_image(img);
    }
    ready = false;
    gfx::ImageDesc d;
    d.format = fmt;
    d.width = e.width;
    d.height = e.height;
    d.usage = usage;
    d.name = name;
    d.dedicated = true;   // freed while paused (paused_frame): in a shared 64 MiB block on a phone its memory would stay taken
    std::string why;
    if (dev.create_image(d, &img, &why) != VK_SUCCESS) {
        NXLOG_E(kTag, "%s %ux%u (format %d) could not be made: %s", name, e.width, e.height, static_cast<int>(fmt), why.c_str());
        img = {};
        return false;
    }
    return true;
}

void make_general(VkCommandBuffer cb, gfx::Image& img, bool& ready) {
    if (ready) return;
    barrier(cb, img.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    ready = true;
}

VkFormat copy_format(gfx::Device& dev, VkFormat format) {
    constexpr VkFormat kSmall = VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    // the HDR picture only (hdr_promote_target: the game's sRGB target as RGBA16F, linear light, where a float's relative steps stay
    // finer than the eye sees); any other 16F picture keeps its format, as SDR values near 1.0 would band with a 6-bit mantissa
    if (format != VK_FORMAT_R16G16B16A16_SFLOAT || !nxrt::extras::hdr_scene_active()) return format;
    State& s = st();
    if (s.small < 0) {
        // blitted into from the picture, sampled (linear) by the passes, and drawn into as the picture out (framegen.cpp: s.gen)
        constexpr VkFormatFeatureFlags need = VK_FORMAT_FEATURE_BLIT_DST_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                                              VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
        VkFormatProperties src = {}, dst = {};
        vkGetPhysicalDeviceFormatProperties(dev.physical(), format, &src);
        vkGetPhysicalDeviceFormatProperties(dev.physical(), kSmall, &dst);
        s.small = (src.optimalTilingFeatures & VK_FORMAT_FEATURE_BLIT_SRC_BIT) && (dst.optimalTilingFeatures & need) == need ? 1 : 0;
        if (s.small)
            NXLOG_I(kTag, "picture copies kept as B10G11R11 (4 bytes a pixel, half of RGBA16F; alpha and negative values are not kept, neither is read)");
        else
            NXLOG_W(kTag, "B10G11R11 cannot be blitted into, sampled and drawn into here (features 0x%x, picture 0x%x): picture copies kept as RGBA16F",
                    static_cast<unsigned>(dst.optimalTilingFeatures), static_cast<unsigned>(src.optimalTilingFeatures));
    }
    return s.small ? kSmall : format;
}

bool copy_picture(gfx::Device& dev, VkCommandBuffer cb, VkImage image, VkFormat format, VkExtent3D extent, gfx::Image& dst, bool& ready, const char* name) {
    const VkFormat keep = copy_format(dev, format);
    if (!ensure(dev, dst, ready, keep, VkExtent2D{extent.width, extent.height}, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, name))
        return false;
    make_general(cb, dst, ready);
    if (keep != format) {   // a copy between formats is a blit: per texel at the same size, rounded to the smaller float (negatives to 0)
        VkImageBlit b = {};
        b.srcSubresource = b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        b.srcOffsets[1] = b.dstOffsets[1] = {static_cast<int32_t>(extent.width), static_cast<int32_t>(extent.height), 1};
        vkCmdBlitImage(cb, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst.image, VK_IMAGE_LAYOUT_GENERAL, 1, &b, VK_FILTER_NEAREST);
    } else {
        VkImageCopy r = {};
        r.srcSubresource = r.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        r.extent = {extent.width, extent.height, 1};
        vkCmdCopyImage(cb, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst.image, VK_IMAGE_LAYOUT_GENERAL, 1, &r);
    }
    general(cb, dst.image);
    return true;
}

void ts_write(VkCommandBuffer cb, uint32_t q) {
    if (st().ts) vkCmdWriteTimestamp2(cb, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, st().ts, q);
}

void record_splat(gfx::Device& dev, VkCommandBuffer cb, const SplatPush& pc, const SplatPush* bp, VkImageView depth, VkImageLayout depth_layout,
                  Set& set, VkImageView prev_dep, VkDescriptorSet df, VkDescriptorSet db) {
    State& s = st();
    const bool smooth = interpolated();
    const VkClearColorValue zero = {};
    const VkImageSubresourceRange all = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    for (gfx::Image* i : {&set.key, smooth ? &set.key2 : nullptr, smooth ? &set.keyp : nullptr}) {
        if (!i) continue;
        vkCmdClearColorImage(cb, i->image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &all);
        general(cb, i->image);
    }
    // binding 3: the background keys in Smooth; Fast never touches it (the key stands in)
    const VkDescriptorImageInfo fi[4] = {{s.nearest, depth, depth_layout}, {VK_NULL_HANDLE, set.key.view, VK_IMAGE_LAYOUT_GENERAL},
                                         {VK_NULL_HANDLE, set.dep.view, VK_IMAGE_LAYOUT_GENERAL},
                                         {VK_NULL_HANDLE, smooth ? set.key2.view : set.key.view, VK_IMAGE_LAYOUT_GENERAL}};
    write_images(dev, df, fi, 0b1110);
    const uint32_t gx = (set.render.width + 7) / 8, gy = (set.render.height + 7) / 8;
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.splat);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.splat_pl, 0, 1, &df, 0, nullptr);
    vkCmdPushConstants(cb, s.splat_pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof pc, &pc);
    vkCmdDispatch(cb, gx, gy, 1);
    general(cb, set.key.image);
    general(cb, set.dep.image);
    if (smooth) general(cb, set.key2.image);
    if (!smooth || !bp) return;
    // binding 2 (o_dep) is never written with back = 1; dep stands in. Bindings 1 and 3: key_prev
    const VkDescriptorImageInfo bi[4] = {{s.nearest, prev_dep, VK_IMAGE_LAYOUT_GENERAL}, {VK_NULL_HANDLE, set.keyp.view, VK_IMAGE_LAYOUT_GENERAL},
                                         {VK_NULL_HANDLE, set.dep.view, VK_IMAGE_LAYOUT_GENERAL}, {VK_NULL_HANDLE, set.keyp.view, VK_IMAGE_LAYOUT_GENERAL}};
    write_images(dev, db, bi, 0b1110);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.splat_pl, 0, 1, &db, 0, nullptr);
    vkCmdPushConstants(cb, s.splat_pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof *bp, bp);
    vkCmdDispatch(cb, gx, gy, 1);
    general(cb, set.keyp.image);
}

void record_generation(gfx::Device& dev, VkCommandBuffer cb, const Generation& g) {
    State& s = st();
    const Set& set = *g.set;
    const Set& before = *g.before;
    const bool smooth = interpolated();
    const VkExtent2D r = set.render;
    if (g.gen_img) barrier(cb, g.gen_img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    if (g.use_prev) {   // the still mask at the render size, before the resolve reads it
        const VkDescriptorImageInfo mi[4] = {{s.nearest, set.key.view, VK_IMAGE_LAYOUT_GENERAL}, {s.linear, set.scene.view, VK_IMAGE_LAYOUT_GENERAL},
                                             {s.linear, before.scene.view, VK_IMAGE_LAYOUT_GENERAL}, {VK_NULL_HANDLE, s.still.view, VK_IMAGE_LAYOUT_GENERAL}};
        write_images(dev, g.dm, mi, 0b1000);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.mask_pl, 0, 1, &g.dm, 0, nullptr);
        const MaskPush mp = {{static_cast<float>(r.width), static_cast<float>(r.height)}, {static_cast<float>(g.pe.width), static_cast<float>(g.pe.height)},
                             1.0f / set.t};
        vkCmdPushConstants(cb, s.mask_pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof mp, &mp);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.mask);
        vkCmdDispatch(cb, (r.width + 15) / 16, (r.height + 15) / 16, 1);   // 16 x 16 groups
        general(cb, s.still.image);
    }
    // Smooth: the still region's residual motion (after the mask it is limited to, before the resolve reads it): luma, block motion,
    // then the median refined per 4 x 4 sub-block back into the luma image (the resolve's binding 8). In the "mask" timestamp
    const bool rf = g.use_prev && smooth;
    if (rf) {
        const VkExtent2D le{(r.width + 3) / 4, (r.height + 3) / 4}, fe{(r.width + 7) / 8, (r.height + 7) / 8};
        const VkDescriptorImageInfo ri[7] = {{s.linear, set.scene.view, VK_IMAGE_LAYOUT_GENERAL}, {s.linear, before.scene.view, VK_IMAGE_LAYOUT_GENERAL},
                                             {s.linear, s.still.view, VK_IMAGE_LAYOUT_GENERAL}, {VK_NULL_HANDLE, s.rf_lum_img.view, VK_IMAGE_LAYOUT_GENERAL},
                                             {s.linear, s.rf_lum_img.view, VK_IMAGE_LAYOUT_GENERAL}, {VK_NULL_HANDLE, s.rf_raw.view, VK_IMAGE_LAYOUT_GENERAL},
                                             {s.nearest, s.rf_raw.view, VK_IMAGE_LAYOUT_GENERAL}};
        write_images(dev, g.dr, ri, 0b0101000);
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.rf_pl, 0, 1, &g.dr, 0, nullptr);
        const ResidualPush rp = {{static_cast<float>(r.width), static_cast<float>(r.height)}, {static_cast<float>(le.width), static_cast<float>(le.height)},
                                 {static_cast<float>(fe.width), static_cast<float>(fe.height)}};
        vkCmdPushConstants(cb, s.rf_pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof rp, &rp);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.rf_lum);
        vkCmdDispatch(cb, (le.width + 7) / 8, (le.height + 7) / 8, 1);
        general(cb, s.rf_lum_img.image);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.rf_flow);
        vkCmdDispatch(cb, (fe.width + 7) / 8, (fe.height + 7) / 8, 1);
        general(cb, s.rf_raw.image);
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, s.rf_ref);
        vkCmdDispatch(cb, (le.width + 7) / 8, (le.height + 7) / 8, 1);
        general(cb, s.rf_lum_img.image);
    }
    ts_write(cb, g.tq + 1);
    // 1: the HUD-less copy (or the picture itself without one); 3: the previous HUD-less copy (or the picture, unread without use_prev);
    // 6..10 (Smooth): nearness of both frames, the residual motion (the still mask stands in without it, unread), background keys and
    // key_prev (Fast: the key stands in, unread)
    const VkImageView prev_dep = g.prev_dep ? before.dep.view : set.dep.view;
    const VkDescriptorImageInfo ii[11] = {{s.nearest, set.key.view, VK_IMAGE_LAYOUT_GENERAL},
                                          {s.linear, g.hud ? set.scene.view : set.final.view, VK_IMAGE_LAYOUT_GENERAL},
                                          {s.nearest, set.final.view, VK_IMAGE_LAYOUT_GENERAL},
                                          {s.linear, g.use_prev ? before.scene.view : set.final.view, VK_IMAGE_LAYOUT_GENERAL},
                                          {s.linear, s.still.view, VK_IMAGE_LAYOUT_GENERAL},   // linear: the soft edge
                                          {},
                                          {s.nearest, set.dep.view, VK_IMAGE_LAYOUT_GENERAL},
                                          {s.nearest, prev_dep, VK_IMAGE_LAYOUT_GENERAL},
                                          {s.linear, rf ? s.rf_lum_img.view : s.still.view, VK_IMAGE_LAYOUT_GENERAL},
                                          {s.nearest, smooth ? set.key2.view : set.key.view, VK_IMAGE_LAYOUT_GENERAL},
                                          {s.nearest, smooth ? set.keyp.view : set.key.view, VK_IMAGE_LAYOUT_GENERAL}};
    const VkDescriptorBufferInfo sbi = {g.stats, 0, 8};
    VkWriteDescriptorSet w[11];
    for (uint32_t b = 0; b < 11; ++b) w[b] = write(g.ds, b, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii[b]);
    w[5].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    w[5].pImageInfo = nullptr;
    w[5].pBufferInfo = &sbi;
    vkUpdateDescriptorSets(dev.device(), 11, w, 0, nullptr);
    VkRenderingAttachmentInfo att = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    att.imageView = g.out;
    att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    att.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo rinfo = {VK_STRUCTURE_TYPE_RENDERING_INFO};
    rinfo.renderArea = {{0, 0}, g.pe};
    rinfo.layerCount = 1;
    rinfo.colorAttachmentCount = 1;
    rinfo.pColorAttachments = &att;
    vkCmdBeginRendering(cb, &rinfo);
    const VkViewport vp = {0, 0, static_cast<float>(g.pe.width), static_cast<float>(g.pe.height), 0, 1};
    const VkRect2D sc = {{0, 0}, g.pe};
    vkCmdSetViewport(cb, 0, 1, &vp);
    vkCmdSetScissor(cb, 0, 1, &sc);
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, resolve_pipeline(dev, g.fmt));
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, s.res_pl, 0, 1, &g.ds, 0, nullptr);
    ResolvePush pc = {};
    pc.rsize[0] = static_cast<float>(r.width);
    pc.rsize[1] = static_cast<float>(r.height);
    pc.psize[0] = static_cast<float>(g.pe.width);
    pc.psize[1] = static_cast<float>(g.pe.height);
    pc.hud = g.hud ? 1.0f : 0.0f;
    pc.prev = g.use_prev ? 1.0f : 0.0f;
    for (int i = 0; i < 4; ++i) pc.enc[i] = g.enc[i];
    const float* jp = g.prev_dep ? before.jitter : set.jitter;   // binding 7's frame
    pc.dj[0] = -0.5f * set.jitter[0];
    pc.dj[1] = 0.5f * set.jitter[1];
    pc.dj[2] = -0.5f * jp[0];
    pc.dj[3] = 0.5f * jp[1];
    vkCmdPushConstants(cb, s.res_pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
    vkCmdDraw(cb, 3, 1, 0, 0);
    vkCmdEndRendering(cb);
    ts_write(cb, g.tq + 2);
}
}  // namespace nxrt::extras::framegen::detail
