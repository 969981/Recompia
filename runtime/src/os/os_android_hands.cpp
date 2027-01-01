// SPDX-License-Identifier: GPL-3.0-or-later
#if defined(__ANDROID__) || defined(HANDS_TEST)   // tools/android/hands/hands_test.cpp
#define VK_NO_PROTOTYPES
#define XR_NO_PROTOTYPES
#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_VULKAN
#include <jni.h>
#include "os_android_hands.h"
#include <openxr/openxr_platform.h>

#include <pthread.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "nxrt/log.h"

namespace nxrt::os {
namespace {
#include "hand_shaders.inc"
constexpr const char* kTag = "xr";

struct V3 { float x = 0, y = 0, z = 0; };
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(V3 a, V3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
V3 unit(V3 a) { return a * (1 / std::max(std::sqrt(dot(a, a)), 1e-6f)); }
V3 v3(const float* p) { return {p[0], p[1], p[2]}; }
struct M3 { V3 r[3]; };   // rows
V3 operator*(const M3& m, V3 v) { return {dot(m.r[0], v), dot(m.r[1], v), dot(m.r[2], v)}; }
M3 transposed(const M3& m) { return {{{m.r[0].x, m.r[1].x, m.r[2].x}, {m.r[0].y, m.r[1].y, m.r[2].y}, {m.r[0].z, m.r[1].z, m.r[2].z}}}; }
M3 operator*(const M3& a, const M3& b) { const M3 t = transposed(b); return transposed({{a * t.r[0], a * t.r[1], a * t.r[2]}}); }
M3 turn(V3 k, float w) {   // about a unit axis
    const float c = std::cos(w), s = std::sin(w), t = 1 - c;
    return {{{c + t * k.x * k.x, t * k.x * k.y - s * k.z, t * k.x * k.z + s * k.y}, {t * k.x * k.y + s * k.z, c + t * k.y * k.y, t * k.y * k.z - s * k.x}, {t * k.x * k.z - s * k.y, t * k.y * k.z + s * k.x, c + t * k.z * k.z}}};
}
M3 of(const float q[4]) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    return {{{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)}, {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)}, {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}}};
}
XrQuaternionf quat(V3 x, V3 y, V3 z) {   // the turn that takes the axes to these
    const float w = std::sqrt(std::max(0.f, 1 + x.x + y.y + z.z)) / 2, a = std::sqrt(std::max(0.f, 1 + x.x - y.y - z.z)) / 2;
    const float b = std::sqrt(std::max(0.f, 1 - x.x + y.y - z.z)) / 2, c = std::sqrt(std::max(0.f, 1 - x.x - y.y + z.z)) / 2;
    return {std::copysign(a, y.z - z.y), std::copysign(b, z.x - x.z), std::copysign(c, x.y - y.x), w};
}

// tools/android/hands/make_hands.py writes them
struct Head {
    float turn[9], at[3], side, system[3], stick[3], press[3], lo[3], hi[3];   // turn, at: the grip pose to the hand's frame, cm; side: +1 right
    struct Move { float axis[3], angle, from[3], to[3]; } move[4];                      // the two buttons, the trigger, the grip
    uint32_t corners, solid, skin, lines, indices;
};
static_assert(sizeof(Head) == (28 + 40 + 5) * 4);
constexpr size_t kCorner = 24;
constexpr float kSkin = .28f;   // how far out the glow's skin was made

constexpr int kCards = 10;
struct alignas(16) Numbers {    // hand.glsl
    float part[7][16], grip[3][4], hi[4], lo[4], sys[4], stick[4], sun[4], tint[4], col[4], eyes[4], mouth[4], gaze[4], fc[4], fn[4], lag[4], skin[4], face[3][4], card[kCards][4][4];
};
struct Push { float vp[16], eye[4], flat[4]; };
constexpr float kFace[3] = {0, 2.86f, 1.25f}, kFaceUp[3] = {0, -.52f, .854f};

// The pictures of the art that stand in the room round one hand: hand.glsl uCard
struct Cards {
    struct Card { float mid[4], x[4], y[4], uv[4]; } card[kCards];
    struct { V3 at; float more; } reach[kCards * 4];   // corners of what is to be seen of them
    int n = 0;
};
Cards cards(const vr::HandArt& art, const xr::VoltLook& look, V3 eye, uint32_t seed, float time, float pull, float side, V3 bend) {
    using Art = vr::HandArt;
    Cards out;
    // its foot at `from` and its head at `to`, turned about that line to the eye; wide: its width by its height, as a part of the picture's own; more: glow round it, cm
    const auto put = [&](Art::Place what, int kind, V3 from, V3 to, float wide, bool other, float line, float more) {
        const auto& p = art.place[what];
        const V3 way = to - from, middle = (from + to) * .5f;
        const float len = std::sqrt(dot(way, way)), w = (p.u1 - p.u0) * Art::kSize, h = (p.v1 - p.v0) * Art::kSize, in_w = w - 2 * p.pad, in_h = h - 2 * p.pad;
        if (p.u1 <= 0 || out.n >= kCards || len < .05f || in_w < 1 || in_h < 1) return;
        const V3 u = way * (1 / len), across = cross(u, eye - middle);
        if (dot(across, across) < 1e-4f) return;
        const V3 r = unit(across) * (other ? -1.f : 1.f);
        const float texel = len / in_h;   // cm
        Cards::Card& c = out.card[out.n];
        const V3 x = r * (.5f * w * texel * wide), y = u * (.5f * h * texel);
        c = {{middle.x, middle.y, middle.z, static_cast<float>(kind)}, {x.x, x.y, x.z, line}, {y.x, y.y, y.z, 2 * p.pad * texel}, {p.u0, p.v0, p.u1, p.v1}};
        for (int i = 0; i < 4; ++i) out.reach[4 * out.n + i] = {middle + x * ((i & 1 ? 1.f : -1.f) * in_w / w) + y * ((i & 2 ? 1.f : -1.f) * in_h / h), more};
        ++out.n;
    };
    const auto noise = [&](uint32_t n) { n = (n + seed * 32u) * 2654435761u; return static_cast<float>((n ^ n >> 15) & 0xffff) / 32767.5f - 1; };
    const float awake = std::clamp((look.bolt + .3f) * 8, 0.f, 1.f), k = std::clamp(look.bolt, 0.f, 1.2f);
    const V3 up = unit({-.3f * side, 2.3f, 2.1f}), foot = V3{0, 4.6f, .9f} - up * 1.1f;
    put(Art::Crest, 0, foot, foot + up * (3.7f + .5f * awake) + bend, .92f, false, .05f, look.band + .1f);
    for (int i = 0; i < 2 && awake > 0; ++i) {
        const float d = i ? 1.f : -1.f, j = .5f * look.jag;
        const V3 at = {d * 2.75f, -.3f, -.6f}, to = unit(eye - at);
        V3 u = unit({d, -.42f + j * noise(2 * static_cast<uint32_t>(i)), .10f});
        u = unit(u + (V3{0, -.62f, -.55f} - to * .35f) * (2.4f * std::max(dot(u, to) - .5f, 0.f)));   // it bends down before it points at the eye
        put(Art::Bolt, 1, at, at + u * ((2.1f + 3.1f * k) * awake * (1 + .2f * j * noise(9 + static_cast<uint32_t>(i)))), .82f, i == 0, .10f + .13f * k, .12f);
    }
    const V3 head = {0, 4.4f, 1.6f}, right = unit(cross(V3{0, 1, .5f}, eye - head)), top = unit(cross(eye - head, right));
    const float lively = std::max(std::clamp((pull - .6f) * 2.5f, 0.f, 1.f), std::clamp(look.jag * 1.6f, 0.f, 1.f));
    for (int i = 0; i < 4 && lively > .05f; ++i) {   // sparks that fly off, two to a side
        const float t = time / 6.2831853f * 2 + .5f * static_cast<float>(i / 2) + (i & 1 ? .2f : 0.f), gone = t - std::floor(t), size = lively * 1.25f * std::sin(3.14159f * std::min(gone * 1.15f + .08f, 1.f));
        const V3 way = unit(right * ((i & 1 ? 1.f : -1.f) * (i < 2 ? .8f : 1.7f)) + top * (i < 2 ? 1.f : .55f)), at = head + way * (2.5f + 1.5f * gone);
        put(i < 2 ? Art::SparkSlim : Art::SparkWide, 3, at, at + way * size, 1, i & 1, 0, .05f);
    }
    for (int i = 0; i < 2 && look.notes > 0; ++i) {   // glad: two notes rise
        const float d = i ? 1.f : -1.f, t = std::clamp(look.notes * 1.25f - .25f * static_cast<float>(i), 0.f, 1.f), size = 1.7f * std::sin(3.14159f * std::min(t * 1.1f, 1.f));
        const V3 at = head + right * (d * (2.6f + .5f * std::sin(5 * t))) + top * (1.2f + 2.4f * t);
        put(Art::Note, 2, at, at + unit(top + right * (.25f * d)) * size, 1, false, 0, .05f);
    }
    return out;
}
}  // namespace

