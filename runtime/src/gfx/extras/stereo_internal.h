// SPDX-License-Identifier: GPL-3.0-or-later
// What the parts of the headset's two eyes share: the pictures of the game (stereo.cpp), the thread that shows them (stereo_show.h) and what the
// player's hands and the game say about the view (vr_view.cpp).
#pragma once
#if defined(__ANDROID__) && !defined(VK_USE_PLATFORM_ANDROID_KHR)
#define VK_USE_PLATFORM_ANDROID_KHR   // the HUD layer's surface
#endif
#include "extras/stereo.h"
#include "extras/stereo_lean.h"
#include "extras/stereo_path.h"
#include "extras/stereo_time.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <iterator>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "extras/aim_draw.h"
#include "extras/hud_tight.h"
#include "extras/framegen_internal.h"   // image helpers: ensure, make_general, copy_picture, barrier
#include "extras/vk_make.h"
#include "nvn/nvn_gpu.h"
#include "nxrt/config.h"
#include "nxrt/game.h"
#include "nxrt/game_render.h"
#include "nxrt/ini_edit.h"
#include "nxrt/log.h"
#include "nxrt/diag.h"
#include "nxrt/qpc.h"
#include "nxrt/vr.h"
#include "nxrt/vr_room.h"
#include "nxrt/vr_signs.h"
#if defined(__ANDROID__)
#include "../../os/os_android_xr.h"
#endif

