// SPDX-License-Identifier: GPL-3.0-or-later
// Draws the controllers ([vr] hand_model) without a headset: runtime/src/os/os_android_hands.cpp as it is, on any Vulkan device, into an image that stands in for the
// headset's; their pictures come from your own copy of the game (its romfs folder). From the repository's root, OXR: a folder with openxr/, JNI: one with jni.h:
//   gcc -c -DMINIZ_NO_STDIO -DMINIZ_NO_TIME -DMINIZ_NO_ZLIB_COMPATIBLE_NAMES runtime/third_party/miniz/miniz.c -o miniz.o
//   g++ -std=c++20 -DHANDS_TEST -DHAND_ART_TEST -Iruntime/include -Iruntime/src/os -Iruntime/third_party/miniz -Iruntime/src/gfx/nvn/third_party -I$OXR -I$JNI -I$JNI/linux tools/android/hands/hands_test.cpp miniz.o -ldl -o hands_test
//   ./hands_test game-build/android/app/src/main/assets/hands/hands.bin out <romfs>     writes out_<state>.ppm: the hands below each other, left eye, right eye. HANDS_CHECK=1: with the validation layer.
// HANDS_BROKEN=n: only reads the pictures, n times out of files with bytes changed, cut off or gone: it must say no or yes, never fall over (build with -fsanitize=address,undefined)
#include "../../../runtime/src/os/os_android_hands.cpp"
#include "../../../runtime/games/pkp/ui/pkp_hand_art.cpp"

#include <dlfcn.h>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <random>
#include <string>

namespace nxrt {
bool log_enabled(LogLevel) { return true; }
void logf(LogLevel, const char*, const char* f, ...) { va_list a; va_start(a, f); std::vprintf(f, a), std::puts(""); va_end(a); }
}  // namespace nxrt
static std::string g_romfs;
static int g_harm = 0;                   // 1 bytes changed, 2 files shorter, 3 one gone
static std::mt19937 g_dice{1};
namespace nxrt::services::fsapi {
int64_t romfs_game_file_size(const std::string& path) {
    std::ifstream f(g_romfs + "/" + path, std::ios::binary | std::ios::ate);
    return !f || (g_harm == 3 && g_dice() % 4 == 0) ? -1 : static_cast<int64_t>(f.tellg()) / (g_harm == 2 && g_dice() % 2 ? 1 + g_dice() % 9 : 1);
}
int64_t romfs_game_read(const std::string& path, uint64_t offset, void* buf, uint64_t n) {
    std::ifstream f(g_romfs + "/" + path, std::ios::binary);
    if (!f || !f.seekg(static_cast<std::streamoff>(offset)) || (g_harm == 3 && g_dice() % 9 == 0)) return -1;
    f.read(static_cast<char*>(buf), static_cast<std::streamsize>(g_harm == 2 && g_dice() % 5 == 0 ? n / 2 : n));
    for (int i = 0, most = g_dice() % 4 ? 0 : 1 + static_cast<int>(g_dice() % 9); i < most && g_harm == 1; ++i) static_cast<uint8_t*>(buf)[g_dice() % (g_dice() % 2 ? std::min<uint64_t>(n, 64) : n)] = static_cast<uint8_t>(g_dice());
    return f.gcount();
}
void romfs_game_release() {}
}  // namespace nxrt::services::fsapi
using namespace nxrt;
using namespace nxrt::os;

static VkDevice g_dev;
static VkPhysicalDeviceMemoryProperties g_mem;
static VkImage g_image;
static int g_w, g_h, g_held = 0, g_taken = 0;
static PFN_vkGetDeviceProcAddr g_get;
#define DEV(f) const auto f = reinterpret_cast<PFN_##f>(g_get(g_dev, #f))
#define MUST(x) do { if (const auto r_ = (x); r_ != 0) { std::printf("%s = %d\n", #x, static_cast<int>(r_)); std::exit(1); } } while (0)

