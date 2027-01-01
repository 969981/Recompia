// SPDX-License-Identifier: GPL-3.0-or-later
// A headset's views inside the world (nxrt/vr.h): what the game draws as 2D over a place in the world (speech bubbles, icons and gauges over
// heads, the interaction prompt) is put on the canvas where that place is in the game's picture. The canvas is on a panel in the room there,
// so the same point of it lies elsewhere. Each such widget is a sign at its place in the world (nxrt/vr_signs.h): it is moved to a part of the
// picture where nothing else is drawn, and the headset's side hangs that part over its character or thing. Without a free part or a place
// it goes to where the line from the head to its place meets the panel, or to the panel's edge on that side.
// Installed only in a headset.
//
// A widget is a layout instance (pkp_layout.h); its place is its first pane's position. The panes are moved at their draw, as
// pkp_prompt_scale.cpp does it: pictures and texts by their matrix, a window pane by the quads of its nine parts. The game's own matrices are
// put back before the next frame.
#include "ui/pkp_vr_prompts.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string_view>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_resident_census.h"
#include "core/pkp_settings.h"
#include "input/pkp_aim.h"
#include "input/pkp_kbm.h"
#include "input/pkp_play.h"
#include "nxrt/config.h"
#include "nxrt/gfx_tuning.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "nxrt/vr.h"
#include "nxrt/vr_signs.h"
#include "render/pkp_phone_res.h"
#include "render/pkp_shoulder_camera.h"
#include "render/pkp_view_projection.h"
#include "ui/pkp_key_guide.h"
#include "ui/pkp_menu_internal.h"
#include "ui/pkp_screens.h"

