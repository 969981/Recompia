// SPDX-License-Identifier: GPL-3.0-or-later
// Outlines and previews of building with the controllers (aim_draw.h).
#include "extras/aim_draw.h"

#include <chrono>
#include <algorithm>
#include <iterator>
#include <map>
#include <mutex>

#include "extras/vk_make.h"
#include "nxrt/config.h"
#include "nxrt/gfx.h"
#include "nxrt/log.h"

namespace nxrt::extras::aim {
namespace {
#include "extras/aim_shaders.inc"
constexpr const char* kTag = "aim";

struct Push {
    float cam[3][4], panel[3][4], box[4][4], ink[4], px[4], py[4], size[2], reach[2], jitter[2], scale, flags;
};
static_assert(sizeof(Push) == 240);

struct State {   // the eyes' thread only
    VkSampler sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipe = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    Marks marks;
    float pin_at[3] = {}, pin = 0;         // where, and how much of it there is
    float pin_x[3] = {}, pin_y[3] = {};    // arrow() instead: half its sides, world
    bool pinned = false, points = false;
    std::chrono::steady_clock::time_point last;
    // copy(), taken()
    gfx::Device* dev = nullptr;
    gfx::Buffer pic, close_by;
    struct { bool on = false; uint32_t look; Box box; Shot shot; Part pic, close_by; } ask;
    vr::Aim on[2];                         // what the hands were on at the last step
    bool met[2] = {};
    uint32_t presses = 0;
    double now = 0, pressed = 0, asked = 0;   // seconds
};
State g;
std::mutex g_mu;
Seen g_seen;   // under g_mu, like the next
struct Known { Tiles tiles; uint32_t version = 0; double at = 0; Box box; };
std::map<uint32_t, Known> g_known;   // by vr::Aim::look
uint32_t g_version = 0;
constexpr int kMostPixels = 1024, kMostNear = 640;   // of a block's place in the picture; one that fills more is too near to be worth it
constexpr size_t kMostKnown = 48;
void know(uint32_t look, const Known& k) {   // under g_mu; for a new one the oldest goes
    if (!g_known.count(look) && g_known.size() >= kMostKnown) g_known.erase(std::min_element(g_known.begin(), g_known.end(), [](const auto& a, const auto& b) { return a.second.at < b.second.at; }));
    g_known[look] = k;
}

bool make(VkDevice d, VkFormat fmt) {
    if (!make_clamp_sampler(d, VK_FILTER_LINEAR, &g.sampler) || !make_sampler_pool(d, 8, &g.pool)) return false;
    VkDescriptorSetLayoutBinding b[3] = {};
    for (uint32_t i = 0; i < 3; ++i) b[i] = {i, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo li = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount = 3;
    li.pBindings = b;
    if (vkCreateDescriptorSetLayout(d, &li, nullptr, &g.dsl) != VK_SUCCESS) return false;
    VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, g.pool, 1, &g.dsl};
    if (vkAllocateDescriptorSets(d, &ai, &g.set) != VK_SUCCESS) return false;
    const VkPushConstantRange r = {VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo pi = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pi.setLayoutCount = 1;
    pi.pSetLayouts = &g.dsl;
    pi.pushConstantRangeCount = 1;
    pi.pPushConstantRanges = &r;
    if (vkCreatePipelineLayout(d, &pi, nullptr, &g.layout) != VK_SUCCESS) return false;
    VkShaderModule vs = make_module(d, kAimVert, sizeof kAimVert), fs = make_module(d, kAimFrag, sizeof kAimFrag);
    if (!vs || !fs) return false;
    VkPipelineShaderStageCreateInfo stages[2] = {
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "main", nullptr},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fs, "main", nullptr}};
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
    cba.blendEnable = VK_TRUE;
    cba.srcColorBlendFactor = cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    cba.dstColorBlendFactor = cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba.colorWriteMask = 0xF;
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
    gi.layout = g.layout;
    const bool ok = vkCreateGraphicsPipelines(d, VK_NULL_HANDLE, 1, &gi, nullptr, &g.pipe) == VK_SUCCESS;
    vkDestroyShaderModule(d, vs, nullptr);
    vkDestroyShaderModule(d, fs, nullptr);
    vk_gauge_shader_modules().add(-2);
    return ok;
}

}  // namespace