static VkDeviceMemory memory_for(const VkMemoryRequirements& r, VkMemoryPropertyFlags want) {
    DEV(vkAllocateMemory);
    for (uint32_t i = 0; i < g_mem.memoryTypeCount; ++i)
        if (r.memoryTypeBits >> i & 1 && (g_mem.memoryTypes[i].propertyFlags & want) == want) {
            const VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, r.size, i};
            VkDeviceMemory m;
            MUST(vkAllocateMemory(g_dev, &ai, nullptr, &m));
            return m;
        }
    std::exit(1);
}
static XrResult XRAPI_CALL make(XrSession, const XrSwapchainCreateInfo* ci, XrSwapchain* out) {
    DEV(vkCreateImage); DEV(vkGetImageMemoryRequirements); DEV(vkBindImageMemory);
    g_w = static_cast<int>(ci->width), g_h = static_cast<int>(ci->height);
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D, ii.format = static_cast<VkFormat>(ci->format), ii.extent = {ci->width, ci->height, 1}, ii.mipLevels = ii.arrayLayers = 1, ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    MUST(vkCreateImage(g_dev, &ii, nullptr, &g_image));
    VkMemoryRequirements r;
    vkGetImageMemoryRequirements(g_dev, g_image, &r);
    MUST(vkBindImageMemory(g_dev, g_image, memory_for(r, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT), 0));
    *out = reinterpret_cast<XrSwapchain>(1);
    return XR_SUCCESS;
}
static XrResult XRAPI_CALL formats(XrSession, uint32_t, uint32_t* n, int64_t* f) { *n = 1; if (f) *f = VK_FORMAT_R8G8B8A8_SRGB; return XR_SUCCESS; }
static XrResult XRAPI_CALL images(XrSwapchain, uint32_t, uint32_t* n, XrSwapchainImageBaseHeader* i) { *n = 1; if (i) reinterpret_cast<XrSwapchainImageVulkan2KHR*>(i)->image = g_image; return XR_SUCCESS; }
static XrResult XRAPI_CALL acquire(XrSwapchain, const XrSwapchainImageAcquireInfo*, uint32_t* i) { *i = 0, ++g_taken; return g_held++ ? XR_ERROR_CALL_ORDER_INVALID : XR_SUCCESS; }
static std::atomic<int> g_slow{0};   // ms the next image takes to be free
static XrResult XRAPI_CALL wait(XrSwapchain, const XrSwapchainImageWaitInfo*) { std::this_thread::sleep_for(std::chrono::milliseconds(g_slow.exchange(0))); return XR_SUCCESS; }
static XrResult XRAPI_CALL release(XrSwapchain, const XrSwapchainImageReleaseInfo*) { return --g_held ? XR_ERROR_CALL_ORDER_INVALID : XR_SUCCESS; }
static XrResult XRAPI_CALL gipa(XrInstance, const char* n, PFN_xrVoidFunction* f) {
    const std::string s = n;
    const auto is = [&](const char* name, auto fn) { if (s == name) *f = reinterpret_cast<PFN_xrVoidFunction>(fn); };
    *f = nullptr;
    is("xrCreateSwapchain", make), is("xrEnumerateSwapchainFormats", formats), is("xrEnumerateSwapchainImages", images);
    is("xrAcquireSwapchainImage", acquire), is("xrWaitSwapchainImage", wait), is("xrReleaseSwapchainImage", release);
    return *f ? XR_SUCCESS : XR_ERROR_FUNCTION_UNSUPPORTED;
}
static int settled(HandModel& hands, XrCompositionLayerQuad* q) {   // the picture that was begun is done
    if (std::getenv("HANDS_THREAD")) std::this_thread::sleep_for(std::chrono::milliseconds(500));   // HANDS_THREAD=1: on a thread of its own, as in the headset
    else {
        DEV(vkDeviceWaitIdle);
        MUST(vkDeviceWaitIdle(g_dev));
    }
    return hands.layers(XR_NULL_HANDLE, q);
}
static void save(const std::string& name) {
    DEV(vkCreateBuffer); DEV(vkGetBufferMemoryRequirements); DEV(vkBindBufferMemory); DEV(vkMapMemory); DEV(vkCreateCommandPool); DEV(vkAllocateCommandBuffers); DEV(vkBeginCommandBuffer); DEV(vkEndCommandBuffer);
    DEV(vkCmdPipelineBarrier); DEV(vkCmdCopyImageToBuffer); DEV(vkQueueSubmit); DEV(vkQueueWaitIdle); DEV(vkGetDeviceQueue);
    static uint8_t* px = nullptr;
    static VkBuffer b;
    static VkCommandBuffer c;
    if (!px) {
        const VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, VkDeviceSize(g_w) * g_h * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr};
        MUST(vkCreateBuffer(g_dev, &bi, nullptr, &b));
        VkMemoryRequirements r;
        vkGetBufferMemoryRequirements(g_dev, b, &r);
        const VkDeviceMemory m = memory_for(r, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        MUST(vkBindBufferMemory(g_dev, b, m, 0));
        MUST(vkMapMemory(g_dev, m, 0, VK_WHOLE_SIZE, 0, reinterpret_cast<void**>(&px)));
        const VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, 0};
        VkCommandPool p;
        MUST(vkCreateCommandPool(g_dev, &pi, nullptr, &p));
        const VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, p, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        MUST(vkAllocateCommandBuffers(g_dev, &ai, &c));
    }
    const VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, 0, nullptr};
    MUST(vkBeginCommandBuffer(c, &bi));
    const VkImageMemoryBarrier to{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0, 0, g_image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
    vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &to);
    const VkBufferImageCopy all{0, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {}, {static_cast<uint32_t>(g_w), static_cast<uint32_t>(g_h), 1}};
    vkCmdCopyImageToBuffer(c, g_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, b, 1, &all);
    MUST(vkEndCommandBuffer(c));
    VkQueue q;
    vkGetDeviceQueue(g_dev, 0, 0, &q);
    const VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 0, nullptr, nullptr, 1, &c, 0, nullptr};
    MUST(vkQueueSubmit(q, 1, &si, VK_NULL_HANDLE));
    MUST(vkQueueWaitIdle(q));
    std::ofstream f(name, std::ios::binary);
    f << "P6 " << g_w << " " << g_h << " 255\n";
    for (int i = 0; i < g_w * g_h; ++i)
        for (int k = 0; k < 3; ++k) {   // over a light grey, blended in light like the headset does
            const auto lin = [](float v) { return v <= .04045f ? v / 12.92f : std::pow((v + .055f) / 1.055f, 2.4f); };
            const float v = lin(px[4 * i + k] / 255.f) + lin(.72f) * (1 - px[4 * i + 3] / 255.f);
            f.put(static_cast<char>(static_cast<uint8_t>(std::clamp(v <= .0031308f ? v * 12.92f : 1.055f * std::pow(v, 1 / 2.4f) - .055f, 0.f, 1.f) * 255 + .5f)));
        }
}