#define VK_FUNCTIONS(X) \
    X(GetDeviceQueue) X(CreateBuffer) X(GetBufferMemoryRequirements) X(BindBufferMemory) X(AllocateMemory) X(MapMemory) X(CreateImage) X(GetImageMemoryRequirements) \
    X(BindImageMemory) X(CreateImageView) X(CreateRenderPass) X(CreateFramebuffer) X(CreateShaderModule) X(DestroyShaderModule) X(CreateDescriptorSetLayout) X(CreatePipelineLayout) \
    X(CreateGraphicsPipelines) X(CreateDescriptorPool) X(AllocateDescriptorSets) X(UpdateDescriptorSets) X(CreateCommandPool) X(AllocateCommandBuffers) X(BeginCommandBuffer) \
    X(EndCommandBuffer) X(CmdBeginRenderPass) X(CmdEndRenderPass) X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdBindVertexBuffers) X(CmdBindIndexBuffer) X(CmdPushConstants) \
    X(CmdSetViewport) X(CmdSetScissor) X(CmdDrawIndexed) X(CmdDraw) X(CreateFence) X(ResetFences) X(WaitForFences) X(QueueSubmit) X(CreateQueryPool) X(CmdResetQueryPool) \
    X(CmdWriteTimestamp) X(GetQueryPoolResults) X(CmdPipelineBarrier) X(CmdCopyBufferToImage) X(CreateSampler)

struct HandModel::Vk {
#define X(f) PFN_vk##f f = nullptr;
    VK_FUNCTIONS(X)
#undef X
    PFN_xrAcquireSwapchainImage acquire = nullptr;
    PFN_xrWaitSwapchainImage wait = nullptr;
    PFN_xrReleaseSwapchainImage release = nullptr;
    VkDevice dev = VK_NULL_HANDLE;
    VkQueue queue[2] = {};          // the session's, our own if there is one
    std::mutex* gate = nullptr;     // of the session's
    VkPhysicalDeviceMemoryProperties memory{};
    XrSwapchain chain = XR_NULL_HANDLE;
    std::vector<VkFramebuffer> frame;
    VkRenderPass pass = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    enum Pipe { Skin, Solid, Ink, Lines, CardBack, CardFront, Tile, kPipes };
    VkPipeline pipe[kPipes] = {};
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkBuffer mesh = VK_NULL_HANDLE, numbers = VK_NULL_HANDLE;
    uint8_t* mapped = nullptr;      // of numbers
    uint32_t stride = 0;            // from one hand's to the other's
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkQueryPool times = VK_NULL_HANDLE;
    double tick_ms = 0, cost_sum = 0, cost_most = 0, busy_ms = 0;
    int costs = 0, late = 0, frames = 0;
    Head head[2]{};
    vr::HandArt art;                // where its parts are; the pixels are in the texture
    VkDeviceSize corners[2] = {}, indices[2] = {};
    int density = 1400;
    bool pending = false;           // a picture is on its way; until layers has seen its end, these are the worker's: job, look, still, next, cmd, busy
    std::atomic<bool> broken{false};
    std::thread worker;
    bool threaded = false;          // this picture is the worker's
    std::mutex mu;
    std::condition_variable cv;
    bool asked = false, done = false, quit = false;   // under mu
    HandsIn job;
    xr::VoltLook look[2];
    xr::Loose still[2];
    double busy = 0, waited_ms = 0;
    bool acquired = false;          // the image `got`, not drawn into yet
    uint32_t got = 0;
    void begin();
    void work();
    ~Vk();
    struct Shown {
        int n = 0;
        XrRect2Di beam[2], ring[2];   // no width: none
        struct One { int hand; V3 at, axis[3]; XrCompositionLayerQuad quad; } one[kQuads];   // at, axis: in the grip pose, metres
    } next, shown;
    xr::Loose loose[2];
    double loose_at = 0;
    bool here[2] = {};              // now
    float at[2][3] = {}, q[2][4] = {};
    std::chrono::steady_clock::time_point begun;
    struct Drawn { double at = -1; bool on[2] = {}; V3 eye[2][2]; float number[2][xr::VoltLook::kNumbers + 23] = {}; } drawn;   // what the last picture was made of; eye: in the grip pose
    bool stale(const HandsIn& in);

    // The four pictures in one image: hands below each other, the two eyes side by side, each only as large as it needs.
    VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_4_BIT;
    static constexpr int kTileW = 720, kTileH = 1024, kBeamW = 512, kBeamH = 48, kRing = 160, kW = 2 * kTileW, kH = 2 * kTileH + kRing + 4;   // below them a row of the beams and rings

    uint32_t type_of(uint32_t bits, VkMemoryPropertyFlags want) const {
        for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
            if (bits >> i & 1 && (memory.memoryTypes[i].propertyFlags & want) == want) return i;
        return UINT32_MAX;
    }
    bool take(const VkMemoryRequirements& r, VkMemoryPropertyFlags want, VkMemoryPropertyFlags else_, VkDeviceMemory& out) const {
        uint32_t t = type_of(r.memoryTypeBits, want);
        if (t == UINT32_MAX) t = type_of(r.memoryTypeBits, else_);
        const VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, r.size, t};
        return t != UINT32_MAX && AllocateMemory(dev, &ai, nullptr, &out) == VK_SUCCESS;
    }
    bool buffer(VkDeviceSize size, VkBufferUsageFlags use, VkBuffer& b, uint8_t*& at) const {
        const VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, size, use, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr};
        if (CreateBuffer(dev, &ci, nullptr, &b) != VK_SUCCESS) return false;
        VkMemoryRequirements r;
        GetBufferMemoryRequirements(dev, b, &r);
        VkDeviceMemory m;
        constexpr VkMemoryPropertyFlags host = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        void* p = nullptr;
        if (!take(r, host | VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, host, m) || BindBufferMemory(dev, b, m, 0) != VK_SUCCESS || MapMemory(dev, m, 0, VK_WHOLE_SIZE, 0, &p) != VK_SUCCESS) return false;
        at = static_cast<uint8_t*>(p);
        return true;
    }
    bool view(VkImage i, VkFormat f, VkImageAspectFlags a, VkImageView& v) const {
        const VkImageViewCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, nullptr, 0, i, VK_IMAGE_VIEW_TYPE_2D, f, {}, {a, 0, 1, 0, 1}};
        return CreateImageView(dev, &ci, nullptr, &v) == VK_SUCCESS;
    }
    bool target(VkFormat f, VkImageUsageFlags use, VkImageAspectFlags a, VkImageView& v) const {   // lives in the tiles only
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType = VK_IMAGE_TYPE_2D, ci.format = f, ci.extent = {kW, kH, 1}, ci.mipLevels = ci.arrayLayers = 1, ci.samples = samples;
        ci.usage = use | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
        VkImage i;
        if (CreateImage(dev, &ci, nullptr, &i) != VK_SUCCESS) return false;
        VkMemoryRequirements r;
        GetImageMemoryRequirements(dev, i, &r);
        VkDeviceMemory m;
        return take(r, VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, m) && BindImageMemory(dev, i, m, 0) == VK_SUCCESS && view(i, f, a, v);
    }
    bool pipelines();
    bool texture(const std::vector<uint8_t>& rgba, VkImageView& v);
    void record(VkCommandBuffer c, uint32_t image, const HandsIn& in);
};