bool open(VkDevice d, VkFormat fmt) {
    if (g.pipe) return true;
    if (make(d, fmt)) return true;
    NXLOG_E(kTag, "no outlines while building: their pipeline could not be made");
    return false;
}

void close(VkDevice d) {
    vkDestroyPipeline(d, g.pipe, nullptr);
    vkDestroyPipelineLayout(d, g.layout, nullptr);
    vkDestroyDescriptorSetLayout(d, g.dsl, nullptr);
    if (g.pool) vkDestroyDescriptorPool(d, g.pool, nullptr), vk_gauge_descriptor_pools().add(-1);
    if (g.pic) g.dev->destroy_buffer(g.pic);
    if (g.close_by) g.dev->destroy_buffer(g.close_by);
    if (g.sampler) vkDestroySampler(d, g.sampler, nullptr), vk_gauge_samplers().add(-1);
    g = State{};
}

bool step(bool scene) {
    if (!g.pipe) return false;
    const auto now = std::chrono::steady_clock::now();
    const float dt = std::clamp(std::chrono::duration<float>(now - g.last).count(), 0.0f, 0.05f);
    g.last = now;
    vr::Aim aim[2];
    const bool world = scene && !vr::menu_takes_touches.load(std::memory_order_relaxed);
    const vr::Aim* met[2] = {};
    for (int h = 0; h < 2; ++h)
        if (vr::aim(h, aim[h]) && world && aim[h].kind != vr::Aim::Kind::None) met[h] = &aim[h];
    g.now += static_cast<double>(dt);
    const uint32_t x = vr::presses[0].load(std::memory_order_relaxed), a = vr::presses[1].load(std::memory_order_relaxed);
    if (std::exchange(g.presses, x + a) != x + a) g.pressed = g.now;
    float ink[2][3];
    for (int h = 0; h < 2; ++h) {
        g.on[h] = aim[h], g.met[h] = met[h] != nullptr, g.marks.own[h] = nullptr;
        if (!aim[h].held) continue;
        std::lock_guard<std::mutex> lk(g_mu);
        // a thing that is no block: the last one of its kind a hand was on
        if (aim[h].held >= vr::kLookPart)
            if (const auto it = g_known.find(vr::kLookPart); it != g_known.end() && !g_known.count(aim[h].held)) {
                Known k = it->second;
                k.version = ++g_version, k.at = g.now, know(aim[h].held, k);
            }
        if (const auto it = g_known.find(aim[h].held); it != g_known.end()) std::copy(it->second.tiles.ink, it->second.tiles.ink + 3, ink[h]), g.marks.own[h] = ink[h];
    }
    // Inside the world one mark at a time. Ours for what a hand can reach; past that only the ring at the beam's end,
    // and the game marks what the character's own moves meet.
    const vr::Aim* drawn[2] = {met[0], met[1]};
    bool ours = false;
    if (vr::inside())
        for (const vr::Aim*& a : drawn) {
            if (!a) continue;
            const bool place = filled(a->put_lo, a->put_hi);
            if (!a->in_reach && !place) a = nullptr;
            else ours |= place || filled(a->lo, a->hi);
        }
    // Only for a thing to place. What the game shows by itself needs none.
    for (const vr::Aim*& a : drawn)
        if (a && (!vr::out_to_place || vr::own_preview)) a = nullptr, ours = false;
    vr::marked.store(ours, std::memory_order_relaxed);
    const float pin = std::exchange(g.pin, std::clamp(g.pin + (g.pinned && world ? dt : -dt) / 0.2f, 0.0f, 1.0f));
    return g.marks.step(drawn, dt, x, a) || pin != g.pin;
}