namespace nxrt::games::pkp {
namespace {

using guest::ok;
using guest::rd;

// The layout ids (the game's own list of names) of what stands over a place in the world.
constexpr uint32_t kOverPlaces[] = {
    1203416864,   // the speech bubble over a head
    4035013994,   // the gauge over a head
    2881786910,   // the icon over a head
    1886527780,   // the attention icon over a head
    2677541814,   // the parts gauge over a head
    291948134,    // the interaction prompt (A / Y / X)
    // cards, with a place of their own instead (kCards)
    2259553237,   // the habitats nearby
    4095396525,   // what was picked up
    4250596840,   // a message ("... too much stuff")
};
constexpr struct { uint32_t id; vr::Stand stand; } kCards[] = {{kOverPlaces[6], vr::Stand::Rim}, {kOverPlaces[7], vr::Stand::Bar}, {kOverPlaces[8], vr::Stand::Ahead}};
constexpr uint32_t kCardParts = 1689285569;   // who lives in the habitats nearby: layouts of their own, which lie on that card
// The item bar and the move dial of play, at the picture's bottom; the bag has the same slots further up.
constexpr uint32_t kBar[] = {layout::kLayHandyRow, layout::kLayMoveHud};
constexpr uint32_t kHint = 881468973, kHintTwo = 3224046369, kWheel = 3265178779;   // one button hint, one with two buttons; the move wheel's fields
constexpr uint32_t kBubble = kOverPlaces[0], kPrompt = kOverPlaces[5];
constexpr int kScanEvery = 30;   // game frames between two looks at the layout pools

struct Moved { uint64_t mp = 0; float base[2] = {}, wrote[2] = {}; };
struct Widget { uint64_t root = 0; float dx = 0, dy = 0, y = 0; };   // y: its root's own, before the move
// How far below its root a widget is drawn, in canvas pixels: in the frame before, and in this one so far.
struct Reach { float was = 150, now = -1e9f; };
// A widget as a sign: how far its panes reach from its root (canvas pixels, y down), where in the picture it is drawn, and whose it is.
struct Hang { vr::Box reach = {-170, -110, 170, 60}, now = {1e9f, 1e9f, -1e9f, -1e9f}; float x = -1, y = -1; uint64_t of = 0; bool on = false, known = false; int unseen = 0; uint64_t window = 0; int lost = 0; };   // window: the part of a bubble its place and reach are taken from; lost: frames without it
struct Known { float tall = 100; uint64_t view = 0; bool hidden = false; int looked = 0; };   // of a character: its height, what the bubble over it shows (layout::kBubbleView; 0 none), if something is before it, frames until the next look
struct Being { uint64_t who = 0; float tall = 0; bool speaks = false, hidden = false; };   // speaks: a bubble of it is on the screen
struct Hint { float left = 1e9f, now = 1e9f, last = 0, lasts = 0, wide = 0, wides = 0; uint8_t seen = 0, alpha = 0; };   // a button hint: where its first and its last icon begin and how wide its text is (canvas pixels), how far the icon is faded in; in the frame before and so far
struct Lent { uint64_t at; uint32_t was, now; };
constexpr uint64_t kPartMatrix = 0xb0;                // of a window's part: the matrix it is drawn with
constexpr float kHeard = 2000;                        // from the eyes to a speaker: further away its bubble would be larger than all of it
constexpr float kFar = 4000;                          // world units from the player: further away is not looked for
struct State {
    uint64_t base = 0;
    bool closing = false;                          // the menu has left the game's stack and is still seen
    std::unordered_map<uint64_t, Hang> hung;       // layout instance -> its sign
    std::vector<vr::Box> taken, taken_now;         // what else is drawn, in the frame before and in this one so far
    std::vector<Being> beings;
    std::vector<std::array<float, 3>> things;      // what lies on the ground
    std::unordered_map<uint64_t, Known> known;     // of a character, asked now and then
    std::vector<uint64_t> spoke;                   // whose bubble this frame's signs have
    view_projection::View view;                    // this frame's, from its first sign on
    bool seen = false, told = false;
    int age = 0;
    vr::Signs out;
    std::mutex m;                                  // the draws run on the game's worker threads
    std::unordered_map<uint64_t, uint32_t> ids;    // layout instance -> id: those of kOverPlaces
    std::unordered_map<uint64_t, Widget> widgets;  // layout instance -> its move this frame
    std::unordered_map<uint64_t, Moved> moved;     // pane -> its matrix this frame
    std::unordered_map<uint64_t, Reach> below;     // layout instance -> how far down it reaches
    std::unordered_map<uint64_t, uint64_t> windows;   // window pane -> its widget's layout, kept
    std::unordered_set<uint64_t> focus;            // the parts that are the row "(Hold) Focus" now
    uint64_t card = 0, card_root = 0;              // the card of the habitats nearby, as last drawn
    int until_scan = 0;
    std::unordered_map<uint64_t, Hint> hint;       // by layout
    std::vector<Lent> lent;                        // what with_pill has changed in this frame
    int wheel = -10;                               // g.age when the move wheel was drawn last
    float hints[2] = {1e9f, -1e9f}, hints_now[2] = {1e9f, -1e9f};   // the button hints' left and right end (canvas pixels), in the frame before and so far
};
State g;

bool of_bar(uint32_t id) { return std::find(std::begin(kBar), std::end(kBar), id) != std::end(kBar); }
bool over_place(uint32_t id) { return std::find(std::begin(kOverPlaces), std::end(kOverPlaces), id) != std::end(kOverPlaces); }
bool wanted(uint32_t id) { return over_place(id) || of_bar(id) || id == kCardParts || id == kHint || id == kHintTwo || id == kWheel; }

void note_layout(uint64_t placeable, uint32_t id) {
    if (!wanted(id)) return;
    const uint64_t obj = guest::deref(placeable + menu_detail::kPlaceableObj), lay = obj ? guest::deref(obj + menu_detail::kObjLayout) : 0;
    if (lay) g.ids[lay] = id;
}

// The layout instances in the UI manager's two pools (pkp_menu_scan.cpp scan()); used or free does not matter, only drawn ones are asked for.
void scan_pools() {
    using namespace menu_detail;
    const uint64_t mgr = guest::deref(g.base + layout::kUiMgr);
    if (!mgr) return;
    g.ids.clear();
    for (const uint64_t pool : {kPoolA, kPoolB}) {
        uint64_t list[2] = {};
        if (!guest::read(mgr + pool + kPoolEntries, list, sizeof list) || !list[0] || list[1] > kMaxPoolEntries || !ok(list[0], list[1] * 8 + 1)) continue;
        for (uint64_t i = 0; i < list[1]; ++i) {
            const uint64_t e = rd<uint64_t>(list[0] + 8 * i);
            if (!ok(e, 48)) continue;
            const uint32_t id = rd<uint32_t>(e + 8);
            if (pool == kPoolB) { note_layout(rd<uint64_t>(e), id); continue; }
            uint64_t v[2] = {};
            if (!wanted(id) || !guest::read(rd<uint64_t>(e + kEntInstances), v, sizeof v) || !v[0] || v[1] > kMaxInstances || !ok(v[0], v[1] * 8 + 1)) continue;
            for (uint64_t k = 0; k < v[1]; ++k)
                if (const uint64_t plc = rd<uint64_t>(v[0] + 8 * k)) note_layout(plc, id);
        }
    }
}

// The widget the pane belongs to: the outermost layout of kOverPlaces among its ancestors, and that layout's first pane. on_card: it is one of kCardParts.
uint64_t widget_of(uint64_t pane, uint64_t* root, bool* on_card = nullptr) {
    uint64_t found = 0;
    bool part = false;
    for (int d = 0; pane && d < 16 && ok(pane, layout::kPaneNameLen + 2); ++d, pane = rd<uint64_t>(pane + layout::kPaneParent)) {
        const uint64_t lay = rd<uint64_t>(pane + layout::kPaneLayout);
        const auto it = g.ids.find(lay);
        if (it == g.ids.end()) continue;
        if (over_place(it->second)) found = lay, *root = pane;
        part |= it->second == kCardParts;
    }
    if (found || !part || !g.hung.contains(g.card) || !ok(g.card_root, layout::kPaneNameLen + 2)) return found;
    if (on_card) *on_card = true;
    return *root = g.card_root, g.card;
}

float canvas_x(float x) { return menu_detail::kCanvasW * 0.5f * (1 + x / (play_ui_canvas_width() * 0.5f)); }
float canvas_y(float y) { return menu_detail::kCanvasH * 0.5f * (1 - y / (play_ui_canvas_height() * 0.5f)); }

// The root's own place at this moment, also after our move of it.
bool root_at(uint64_t root, float out[2]) {
    const uint64_t mp = rd<uint64_t>(root + layout::kPaneWorld);
    if (!ok(mp, 64)) return false;
    out[0] = rd<float>(mp + 48), out[1] = rd<float>(mp + 52);
    if (const auto it = g.moved.find(root); it != g.moved.end() && it->second.mp == mp && it->second.wrote[0] == out[0] && it->second.wrote[1] == out[1]) out[0] = it->second.base[0], out[1] = it->second.base[1];
    return std::isfinite(out[0]) && std::isfinite(out[1]);
}

void place_of(uint64_t who, float out[3]) { std::memcpy(out, reinterpret_cast<const void*>(who + layout::kPosition), 12); }

// Whose the widget at u, v (-1..1, y up) is: the character, or the thing on the ground for a prompt, whose top is nearest to it in the picture.
// False: nobody's in sight.
bool whose(Hang& h, uint32_t id, float u, float v, vr::Sign& s) {
    if (id == kPrompt) {   // the game draws it beside the player on its flat picture, whatever it is for: over what they face, a block before them
        const uint64_t own = aim::player();
        if (!own || !ok(own + layout::kPosition, 12) || !ok(own + layout::kHeading, 4)) return false;
        float me[3], at[64][3], up[64];
        uint64_t who[64];
        int n = 0;
        place_of(own, me);
        float tall = 100;
        for (const Being& b : g.beings) {
            if (b.who == own) tall = b.tall;
            else if (n < 64 && ok(b.who + layout::kPosition, 12)) place_of(b.who, at[n]), up[n] = b.tall + 12, who[n++] = b.who;
        }
        for (const auto& t : g.things)
            if (n < 64) std::copy(t.begin(), t.end(), at[n]), up[n] = 50, who[n++] = 0;
        const float yaw = rd<float>(own + layout::kHeading), fx = std::sin(yaw), fz = std::cos(yaw);
        constexpr float kBlock = 100;
        const int i = vr::faced(me, fx, fz, kBlock, 1.5f * kBlock, at, n);
        s.at[0] = i < 0 ? me[0] + kBlock * fx : at[i][0], s.at[1] = i < 0 ? me[1] + tall + 12 : at[i][1] + up[i], s.at[2] = i < 0 ? me[2] + kBlock * fz : at[i][2];
        h.of = i < 0 ? 0 : who[i];
        return s.over = std::isfinite(yaw);
    }
    if (!g.seen) g.view = view_projection::capture(g.base, 0), g.seen = true;
    if (!g.view.valid) return false;
    if (id == kBubble) {   // the game says who has one: also of somebody beside or behind the picture, whose bubble it holds at the rim
        const Being* is = nullptr;
        float least = 1e9f;
        for (const Being& b : g.beings) {
            if (!b.speaks || !ok(b.who + layout::kPosition, 12) || std::find(g.spoke.begin(), g.spoke.end(), b.who) != g.spoke.end()) continue;
            float p[3];
            place_of(b.who, p), p[1] += b.tall + 12;
            const view_projection::Clip c = view_projection::to_clip(g.view, p);
            const float off = c.w <= view_projection::kNear ? 100 : std::min(std::hypot(c.x / c.w - u, (g.view.matrix ? g.view.y_sign : 1) * c.y / c.w - v), 99.f);
            if (off < least) least = off, is = &b, std::copy(p, p + 3, s.at);
        }
        if (is) return g.spoke.push_back(h.of = is->who), !is->hidden;
    }
    float best = 1;
    const auto close_by = [&](const float p[3], float wide, float high) {
        const view_projection::Clip c = view_projection::to_clip(g.view, p);
        if (c.w <= view_projection::kNear) return false;
        const float dx = (c.x / c.w - u) / wide, dy = (g.view.matrix ? g.view.y_sign * c.y / c.w : c.y / c.w) - v, off = dx * dx + dy * dy / (high * high);
        if (off >= best) return false;
        best = off;
        std::copy(p, p + 3, s.at);
        return true;
    };
    const uint64_t was = std::exchange(h.of, 0);
    float top[3];
    for (const Being& b : g.beings) {
        if (!ok(b.who + layout::kPosition, 12)) continue;
        place_of(b.who, top);
        top[1] += b.tall + 12;
        if (close_by(top, 0.14f, 0.35f)) h.of = b.who, s.over = true;
    }
    if (best < 1) return true;
    // out of the picture the game holds it at the rim: still the one it was over
    const auto b = std::find_if(g.beings.begin(), g.beings.end(), [&](const Being& x) { return x.who == was; });
    if (was && b != g.beings.end() && ok(was + layout::kPosition, 12)) {
        place_of(was, s.at), s.at[1] += b->tall + 12, s.over = true, h.of = was;
        return true;
    }
    return false;
}

bool signs_on() { return vr::counter_apart.load(std::memory_order_relaxed); }

// The widget as a sign, at its first pane in a frame: whose, and where in the picture.
bool hang(uint64_t lay, uint32_t id, float x, float y) {
    Hang& h = g.hung[lay];
    h.on = false;
    if (!h.known || g.out.count >= vr::kSigns || !signs_on()) return false;
    vr::Sign s = {static_cast<uint32_t>(lay >> 4) | 1u, {}, {}, true};
    if (const auto* card = std::find_if(std::begin(kCards), std::end(kCards), [&](const auto& k) { return k.id == id; }); card != std::end(kCards)) {
        s.stand = card->stand;
    } else if (!whose(h, id, x / (play_ui_canvas_width() * 0.5f), y / (play_ui_canvas_height() * 0.5f), s)) return false;
    constexpr float kRim = 6;
    const float w = h.reach.x1 - h.reach.x0 + 2 * kRim, t = h.reach.y1 - h.reach.y0 + 2 * kRim;
    static std::vector<vr::Box> no;   // under g.m
    no = g.taken;
    for (int i = 0; i < g.out.count; ++i) {
        const float* f = g.out.sign[i].from;
        no.push_back({f[0] * menu_detail::kCanvasW, f[1] * menu_detail::kCanvasH, f[2] * menu_detail::kCanvasW, f[3] * menu_detail::kCanvasH});
    }
    if (const vr::CounterAt at = vr::counter_at.load(std::memory_order_relaxed); at.right) no.push_back({0, at.of(at.top) * menu_detail::kCanvasH, at.of(at.right) * menu_detail::kCanvasW, at.of(at.bottom) * menu_detail::kCanvasH});
    const vr::Box all = {8, 40, menu_detail::kCanvasW - 8, vr::kBarFrom * menu_detail::kCanvasH - 6};
    const vr::Box is = {h.x, h.y, h.x + w, h.y + t};
    if (h.x < 0 || is.x1 > all.x1 || is.y1 > all.y1 || std::any_of(no.begin(), no.end(), [&](const vr::Box& b) { return vr::meets(is, b); })) {
        if (!vr::free_place(w, t, all, no.data(), static_cast<int>(no.size()), h.x, h.y)) { h.x = -1; return false; }
    }
    const float from[4] = {h.x / menu_detail::kCanvasW, h.y / menu_detail::kCanvasH, (h.x + w) / menu_detail::kCanvasW, (h.y + t) / menu_detail::kCanvasH};
    std::copy(from, from + 4, s.from);
    g.out.sign[g.out.count++] = s;
    vr::signs_drawn(g.out);
    return h.on = true;
}

bool is_card(uint32_t id) { return std::any_of(std::begin(kCards), std::end(kCards), [&](const auto& k) { return k.id == id; }); }
constexpr float kAway = 4;   // so many pictures down

// Where a widget is measured from: the first part of it that can be seen. Every layout's root is the middle of the screen, and the game moves what is in it.
uint64_t from_of(uint64_t lay, uint64_t root) {
    const Hang& h = g.hung[lay];
    return h.window && ok(h.window, layout::kPaneNameLen + 2) ? h.window : root;
}

// How far a sign goes from at, the place of what it is measured from, to its fixed part of the picture (the layouts' units, y up).
void to_part(const Hang& h, const float at[2], float* dx, float* dy) {
    *dx = (h.x + 6 - h.reach.x0 - canvas_x(at[0])) / menu_detail::kCanvasW * play_ui_canvas_width();
    *dy = -(h.y + 6 - h.reach.y0 - canvas_y(at[1])) / menu_detail::kCanvasH * play_ui_canvas_height();
}

// A pane that only holds others: it has a size, up to the whole picture's, and nothing to see.
bool is_null(uint64_t pane) {
    const uint64_t n = rd<uint64_t>(pane + layout::kPaneName);
    return ok(n, 5) && (std::memcmp(reinterpret_cast<const void*>(n), "Null_", 5) == 0 || std::memcmp(reinterpret_cast<const void*>(n), "scl_r", 5) == 0);
}

// How far the widget moves this frame, in the layouts' units (y up); its root's matrix is still the game's own at the first call of a frame.
const Widget* widget(uint64_t lay, uint64_t root) {
    const auto [it, fresh] = g.widgets.try_emplace(lay);
    Widget& w = it->second;
    // A sign goes to a fixed part of the picture from wherever its root is now: a frame's draws can go on while the next one is made, and with one
    // move for all of them the text and its bubble came apart.
    if (float at[2]; root_at(from_of(lay, root), at)) {
        if (fresh ? hang(lay, g.ids[lay], at[0], at[1]) : g.hung[lay].on) {
            w.root = root, w.y = at[1];
            to_part(g.hung[lay], at, &w.dx, &w.dy);
            return &w;
        }
    }
    if (!fresh) return &w;
    w.root = root;
    // The game keeps spare ones with nothing to see in them: such a one took the speaker, and the bubble that is seen stayed flat at the rim. So the first
    // frame of each is drawn past the picture's bottom, and only what was seen in the frame before becomes a sign.
    // One without a place in the world is not shown either: a bubble whose speaker cannot be seen or is too far away, and all of them while signs are
    // off for a moment (a wheel opens or closes). Flat it would hang in the sky.
    if (!is_card(g.ids[lay]) || (!g.hung[lay].known && signs_on())) {
        w.dy = -kAway * play_ui_canvas_height();
        return &w;
    }
    const uint64_t mp = rd<uint64_t>(root + layout::kPaneWorld);
    if (!ok(mp, 64)) return &w;
    const float x = rd<float>(mp + 48), y = rd<float>(mp + 52), hw = play_ui_canvas_width() * 0.5f, hh = play_ui_canvas_height() * 0.5f;
    const float at[2] = {x / hw, y / hh};
    float to[2], cut;
    w.y = y;
    if (is_card(g.ids[lay])) return &w;   // it stays where the game has it
    if (!std::isfinite(x) || !std::isfinite(y) || !vr::on_panel(at, to, &cut)) return &w;
    // the rows below the cut are shown elsewhere: all of the widget stays above it
    if (cut < 1) to[1] = std::max(to[1], 1 - 2 * cut + (std::min(g.below[lay].was, 300.0f) + 8) / (0.5f * menu_detail::kCanvasH));
    w.dx = to[0] * hw - x, w.dy = to[1] * hh - y;
    return &w;
}

// While a menu or the move wheel is up the picture is on one large panel: the bar of play, still fading or already back, would jump up there with it. It is drawn
// past the picture's bottom then.
bool bar_away(uint64_t pane, uint64_t mp) {
    if (g.out.over != vr::Over::Screen || !(canvas_y(rd<float>(mp + 52)) > vr::kBarFrom * menu_detail::kCanvasH)) return false;
    for (int d = 0; pane && d < 16 && ok(pane, layout::kPaneNameLen + 2); ++d, pane = rd<uint64_t>(pane + layout::kPaneParent))
        if (const auto it = g.ids.find(rd<uint64_t>(pane + layout::kPaneLayout)); it != g.ids.end() && of_bar(it->second)) return true;
    return false;
}
bool is_window(uint64_t pane) {
    const uint64_t name = rd<uint64_t>(pane + layout::kPaneName);
    return ok(name, 6) && std::memcmp(reinterpret_cast<const void*>(name), "Win", 3) == 0;
}

// A window's parts are drawn with matrices of their own, which are moved here, at its draw, as every other pane's. Moved in
// their quads (hook_quad) instead they lagged: those are built earlier, and in one of four frames in which the game moved a prompt it did so only after that.
void shift(uint64_t pane, uint64_t mp, float dx, float dy, bool part = false) {
    if (!part && is_window(pane))
        for (uint64_t p = pane + layout::kWindowParts, i = 0; i < 9; ++i, p += layout::kWindowPartStride)
            if (ok(p + kPartMatrix, 64) && rd<float>(p + kPartMatrix + 60) == 1) shift(p, p + kPartMatrix, dx, dy, true);
    Moved& v = g.moved[pane];
    if (v.mp == mp && rd<float>(mp + 48) == v.wrote[0] && rd<float>(mp + 52) == v.wrote[1]) return;
    v.mp = mp;
    v.base[0] = rd<float>(mp + 48), v.base[1] = rd<float>(mp + 52), v.wrote[0] = v.base[0] + dx, v.wrote[1] = v.base[1] + dy;
    guest::wr<float>(mp + 48, v.wrote[0]), guest::wr<float>(mp + 52, v.wrote[1]);
}
void send_away(uint64_t pane, uint64_t mp) { shift(pane, mp, 0, -kAway * play_ui_canvas_height()); }

// The move wheel's button hints are at the picture's lower right corner, which is far from the wheel for somebody inside the view: they go right under it.
// True: the pane is one of them and has been moved.
bool under_wheel(uint64_t pane, uint64_t mp) {
    const auto it = g.ids.find(rd<uint64_t>(pane + layout::kPaneLayout));
    if (it == g.ids.end()) return false;
    if (it->second == kWheel && std::exchange(g.wheel, g.age) != g.age && !std::exchange(g.out.wheel, true)) vr::signs_drawn(g.out);
    if (it->second != kHint || g.age - g.wheel > 1) return false;
    float m[16];
    std::memcpy(m, reinterpret_cast<const void*>(mp), sizeof m);
    if (const auto v = g.moved.find(pane); v != g.moved.end() && v->second.mp == mp && v->second.wrote[0] == m[12] && v->second.wrote[1] == m[13]) return true;
    if (menu_detail::Pane r; rd<uint8_t>(pane + menu_detail::kPaneAlpha) && is_window(pane) && menu_detail::rect_from(m, m[14], rd<uint32_t>(pane + layout::kPaneSize), rd<uint8_t>(pane + layout::kPaneAnchor), &r))
        g.hints_now[0] = std::min(g.hints_now[0], r.x0), g.hints_now[1] = std::max(g.hints_now[1], r.x1);
    if (g.hints[0] > g.hints[1]) return send_away(pane, mp), true;   // not measured yet
    constexpr float kUp = 0.115f;   // of the picture's height: from the bottom row to under the lowest name
    shift(pane, mp, (0.5f - 0.5f * (g.hints[0] + g.hints[1]) / menu_detail::kCanvasW) * play_ui_canvas_width(), kUp * play_ui_canvas_height());
    return true;
}

// "Run" is B held to the game, and here B jumps: its row in the list of play's prompts shows the other way to run, the left stick pressed while walking.
// "(Hold) Focus" in that list and "Take Out" under the item bar are both ZL to the game; with the headset's table one is a long press of one
// button and the other a tap of another, and the atlas has one picture for the two, the tap's.
void row_filled(::Ctx* c, const key_guide::Part& p) {
    const bool ours = p.row && vr::touch_pad.load(std::memory_order_relaxed) && vr::button_signs[0].load(std::memory_order_relaxed);
    if (ours && p.row == key_guide::guide_row(c, layout::kGuideRun)) key_guide::set_icon(c, p, layout::kActionRunStick);
    if (ours && vr::over.load(std::memory_order_relaxed) == vr::Over::Play && p.row == key_guide::guide_row(c, layout::kGuideSwitch)) key_guide::set_icon(c, p, layout::kActionRightStick);
    const uint64_t lay = key_guide::layout_of(c, p);
    const bool focus = ours && p.row == key_guide::guide_row(c, layout::kGuideFocus);
    std::lock_guard<std::mutex> lk(g.m);
    if (focus) g.focus.insert(lay);
    else g.focus.erase(lay);   // the parts are used again for other rows
}

// With a block our own hand took, the game's hand is empty, and the row under the item bar offers what an empty hand does. Instead: what the buttons do with that
// block. Turning is not among them: such a block goes down the way the character looks.
void row_laid_out(::Ctx* c, uint64_t widget) {
    static uint64_t changed = 0;   // the widget with our two in it; the guest thread that lays it out only
    const bool ours = vr::own_block.load(std::memory_order_relaxed) && vr::touch_pad.load(std::memory_order_relaxed);
    key_guide::Entries e;
    if (key_guide::entries(widget, &e)) {   // the bar's row with a thing in the hand
        bool out = false, verb = false;
        for (uint64_t i = 0; i < e.count; ++i) out |= e.id(i) == layout::kGuidePutAway, verb |= e.id(i) == layout::kGuideItemVerb;
        if (out) vr::item_verb.store(verb, std::memory_order_relaxed);
    }
    // In play the row also says what chooses in the bar, the right stick pressed and pushed; the game shows that nowhere
    if (!ours && vr::touch_pad.load(std::memory_order_relaxed) && vr::over.load(std::memory_order_relaxed) == vr::Over::Play && key_guide::entries(widget, &e)) {
        bool idle = false, there = false;
        for (uint64_t i = 0; i < e.count; ++i) idle |= e.id(i) == layout::kGuideTakeOut, there |= e.id(i) == layout::kGuideSwitch;
        if (idle && !there) e.append(layout::kGuideSwitch);
    }
    if ((!ours && changed != widget) || !key_guide::entries(widget, &e)) return;
    constexpr uint16_t kSwap[2][2] = {{layout::kGuideTakeOut, layout::kGuidePlace}, {layout::kGuideChangeMoves, layout::kGuidePutAway}};
    uint64_t at[2] = {e.count, e.count};
    for (uint64_t i = 0; i < e.count; ++i)
        for (int k = 0; k < 2; ++k) if (e.id(i) == kSwap[k][ours ? 0 : 1]) at[k] = i;
    if (!ours) changed = 0;
    if (at[0] == e.count || at[1] == e.count) return;   // another row, or the game has filled it anew
    for (int k = 0; k < 2; ++k) e.set_id(at[k], kSwap[k][ours ? 1 : 0]);
    if (ours) changed = widget;
}

// Where else the picture has something: a sign must not be drawn over it. The large ones are backdrops.
void note_taken(uint64_t pane) {
    const uint64_t mp = rd<uint64_t>(pane + layout::kPaneWorld);
    if (g.taken_now.size() >= 512 || !ok(mp, 64) || !rd<uint8_t>(pane + menu_detail::kPaneAlpha)) return;
    float m[16];
    std::memcpy(m, reinterpret_cast<const void*>(mp), sizeof m);
    menu_detail::Pane r;
    if (!menu_detail::rect_from(m, m[14], rd<uint32_t>(pane + layout::kPaneSize), rd<uint8_t>(pane + layout::kPaneAnchor), &r) || !(r.x1 - r.x0 > 3) || !(r.y1 - r.y0 > 3)) return;
    if ((r.x1 - r.x0) * (r.y1 - r.y0) < 0.35f * menu_detail::kCanvasW * menu_detail::kCanvasH) g.taken_now.push_back({r.x0, r.y0, r.x1, r.y1});
}

// The prompt shows its button in a pale cross of all four, which says on a pad where the button is. Beside a thing in the world it is only a see-through
// purple patch: there the button stands alone. The set for X has the cross below its button and keeps it.
std::string_view name_of(uint64_t pane) {
    const uint64_t n = ok(pane, layout::kPaneNameLen + 2) ? rd<uint64_t>(pane + layout::kPaneName) : 0;
    const size_t len = n ? rd<uint16_t>(pane + layout::kPaneNameLen) : 0;
    return n && len < 64 && ok(n, len + 1) ? std::string_view(reinterpret_cast<const char*>(n), len) : std::string_view();
}
char set_of(uint64_t pane) {   // of the prompt's three: 'A', 'Y', 'X'; 0 none
    const std::string_view set = name_of(rd<uint64_t>(pane + layout::kPaneParent));
    return set.starts_with("Null_set_") && set.size() == 10 ? set[9] : 0;
}
bool pale_key(uint64_t pane) {
    const std::string_view key = name_of(pane);
    const char set = set_of(pane);
    return (set == 'A' || set == 'Y') && key.starts_with("0000_key_1_") && key.size() == 17 && key[11] != set + ('a' - 'A');
}

// About how wide a hint's text is drawn, canvas pixels. Its pane holds no width, only the frame for the longest one there may be.
// ponytail: by kinds of letters, 3 pixels off at most for the six seen; the font's own table when another language shows a pill too long or short
float text_wide(uint64_t pane) {
    const uint64_t str = guest::deref(pane + 0x310), at = str ? rd<uint64_t>(str + 0x30) : 0, n = str ? rd<uint64_t>(str + 0x20) : 0;   // with the zero at its end
    if (!at || n < 2 || n > 200 || !ok(at, 2 * n)) return 0;
    float wide = 0;
    for (uint64_t i = 0; i + 1 < n; ++i) {   // UTF-16
        const uint16_t c = rd<uint16_t>(at + 2 * i);
        wide += c >= 0x2e80 ? 27.0f : c >= 0x80 ? 15.0f : c == 'M' || c == 'W' ? 20.0f : c == 'm' || c == 'w' ? 17.0f : c >= 'A' && c <= 'Z' && c != 'I' ? 15.0f : c && std::strchr(" ()iIjltfr.,:'!1-", c) ? 7.0f : 12.0f;
    }
    return wide;
}

// The hints of play are thin light letters without a backing, which nobody can read on a bright bush. The part has the pill of the menus' hints as well, see-through
// in play: it is shown, with the menus' dark letters.
void lend(uint64_t at, uint32_t value) {   // until the next frame's update
    if (const uint32_t was = rd<uint32_t>(at); was != value) g.lent.push_back({at, was, value}), guest::wr<uint32_t>(at, value);
}
void lend(uint64_t at, float value) { lend(at, std::bit_cast<uint32_t>(value)); }
void with_pill(uint64_t pane) {
    const auto it = g.ids.find(rd<uint64_t>(pane + layout::kPaneLayout));
    if (it == g.ids.end() || (it->second != kHint && it->second != kHintTwo) || g.out.over != vr::Over::Play) return;
    const std::string_view name = name_of(pane);
    const uint64_t mp = rd<uint64_t>(pane + layout::kPaneWorld);
    const uint8_t alpha = rd<uint8_t>(pane + menu_detail::kPaneAlpha);
    Hint& h = g.hint[it->first];
    menu_detail::Pane r;
    const auto rect = [&] {
        float m[16];
        return ok(mp, 64) && (std::memcpy(m, reinterpret_cast<const void*>(mp), sizeof m), menu_detail::rect_from(m, m[14], rd<uint32_t>(pane + layout::kPaneSize), rd<uint8_t>(pane + layout::kPaneAnchor), &r));
    };
    if ((name.starts_with("000_key_") || (it->second == kHintTwo && name.starts_with("0000_key_"))) && alpha && rect()) {
        h.now = std::min(h.now, r.x0), h.lasts = std::max(h.lasts, r.x0), h.alpha = std::max(h.alpha, alpha);
    } else if (is_window(pane) && !alpha && h.seen && rect()) {
        const uint64_t word = pane + (menu_detail::kPaneAlpha & ~size_t{3});
        lend(word, (rd<uint32_t>(word) & 0x00ffffffu) | static_cast<uint32_t>(h.seen) << 24);
        // it has room for a second button that play does not show, and for the longest text: its ends go up to the first button there is and to where the text ends
        constexpr float kEnd = 30, kTall = 0.84f, kText = 53, kAfter = 24;   // each end column's width; its share of the height, so that two rows do not touch; the text begins so far from its icon's left end; room after it
        const float per = play_ui_canvas_width() / menu_detail::kCanvasW, middle = static_cast<float>(rd<uint16_t>(pane + layout::kPaneSize)) - 2 * kEnd * per;
        const float less = std::clamp((h.left - 4 - r.x0) * per, 0.0f, std::max(middle - 1, 0.0f)), cut = h.wide > 0 ? std::clamp((r.x1 - h.last - kText - h.wide - kAfter) * per, 0.0f, std::max(middle - 1 - less, 0.0f)) : 0.0f;
        for (int i = 0; i < 9 && middle > 1; ++i) {
            const uint64_t m = pane + layout::kWindowParts + static_cast<uint64_t>(i) * layout::kWindowPartStride + kPartMatrix;
            if (!ok(m, 64) || rd<float>(m + 60) != 1) continue;
            lend(m + 48, rd<float>(m + 48) + (i < 3 ? less : i < 6 ? 0.5f * (less - cut) : -cut));
            if (i / 3 == 1) lend(m, rd<float>(m) * (middle - less - cut) / middle);
            if (const uint64_t row = pane + layout::kWindowParts + static_cast<uint64_t>(i / 3 * 3 + 1) * layout::kWindowPartStride + kPartMatrix + 52; i % 3 != 1 && ok(row, 4))   // towards the middle row
                lend(m + 52, rd<float>(row) + (rd<float>(m + 52) - rd<float>(row)) * kTall);
            lend(m + 20, rd<float>(m + 20) * kTall);
        }
    } else if (constexpr uint64_t kColours = 0x1c0; name == "TextBox_0000" && rd<uint32_t>(pane + kColours) == 0xfff0f0f0u) {   // its four corners, abgr; then its outline
        if (alpha) h.wides = std::max(h.wides, text_wide(pane));
        for (int i = 0; i < 4; ++i) lend(pane + kColours + 4 * i, 0xff211b1eu);
        lend(pane + 0x23c, 2u), lend(pane + 0x240, 1.0f), lend(pane + 0x244, 0xff000000u), lend(pane + 0x260, 0x01000200u);   // as the menus' text box has them
    }
}
// Before the next frame's update: as the game had them, where it has not written since (the layout can be gone).
void give_back() {
    for (auto it = g.lent.rbegin(); it != g.lent.rend(); ++it) if (ok(it->at, 4) && rd<uint32_t>(it->at) == it->now) guest::wr<uint32_t>(it->at, it->was);
    g.lent.clear();
    for (auto& [lay, h] : g.hint) h.left = std::exchange(h.now, 1e9f), h.last = std::exchange(h.lasts, 0.0f), h.wide = std::exchange(h.wides, 0.0f), h.seen = std::exchange(h.alpha, uint8_t{0});
}

int hook_draw(::Ctx* c, uint64_t, void* user) {
    const uint64_t pane = c->x[reinterpret_cast<uintptr_t>(user)];
    if (!pane || !vr::headset()) return 0;
    std::lock_guard<std::mutex> lk(g.m);
    if (!g.focus.empty() && g.focus.count(rd<uint64_t>(pane + layout::kPaneLayout)) && !focus_picture(pane)) {   // no picture is better than a false one
        const uint64_t mp = rd<uint64_t>(pane + layout::kPaneWorld);
        if (ok(mp, 64)) send_away(pane, mp);
        return 0;
    }
    if (!vr::inside()) return 0;
    with_pill(pane);
    uint64_t root = 0;
    bool on_card = false;
    const uint64_t lay = widget_of(pane, &root, &on_card);
    if (!std::exchange(g.told, true)) vr::signs_drawn(g.out);
    if (!lay) {
        const uint64_t mp = rd<uint64_t>(pane + layout::kPaneWorld);
        if (!ok(mp, 64)) { note_taken(pane); return 0; }
        if (!under_wheel(pane, mp)) {
            if (!bar_away(pane, mp)) { note_taken(pane); return 0; }
            send_away(pane, mp);
        }
        if (is_window(pane)) g.windows[pane] = 0;
        return 0;
    }
    if (!on_card && g.ids[lay] == kOverPlaces[6]) g.card = lay, g.card_root = root;
    const Widget& w = *widget(lay, root);
    const uint64_t mp = rd<uint64_t>(pane + layout::kPaneWorld);
    if (!ok(mp, 64)) return 0;
    if (g.ids[lay] == kPrompt && pale_key(pane)) { send_away(pane, mp); return 0; }
    if (is_window(pane)) g.windows[pane] = lay;
    const auto [it, fresh] = g.moved.try_emplace(pane);
    if (!fresh && it->second.mp == mp && rd<float>(mp + 48) == it->second.wrote[0] && rd<float>(mp + 52) == it->second.wrote[1]) return 0;   // else the game has placed it anew since
    float m[16];
    std::memcpy(m, reinterpret_cast<const void*>(mp), sizeof m);
    if (menu_detail::Pane r; rd<uint8_t>(pane + menu_detail::kPaneAlpha) && menu_detail::rect_from(m, m[14], rd<uint32_t>(pane + layout::kPaneSize), rd<uint8_t>(pane + layout::kPaneAnchor), &r) && std::isfinite(r.y1)) {
        const float half = 0.5f * menu_detail::kCanvasH;
        Hang& h = g.hung[lay];
        const bool shows = !is_null(pane);
        if (shows && !on_card && !h.window) h.window = pane;
        if (h.window == pane) h.lost = 0;
        if (float at[2]; shows && h.window && root_at(from_of(lay, root), at)) {
            const float x = canvas_x(at[0]), y = canvas_y(at[1]);
            vr::Box& n = g.hung[lay].now;
            const float wide = is_card(g.ids[lay]) ? 700.f : 330.f;
            n = {std::min(n.x0, std::max(r.x0 - x, -wide)), std::min(n.y0, std::max(r.y0 - y, -260.f)), std::max(n.x1, std::min(r.x1 - x, wide)), std::max(n.y1, std::min(r.y1 - y, 260.f))};
        }
        Reach& b = g.below[lay];
        b.now = std::max(b.now, r.y1 - half + w.y / (play_ui_canvas_height() * 0.5f) * half);
    }
    shift(pane, mp, w.dx, w.dy);
    return 0;
}

// Pill and cross are one picture in three columns: the outer one at the button's side has the cross and the pill's round end, the middle is plain, the other
// outer one is the other round end. So the first gets the last one's picture, turned round, and the middle reaches up to it.
struct Ends { float uv[24]; float half = 0; int cross = 0; };   // cross: the part with it
void only_pill(::Ctx* c, uint64_t window, int part) {
    static std::unordered_map<uint64_t, Ends> all;   // under g.m
    // of the outer column's 140 units, where the button's round end begins; the quads are in units of the layout camera, half as large again on a headset
    const float unit = play_ui_layout_scale(), from = 71 * unit;
    const uint64_t uv = c->x[23];                    // the quad's three sets of four corners, the caller's own copy
    const char set = set_of(window);
    if ((set != 'A' && set != 'Y') || !name_of(window).starts_with("Window_0200_base_keyguide_cross") || !ok(uv, sizeof Ends::uv)) return;
    Ends& e = all[window];
    float &half = c->v[0].f32[0], &x = c->v[2].f32[0];
    if (part == 1 || part == 7) {
        if (half < 40 * unit) { std::memcpy(e.uv, reinterpret_cast<const void*>(uv), sizeof e.uv), e.half = half; return; }
        e.cross = part;
        if (!e.half) return;
        const float out = part == 1 ? -1.f : 1.f;
        x += out * (half - from - e.half), half = e.half;
        for (int k = 0; k < 24; k += 4)
            for (int i = 0; i < 2; ++i) guest::wr<float>(uv + 4 * (k + i), e.uv[k + 2 + i]), guest::wr<float>(uv + 4 * (k + 2 + i), e.uv[k + i]);
    } else if (part == 4 && e.half && e.cross) {
        const float more = 0.5f * (140 * unit - from - 2 * e.half);
        half += more, x += e.cross == 1 ? -more : more;
    }
}

// A window pane's part: its quads carry the move (pkp_prompt_scale.cpp hook_quad), in the window's own units.
int hook_quad(::Ctx* c, uint64_t addr, void*) {
    if (!vr::inside() || rd<uint64_t>(c->x[29] + layout::kQuadReturn) != addr - layout::kQuadGeometry + layout::kWindowQuadReturn) return 0;
    const uint64_t draw = rd<uint64_t>(c->x[31] + layout::kQuadWindowDraw), part = guest::deref(draw + layout::kDrawPane);
    std::lock_guard<std::mutex> lk(g.m);
    for (const auto& [window, lay] : g.windows) {
        if (!lay) continue;
        if (part < window + layout::kWindowParts || part >= window + layout::kWindowParts + 9 * layout::kWindowPartStride) continue;
        uint64_t root = 0;
        if (widget_of(window, &root) != lay) return 0;   // the pane is another widget's now
        widget(lay, root);   // from its first pane on it has its place
        if (ok(rd<uint64_t>(window + layout::kPaneWorld), 64) && g.ids[lay] == kPrompt) only_pill(c, window, static_cast<int>((part - window - layout::kWindowParts) / layout::kWindowPartStride));
        return 0;
    }
    return 0;
}

// Tells the headset when one of the big menus is up (vr::menu_fills): not talk, photo mode and the small screens.
void menus() {
    // seconds, and frames where the game is slow: a closing menu leaves the stack at once and is seen a moment longer; a talk leaves it between its lines
    struct Stays {
        double until = 0;
        int frames = 0;
        bool step(bool on, double now, double more, int least) {
            if (on) until = now + more, frames = least;
            else if (frames) --frames;
            return on || now < until || frames;
        }
    };
    static Stays filled, shown;
    const double now_s = static_cast<double>(qpc::now_ns()) * 1e-9;
    static bool talk = false;
    bool talks = false;
    using screens::Kind;
    static bool titled = false;   // a start without a save goes to its story with no title: that world is not one to wait for
    bool fills = false, bag = screens::box_panel_open(g.base);
    for (int depth = 0; depth < 4; ++depth) {
        const Kind k = screens::top(g.base, 0, depth).kind;
        if (k == Kind::None) break;
        fills |= k != Kind::Talk && k != Kind::Photo && k != Kind::Other;
        talks |= k == Kind::Talk;
        bag |= k == Kind::Bag;
        titled |= k == Kind::Title;
    }
    vr::plus_drops.store(bag, std::memory_order_relaxed);
    const bool any = screens::top(g.base, 0).kind != Kind::None, up = shown.step(any, now_s, 0.3, 4), left = filled.step(fills, now_s, 0.3, 3);
    if (any) talk = talks && !fills, vr::started.store(true, std::memory_order_relaxed);
    uint32_t state = 1;
    double played = 0;
    vr::loads_save.store(!up && titled && guest::read(guest::deref(g.base + layout::kGameState) + layout::kFrameState, state) && !state &&
                         guest::read(guest::deref(g.base + layout::kSaveRoot) + layout::kSavePlayTime, played) && played > 0, std::memory_order_relaxed);
    g.closing = left && !fills;
    vr::over.store(!up ? vr::Over::Play : talk ? vr::Over::Talk : vr::Over::Screen, std::memory_order_relaxed);
    if (const bool now = left; vr::menu_fills.exchange(now, std::memory_order_relaxed) != now) NXLOG_I("vr", "a menu %s (%s)", now ? "is open" : "closed", screens::kind_name(screens::top(g.base, 0).kind));
}

// For the headset's own sheet and hints: is somebody near to talk to, and the picture it asked for.
void sheet() {
    if (const int asked = vr::picture_asked.exchange(0)) {
        settings::set_int(settings::Key::Resolution, asked);
        gfx::tuning().res_pct.store(phone_res_value(), std::memory_order_relaxed);   // the frame rate counter's line, as its row does
    }
    static int n = 0;
    if (++n % 8) return;
    vr::picture.store(phone_res_setting(), std::memory_order_relaxed);
    const uint64_t player = aim::player();
    float who[8][3];
    bool close_by = false;
    if (player && ok(player + layout::kPosition, 12)) {
        const float me[3] = {rd<float>(player + layout::kPosition), rd<float>(player + layout::kPosition + 4), rd<float>(player + layout::kPosition + 8)};
        for (size_t i = resident_census::positions(g.base, me[0], me[2], 250.f, who, std::size(who)); i--;)   // two and a half blocks; the player's own record is one of them
            close_by |= std::hypot(who[i][0] - me[0], who[i][2] - me[2]) > 30.f && std::fabs(who[i][1] - me[1]) < 150.f;
    }
    vr::near_one.store(close_by, std::memory_order_relaxed);
}

// The characters around the player with their heights, what lies on the ground, and who talks.
void look_around(::Ctx* c) {
    g.beings.clear(), g.things.clear();
    g.out = {};
    const uint64_t pm = guest::deref(g.base + layout::kPlayerManager), own = aim::player();
    if (!vr::inside() || !pm || !own || !ok(pm + layout::kManagerKind2, 8 * layout::kManagerKind2Count) || !ok(own + layout::kPosition, 12)) return;
    float me[3];
    place_of(own, me);
    if (++g.age % 120 == 0) g.known.clear();   // they grow and shrink, rarely
    g.spoke.clear();
    // where the player looks from; a bubble only over somebody who can be seen from there
    vr::Stage stage;
    vr::Pose head;
    float eye[3];
    const bool have_eye = vr::stage(stage) && vr::pose(head);
    if (have_eye) {
        stage.turn(head.pos, eye);
        for (int i = 0; i < 3; ++i) eye[i] = stage.at[i] + eye[i] * stage.units;
    }
    const auto close_by = [&](const float p[3]) { return std::hypot(p[0] - me[0], p[2] - me[2]) < kFar; };
    const auto add = [&](uint64_t who) {
        float p[3];
        if (!who || !ok(who + layout::kPosition, 12) || (place_of(who, p), !close_by(p))) return;
        const auto [it, fresh] = g.known.try_emplace(who);
        if (fresh) {
            constexpr uint64_t kBodyHeight = 0x28;   // vtable: () -> s0 (pkp_vr_build.cpp)
            const uint64_t vt = guest::deref(who), fn = vt && ok(vt + kBodyHeight, 8) ? rd<uint64_t>(vt + kBodyHeight) : 0;
            if (fn) {
                ::Ctx after;
                guest::call_nf<1, 0>(c, fn, {who}, {}, &after);
                if (const float t = after.v[0].f[0]; t > 10 && t < 600) it->second.tall = t;
            }
            if (vt == g.base + layout::kResidentVtable && ok(vt + layout::kFollowPart, 8)) {
                const uint64_t part = guest::call(c, rd<uint64_t>(vt + layout::kFollowPart), who);
                if (part && ok(part + layout::kBubbleView, 0xb0)) it->second.view = part + layout::kBubbleView;
            }
        }
        const uint64_t view = it->second.view;
        const bool speaks = view && ok(view, 0xb0) && rd<uint32_t>(view + layout::kBubbleHandle) != UINT32_MAX;
        if (Known& k = it->second; speaks && have_eye && --k.looked <= 0) {
            const float top[3] = {p[0], p[1] + 0.8f * k.tall, p[2]};
            k.looked = 8;
            const float far_off = std::hypot(top[0] - eye[0], top[1] - eye[1], top[2] - eye[2]);
            const bool clear = in_sight(c, eye, top), hidden = far_off > kHeard || !clear;
            k.hidden = hidden;
        }
        g.beings.push_back({who, it->second.tall, speaks, it->second.hidden});
    };
    for (uint64_t i = 0; i < layout::kManagerPlayers; ++i) add(rd<uint64_t>(pm + layout::kManagerPlayer + 8 * i));
    for (uint64_t i = 0; i < layout::kManagerKind2Count; ++i) add(rd<uint64_t>(pm + layout::kManagerKind2 + 8 * i));
    const uint64_t gm = guest::deref(g.base + layout::kGameState), drops = gm ? guest::deref(gm + layout::kDropManager) : 0;
    if (drops && ok(drops + layout::kDropNormal, layout::kDropNormalCount * layout::kDropEntrySize))
        for (uint32_t i = 0; i < layout::kDropNormalCount && g.things.size() < 64; ++i) {
            const uint64_t e = rd<uint64_t>(drops + layout::kDropNormal + i * layout::kDropEntrySize);
            std::array<float, 3> p;
            if (!e || !ok(e, layout::kDropElemPos + 12) || !rd<uint32_t>(e + layout::kDropElemItem)) continue;
            std::memcpy(p.data(), reinterpret_cast<const void*>(e + layout::kDropElemPos), 12);
            if (std::hypot(p[0] - me[0], p[2] - me[2]) < 400) g.things.push_back(p);   // the player's reach
        }
    for (const Being& b : g.beings)   // the player's own: the item bar keeps clear of it
        if (b.who == own) std::copy(me, me + 3, g.out.me), g.out.tall = b.tall;
    if (vr::over.load(std::memory_order_relaxed) != vr::Over::Talk) return;
    static uint64_t talks = 0;   // between two lines the record is off for a moment
    if (const uint64_t rec = guest::deref(guest::deref(g.base + layout::kTalkRecord)); rec && ok(rec, 0x1c) && rd<uint8_t>(rec + 0x10)) {
        const uint16_t id[2] = {rd<uint16_t>(rec + 0x18), rd<uint16_t>(rec + 0x1a)};
        for (const Being& b : g.beings)
            if (b.who != own && ok(b.who + layout::kPlayerActorId, 2) && (rd<uint16_t>(b.who + layout::kPlayerActorId) == id[0] || rd<uint16_t>(b.who + layout::kPlayerActorId) == id[1])) talks = b.who;
    }
    for (const Being& b : g.beings)
        if (b.who == talks) {
            g.out.talks = true, place_of(talks, g.out.talker);
            g.out.talker[1] += b.tall + 12;
        }
}

// Game thread, before the frame's update: the game's own matrices back, a new frame.
void game_frame(::Ctx* c) {
    if (!vr::headset()) return;
    menus();
    sheet();
    std::lock_guard<std::mutex> lk(g.m);
    look_around(c);
    g.out.over = vr::over.load(std::memory_order_relaxed), g.out.menu = vr::menu_fills.load(std::memory_order_relaxed), g.out.closing = g.closing;
    if (vr::inside()) vr::signs_drawn(g.out);
    g.seen = g.told = false;
    std::swap(g.taken, g.taken_now), g.taken_now.clear();
    for (auto it = g.hung.begin(); it != g.hung.end();) {
        Hang& h = it->second;
        if (h.now.x1 < h.now.x0) {   // nothing of it was seen: gone, or only this frame's draws come late
            if (!h.known || ++h.unseen > 3) it = g.hung.erase(it);
            else ++it;
            continue;
        }
        h.unseen = 0;
        if (h.window && ++h.lost > 3) { it = g.hung.erase(it); continue; }   // another part comes first now
        const auto ease = [](float& was, float now, float out) { was = now * out > was * out ? now : was + 0.1f * (now - was); };   // larger at once, smaller slowly
        if (!std::exchange(h.known, true)) h.reach = h.now;
        ease(h.reach.x0, h.now.x0, -1), ease(h.reach.y0, h.now.y0, -1), ease(h.reach.x1, h.now.x1, 1), ease(h.reach.y1, h.now.y1, 1);
        h.now = {1e9f, 1e9f, -1e9f, -1e9f};
        ++it;
    }
    for (const auto& [pane, v] : g.moved)
        if (ok(v.mp, 64) && rd<float>(v.mp + 48) == v.wrote[0] && rd<float>(v.mp + 52) == v.wrote[1])
            guest::wr<float>(v.mp + 48, v.base[0]), guest::wr<float>(v.mp + 52, v.base[1]);
    give_back();
    g.moved.clear();
    g.widgets.clear();
    std::copy(g.hints_now, g.hints_now + 2, g.hints), g.hints_now[0] = 1e9f, g.hints_now[1] = -1e9f;
    for (auto& [lay, b] : g.below) {
        if (b.now > -1e8f) b.was = b.now;
        b.now = -1e9f;
    }
    if (!vr::inside()) g.windows.clear(), g.below.clear();
    if (--g.until_scan > 0) return;
    g.until_scan = kScanEvery;
    scan_pools();
}

void install(const FeatureInstall& in) {
    if (!vr::headset()) return;
    g.base = in.base;
    key_guide::add({.name = "vr prompts", .laying_out = &row_laid_out, .part_filled = &row_filled});
    for (const layout::DrawSite& d : layout::kDrawSites) in.hooks.add_mid(in.base + d.off, &hook_draw, reinterpret_cast<void*>(static_cast<uintptr_t>(d.reg)));
    in.hooks.add_mid(in.base + layout::kQuadGeometry, &hook_quad);
}

}  // namespace

const Feature kVrPromptsFeature = {.name = "vr_prompts", .install = &install, .game_frame = &game_frame};

}  // namespace nxrt::games::pkp