HandModel::HandModel() = default;
HandModel::~HandModel() = default;

#define VK_TRY(x) do { if (const VkResult r_ = (x); r_ != VK_SUCCESS) { NXLOG_W(kTag, "the hands: %s = %d", #x, static_cast<int>(r_)); return false; } } while (0)
#define HAND_TRY(x) do { if (!(x)) { NXLOG_W(kTag, "the hands: no %s", #x); return false; } } while (0)

bool HandModel::open(PFN_vkGetInstanceProcAddr vk, VkInstance vi, VkPhysicalDevice gpu, VkDevice dev, PFN_xrGetInstanceProcAddr gipa, XrInstance inst, XrSession ses, const void* mesh, size_t size, const vr::HandArt& art, int density, int samples, bool own_queue) {
    d = std::make_unique<Vk>();
    Vk& v = *d;
    v.dev = dev, v.density = density, v.samples = samples > 2 ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_2_BIT;
    const auto get = reinterpret_cast<PFN_vkGetDeviceProcAddr>(vk(vi, "vkGetDeviceProcAddr"));
    const auto properties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(vk(vi, "vkGetPhysicalDeviceProperties"));
    const auto memory = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(vk(vi, "vkGetPhysicalDeviceMemoryProperties"));
    HAND_TRY(get && properties && memory);
#define X(f) v.f = reinterpret_cast<PFN_vk##f>(get(dev, "vk" #f)); HAND_TRY(v.f);
    VK_FUNCTIONS(X)
#undef X
    VkPhysicalDeviceProperties is;
    properties(gpu, &is), memory(gpu, &v.memory);
    v.tick_ms = static_cast<double>(is.limits.timestampPeriod) * 1e-6;
    v.GetDeviceQueue(dev, 0, 0, &v.queue[0]);   // the headset's own: under session_queue only
    if (own_queue) v.GetDeviceQueue(dev, 0, 1, &v.queue[1]);
    v.gate = &session_queue;

    // the mesh: the file as it is, each hand's corners and indices where they lie in it
    const auto* const file = static_cast<const uint8_t*>(mesh);
    HAND_TRY(size > 4 && !std::memcmp(file, "HND1", 4));
    size_t at = 4;
    for (int h = 0; h < 2; ++h) {
        HAND_TRY(size - at >= sizeof(Head));
        std::memcpy(&v.head[h], file + at, sizeof(Head));
        at += sizeof(Head);
        const Head& q = v.head[h];
        HAND_TRY(q.corners < 65536 && q.indices < 1'000'000 && uint64_t{q.solid} + q.skin + q.lines <= q.indices && size - at >= q.corners * kCorner + q.indices * size_t{2});
        v.corners[h] = at, at += q.corners * kCorner;
        v.indices[h] = at, at += q.indices * size_t{2};
        for (size_t i = 0; i < q.indices; ++i) {
            uint16_t c;
            std::memcpy(&c, file + v.indices[h] + 2 * i, 2);
            HAND_TRY(c < q.corners);
        }
    }
    uint8_t* to = nullptr;
    HAND_TRY(v.buffer(size, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT, v.mesh, to));
    std::memcpy(to, file, size);
    const auto align = static_cast<uint32_t>(std::max<VkDeviceSize>(is.limits.minUniformBufferOffsetAlignment, 16));
    v.stride = (static_cast<uint32_t>(sizeof(Numbers)) + align - 1) / align * align;
    HAND_TRY(v.buffer(2 * VkDeviceSize{v.stride}, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, v.numbers, v.mapped));

    // the pictures
    PFN_xrCreateSwapchain make = nullptr;
    PFN_xrEnumerateSwapchainFormats formats = nullptr;
    PFN_xrEnumerateSwapchainImages images = nullptr;
    gipa(inst, "xrCreateSwapchain", reinterpret_cast<PFN_xrVoidFunction*>(&make));
    gipa(inst, "xrEnumerateSwapchainFormats", reinterpret_cast<PFN_xrVoidFunction*>(&formats));
    gipa(inst, "xrEnumerateSwapchainImages", reinterpret_cast<PFN_xrVoidFunction*>(&images));
    gipa(inst, "xrAcquireSwapchainImage", reinterpret_cast<PFN_xrVoidFunction*>(&v.acquire));
    gipa(inst, "xrWaitSwapchainImage", reinterpret_cast<PFN_xrVoidFunction*>(&v.wait));
    gipa(inst, "xrReleaseSwapchainImage", reinterpret_cast<PFN_xrVoidFunction*>(&v.release));
    HAND_TRY(make && formats && images && v.acquire && v.wait && v.release);
    constexpr VkFormat kColour = VK_FORMAT_R8G8B8A8_SRGB;
    const auto can = reinterpret_cast<PFN_vkGetPhysicalDeviceFormatProperties>(vk(vi, "vkGetPhysicalDeviceFormatProperties"));
    HAND_TRY(can);
    VkFormatProperties fp;
    can(gpu, VK_FORMAT_D24_UNORM_S8_UINT, &fp);
    const VkFormat kDepth = fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT ? VK_FORMAT_D24_UNORM_S8_UINT : VK_FORMAT_D32_SFLOAT_S8_UINT;
    uint32_t n = 0;
    formats(ses, 0, &n, nullptr);
    std::vector<int64_t> have(n);
    formats(ses, n, &n, have.data());
    HAND_TRY(std::count(have.begin(), have.end(), int64_t{kColour}));
    XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
    ci.format = kColour, ci.sampleCount = 1, ci.width = Vk::kW, ci.height = Vk::kH, ci.faceCount = ci.arraySize = ci.mipCount = 1;
    HAND_TRY(XR_SUCCEEDED(make(ses, &ci, &v.chain)));
    HAND_TRY(XR_SUCCEEDED(images(v.chain, 0, &n, nullptr)));
    std::vector<XrSwapchainImageVulkan2KHR> image(n, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
    HAND_TRY(XR_SUCCEEDED(images(v.chain, n, &n, reinterpret_cast<XrSwapchainImageBaseHeader*>(image.data()))));

    const VkAttachmentDescription parts[3] = {
        {0, kColour, v.samples, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
        {0, kDepth, v.samples, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL},
        {0, kColour, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE, VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}};
    const VkAttachmentReference colour{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}, depth{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}, single{2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    const VkSubpassDescription sub{0, VK_PIPELINE_BIND_POINT_GRAPHICS, 0, nullptr, 1, &colour, &single, &depth, 0, nullptr};
    constexpr VkPipelineStageFlags stages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    constexpr VkAccessFlags writes = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    const VkSubpassDependency before{VK_SUBPASS_EXTERNAL, 0, stages, stages, writes, writes | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT, 0};
    const VkRenderPassCreateInfo pi{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, nullptr, 0, 3, parts, 1, &sub, 1, &before};
    VK_TRY(v.CreateRenderPass(dev, &pi, nullptr, &v.pass));
    VkImageView many, deep;
    HAND_TRY(v.target(kColour, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_ASPECT_COLOR_BIT, many));
    HAND_TRY(v.target(kDepth, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, deep));
    v.frame.resize(n);
    for (uint32_t i = 0; i < n; ++i) {
        VkImageView one;
        HAND_TRY(v.view(image[i].image, kColour, VK_IMAGE_ASPECT_COLOR_BIT, one));
        const VkImageView all[3] = {many, deep, one};
        const VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, nullptr, 0, v.pass, 3, all, Vk::kW, Vk::kH, 1};
        VK_TRY(v.CreateFramebuffer(dev, &fi, nullptr, &v.frame[i]));
    }

    const VkDescriptorSetLayoutBinding bind[2] = {{0, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}, {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr}};
    const VkDescriptorSetLayoutCreateInfo si{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 2, bind};
    VkDescriptorSetLayout set;
    VK_TRY(v.CreateDescriptorSetLayout(dev, &si, nullptr, &set));
    const VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
    const VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO, nullptr, 0, 1, &set, 1, &push};
    VK_TRY(v.CreatePipelineLayout(dev, &li, nullptr, &v.layout));
    const VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1}};
    const VkDescriptorPoolCreateInfo di{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO, nullptr, 0, 1, 2, ps};
    VkDescriptorPool pool;
    VK_TRY(v.CreateDescriptorPool(dev, &di, nullptr, &pool));
    const VkDescriptorSetAllocateInfo sa{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, pool, 1, &set};
    VK_TRY(v.AllocateDescriptorSets(dev, &sa, &v.set));
    const VkDescriptorBufferInfo bi{v.numbers, 0, sizeof(Numbers)};
    if (!v.pipelines()) return false;

    const VkCommandPoolCreateInfo pc{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, 0};
    VkCommandPool cp;
    VK_TRY(v.CreateCommandPool(dev, &pc, nullptr, &cp));
    const VkCommandBufferAllocateInfo ca{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, cp, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    VK_TRY(v.AllocateCommandBuffers(dev, &ca, &v.cmd));
    const VkFenceCreateInfo fc{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr, 0};
    VK_TRY(v.CreateFence(dev, &fc, nullptr, &v.fence));
    VkDescriptorImageInfo ii{VK_NULL_HANDLE, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    HAND_TRY(v.texture(art.rgba, ii.imageView));
    std::copy(art.skin, art.skin + 3, v.art.skin), std::copy(std::begin(art.place), std::end(art.place), v.art.place);
    VkSamplerCreateInfo sm{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    sm.magFilter = sm.minFilter = VK_FILTER_LINEAR, sm.addressModeU = sm.addressModeV = sm.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    VK_TRY(v.CreateSampler(dev, &sm, nullptr, &ii.sampler));
    const VkWriteDescriptorSet w[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, v.set, 0, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, nullptr, &bi, nullptr},
                                       {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, v.set, 1, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &ii, nullptr, nullptr}};
    v.UpdateDescriptorSets(dev, 2, w, 0, nullptr);
    const VkQueryPoolCreateInfo qc{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, nullptr, 0, VK_QUERY_TYPE_TIMESTAMP, 2, 0};
    VK_TRY(v.CreateQueryPool(dev, &qc, nullptr, &v.times));
    NXLOG_I(kTag, "the hands: %u and %u triangles, %d pixels a unit, %d samples, %u pictures, %s", (v.head[0].solid + v.head[0].skin) / 3, (v.head[1].solid + v.head[1].skin) / 3, density, static_cast<int>(v.samples), n, own_queue ? "with a queue of their own" : "on the session's queue");
    v.worker = std::thread([&v] { v.work(); });
    return true;
}

// The art as a texture; waits until the GPU has it.
bool HandModel::Vk::texture(const std::vector<uint8_t>& rgba, VkImageView& v) {
    constexpr uint32_t size = vr::HandArt::kSize;
    HAND_TRY(rgba.size() == size_t{4} * size * size);
    VkBuffer b;
    uint8_t* to = nullptr;
    HAND_TRY(buffer(rgba.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, b, to));   // 1 MB, kept
    std::memcpy(to, rgba.data(), rgba.size());
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D, ci.format = VK_FORMAT_R8G8B8A8_UNORM, ci.extent = {size, size, 1}, ci.mipLevels = ci.arrayLayers = 1, ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    VkImage i;
    VK_TRY(CreateImage(dev, &ci, nullptr, &i));
    VkMemoryRequirements r;
    GetImageMemoryRequirements(dev, i, &r);
    VkDeviceMemory m;
    HAND_TRY(take(r, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, m) && BindImageMemory(dev, i, m, 0) == VK_SUCCESS && view(i, ci.format, VK_IMAGE_ASPECT_COLOR_BIT, v));
    const VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
    VK_TRY(BeginCommandBuffer(cmd, &bi));
    VkImageMemoryBarrier is{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0, VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, i, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &is);
    const VkBufferImageCopy all{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {}, {size, size, 1}};
    CmdCopyBufferToImage(cmd, b, i, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &all);
    is.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT, is.dstAccessMask = VK_ACCESS_SHADER_READ_BIT, is.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, is.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    CmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &is);
    VK_TRY(EndCommandBuffer(cmd));
    const VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 0, nullptr, nullptr, 1, &cmd, 0, nullptr};
    {
        std::unique_lock<std::mutex> lk(*gate, std::defer_lock);
        if (!queue[1]) lk.lock();
        VK_TRY(QueueSubmit(queue[queue[1] != VK_NULL_HANDLE], 1, &si, fence));
    }
    VK_TRY(WaitForFences(dev, 1, &fence, VK_TRUE, 2'000'000'000));
    return true;
}

bool HandModel::Vk::pipelines() {
    const auto module = [&](const uint32_t* code, size_t size) {
        const VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, nullptr, 0, size, code};
        VkShaderModule m = VK_NULL_HANDLE;
        CreateShaderModule(dev, &ci, nullptr, &m);
        return m;
    };
    const VkShaderModule hand_v = module(k_hand_vert, sizeof k_hand_vert), card_v = module(k_card_vert, sizeof k_card_vert), card_f = module(k_card_frag, sizeof k_card_frag), hand_f = module(k_hand_frag, sizeof k_hand_frag), flat_f = module(k_flat_frag, sizeof k_flat_frag), tile_v = module(k_tile_vert, sizeof k_tile_vert), tile_f = module(k_tile_frag, sizeof k_tile_frag);
    const VkVertexInputBindingDescription b{0, kCorner, VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription a[3] = {{0, 0, VK_FORMAT_R16G16B16A16_SNORM, 0}, {1, 0, VK_FORMAT_R16G16B16A16_SNORM, 8}, {2, 0, VK_FORMAT_R16G16B16A16_SNORM, 16}};
    const VkPipelineVertexInputStateCreateInfo corners{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO, nullptr, 0, 1, &b, 3, a}, none{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    const VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO, nullptr, 0, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, VK_FALSE};
    const VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, nullptr, 0, 1, nullptr, 1, nullptr};
    const VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, nullptr, 0, samples, VK_FALSE, 0, nullptr, VK_FALSE, VK_FALSE};
    VkPipelineColorBlendAttachmentState over{};
    over.colorWriteMask = 15;   // every part covers what it lies on; the whole is blended by the headset
    VkPipelineColorBlendAttachmentState soft = over;   // the cards have edges of their own
    soft.blendEnable = VK_TRUE, soft.srcColorBlendFactor = soft.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE, soft.dstColorBlendFactor = soft.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    const VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, nullptr, 0, VK_FALSE, VK_LOGIC_OP_COPY, 1, &over, {}}, cb_soft{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, nullptr, 0, VK_FALSE, VK_LOGIC_OP_COPY, 1, &soft, {}};
    const VkDynamicState dyn[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    const VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO, nullptr, 0, 2, dyn};
    VkPipelineShaderStageCreateInfo stage[kPipes][2];
    VkPipelineRasterizationStateCreateInfo rs[kPipes];
    VkPipelineDepthStencilStateCreateInfo ds[kPipes];
    VkGraphicsPipelineCreateInfo gi[kPipes];
    for (int i = 0; i < kPipes; ++i) {
        const bool card = i == CardBack || i == CardFront, tile = i == Tile, deep = i != Skin && i != CardBack && !tile;
        stage[i][0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, tile ? tile_v : card ? card_v : hand_v, "main", nullptr};
        stage[i][1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, tile ? tile_f : card ? card_f : i == Solid ? hand_f : flat_f, "main", nullptr};
        rs[i] = {VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs[i].cullMode = static_cast<VkCullModeFlags>(i == Skin || i == Solid ? VK_CULL_MODE_BACK_BIT : i == Ink ? VK_CULL_MODE_FRONT_BIT : VK_CULL_MODE_NONE);
        rs[i].frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE, rs[i].lineWidth = 1;   // with the viewport's height below 0, as in GL
        ds[i] = {VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        ds[i].depthTestEnable = deep, ds[i].depthWriteEnable = i == Solid || i == Ink, ds[i].depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        // the machine marks its pixels, and the cards come back on those alone: else their rim would cut the glow where they leave it
        ds[i].stencilTestEnable = deep;
        ds[i].front = ds[i].back = {VK_STENCIL_OP_KEEP, i == CardFront ? VK_STENCIL_OP_KEEP : VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_KEEP, i == CardFront ? VK_COMPARE_OP_EQUAL : VK_COMPARE_OP_ALWAYS, 1, 1, 1};
        gi[i] = {VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        gi[i].stageCount = 2, gi[i].pStages = stage[i], gi[i].pVertexInputState = card || tile ? &none : &corners, gi[i].pInputAssemblyState = &ia, gi[i].pViewportState = &vp, gi[i].pRasterizationState = &rs[i];
        gi[i].pMultisampleState = &ms, gi[i].pDepthStencilState = &ds[i], gi[i].pColorBlendState = card ? &cb_soft : &cb, gi[i].pDynamicState = &dy, gi[i].layout = layout, gi[i].renderPass = pass;
    }
    VK_TRY(CreateGraphicsPipelines(dev, VK_NULL_HANDLE, kPipes, gi, nullptr, pipe));
    for (const VkShaderModule m : {hand_v, card_v, card_f, hand_f, flat_f, tile_v, tile_f}) DestroyShaderModule(dev, m, nullptr);
    return true;
}

void HandModel::Vk::record(VkCommandBuffer c, uint32_t image, const HandsIn& in) {
    struct View { int hand; Push push; VkRect2D area; float line; };
    View views[kQuads];
    Cards card[2];
    int count = 0;
    uint32_t down = 0, wide = 1;
    next.n = 0;
    for (int h = 0; h < 2; ++h) {
        const HandsIn::Hand& is = in.hand[h];
        if (!is.on || !is.look || is.lit <= 0) continue;
        const Head& q = head[h];
        const xr::VoltLook& look = *is.look;
        const M3 grip = {{v3(q.turn), v3(q.turn + 3), v3(q.turn + 6)}}, back = transposed(grip), out = of(is.q) * back, into = transposed(out);   // out: the hand's frame in the room
        const V3 at = v3(is.at) + of(is.q) * v3(q.at) * .01f;
        const V3 eye[2] = {into * (v3(in.eye[0]) - at) * 100, into * (v3(in.eye[1]) - at) * 100}, between = (eye[0] + eye[1]) * .5f;
        card[h] = cards(art, look, between, is.seed, is.time, is.trigger, q.side, v3(still[h].bend));

        Numbers& n = *reinterpret_cast<Numbers*>(mapped + static_cast<size_t>(h) * stride);
        std::memset(n.part, 0, sizeof n.part);
        const auto put = [&](int i, const M3& m, V3 t) {
            const float a[16] = {m.r[0].x, m.r[1].x, m.r[2].x, 0, m.r[0].y, m.r[1].y, m.r[2].y, 0, m.r[0].z, m.r[1].z, m.r[2].z, 0, t.x, t.y, t.z, 1};
            std::memcpy(n.part[i], a, sizeof a);
        };
        for (int i = 0; i < 7; ++i) put(i, {{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}}, {});
        constexpr int kPart[4] = {1, 2, 4, 5};
        const float far[4] = {is.upper, is.lower, is.trigger, is.grip};
        for (int i = 0; i < 4; ++i) {
            const Head::Move& m = q.move[i];
            const M3 r = turn(v3(m.axis), m.angle * far[i]);
            put(kPart[i], r, v3(m.from) + (v3(m.to) - v3(m.from)) * far[i] - r * v3(m.from));
        }
        const M3 r = turn({0, 1, 0}, .349f * is.stick[0]) * turn({1, 0, 0}, -.349f * is.stick[1]);
        put(3, r, v3(q.stick) - r * v3(q.stick) + v3(q.press) * is.press);
        const auto four = [](float (&to)[4], V3 a, float w) { to[0] = a.x, to[1] = a.y, to[2] = a.z, to[3] = w; };
        for (int i = 0; i < 3; ++i) four(n.grip[i], back.r[i], q.at[i]);
        four(n.hi, v3(q.move[0].from), is.upper), four(n.lo, v3(q.move[1].from), is.lower), four(n.sys, v3(q.system), is.system), four(n.stick, v3(q.stick), is.press);
        four(n.sun, unit(into * v3(in.sun)), in.soft), four(n.tint, v3(in.tint), is.lit), four(n.col, v3(look.col), q.side);
        four(n.eyes, v3(look.eyes), 0), four(n.mouth, {look.meter[0], look.meter[1], std::clamp(look.glint, 0.f, 1.f)}, is.trigger), four(n.gaze, {look.gaze[0], look.gaze[1], is.grip}, is.time);
        four(n.fc, v3(kFace), 1.24f), four(n.fn, unit(v3(kFaceUp)), 0), four(n.skin, v3(art.skin), 0), four(n.lag, v3(still[h].lag), 0);
        for (int i = 0; i < 3; ++i) std::memcpy(n.face[i], &art.place[i].u0, sizeof n.face[i]);
        static_assert(sizeof(Cards::card) == sizeof(Numbers::card) && vr::HandArt::Eye == 0 && vr::HandArt::Mouth == 1 && vr::HandArt::Bar == 2);
        std::memcpy(n.card, card[h].card, static_cast<size_t>(card[h].n) * sizeof n.card[0]);

        uint32_t x = 0, tall = 0;
        for (int e = 0; e < 2; ++e) {
            // The picture lies in the hand's middle along the hand's length, turned about it to the eye: so no part of the hand is far before or behind it (1.2 cm rms;
            // 3.8 if it faced the eye), and it stays right while the hand turns. At most 60 degrees oblique. A point p is seen where the ray to it meets it
            const V3 mid = {0, -1, -1}, along = unit({-.117f * q.side, .89f, .44f}), to_eye = eye[e] - mid;
            const float dist = std::sqrt(dot(to_eye, to_eye));
            if (dist < 12) continue;   // cm: at the face itself
            const V3 u = to_eye * (1 / dist);
            const float s = std::clamp(dot(u, along), -.999f, .999f), more_than = std::max(std::asin(std::fabs(s)) - 1.05f, 0.f);
            const V3 f = unit(u - along * s) * std::cos(more_than) + along * std::copysign(std::sin(more_than), s), rt = unit(cross(along, f)), up = cross(f, rt);
            const float away = dot(to_eye, f);
            const V3 foot = eye[e] - f * away;   // of the eye on the picture's plane
            float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
            const auto meet = [&](V3 p, float more) {
                const V3 to = p - eye[e];
                const float z = std::max(-dot(to, f), 3.f), k = away / z, s[2] = {dot(to, rt) * k, dot(to, up) * k};
                for (int i = 0; i < 2; ++i) lo[i] = std::min(lo[i], s[i] - more * k), hi[i] = std::max(hi[i], s[i] + more * k);
            };
            for (int i = 0; i < 8; ++i) meet({i & 1 ? q.hi[0] : q.lo[0], i & 2 ? q.hi[1] : q.lo[1], i & 4 ? q.hi[2] : q.lo[2]}, .7f);
            for (int i = 0; i < 4 * card[h].n; ++i) meet(card[h].reach[i].at, card[h].reach[i].more);
            const float fine = static_cast<float>(density) * (in.test & 4 ? .71f : 1.f) / dist;
            const float w = hi[0] - lo[0], t = hi[1] - lo[1], px = std::min(fine, (kTileW - 4) / w), py = std::min(fine * std::sqrt(1 - dot(u, up) * dot(u, up)), (kTileH - 4) / t);   // pixels a cm, as the eye sees them
            const uint32_t pw = static_cast<uint32_t>(std::clamp(w * px, 8.f, kTileW - 4.f)), ph = static_cast<uint32_t>(std::clamp(t * py, 8.f, kTileH - 4.f));
            View& v = views[count++];
            v.hand = h, v.area = {{static_cast<int32_t>(x) + 2, static_cast<int32_t>(down) + 2}, {pw, ph}};
            x += pw + 4, tall = std::max(tall, ph + 4);
            v.line = std::max(.05f, 1.15f / px);
            const float cx = (lo[0] + hi[0]) / 2, cy = (lo[1] + hi[1]) / 2, zn = std::max(away - 16, 2.f), zf = away + 16;
            const V3 r0 = (rt * away + f * cx) * (2 / w), r1 = (up * away + f * cy) * (2 / t), r3 = f * -1;
            const float a = zf / (zf - zn);
            const V3 r2 = r3 * a, row[4] = {r0, r1, r2, r3};
            const float last[4] = {-dot(r0, eye[e]), -dot(r1, eye[e]), -dot(r2, eye[e]) - a * zn, -dot(r3, eye[e])};
            for (int i = 0; i < 4; ++i) v.push.vp[i] = row[i].x, v.push.vp[4 + i] = row[i].y, v.push.vp[8 + i] = row[i].z, v.push.vp[12 + i] = last[i];
            four(v.push.eye, eye[e], 0);
            next.one[next.n++] = {h, (v3(q.at) + back * (foot + rt * cx + up * cy)) * .01f, {back * rt, back * up, back * f}, {XR_TYPE_COMPOSITION_LAYER_QUAD, nullptr, XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT, XR_NULL_HANDLE, e ? XR_EYE_VISIBILITY_RIGHT : XR_EYE_VISIBILITY_LEFT,
                                   {chain, {{v.area.offset.x, v.area.offset.y}, {static_cast<int32_t>(pw), static_cast<int32_t>(ph)}}, 0}, {}, {w * .01f, t * .01f}}};
        }
        down += tall, wide = std::max(wide, x);
    }

    bool beams = false;
    for (int h = 0; h < 2; ++h) {
        const bool some = in.hand[h].on && in.hand[h].beam.much > 0;
        const auto x = static_cast<int32_t>(h * (kBeamW + kRing + 8)), y = static_cast<int32_t>(down);
        next.beam[h] = {{x + 2, y + 2}, {some ? kBeamW : 0, kBeamH}}, next.ring[h] = {{x + kBeamW + 6, y + 2}, {some ? kRing : 0, kRing}};
        if (some) beams = true, wide = std::max(wide, static_cast<uint32_t>(x + kBeamW + kRing + 8));
    }
    if (beams) down += kRing + 4;

    const VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
    BeginCommandBuffer(c, &bi);
    CmdResetQueryPool(c, times, 0, 2);
    CmdWriteTimestamp(c, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, times, 0);
    VkClearValue clear[2]{};
    clear[1].depthStencil = {1, 0};
    const VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, nullptr, pass, frame[image], {{0, 0}, {std::min<uint32_t>(wide, kW), std::clamp<uint32_t>(down, 1, kH)}}, 2, clear};
    CmdBeginRenderPass(c, &rb, VK_SUBPASS_CONTENTS_INLINE);
    int bound = -1;
    for (int i = 0; i < count; ++i) {
        View& v = views[i];
        const Head& q = head[v.hand];
        const xr::VoltLook& look = *in.hand[v.hand].look;
        const auto ax = static_cast<float>(v.area.offset.x), ay = static_cast<float>(v.area.offset.y), aw = static_cast<float>(v.area.extent.width), ah = static_cast<float>(v.area.extent.height);
        const VkViewport vp{ax, ay + ah, aw, -ah, 0, 1};
        CmdSetViewport(c, 0, 1, &vp);
        CmdSetScissor(c, 0, 1, &v.area);
        if (bound != v.hand) {
            bound = v.hand;
            const uint32_t offset = static_cast<uint32_t>(v.hand) * stride;
            CmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 1, &offset);
            CmdBindVertexBuffers(c, 0, 1, &mesh, &corners[v.hand]);
            CmdBindIndexBuffer(c, mesh, indices[v.hand], VK_INDEX_TYPE_UINT16);
        }
        const auto use = [&](Pipe p, V3 colour, float grow, float breath) {
            CmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe[p]);
            v.push.eye[3] = grow, v.push.flat[0] = colour.x, v.push.flat[1] = colour.y, v.push.flat[2] = colour.z, v.push.flat[3] = breath;
            CmdPushConstants(c, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push), &v.push);
        };
        const V3 col = v3(look.col), white = {1, 1, 1}, ink = {.085f, .055f, .06f}, pale = col * .55f + white * .45f, body = col * .86f + white * .14f, dark = {col.x * .42f, col.y * .48f, col.z * .55f};
        const auto stand = [&](Pipe p, int layer, V3 colour, float grow) { if (card[v.hand].n) use(p, colour, grow, static_cast<float>(layer)), CmdDraw(c, static_cast<uint32_t>(6 * card[v.hand].n), 1, 0, 0); };
        // the glow without depth, each layer over the last, so it is one shape round the machine and its cards, and the machine always lies on it cleanly
        if (const float b = look.band; b > .02f && !(in.test & 2)) {
            const auto skin = [&](float g, V3 colour) { use(Skin, colour, g - kSkin, look.wave * g), CmdDrawIndexed(c, q.skin, 1, q.solid, 0, 0); };
            skin(b + .07f, dark), stand(CardBack, 0, dark, b + .07f), skin(b, body), stand(CardBack, 1, body, b), skin(b * .5f, pale), stand(CardBack, 2, pale, b * .5f);
        }
        use(Solid, white, 0, 0), CmdDrawIndexed(c, q.solid, 1, 0, 0, 0);
        if (!(in.test & 1)) use(Ink, ink, v.line, 0), CmdDrawIndexed(c, q.solid, 1, 0, 0, 0);
        use(Lines, ink, v.line * 1.1f, -1), CmdDrawIndexed(c, q.lines, 1, q.solid + q.skin, 0, 0);
        stand(CardFront, 3, white, 0);   // what of the cards is before the machine
    }
    for (int h = 0; h < 2 && beams; ++h)
        for (int ring = 0; ring < 2; ++ring) {
            const XrRect2Di& r = ring ? next.ring[h] : next.beam[h];
            if (r.extent.width <= 0) continue;
            const VkRect2D area{{r.offset.x, r.offset.y}, {static_cast<uint32_t>(r.extent.width), static_cast<uint32_t>(r.extent.height)}};
            const VkViewport vp{static_cast<float>(r.offset.x), static_cast<float>(r.offset.y + r.extent.height), static_cast<float>(r.extent.width), -static_cast<float>(r.extent.height), 0, 1};
            const HandsIn::Hand::Beam& b = in.hand[h].beam;
            const uint32_t offset = static_cast<uint32_t>(h) * stride;
            Push p{};
            p.vp[0] = b.waves, p.eye[0] = static_cast<float>(ring), p.eye[1] = b.pull, p.eye[2] = b.drop, p.eye[3] = b.refused;
            std::copy(b.col, b.col + 3, p.flat), p.flat[3] = b.much;
            CmdSetViewport(c, 0, 1, &vp), CmdSetScissor(c, 0, 1, &area);
            CmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &set, 1, &offset);
            CmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe[Tile]);
            CmdPushConstants(c, layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push), &p);
            CmdDraw(c, 3, 1, 0, 0);
        }
    CmdEndRenderPass(c);
    CmdWriteTimestamp(c, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, times, 1);
}