bool any() { return g.marks.count > 0 || g.pin > 0; }

void pin(const float head[3], bool on) {
    g.pinned = on;
    if (on) std::copy(head, head + 3, g.pin_at), g.points = false;
}

void arrow(const float at[3], const float to[3], const float up[3], float half, bool on) {
    g.pinned = on;
    if (!on) return;
    g.points = true;
    for (int i = 0; i < 3; ++i) g.pin_at[i] = at[i], g.pin_x[i] = to[i] * half, g.pin_y[i] = up[i] * half;
}

void bind(VkDevice d, VkImageView full, VkImageView scene, VkImageView near_img) {
    const VkImageView v[3] = {full, scene, near_img};
    VkDescriptorImageInfo ii[3];
    VkWriteDescriptorSet w[3];
    for (uint32_t i = 0; i < 3; ++i) {
        ii[i] = {g.sampler, v[i], VK_IMAGE_LAYOUT_GENERAL};
        w[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, g.set, i, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii[i], nullptr, nullptr};
    }
    vkUpdateDescriptorSets(d, 3, w, 0, nullptr);
}

static Push pushed(const EyeView& v) {
    Push pc = {};
    std::memcpy(pc.cam, v.cam, sizeof pc.cam);
    std::memcpy(pc.panel, v.panel, sizeof pc.panel);
    std::copy(v.px, v.px + 3, pc.px), std::copy(v.py, v.py + 3, pc.py);
    std::copy(v.size, v.size + 2, pc.size), std::copy(v.reach, v.reach + 2, pc.reach), std::copy(v.jitter, v.jitter + 2, pc.jitter);
    pc.scale = v.scale;
    pc.flags = v.hud ? (v.inside ? 2.0f : 1.0f) + (v.apart ? 2.0f : 0.0f) : 0.0f;
    return pc;
}

