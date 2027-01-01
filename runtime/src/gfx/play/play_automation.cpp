// SPDX-License-Identifier: GPL-3.0-or-later
// Play mode: test automation sinks (scripted pointer and keys, virtual pad, screenshot) and the self-test's window onto play mode.
#include "play_state.h"
#include "nxrt/qpc.h"
#include "nxrt/vr.h"
#if defined(__ANDROID__)
#include "../../os/os_android_xr.h"
#endif

namespace nxrt::play {
using namespace detail;
namespace detail {

bool key_sink(const char* name, bool down) {
    InputId id;
    static float s_mx = 0, s_my = 0;     // the last scripted pointer position: a scripted click lands there, as a real one would
    // Scripted pointer: `keydown mpos <x> <y>` puts the pointer at window pixel (x, y) the way a real motion event does (S28 tests).
    if (name && std::strncmp(name, "mpos ", 5) == 0) {
        if (!down) return true;
        float px = 0, py = 0;
        if (std::sscanf(name + 5, "%f %f", &px, &py) != 2) return false;
        s_mx = px;
        s_my = py;
        input::Event m;
        m.type = input::EventType::MouseMotion;
        m.u.motion.x = px;
        m.u.motion.y = py;
        input::queue_push(m);
        return true;
    }
    // Scripted virtual gamepad (S35 tests): `keydown vpad attach xbox`, `keydown vpad axis ry 0.8`, `keydown vpad button south 1`, `keydown vpad gyro 0 1 0` ...
    if (name && std::strncmp(name, "vpad ", 5) == 0) return !down || vpad_command(name + 5);
    if (!name || !parse_input(name, &id)) return false;
    input::Event e;
    e.timestamp_ns = 0;
    switch (id.kind) {
        case InKind::Key:
            e.type = down ? input::EventType::KeyDown : input::EventType::KeyUp;
            e.u.key.scancode = id.code;
            e.u.key.keycode = static_cast<int32_t>(SDL_GetKeyFromScancode(static_cast<SDL_Scancode>(id.code), SDL_KMOD_NONE, false));
            break;
        case InKind::Mouse:
            e.type = down ? input::EventType::MouseButtonDown : input::EventType::MouseButtonUp;
            e.u.button.button = static_cast<uint8_t>(id.code);
            e.u.button.clicks = 1;
            e.u.button.x = s_mx;
            e.u.button.y = s_my;
            break;
        case InKind::Wheel:
            if (!down) return true;      // a notch has no release
            e.type = input::EventType::MouseWheel;
            e.u.wheel.dy = static_cast<float>(id.code);
            break;
        default: return false;
    }
    input::queue_push(e);
    return true;
}

namespace {
// One step of a finger (d down, m moved, u up, c canceled) as the events a touch screen makes; `mouse`: also the mouse events SDL makes
// from its first finger.
void push_finger(char kind, uint64_t id, float x, float y, uint64_t ticks_ns, bool mouse) {
    input::Event e;
    e.type = kind == 'd'   ? input::EventType::FingerDown
             : kind == 'u' ? input::EventType::FingerUp
             : kind == 'c' ? input::EventType::FingerCancel
                           : input::EventType::FingerMotion;
    e.u.finger = {id, x, y};
    e.timestamp_ns = ticks_ns;
    input::queue_push(e);
    if (!mouse) return;
    if (kind == 'c') {   // no point of its own: the button is let go where the finger was
        input::Event b;
        b.type = input::EventType::MouseButtonUp;
        b.flags = input::kFlagTouch;
        b.u.button = {1, 1, 0.f, 0.f};
        input::queue_push(b);
        return;
    }
    input::Event m;
    m.type = input::EventType::MouseMotion;
    m.flags = input::kFlagTouch;
    m.u.motion.x = x;
    m.u.motion.y = y;
    input::queue_push(m);
    if (kind == 'm') return;
    input::Event b;
    b.type = kind == 'd' ? input::EventType::MouseButtonDown : input::EventType::MouseButtonUp;
    b.flags = input::kFlagTouch;
    b.u.button = {1, 1, x, y};
    input::queue_push(b);
}
}  // namespace

void headset_fingers() {
#if defined(__ANDROID__)
    if (!os::xr_ready()) return;
    const bool overlay = g().overlay && g().overlay->blocks_game();   // its menu and its prompts are drawn over the whole window
    vr::overlay_up.store(overlay, std::memory_order_relaxed);
    os::xr_touches(overlay || vr::menu_takes_touches.load(std::memory_order_relaxed));
    const mm::Rect r = mm::picture_rect(frame_geometry());
    os::XrTouch t[16];
    for (size_t n; (n = os::xr_touch(t, std::size(t))) > 0;)
        for (size_t i = 0; i < n; ++i)
            push_finger(t[i].kind, 1ull << 40, static_cast<float>(r.x + t[i].u * r.w), static_cast<float>(r.y + t[i].v * r.h), t[i].ns, true);   // an id no touch screen gives
#endif
}

// Scripted fingers: each command becomes the events a touch screen makes, at the picture point it names (window pixels through the
// picture rectangle, so a point means the same on any window shape). Finger 0 also moves and clicks the pointer, as SDL does for the first
// finger of a touch screen, and those mouse events carry kFlagTouch as the platform layer marks SDL's (touch_route.h). A cancel ('c')
// has no point: its event and the button release carry none. A mouse command ('M') is a real mouse's left click there: motion, down, up,
// flags 0.
void test_fingers() {
    const mm::Rect r = mm::picture_rect(frame_geometry());
    tt::FingerCmd cmd[32];
    for (size_t n; (n = tt::poll_fingers(cmd, std::size(cmd))) > 0;) {
        for (size_t i = 0; i < n; ++i) {
            const tt::FingerCmd& c = cmd[i];
            const float x = static_cast<float>(r.x + c.u * r.w), y = static_cast<float>(r.y + c.v * r.h);
            if (c.kind == 'M') {
                input::Event m;
                m.type = input::EventType::MouseMotion;
                m.u.motion.x = x;
                m.u.motion.y = y;
                input::queue_push(m);
                for (const auto t : {input::EventType::MouseButtonDown, input::EventType::MouseButtonUp}) {
                    input::Event b;
                    b.type = t;
                    b.u.button = {1, 1, x, y};
                    input::queue_push(b);
                }
                continue;
            }
            uint64_t at = 0;
            if (c.t_ns) {   // the line's arrival on the events' clock (SDL_GetTicksNS), as a touch screen's event carries its own time
                const uint64_t ticks = SDL_GetTicksNS(), age = qpc::now_ns() - std::min(qpc::now_ns(), c.t_ns);
                at = ticks > age ? ticks - age : 0;
            }
            push_finger(c.kind, c.id, x, y, at, c.id == 0);
        }
    }
}

// A photo is the game's picture alone: the letterbox bars around it (an upright phone, [display] keep_aspect) are cut off.
bool photo_provider(screenshot::Photo&& photo) {
    G& st = g();
    if (!st.renderer || !photo.picture) return false;
    const mm::Geometry geo = frame_geometry();
    const mm::Rect r = mm::picture_rect(geo);
    const double ww = std::max(1, geo.win_w), wh = std::max(1, geo.win_h);
    const double left = r.x / ww, top = r.y / wh, wide = r.w / ww, tall = r.h / wh;
    photo.picture = [picture = std::move(photo.picture), left, top, wide, tall](std::vector<uint8_t>&& px, uint32_t w, uint32_t h) {
        const uint32_t cw = std::min(w, static_cast<uint32_t>(std::lround(wide * w))), ch = std::min(h, static_cast<uint32_t>(std::lround(tall * h)));
        if (px.empty() || cw == 0 || ch == 0 || (cw + 2 >= w && ch + 2 >= h)) return picture(std::move(px), w, h);
        const uint32_t x = std::min(w - cw, static_cast<uint32_t>(std::lround(left * w))), y = std::min(h - ch, static_cast<uint32_t>(std::lround(top * h)));
        for (uint32_t row = 0; row < ch; ++row)   // forwards in place: a row never moves behind one that is still to be read
            std::memmove(px.data() + size_t{row} * cw * 4, px.data() + (size_t{y + row} * w + x) * 4, size_t{cw} * 4);
        px.resize(size_t{cw} * ch * 4);
        picture(std::move(px), cw, ch);
    };
    return st.renderer->capture_photo(std::move(photo));
}

// The screenshot provider (nxrt/screenshot.h; @shot in a script, a mod's screenshot): the renderer writes the next presented frame as a PNG.
bool screenshot_provider(const char* path, bool bare, void*) {
    G& st = g();
    if (!st.renderer || !path) return false;
    DeleteFileA(path);
    if (std::strstr(path, "nvntrace_")) nvn::backend_trace_next_frame();   // `@shot nvntrace_<name>`: also trace the frame that is captured
    // The caller is the game's thread at a frame boundary, and the capture happens at the render thread's next end of frame, which
    // needs the game's next frame: waiting here for the file held every shot for the 5 s timeout. Wait only for an earlier request to
    // be taken (one capture path at a time), then return; the file is written on a worker and the test runner waits for it at exit.
    // A mod's (bare) request comes from a game thread inside a hook or an event: it never waits, a busy slot answers false at once.
    const int tries = bare ? 1 : 200;
    for (int i = 0; i < tries; ++i) {
        if (st.renderer->request_screenshot(path, bare)) return true;
        if (i + 1 < tries) Sleep(5);
    }
    return false;
}

// The self-test's window onto play mode: the same entry points the settings page uses.
class SelfTestHostImpl : public SelfTestHost {
public:
    bool set(const std::string& key, const std::string& value) override {
        G& st = g();
        Settings s = ui_host().settings();
        const double d = std::atof(value.c_str());
        if (key == "vsync") s.display.vsync = d != 0;
        else if (key == "fps_cap" || key == "fps_limit") s.display.fps_cap = static_cast<int>(d);
        else if (key == "window_mode") s.display.window_mode = value;
        else if (key == "yaw_source") s.mouse.yaw_rad = rad_per_count(d);
        else if (key == "pitch_source") s.mouse.pitch_rad = rad_per_count(d);
        else if (key == "invert_y") s.mouse.invert_y = d != 0;
        else if (key == "invert_x") s.mouse.invert_x = d != 0;
        else if (key == "fps") s.fps.show = d != 0;
        else if (key == "fps_in_shots") s.fps.in_screenshots = d != 0;
        else if (key == "fps_corner") {
            if (!parse_corner(value, &s.fps.corner)) return false;
        } else if (key == "fps_detail") s.fps.detail = std::clamp(static_cast<int>(d), 0, 2);
        else if (key == "prompt_style") {
            if (!parse_prompt_style(value, &s.prompts.style)) return false;
        } else return false;
        ui_host().apply(s);
        (void)st;
        return true;
    }
    std::string present_mode() override { G& st = g(); return st.renderer ? gfx::present_mode_name(st.renderer->present_mode()) : ""; }
    // The settings files as the game reads them: the player's own file (it holds the player's part) and then the shared one.
    std::string settings_text() override {
        G& st = g();
        std::string text;
        for (const std::string& path : {st.files.player, st.files.shared}) {
            FILE* f = path.empty() ? nullptr : std::fopen(path.c_str(), "rb");
            if (!f) continue;
            char buf[4096];
            size_t n;
            while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) text.append(buf, n);
            std::fclose(f);
            text += '\n';
        }
        return text;
    }
};

SelfTestHost* selftest_host() {
    static SelfTestHostImpl h;
    return &h;
}

}  // namespace detail
}  // namespace nxrt::play