bool HandModel::works() const { return d && !d->broken; }

// Does the last picture still show the hands as they are? It moves with the hand, so only what the eyes see of the hand counts, not where it is.
bool HandModel::Vk::stale(const HandsIn& in) {
    Drawn is;
    is.at = in.now;
    float turned = 0, nearer = 0;
    bool other = false;
    for (int h = 0; h < 2; ++h) {
        const HandsIn::Hand& o = in.hand[h];
        if ((is.on[h] = o.on && o.look && o.lit > 0) != drawn.on[h]) other = true;
        if (!is.on[h]) continue;
        const M3 into = transposed(of(o.q));
        for (int e = 0; e < 2; ++e) {
            is.eye[h][e] = into * (v3(in.eye[e]) - v3(o.at));
            const V3 a = is.eye[h][e], b = drawn.eye[h][e];
            const float la = std::sqrt(dot(a, a)), lb = std::sqrt(dot(b, b));
            const V3 off = unit(a) - unit(b);
            turned = std::max(turned, std::sqrt(dot(off, off))), nearer = std::max(nearer, std::fabs(la - lb) / std::max(lb, .05f));
        }
        std::memcpy(is.number[h], o.look, sizeof *o.look);
        for (int i = 0; i < 2; ++i) is.number[h][xr::VoltLook::kGaze + i] *= .15f;   // a look aside moves the iris by a millimetre only
        const float *b = loose[h].bend, *l = loose[h].lag;
        constexpr float k = .083f;   // 1.2 mm of these are a change
        const float keys[] = {o.stick[0], o.stick[1], o.trigger, o.grip, o.upper, o.lower, o.system, o.press, o.lit, static_cast<float>(o.seed), k * b[0], k * b[1], k * b[2], k * l[0], k * l[1], k * l[2],
            o.beam.col[0], o.beam.col[1], o.beam.much, o.beam.pull, o.beam.drop, o.beam.refused, o.beam.pull > 0 ? .1f * o.beam.waves : 0};
        static_assert(xr::VoltLook::kNumbers + std::size(keys) == std::size(is.number[0]));
        std::copy(std::begin(keys), std::end(keys), is.number[h] + xr::VoltLook::kNumbers);
    }
    float changed = 0;
    for (int h = 0; h < 2; ++h) for (size_t i = 0; i < std::size(is.number[h]); ++i) changed = std::max(changed, std::fabs(is.number[h][i] - drawn.number[h][i]));
    const double age = in.now - drawn.at;
    // 1.4 degrees: its edges stand half a pixel off (hands_test, HANDS_TURN). A hand in full swing, which no eye follows that closely, may wait 30 ms more: 1.4 pixels.
    // A face or a button that moves: 36 times a second. The glow's breath alone: 12, as drawings are
    const float swing = age > .005 ? std::min(turned / static_cast<float>(age), 2.f) : 0;
    if (!in.always && !other && turned < (in.test & 8 ? .007f : .025f + .03f * swing) && nearer < (in.test & 8 ? .04f : .1f) && !(changed > .01f && age > .026) && age < .083) return false;
    drawn = is;
    return true;
}