void draw(VkCommandBuffer cb, const EyeView& v) {
    if (v.fade <= 0.0f) return;
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g.pipe);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, g.layout, 0, 1, &g.set, 0, nullptr);
    Push pc = pushed(v);
    // a line as wide as 0.23 degrees, about six of the panel's pixels; the big screen is a picture vr::screen().w wide at its dist
    const vr::Screen scr = vr::screen();
    const float per_tan = v.inside ? v.size[0] * v.px[0] : v.size[0] * scr.dist / scr.w;
    pc.px[3] = std::max(size::kLine * per_tan, 1.0f);
    for (int i = 0; i < g.marks.count; ++i) {
        const Mark& m = g.marks.list[i];
        for (int k = 0; k < 3; ++k) {
            double o = 0;
            for (int a = 0; a < 3; ++a) o += v.axis[k][a] * (static_cast<double>(m.box.lo[a]) - v.pos[a]), pc.box[1 + a][k] = v.axis[k][a] * (m.box.hi[a] - m.box.lo[a]) / v.units;
            pc.box[0][k] = static_cast<float>(o) / v.units;
        }
        pc.box[0][3] = v.inside ? 0.05f : 10.0f, pc.box[1][3] = 0.0f;   // the HUD stays over it
        std::copy(m.ink, m.ink + 4, pc.ink);
        pc.ink[3] *= v.fade;
        pc.py[3] = static_cast<float>(m.kind);
        vkCmdPushConstants(cb, g.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
        vkCmdDraw(cb, m.kind < Fill ? 72 : 36, 1, 0, 0);
    }
    if (g.pin <= 0) return;
    if (g.points) {
        float o[3], x[3], y[3];
        for (int k = 0; k < 3; ++k) {
            double c = 0, a = 0, b = 0;
            for (int i = 0; i < 3; ++i) c += v.axis[k][i] * (static_cast<double>(g.pin_at[i]) - v.pos[i]), a += v.axis[k][i] * g.pin_x[i], b += v.axis[k][i] * g.pin_y[i];
            o[k] = static_cast<float>(c - a - b) / v.units, x[k] = static_cast<float>(2 * a) / v.units, y[k] = static_cast<float>(2 * b) / v.units;
        }
        float n[3] = {x[1] * y[2] - x[2] * y[1], x[2] * y[0] - x[0] * y[2], x[0] * y[1] - x[1] * y[0]};
        if (n[0] * o[0] + n[1] * o[1] + n[2] * o[2] < 0) for (float& c : n) c = -c;   // the shader's first face looks at the eye
        for (int k = 0; k < 3; ++k) pc.box[0][k] = o[k], pc.box[1][k] = n[k], pc.box[2][k] = x[k], pc.box[3][k] = y[k];
        pc.box[0][3] = 0.05f, pc.box[1][3] = 0.0f;
        std::copy_n(kBlue, 3, pc.ink), pc.ink[3] = g.pin * v.fade;   // the colour of their silhouette
        pc.py[3] = static_cast<float>(Arrow);
        vkCmdPushConstants(cb, g.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
        vkCmdDraw(cb, 6, 1, 0, 0);
        return;
    }
    // a cube on its corner, a block wide, a little over the head
    constexpr float kSide = 60, kOver = 45, kUp = 0.57735f, kOut = 0.81650f;
    const float o[3] = {g.pin_at[0], g.pin_at[1] + kOver, g.pin_at[2]};
    const float edge[3][3] = {{kOut, kUp, 0}, {-0.5f * kOut, kUp, 0.86603f * kOut}, {-0.5f * kOut, kUp, -0.86603f * kOut}};
    for (int k = 0; k < 3; ++k) {
        double from = 0;
        for (int i = 0; i < 3; ++i) {
            from += v.axis[k][i] * (static_cast<double>(o[i]) - v.pos[i]);
            pc.box[1 + i][k] = (v.axis[k][0] * edge[i][0] + v.axis[k][1] * edge[i][1] + v.axis[k][2] * edge[i][2]) * kSide / v.units;
        }
        pc.box[0][k] = static_cast<float>(from) / v.units;
    }
    pc.box[0][3] = v.inside ? 0.05f : 10.0f, pc.box[1][3] = 0.0f;
    pc.ink[0] = 1.0f, pc.ink[1] = 0.62f, pc.ink[2] = 0.1f, pc.ink[3] = g.pin * v.fade;
    pc.py[3] = static_cast<float>(Solid);
    vkCmdPushConstants(cb, g.layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, &pc);
    vkCmdDraw(cb, 36, 1, 0, 0);
}

void copy(gfx::Device& dev, VkCommandBuffer cb, const Shot& s, VkImage pic, VkImage near_img) {
    g.ask.on = false;
    // not while a press is at work on it: it breaks, or is gone in a newer picture than this one
    if (g.now - g.asked < 0.15 || g.now - g.pressed < 0.7) return;
    for (int h = 1; h >= 0 && !g.ask.on; --h) {
        const vr::Aim& a = g.on[h];
        if (!g.met[h] || !a.look || !a.in_reach) continue;
        Box b;
        std::copy(a.lo, a.lo + 3, b.lo), std::copy(a.hi, a.hi + 3, b.hi);
        {
            std::lock_guard<std::mutex> lk(g_mu);
            const auto it = g_known.find(a.look);
            const bool block = a.look < vr::kLookPart;
            // again when a side is missing, when the light has changed since, and a part whenever it is another one
            if (it != g_known.end() && (block ? g.now - it->second.at < (it->second.tiles.seen == 7 ? 20 : 1) : same(it->second.box, b) && g.now - it->second.at < 5)) continue;
        }
        if (!parts(s, b, kMostPixels, g.ask.pic, g.ask.close_by) || std::max(g.ask.close_by.w, g.ask.close_by.h) > kMostNear) continue;
        g.ask.on = true, g.ask.look = a.look, g.ask.box = b, g.ask.shot = s;
    }
    if (!g.ask.on) return;
    g.asked = g.now, g.dev = &dev;
    const auto room = [&](gfx::Buffer& b, VkDeviceSize size, const char* name) { return b || (dev.create_buffer(size, VK_BUFFER_USAGE_TRANSFER_DST_BIT, gfx::MemoryUse::Readback, &b, name) == VK_SUCCESS && b.mapped); };
    if (!room(g.pic, VkDeviceSize{4} * kMostPixels * kMostPixels, "block look") || !room(g.close_by, VkDeviceSize{2} * kMostNear * kMostNear, "block look depth")) { g.ask.on = false; return; }
    const auto part = [&](VkImage im, const Part& p, const gfx::Buffer& b) {
        VkBufferImageCopy c = {};
        c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        c.imageOffset = {p.x, p.y, 0};
        c.imageExtent = {static_cast<uint32_t>(p.w), static_cast<uint32_t>(p.h), 1};
        vkCmdCopyImageToBuffer(cb, im, VK_IMAGE_LAYOUT_GENERAL, b.buffer, 1, &c);
    };
    const auto wait = [&](VkPipelineStageFlags from, VkAccessFlags wrote, VkPipelineStageFlags to, VkAccessFlags reads) {
        const VkMemoryBarrier m = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, wrote, reads};
        vkCmdPipelineBarrier(cb, from, to, 0, 1, &m, 0, nullptr, 0, nullptr);
    };
    wait(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    part(pic, g.ask.pic, g.pic), part(near_img, g.ask.close_by, g.close_by);
    wait(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
}

void taken(gfx::Device& dev) {
    if (!std::exchange(g.ask.on, false)) return;
    dev.invalidate_buffer(g.pic), dev.invalidate_buffer(g.close_by);
    Tiles t;
    const bool block = g.ask.look < vr::kLookPart;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (const auto it = g_known.find(g.ask.look); block && it != g_known.end()) t = it->second.tiles;
    }
    const bool ok = read(g.ask.shot, g.ask.box, block, static_cast<const uint8_t*>(g.pic.mapped), g.ask.pic, static_cast<const uint16_t*>(g.close_by.mapped), g.ask.close_by, t);
    std::lock_guard<std::mutex> lk(g_mu);
    const auto it = g_known.find(g.ask.look);
    if (!ok) {   // hidden: what is known stays, asked again in a while
        if (it != g_known.end()) it->second.at = g.now;
        return;
    }
    if (it == g_known.end()) {
        NXLOG_I(kTag, "look of %x read: sides %d, colour %.2f %.2f %.2f, from %dx%d pixels", g.ask.look, t.seen, static_cast<double>(t.ink[0]), static_cast<double>(t.ink[1]), static_cast<double>(t.ink[2]), g.ask.pic.w, g.ask.pic.h);
    }
    know(g.ask.look, {t, ++g_version, g.now, g.ask.box});
}

bool look_of(uint32_t held, uint32_t& version, Tiles& out) {
    std::lock_guard<std::mutex> lk(g_mu);
    const auto it = g_known.find(held);
    const uint32_t now = it == g_known.end() ? 0 : it->second.version;
    if (now == version) return false;
    version = now;
    out = now ? it->second.tiles : Tiles{};   // unknown: the preview's blue
    for (int f = 0; !now && f < 3; ++f)
        for (int y = 0; y < Tiles::kSide; ++y)
            for (int x = 0; x < Tiles::kSide; ++x)
                for (int c = 0; c < 4; ++c) out.at(f, x, y)[c] = static_cast<uint8_t>(c == 3 ? 255 : 255 * kSky[c] * (f == 1 ? 1.f : f ? .85f : .7f));
    return true;
}

void seen(const Seen& s) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_seen = s;
}

Seen seen() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_seen;
}
}  // namespace nxrt::extras::aim
