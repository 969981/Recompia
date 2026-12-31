// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer for recompia-world: clean-room terminal client. Registers the port features (display, input, upscalers, audio), the gameplay
// mods that only change what the player's own character and own screens do (the same modules and [pkp] switches as in solo, pkp_game.cpp) and
// kTerminalClientFeature, and ticks the player's Modtopia mods (kModsFeature): zero legacy world/client/ hacks, zero world/server/ code.
#include "core/pkp_game.h"
#include "core/pkp_feature.h"
#include "core/pkp_guest.h"
#include "core/pkp_hook_census.h"
#include "core/pkp_job_spin.h"
#include "core/pkp_layout.h"
#include "core/pkp_load_failures.h"
#include "core/pkp_mods.h"
#include "core/pkp_save_uuid.h"
#include "input/pkp_aim.h"
#include "input/pkp_aim_debug.h"
#include "input/pkp_jump.h"
#include "input/pkp_kbm.h"
#include "input/pkp_play.h"
#include "input/pkp_touch.h"
#include "input/pkp_vr_build.h"
#include "render/pkp_gfx_heap.h"
#include "render/pkp_loading_backdrop.h"
#include "render/pkp_quality.h"
#include "render/pkp_shoulder_camera.h"
#include "render/pkp_taa.h"
#include "ui/pkp_craft.h"
#include "ui/pkp_cross_guide.h"
#include "ui/pkp_key_guide.h"
#include "ui/pkp_menu.h"
#include "ui/pkp_options.h"
#include "ui/pkp_prompt_scale.h"
#include "ui/pkp_sort.h"
#include "ui/pkp_title.h"
#include "world/terminal/pkp_terminal_feature.h"
#if NXRT_TESTTOOLS
#include "core/pkp_items.h"
#include "test/pkp_test_bridge.h"
#include "test/pkp_test_bridge_probes.h"
#include "world/client/pkp_world_own_player.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_cells.h"
#include "world/shared/pkp_world_container.h"
#include "world/shared/pkp_world_item_out.h"
#include "world/shared/pkp_world_players.h"
#include "world/terminal/pkp_terminal_hud.h"
#include "world/terminal/pkp_terminal_input.h"
#include "world/terminal/pkp_terminal_wall.h"
#endif

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

#include "play_game.h"
#include "play_types.h"