void HandModel::draw(const HandsIn& in) {
    Vk& v = *d;
    for (int h = 0; h < 2; ++h) {
        const HandsIn::Hand& o = in.hand[h];
        v.here[h] = o.on && o.look && o.lit > 0;
        std::copy(o.at, o.at + 3, v.at[h]), std::copy(o.q, o.q + 4, v.q[h]);
    }
    const float dt = static_cast<float>(std::min(in.now - std::exchange(v.loose_at, in.now), 1.));
    for (int h = 0; h < 2; ++h) {
        const Head& q = v.head[h];
        const M3 grip = {{v3(q.turn), v3(q.turn + 3), v3(q.turn + 6)}}, out = of(v.q[h]) * transposed(grip), into = transposed(out);
        const V3 mid = v3(v.at[h]) * 100 + of(v.q[h]) * v3(q.at), tip = mid + out * V3{-.3f * q.side, 6.85f, 3};
        const float rows[3][3] = {{into.r[0].x, into.r[0].y, into.r[0].z}, {into.r[1].x, into.r[1].y, into.r[1].z}, {into.r[2].x, into.r[2].y, into.r[2].z}};
        v.loose[h].step(&tip.x, &mid.x, rows, v.here[h] ? dt : 0);
    }
    if (v.broken || (!v.here[0] && !v.here[1])) return;
    if (++v.frames >= 720) {
        NXLOG_I(kTag, "the hands: drawn %d times in %d frames, %.2f ms each on the GPU, at most %.2f, others' work between included: %.2f ms a frame; late %d times; %.3f ms a frame on the CPU, %.3f the frame waited; %s", v.costs, v.frames, v.cost_sum / std::max(v.costs, 1), v.cost_most,
                v.cost_sum / v.frames, v.late, v.busy_ms / v.frames, v.waited_ms / v.frames, !in.thread ? "the session's thread" : in.own_queue ? "own thread, own queue" : "own thread, the session's queue");
        v.cost_sum = v.cost_most = v.busy_ms = v.waited_ms = 0, v.costs = v.late = v.frames = 0;
    }
    if (v.pending || !v.stale(in)) return;
    v.job = in;
    for (int h = 0; h < 2; ++h) {
        v.still[h] = v.loose[h];
        if (in.hand[h].look) v.look[h] = *in.hand[h].look, v.job.hand[h].look = &v.look[h];
    }
    v.pending = true, v.begun = std::chrono::steady_clock::now();
    v.threaded = in.thread;
    if (!v.threaded) return v.begin();
    { std::lock_guard<std::mutex> lk(v.mu); v.asked = true; }
    v.cv.notify_all();
}