int main(int argc, char** argv) {
    if (argc < 4) return 1;
    g_romfs = argv[3];
    if (const char* const times = std::getenv("HANDS_BROKEN")) {
        int yes = 0;
        for (int i = 0; i < std::atoi(times); ++i) {
            vr::HandArt art;
            g_harm = 1 + i % 3, yes += games::pkp::read_art(art);
        }
        return std::printf("%d of %s read all the same\n", yes, times), 0;
    }
    vr::HandArt art;
    const auto begun = std::chrono::steady_clock::now();
    if (!games::pkp::read_art(art)) return 1;
    std::printf("read in %.0f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count());
    for (const auto& p : art.place) if (p.u1 <= 0) return std::puts("a picture is missing"), 1;
    std::ifstream f(argv[1], std::ios::binary);
    const std::string mesh{std::istreambuf_iterator<char>(f), {}};
    void* const lib = dlopen("libvulkan.so.1", RTLD_NOW);
    if (!lib) return std::puts("no Vulkan"), 1;
    const auto vk = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(lib, "vkGetInstanceProcAddr"));
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    const char* const checks = "VK_LAYER_KHRONOS_validation";
    ici.pApplicationInfo = &app;
    if (std::getenv("HANDS_CHECK")) ici.enabledLayerCount = 1, ici.ppEnabledLayerNames = &checks;
    VkInstance vi;
    MUST(reinterpret_cast<PFN_vkCreateInstance>(vk(nullptr, "vkCreateInstance"))(&ici, nullptr, &vi));
    uint32_t n = 8;
    VkPhysicalDevice gpu[8];
    reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(vk(vi, "vkEnumeratePhysicalDevices"))(vi, &n, gpu);
    if (!n) return std::puts("no device"), 1;
    VkPhysicalDeviceProperties is;
    reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(vk(vi, "vkGetPhysicalDeviceProperties"))(gpu[0], &is);
    std::printf("on %s\n", is.deviceName);
    reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(vk(vi, "vkGetPhysicalDeviceMemoryProperties"))(gpu[0], &g_mem);
    const float one = 1;
    const VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, 0, 1, &one};
    VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    di.queueCreateInfoCount = 1, di.pQueueCreateInfos = &qi;
    MUST(reinterpret_cast<PFN_vkCreateDevice>(vk(vi, "vkCreateDevice"))(gpu[0], &di, nullptr, &g_dev));
    g_get = reinterpret_cast<PFN_vkGetDeviceProcAddr>(vk(vi, "vkGetDeviceProcAddr"));
    static HandModel hands;
    if (!hands.open(vk, vi, gpu[0], g_dev, gipa, XR_NULL_HANDLE, XR_NULL_HANDLE, mesh.data(), mesh.size(), art, 1400, std::getenv("HANDS_SAMPLES") ? std::atoi(std::getenv("HANDS_SAMPLES")) : 4, false)) return 1;

    using xr::Volt;
    xr::VoltLook glad = Volt::kGladly, worried = Volt::kWorried;
    glad.jag = .8f, glad.bolt = .45f, glad.band = .36f, glad.notes = .5f;
    const struct { const char* name; xr::VoltLook look; float pull, grip, upper; } states[] = {{"rest", Volt::kRest, 0, 0, 0}, {"full", Volt::kFull, 1, 0, 0}, {"glad", glad, 0, 1, 1}, {"worried", worried, 0, 0, 0}, {"asleep", Volt::kSleeps, 0, 0, 0}};
    for (const auto& s : states) {
        HandsIn in;
        in.thread = std::getenv("HANDS_THREAD") != nullptr;
        in.now = 10 + static_cast<double>(&s - states);
        in.eye[0][0] = -.0315f, in.eye[1][0] = .0315f;
        const float half = .5f * .87f;   // the grip's front raised by 50 degrees
        for (int h = 0; h < 2; ++h) {
            HandsIn::Hand& o = in.hand[h];
            o.on = true, o.look = &s.look, o.at[0] = h ? .14f : -.14f, o.at[1] = -.2f, o.at[2] = -.32f, o.q[0] = std::sin(half), o.q[3] = std::cos(half), o.seed = 5, o.time = 1;
            o.trigger = s.pull, o.grip = s.grip, o.upper = s.upper;
        }
        hands.draw(in);
        XrCompositionLayerQuad q[HandModel::kQuads];
        if (const int got = settled(hands, q); got != 4) return std::printf("%d layers\n", got), 1;
        for (int i = 0; i < 4; ++i) {   // each stands where the hand is, at most 62 degrees oblique to its eye
            const M3 m = transposed(of(&q[i].pose.orientation.x));
            const V3 at = v3(&q[i].pose.position.x), to = unit(v3(in.eye[i & 1]) - at), off = at - v3(in.hand[i / 2].at);
            if (dot(m.r[2], to) < .46f || dot(off, off) > .01f) return std::printf("quad %d stands wrong: %.3f, %.3f m\n", i, dot(m.r[2], to), std::sqrt(dot(off, off))), 1;
            if (&s == states) std::printf("quad %d: %d x %d pixels, %.3f x %.3f m\n", i, q[i].subImage.imageRect.extent.width, q[i].subImage.imageRect.extent.height, q[i].size.width, q[i].size.height);
        }
        // everything 10 cm on, the eyes too: no new picture, and the old one goes along; the hand alone turned by six degrees: a new one
        const int taken = g_taken;
        XrCompositionLayerQuad on[HandModel::kQuads];
        in.now += .01;
        for (int i = 0; i < 2; ++i) in.eye[i][0] += .1f, in.hand[i].at[0] += .1f;
        hands.draw(in);
        if (settled(hands, on) != 4 || g_taken != taken || std::fabs(on[0].pose.position.x - q[0].pose.position.x - .1f) > 1e-4f) return std::puts("the picture did not go along"), 1;
        in.hand[1].q[0] += .05f;
        hands.draw(in);
        if (settled(hands, on) != 4 || g_taken != taken + 1) return std::puts("no new picture of a turned hand"), 1;
        for (int i = 0; i < 2; ++i) in.eye[i][0] -= .1f, in.hand[i].at[0] -= .1f;
        in.hand[1].q[0] -= .05f, in.now += .2;
        hands.draw(in);
        if (settled(hands, on) != 4 || g_taken != taken + 2) return std::puts("the glow does not breathe"), 1;
        save(std::string(argv[2]) + "_" + s.name + ".ppm");
        if (in.thread) {   // a late picture: nobody waits for it longer than 8 ms, and the one before goes on where the hand is now, not where it was
            XrCompositionLayerQuad late[HandModel::kQuads];
            in.always = true, in.now += .01, g_slow = 300;
            for (int i = 0; i < 2; ++i) in.hand[i].at[0] += .02f;
            const auto start = std::chrono::steady_clock::now();
            hands.draw(in);
            const int got = hands.layers(XR_NULL_HANDLE, late);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            if (got != 4 || ms > 60 || std::fabs(late[2].pose.position.x - on[2].pose.position.x - .02f) > 1e-4f || late[2].subImage.imageRect.extent.width != on[2].subImage.imageRect.extent.width) return std::printf("a late picture: %d layers after %.1f ms, moved by %.4f m\n", got, ms, late[2].pose.position.x - on[2].pose.position.x), 1;
            if (&s == states) std::printf("a late picture: %.1f ms waited, the old one moved by %.4f m with the hand\n", ms, late[2].pose.position.x - on[2].pose.position.x);
            settled(hands, late);
        }
    }
    // HANDS_FACES=1: every mood from every side a controller is looked at from, near the eyes; out_face_<mood>_<side>.ppm
    if (std::getenv("HANDS_FACES")) {
        xr::VoltLook blink = Volt::kRest, tired = Volt::kTired, half = Volt::kHalf, waking = Volt::kWaking, side = Volt::kRest;
        blink.eyes[0] = .95f, side.gaze[0] = 1, side.gaze[1] = 1;
        const struct { const char* name; const xr::VoltLook* look; } moods[] = {{"rest", &Volt::kRest}, {"aside", &side}, {"half", &half}, {"full", &Volt::kFull}, {"glad", &glad}, {"worried", &worried}, {"tired", &tired}, {"waking", &waking}, {"blink", &blink}, {"asleep", &Volt::kSleeps}};
        const struct { const char* name; float pitch, yaw, roll; } sides[] = {{"held", 50, 0, 0}, {"aiming", 25, 0, 0}, {"flat", 5, 0, 0}, {"up", 75, 0, 0}, {"steep", 95, 0, 0}, {"in", 45, 35, 0}, {"out", 45, -35, 0}, {"rolled", 45, 0, 40}};
        const auto mul = [](const float (&a)[4], const float (&b)[4], float (&r)[4]) {
            r[0] = a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], r[1] = a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0];
            r[2] = a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], r[3] = a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2];
        };
        double at = 100;
        for (const auto& mood : moods)
            for (const auto& from : sides) {
                HandsIn in;
                in.now = at += 1, in.always = true, in.eye[0][0] = -.0315f, in.eye[1][0] = .0315f;
                for (int h = 0; h < 2; ++h) {
                    HandsIn::Hand& o = in.hand[h];
                    constexpr float half_degree = .00872665f;
                    const float m = h ? 1.f : -1.f, x[4] = {std::sin(from.pitch * half_degree), 0, 0, std::cos(from.pitch * half_degree)}, y[4] = {0, std::sin(m * from.yaw * half_degree), 0, std::cos(from.yaw * half_degree)}, z[4] = {0, 0, std::sin(m * from.roll * half_degree), std::cos(from.roll * half_degree)};
                    float yx[4];
                    mul(y, x, yx), mul(yx, z, o.q);
                    o.on = true, o.look = mood.look, o.at[0] = m * .07f, o.at[1] = -.17f, o.at[2] = -.27f, o.seed = 5;
                }
                hands.draw(in);
                XrCompositionLayerQuad q[HandModel::kQuads];
                if (settled(hands, q) != 4) return std::printf("no face: %s %s\n", mood.name, from.name), 1;
                const std::string name = std::string(argv[2]) + "_face_" + mood.name + "_" + from.name;
                save(name + ".ppm");
                std::ofstream t(name + ".txt");   // where each picture lies, and in it the middle of the face
                for (const auto& l : q) t << l.subImage.imageRect.offset.x << ' ' << l.subImage.imageRect.offset.y << ' ' << l.subImage.imageRect.extent.width << ' ' << l.subImage.imageRect.extent.height << '\n';
            }
    }
    // HANDS_TURN=degrees: both hands turned by so much, once with the picture carried along and once drawn anew; out_carried and out_fresh with their quads
    if (const char* const by = std::getenv("HANDS_TURN")) {
        const xr::VoltLook look = Volt::kRest;
        HandsIn in;
        in.eye[0][0] = -.0315f, in.eye[1][0] = .0315f, in.always = true, in.thread = std::getenv("HANDS_THREAD") != nullptr;
        const auto place = [&](float turn) {
            const float half = .5f * .87f, w = turn * .00872665f;
            for (int h = 0; h < 2; ++h) {
                HandsIn::Hand& o = in.hand[h];
                o.on = true, o.look = &look, o.at[0] = h ? .14f : -.14f, o.at[1] = -.2f, o.at[2] = -.32f;
                o.q[0] = std::sin(half) * std::cos(w), o.q[1] = std::cos(half) * std::sin(w), o.q[2] = -std::sin(half) * std::sin(w), o.q[3] = std::cos(half) * std::cos(w);
            }
        };
        const auto write = [&](const char* name) {
            XrCompositionLayerQuad q[HandModel::kQuads];
            if (settled(hands, q) != 4) std::exit(1);
            save(std::string(argv[2]) + "_" + name + ".ppm");
            std::ofstream t(std::string(argv[2]) + "_" + name + ".txt");
            for (const auto& l : q) t << l.pose.position.x << ' ' << l.pose.position.y << ' ' << l.pose.position.z << ' ' << l.pose.orientation.x << ' ' << l.pose.orientation.y << ' ' << l.pose.orientation.z << ' ' << l.pose.orientation.w << ' '
                                       << l.size.width << ' ' << l.size.height << ' ' << l.subImage.imageRect.offset.x << ' ' << l.subImage.imageRect.offset.y << ' ' << l.subImage.imageRect.extent.width << ' ' << l.subImage.imageRect.extent.height << '\n';
        };
        XrCompositionLayerQuad q[HandModel::kQuads];
        const float turn = static_cast<float>(std::atof(by));
        in.now = 50, place(0), hands.draw(in);
        if (settled(hands, q) != 4) return 1;
        // the hand's new place is told, but the picture stays: its state says so little has changed
        in.always = false, in.now += .01, place(turn), hands.draw(in), write("carried");
        in.always = true, in.now += .01, hands.draw(in), write("fresh");
    }
    std::puts("ok");
}