namespace nxrt::games::pkp {
namespace {

constexpr const Feature* kFeatures[] = {
    &kSaveUuidFeature,
    &kPlayFeature,
    &kKbmFeature,
    &prompt_scale::kPromptScaleFeature,   // before the menu: its draw records copy the scaled panes
    &kMenuFeature,
    &kCrossGuideFeature,
    &kLoadingBackdropFeature,
    &kQualityFeature,
    &kJobSpinFeature,
    &kLoadFailuresFeature,
    &kGfxHeapFeature,
    &kTaaFeature,
    &kShoulderCameraFeature,
    &kJumpFeature,
    &kAimFeature,   // before the co-op hooks: an action's start is noted with the character already turned to its target
    &kAimDebugFeature,
    &kTouchFeature,   // also the menu pointer's: its game frame runs the selections and the map of the screen
    &kTitleFeature,
    &kSortFeature,
    &kCraftFeature,
    &key_guide::kKeyGuideFeature,   // after its clients: its install registers the hooks they need
    &kOptionsFeature,   // the Settings screen's tabs, without those of features that are not here
    &kTerminalClientFeature,
    &kModsFeature,   // the player's Modtopia mods, after the server's state of this frame was applied
#if NXRT_TESTTOOLS
    &kTestBridgeFeature,
#endif
};
constexpr size_t kFeatureCount = std::size(kFeatures);

struct Registry {
    HookSet sets[kFeatureCount];
    HookSet tick;
    bool render_installed = false;
    bool installed = false;
};

Registry& reg() {
    static Registry r;
    return r;
}

int hook_game_frame(::Ctx* c, uint64_t, void*) {
    for (const Feature* f : kFeatures)
        if (f->game_frame) f->game_frame(c);
    return 0;
}

void install_render_all(uint64_t base, const play::DisplaySettings& d, int window_w, int window_h) {
    Registry& r = reg();
    if (r.render_installed) return;
    for (size_t i = 0; i < kFeatureCount; ++i)
        if (kFeatures[i]->install_render) kFeatures[i]->install_render(base, d, window_w, window_h, r.sets[i]);
    r.render_installed = true;
}

void install_all(uint64_t base, play::GameHost* host, const play::Settings& s) {
    Registry& r = reg();
    if (r.installed) return;
#if NXRT_TESTTOOLS
    test_bridge::Role br;
    br.name = "world_client";
    br.has_renderer = true;
    br.allow_world_mut = false;
    br.status = [](::Ctx* c, uint64_t b, uint64_t frame, std::string* out) {
        const uint64_t wv = world::terminal::wall::violation_count();
        const uint64_t lv = world::terminal::wall::logic_violation_count();
        const bool placed = world::client::own_player::placed() && !world::client::own_player::hazard_active();   // as sent with its positions
        const uint64_t own = world::players::in_slot(b, 0);
        const auto hand = world::players::hand(own);
        world::item_out::Hand held;
        const bool held_readable = world::item_out::read(b, own, &held);
        std::vector<world::proto::BagSlot> online_bag;
        const bool held_item_readable = held_readable && world::bag::read_online(b, &online_bag) && held.place < online_bag.size();
        const uint32_t held_item_count = held_item_readable ? online_bag[held.place].count : 0;
        const uint32_t held_item_id = held_item_readable && held_item_count ? items::id_of(online_bag[held.place].item) : 0;
        const uint8_t mode = own && guest::ok(own + layout::kPlayerPickupStateOff, 1) ? guest::rd<uint8_t>(own + layout::kPlayerPickupStateOff) : 0;
        *out = "{\"bridge_role\":\"world_client\",\"member\":" + std::to_string(terminal_client_member()) +
               ",\"stage_up\":" + test_bridge::b2s(test_bridge::stage_is_up(b)) + ",\"placed\":" + test_bridge::b2s(placed) +
               ",\"mode\":" + std::to_string(mode) + ",\"hand\":" + std::to_string(hand.state) +
               ",\"item_out\":" + (held_readable ? std::string(test_bridge::b2s(held.out != 0)) : std::string("null")) +
               ",\"item_out_slot\":" + (held_readable && held.place != world::item_out::kNoPlace ? std::to_string(held.place) : std::string("null")) +
               ",\"item_out_id\":" + (held_item_readable ? std::to_string(held_item_id) : std::string("null")) +
               ",\"item_out_count\":" + (held_item_readable ? std::to_string(held_item_count) : std::string("null")) +
               ",\"area\":" + std::to_string(test_bridge::current_area(b)) +
               ",\"title_name_missing\":" + test_bridge::b2s(test_bridge::title_name_missing(c, b)) +
               ",\"wall_armed\":" + test_bridge::b2s(world::terminal::wall::armed()) +
               ",\"write_violations\":" + std::to_string(wv) + ",\"logic_violations\":" + std::to_string(lv) +
               ",\"frame\":" + std::to_string(frame) + "}";
        return true;
    };
    br.wall_violations = [](std::string* out) {
        const uint64_t wv = world::terminal::wall::violation_count();
        const uint64_t lv = world::terminal::wall::logic_violation_count();
        const auto entries = world::terminal::wall::recent_violations();
        std::string arr = "[";
        for (size_t i = 0; i < entries.size(); ++i) {
            const auto& e = entries[i];
            if (i > 0) arr += ",";
            arr += "{\"kind\":" + test_bridge::jstr(e.is_logic ? "logic" : "write") +
                   ",\"r_off\":" + std::to_string(e.r_off) + ",\"fn_rel\":" + std::to_string(e.fn_rel) +
                   ",\"hits\":" + std::to_string(e.hits) + ",\"domain\":" + test_bridge::jstr(e.domain) +
                   ",\"detail\":" + test_bridge::jstr(e.detail) + "}";
        }
        arr += "]";
        *out = "{\"armed\":" + std::string(test_bridge::b2s(world::terminal::wall::armed())) +
               ",\"logic_wall_instrumented\":true,\"write_violations\":" + std::to_string(wv) +
               ",\"logic_violations\":" + std::to_string(lv) +
               ",\"total\":" + std::to_string(wv + lv) + ",\"entries\":" + arr + "}";
        return true;
    };
    br.container = [](::Ctx* c, uint64_t b, uint32_t kind, uint32_t type, uint32_t id, std::string* out) {
        world::container::Slice s;
        if (!world::container::slice(c, b, kind, type, id, &s)) return false;
        *out = test_bridge::slots_json(world::container::read(s));
        return true;
    };
    br.cell = [](uint64_t b, int x, int y, int z, uint16_t* cell, uint8_t* b2) {
        return world::cells::read(world::cells::world(b), x, y, z, cell, b2);
    };
    br.on_logic_violation = [](const char* detail, uint64_t fn_rel) {
        world::terminal::wall::record_logic_violation(detail, fn_rel);
    };
    br.extra_target = [](std::string* out) {
        float orig[3] = {}, dir[3] = {};
        const bool have_ray = world::terminal::input::camera_ray(orig, dir);
        const auto pr = world::terminal::hud::current_prompt();
        *out = "{\"have_ray\":" + std::string(test_bridge::b2s(have_ray)) + ",\"origin\":[" + test_bridge::jnum(orig[0]) + "," +
               test_bridge::jnum(orig[1]) + "," + test_bridge::jnum(orig[2]) + "],\"dir\":[" + test_bridge::jnum(dir[0]) + "," +
               test_bridge::jnum(dir[1]) + "," + test_bridge::jnum(dir[2]) + "],\"prompt_target\":" +
               std::to_string(static_cast<uint8_t>(pr.target)) + ",\"prompt_label\":" + test_bridge::jstr(pr.label) + "}";
        return true;
    };
    test_bridge::set_role(br);
#endif
    r.tick.add_mid(base + layout::kFrameStep, &hook_game_frame);
    for (size_t i = 0; i < kFeatureCount; ++i)
        if (kFeatures[i]->install) kFeatures[i]->install(FeatureInstall{base, host, s, r.sets[i], false, true});
    log_hook_census("client", r.sets, kFeatureCount);
    r.installed = true;
}

void frame_all(bool in_game, double step_seconds, play::GameFrame* out) {
    for (const Feature* f : kFeatures)
        if (f->frame) f->frame(in_game, step_seconds, out);
}

void settings_changed_all(const play::Settings& s) {
    for (const Feature* f : kFeatures)
        if (f->settings_changed) f->settings_changed(s);
}

void leaving_all(const char* why) {
    for (const Feature* f : kFeatures)
        if (f->leaving) f->leaving(why);
}

void remove_all() {
    Registry& r = reg();
    r.tick.clear();
    for (size_t i = kFeatureCount; i-- > 0;) {
        r.sets[i].clear();
        if (kFeatures[i]->remove) kFeatures[i]->remove();
    }
    r.installed = r.render_installed = false;
}

bool layer_on(const Feature* f) { return f->overlay_active && f->overlay_draw && f->overlay_active(); }
bool overlay_active_all() { return std::any_of(std::begin(kFeatures), std::end(kFeatures), layer_on); }
void overlay_draw_all(gfx::OverlayCanvas& c) {
    for (const Feature* f : kFeatures)
        if (layer_on(f)) f->overlay_draw(c);
}

void status_all(char* buf, size_t n) {
    if (!n) return;
    buf[0] = 0;
    for (const Feature* f : kFeatures) {
        if (!f->status_text) continue;
        const size_t k = std::strlen(buf);
        if (k + 1 < n) f->status_text(buf + k, n - k);
    }
}

const play::GamePlay& game_play() {
    static const play::GamePlay t = [] {
        play::GamePlay p;
        p.frame_update = layout::kFrameUpdate;
        p.display_options = play::kDisplayOptQuality;
        p.quality_preset = &quality_preset;
        p.install_render = &install_render_all;
        p.install = &install_all;
        p.remove = &remove_all;
        p.leaving = &leaving_all;
        p.frame = &frame_all;
        p.settings_changed = &settings_changed_all;
        p.display_live = &play_display_live;
        p.display_hook_calls = &play_display_calls;
        p.status_text = &status_all;
        p.menu_frame = &menu_frame;
        p.menu_over_value = &menu_over_value;
        p.menu_active = &menu_active;
        p.menu_in_game = &menu_in_game;
        p.system_back = &system_back;
        p.overlay_layer = {&overlay_active_all, &overlay_draw_all};
        return p;
    }();
    return t;
}

}  // namespace

// Building by hand (input/pkp_vr_build.cpp) is not in co-op, so the first-person view keeps the aim's pointer.
bool vr_build_on() { return false; }

const game::Info& full_info() {
    static const game::Info info = [] {
        game::Info g = core_info();
        g.play = &game_play();
        g.render = &render_info();
        return g;
    }();
    return info;
}

}  // namespace nxrt::games::pkp

void nxrt_register_game_pkp() { nxrt::game::set_current(&nxrt::games::pkp::full_info()); }