// The picture of `job`, given to the GPU. On the hands' own thread where they have a queue of their own: the driver has let this wait for 58 ms at the first picture and once, as the
// game loaded, for 2.2 s, and on the session's thread the whole headset waited with it.
void HandModel::Vk::begin() {
    using clock = std::chrono::steady_clock;
    const auto start = clock::now();
    const auto bad = [&](const char* what, int r) { NXLOG_W(kTag, "the hands: %s = %d, no more of them", what, r); broken = true; };
    if (!acquired) {
        if (const XrResult r = acquire(chain, nullptr, &got); XR_FAILED(r)) return bad("acquire", r);
        acquired = true;
    }
    const auto have = clock::now();
    // on the session's thread 2 ms at most, and the next frame tries again: the picture before is as good
    const XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO, nullptr, threaded ? XR_INFINITE_DURATION : XrDuration{2'000'000}};
    if (const XrResult r = wait(chain, &wi); XR_FAILED(r)) return bad("wait", r);
    else if (r == XR_TIMEOUT_EXPIRED) {
        pending = false;
        return;
    }
    acquired = false;
    const auto free = clock::now();
    record(cmd, got, job);
    if (const VkResult r = EndCommandBuffer(cmd); r != VK_SUCCESS) return bad("the commands", r);
    const VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 0, nullptr, nullptr, 1, &cmd, 0, nullptr};
    ResetFences(dev, 1, &fence);
    const auto written = clock::now();
    {
        const bool own = job.own_queue && queue[1];
        std::unique_lock<std::mutex> lk(*gate, std::defer_lock);
        if (!own) lk.lock();
        if (const VkResult r = QueueSubmit(queue[own], 1, &si, fence); r != VK_SUCCESS) return bad("submit", r);
    }
    const auto end = clock::now();
    const auto ms = [](clock::duration t) { return std::chrono::duration<double, std::milli>(t).count(); };
    busy = ms(end - start);
    if (busy > 50) NXLOG_W(kTag, "the hands: a picture took %.0f ms to give away: acquire %.1f, wait %.1f, record %.1f, submit %.1f; %s", busy, ms(have - start), ms(free - have), ms(written - free), ms(end - written), threaded ? "nobody waited" : "the frame waited");
}