namespace nxrt::vr { float table_ghost(); }
namespace nxrt::extras::stereo {
constexpr const char* kTag = "stereo";
constexpr uint32_t kSideSlots = 8;
constexpr VkDeviceSize kSidesBytes = (sizeof(vr::TableSides) + 255) & ~VkDeviceSize{255};
constexpr uint32_t kRing = 27;   // descriptor sets per pass (frames in flight <= 3, at most nine sets a frame)
constexpr VkDeviceSize kNearestAt = 16 + 36 * 16;    // before it the focus, then kStereoRimComp's colours
constexpr VkDeviceSize kNearEach = 4 * (kNearBins + 1);   // the last: Stage::who (who_covered)
constexpr VkDeviceSize kPartsAt = 32 * kPictures, kPartsEach = 4 * HudTight::kCols * HudTight::kRows;   // State::seen
constexpr VkDeviceSize kFocusBytes = kNearestAt + kNearEach * kPictures;   // each picture's blocks by their nearness (kStereoTilesComp, stereo_lean.h)

// pad: `who` stands at a multiple of 16 in the shader
struct DepthPush { float zmap[2], ab[2]; int32_t size[2], wide, slot, undot; float before, pad; int32_t quick; float who[4]; };
// What the eyes' shader (kStereoEyesFrag) is asked for: EyesPush::hud, the 2D in this pass,
constexpr float kHudNone = 0, kHudDiffers = 1 /* what differs from the scene */, kHudCover = 3 /* a layer with its cover in alpha */;
constexpr float kHudAbove = -1 /* the headset shows it over this */, kHudOwn = -2 /* this is that layer */, kHudOwnDiffers = -3 /* the same, from what differs */;
// ::inside, where the eyes are,
constexpr float kOnScreen = 0, kInWorld = 1, kInWorldSoft = 2 /* with the soft edges */, kAtModel = 4 /* the Table */;
// and ::on: of a scene whether there is one; of the 2D's own layer 0: by its cover, 1: solid, 2: also what a menu encloses.
struct EyesPush {
    float eye[2], jitter[2];
    float hud, on, inside, width;
    float fov[4], cam[3][4], panel[3][4];
    float reach[2], unit, fade;
    float cut[3][4];
    float around[4];
    float cols;                  // cols below 0: near things keep their shape
    float open, dim;
    float dark_rim;
    float* iris() { return cut[1]; }                                          // the same place as the Table's box: no draw needs both
};
static_assert(sizeof(EyesPush) <= 256);

inline double clock_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
inline std::atomic<uint32_t> g_leaving{0};   // vr::stage_leave
inline std::atomic<double> g_left_at{0.0};   // clock_s() then
inline std::atomic<double> g_screen_left_at{0.0};   // the same for the big screen (vr::set_view), 0: not left
constexpr double kDarkMost = 1.5;      // seconds: then the light comes back whatever became of the change
inline std::atomic<double> g_polled{0.0}, g_read{0.0};   // clock_s() when the pads were read last, when they were for the game's last look at them
inline std::atomic<double> g_called_at[16], g_begun_at[16];   // clock_s() of the game's present call and of the render thread's start on it, by frame
inline std::atomic<uint64_t> g_set_frame{0}, g_drawn_frame{0};   // game_presented(), render_presented(): the frame the game works on, the one being drawn

constexpr VkShaderStageFlags kStages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;   // of the eyes' layout
struct State {
    bool tried = false, ok = false;
    VkSampler nearest = VK_NULL_HANDLE, linear = VK_NULL_HANDLE;
    VkDescriptorSetLayout dsl[2] = {};               // near things' depth and blocks; the eyes
    VkPipelineLayout pl[2] = {};
    VkPipeline depth = VK_NULL_HANDLE, tiles = VK_NULL_HANDLE, look = VK_NULL_HANDLE, parts = VK_NULL_HANDLE, rim = VK_NULL_HANDLE, eyes = VK_NULL_HANDLE, up = VK_NULL_HANDLE, edge = VK_NULL_HANDLE;
    VkPipeline eyes_wide = VK_NULL_HANDLE;           // the eyes with one shaded pixel for 2 x 2
    VkPipeline eyes_only[2][5][8] = {};              // the same two for one use alone: [wide][inside][hud + 3] (EyesOnly)
    bool only_tried = false;
    bool up_tried = false;
    VkFormat eyes_fmt = VK_FORMAT_UNDEFINED;
    VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet sets[2][kRing] = {}, up_sets[kPictures] = {}, edge_sets[kPictures] = {}, cut_sets[2 * kRing] = {};
    gfx::Image cut;                                  // cut_out
    bool cut_ready = false, cut_tried = false;
    VkPipeline cut_over = VK_NULL_HANDLE;
    uint32_t cut_next = 0;
    uint32_t next[2] = {};
    struct Picture {
        struct Eye {
            gfx::Image near_img, tiles, own_tiles, hudless;
            bool near_ready = false, tiles_ready = false, own_ready = false, hudless_ready = false;
            Camera cam = {};
        } eye;                                           // the game's one picture and its depth: both eyes are made from it
        gfx::Image sharp;                                // the scene enlarged for the views inside the world (enlarge)
        gfx::Image edged;                                // before that: the scene with smooth outlines
        bool sharp_ready = false, have_sharp = false, edged_ready = false;
        int unused[2] = {};                              // turns in a row without: the copy before the HUD, sharp (take_next)
        bool lean = false;                               // sharp is all there is of the scene: no copy before the HUD, and the renderer's picture holds the 2D alone
        bool have_scene = false, have_capture = false;
        bool apart = false, whole = false, covered = false;               // view: the 2D alone (its alpha: how much it covers); or all of it on a panel (masks in the 2D)
        uint32_t index = 0;                              // its place in pic[] and seen
        bool parts = false;                              // its cells in seen are known
        bool soft = false;                               // with soft edges
        VkImageView view = VK_NULL_HANDLE;               // the renderer's
        VkImageView before_hud() const { return lean ? sharp.view : eye.hudless.view; }
        VkImageView shown() const { return lean && !have_capture ? sharp.view : view; }   // lean without any 2D: nothing cleared the renderer's
        float head[3] = {};                              // the head the game's camera was moved for
        bool head_known = false;
        bool inside = false;                             // drawn from the player's head in the room `stage`
        vr::Stage stage;
        vr::Signs signs;                                 // of its own frame
        vr::Box waiting[vr::SignLists::kParts];          // where signs wait in the 2D (SignLists::waiting)
        int waits = 0;
        double when = 0;                                 // clock_s() when its camera was set
        double read = 0;                                 // when that frame read the buttons
        uint64_t frame = 0;                              // that frame, as Used::frame
        double way[3] = {};                              // and when the game called present, the render thread came to it, it was recorded
        uint32_t seq = 0;                                // written to done[] by the GPU when the picture is finished
    };
    // The game writes a picture again four frames after it was finished. The eyes' thread looks once more whether the one it chose is still that
    // one (its seq) when it has waited for a surface, right before it is drawn (Show::frame). From there to its submit it holds its queue, and
    // whoever destroys images waits for the queues first, after the pictures that have them are forgotten (seq 0).
    // ponytail: the game may still take it back while the GPU reads it, one mixed frame of the eyes at worst; a hold count if that is ever seen
    Picture pic[kPictures];
    struct Used { bool set = false, inside = false; double when = 0, read = 0; uint64_t frame = 0; float eye[3] = {}, head[3] = {}, fwd[3] = {}; vr::Stage stage; };
    static constexpr int kUsed = 8;
    Used used[kUsed];                                      // under mu
    uint32_t used_next = 0;
    uint32_t cur = 0;                                    // the one the game's frame is recorded into
    uint32_t seq = 0;
    gfx::Buffer focus, done, seen;                       // seen: 8 floats a picture (kStereoLookComp), then its cells (kStereoPartsComp)
    gfx::Buffer sides;                                   // vr::TableSides kSideSlots times: what changed goes to the next one, the GPU may still read the last
    uint32_t sides_at = 0;
    std::atomic<bool> want_whole{false};
    vr::Panel panel;                                     // under mu
    vr::SignLists signs;                                 // signs_drawn; under mu
    vr::Signs said;                                        // the last picture's, for one whose frame said nothing
    vr::Pose game_pose = {};                             // the head the game's frame was made for (its thread)
    float reach[2] = {vr::kViewTanX, vr::kViewTanY};     // of the last picture made inside the world; under mu
    std::mutex mu;                                       // newest order, seq and view of pic[]
    std::thread th;
    std::atomic<bool> quit{false};
};
inline State& st() { static State s; return s; }

inline bool finished(const State& s, uint32_t i) { return s.pic[i].seq && static_cast<const volatile uint32_t*>(s.done.mapped)[i] == s.pic[i].seq; }

// Inside the world: past this many degrees from an eye's middle one shaded pixel for 2 x 2. A flat picture has twice the pixels to a
// degree there, so one of two is as fine as the middle outwards, and 0.7 of it around the middle. The 2D and the pointer have layers of their own and stay sharp.
constexpr int kEyesCoarse = 45;

inline std::mutex g_sides_mu;
inline vr::TableSides g_sides;   // under g_sides_mu
inline bool g_sides_new = false;

inline const game::Person& person() {
    static constexpr game::Person none;
    const game::Render* r = game::info().render;
    return r && r->person ? *r->person : none;
}

bool eyes_pipeline(gfx::Device& dev, VkFormat fmt);
VkPipeline eyes_for(gfx::Device& dev, const EyesPush& pc, bool wide);
void write(gfx::Device& dev, VkDescriptorSet set, const VkDescriptorImageInfo* img, uint32_t images, uint32_t storage_at);
void take_sides(gfx::Device& dev);
uint32_t who_seen(const State::Picture& p);
#if defined(__ANDROID__)
float screen_depth();
void screen_eyes(const float* head, float now[4]);
#endif
}  // namespace nxrt::extras::stereo