void HandModel::Vk::work() {
    pthread_setname_np(pthread_self(), "hands");
    for (std::unique_lock<std::mutex> lk(mu);;) {
        cv.wait(lk, [this] { return asked || quit; });
        if (quit) return;
        asked = false;
        lk.unlock();
        begin();
        if (!broken) WaitForFences(dev, 1, &fence, VK_TRUE, UINT64_MAX);   // what it says is read in layers
        lk.lock();
        done = true;
        cv.notify_all();
    }
}

HandModel::Vk::~Vk() {
    if (!worker.joinable()) return;
    { std::lock_guard<std::mutex> lk(mu); quit = true; }
    cv.notify_all(), worker.join();
}

void HandModel::gaze(int h, const float at[3], const float q[4], const float point[3], float out[2]) const {
    const Head& is = d->head[h];
    const M3 grip = {{v3(is.turn), v3(is.turn + 3), v3(is.turn + 6)}};
    const V3 p = grip * (transposed(of(q)) * (v3(point) - v3(at)) * 100 - v3(is.at)), to = unit(p - V3{0, 3, 1.6f});
    out[0] = std::clamp(1.7f * to.x, -1.f, 1.f), out[1] = std::clamp(1.7f * (.854f * to.y + .52f * to.z), -1.f, 1.f);
}

bool HandModel::tip(int h, float out[3]) const {
    const Vk& v = *d;
    if (v.broken || !v.here[h]) return false;
    const Head& is = v.head[h];
    const M3 grip = {{v3(is.turn), v3(is.turn + 3), v3(is.turn + 6)}};
    const V3 p = v3(v.at[h]) + (of(v.q[h]) * (v3(is.at) + transposed(grip) * (V3{-.3f * is.side, 6.5f, 2.85f} + v3(v.loose[h].bend)))) * .01f;
    out[0] = p.x, out[1] = p.y, out[2] = p.z;
    return true;
}

int HandModel::layers(XrSpace space, XrCompositionLayerQuad* out) {
    Vk& v = *d;
    if (v.pending && !v.broken) {
        // no longer than a frame waits for the game's eyes; the picture before is as good, the hand's place is always the newest
        const auto until = v.begun + std::chrono::microseconds(8000);
        VkResult r = VK_SUCCESS;
        const auto from = std::chrono::steady_clock::now();
        if (v.threaded) {
            std::unique_lock<std::mutex> lk(v.mu);
            if (!v.cv.wait_until(lk, until, [&v] { return v.done; })) r = VK_TIMEOUT;
            else v.done = false;
        }
        if (r == VK_SUCCESS && !v.broken) r = v.WaitForFences(v.dev, 1, &v.fence, VK_TRUE, v.threaded ? 0 : static_cast<uint64_t>(std::max<int64_t>(std::chrono::nanoseconds(until - std::chrono::steady_clock::now()).count(), 0)));
        v.waited_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
        if (v.broken) return 0;
        if (r == VK_SUCCESS) {
            std::lock_guard<std::mutex> lk(session_queue);
            v.pending = false, v.busy_ms += v.busy;
            if (XR_SUCCEEDED(v.release(v.chain, nullptr))) v.shown = v.next;   // here, not in the worker: the new picture and where its parts lie come together
            uint64_t t[2] = {};
            if (v.GetQueryPoolResults(v.dev, v.times, 0, 2, sizeof t, t, sizeof t[0], VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && t[1] > t[0]) {
                const double ms = static_cast<double>(t[1] - t[0]) * v.tick_ms;
                v.cost_sum += ms, v.cost_most = std::max(v.cost_most, ms), ++v.costs;
            }
        } else if (r == VK_TIMEOUT) {
            ++v.late;
        } else {
            v.broken = true;
            NXLOG_W(kTag, "the hands: the GPU says %d, no more of them", static_cast<int>(r));
        }
    }
    int n = 0;
    for (int i = 0; i < v.shown.n && !v.broken; ++i) {
        const Vk::Shown::One& o = v.shown.one[i];
        if (!v.here[o.hand]) continue;
        const M3 room = of(v.q[o.hand]);
        const V3 p = v3(v.at[o.hand]) + room * o.at;
        out[n] = o.quad, out[n].space = space;
        out[n++].pose = {quat(room * o.axis[0], room * o.axis[1], room * o.axis[2]), {p.x, p.y, p.z}};
    }
    return n;
}

int HandModel::beam(XrSpace space, int h, const float from[3], const float to[3], const float head[3], float wide, float ring, XrCompositionLayerQuad* out) const {
    const Vk& v = *d;
    if (v.broken || !v.here[h]) return 0;
    const V3 a = v3(from), b = v3(to), eye = v3(head), way = b - a;
    const float len = std::sqrt(dot(way, way));
    int n = 0;
    const auto put = [&](const XrRect2Di& part, V3 x, V3 y, V3 at, float w, float t) {
        out[n++] = {XR_TYPE_COMPOSITION_LAYER_QUAD, nullptr, XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT, space, XR_EYE_VISIBILITY_BOTH, {v.chain, part, 0}, {quat(x, y, cross(x, y)), {at.x, at.y, at.z}}, {w, t}};
    };
    if (const XrRect2Di& part = v.shown.beam[h]; part.extent.width > 0 && wide > 0 && len > .02f) {   // turned about its length to the head; none when the head looks along it
        const V3 x = way * (1 / len), mid = (a + b) * .5f, side = cross(eye - mid, x);
        if (const float l = std::sqrt(dot(side, side)); l > 1e-3f) put(part, x, side * (1 / l), mid, len, wide);
    }
    if (const XrRect2Di& part = v.shown.ring[h]; part.extent.width > 0 && ring > 0) {
        const V3 z = unit(eye - b), x = cross({0, 1, 0}, z);
        if (const float l = std::sqrt(dot(x, x)); l > .05f) put(part, x * (1 / l), cross(z, x * (1 / l)), b + z * .02f, ring, ring);
    }
    return n;
}
}  // namespace nxrt::os
#endif  // __ANDROID__
