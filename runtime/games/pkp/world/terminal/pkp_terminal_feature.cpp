// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client feature (pkp_terminal_feature.h).
#include "world/terminal/pkp_terminal_feature.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_hook_set.h"
#include "core/pkp_language.h"
#include "core/pkp_port.h"
#include "core/pkp_layout.h"
#include "core/pkp_settings.h"
#include "nxrt/config.h"
#include "nxrt/log.h"
#include "nxrt/play.h"
#include "nxrt/services.h"
#include "nxrt/services_api.h"
#include "world/client/pkp_world_apply.h"
#include "world/client/pkp_world_moments.h"
#include "world/client/pkp_world_own_player.h"
#include "world/client/pkp_world_replica.h"
#include "world/client/pkp_world_shared.h"
#include "world/client/pkp_world_state_check.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_befriended.h"
#include "world/shared/pkp_world_creature_store.h"
#include "world/shared/pkp_world_dream.h"
#include "world/shared/pkp_world_ledger.h"
#include "world/shared/pkp_world_map_walk.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_title.h"
#include "world/shared/pkp_world_trip.h"
#include "world/terminal/pkp_terminal_album.h"
#include "world/terminal/pkp_terminal_box.h"
#include "world/terminal/pkp_terminal_bubble_log.h"
#include "world/terminal/pkp_terminal_camera.h"
#include "world/terminal/pkp_terminal_carry.h"
#include "world/terminal/pkp_terminal_character.h"
#include "world/terminal/pkp_terminal_client.h"
#include "world/terminal/pkp_terminal_daily_finds.h"
#include "world/terminal/pkp_terminal_follow.h"
#include "world/terminal/pkp_terminal_stands.h"
#include "world/terminal/pkp_terminal_bubbles.h"
#include "world/terminal/pkp_terminal_frame.h"
#include "world/terminal/pkp_terminal_habitats.h"
#include "world/terminal/pkp_terminal_house_text.h"
#include "world/terminal/pkp_terminal_handy_bag.h"
#include "world/terminal/pkp_terminal_hud.h"
#include "world/terminal/pkp_terminal_input.h"
#include "world/terminal/pkp_terminal_item_requests.h"
#include "world/terminal/pkp_terminal_mode.h"
#include "world/terminal/pkp_terminal_leave.h"
#include "world/terminal/pkp_terminal_menu.h"
#include "world/terminal/pkp_terminal_own_waits.h"
#include "world/terminal/pkp_terminal_pc.h"
#include "world/terminal/pkp_terminal_photo_count.h"
#include "world/terminal/pkp_terminal_notice.h"
#include "world/terminal/pkp_terminal_request_bubbles.h"
#include "world/terminal/pkp_terminal_item_search.h"
#include "world/terminal/pkp_terminal_roster.h"
#include "world/terminal/pkp_terminal_pp.h"
#include "world/terminal/pkp_terminal_return_home.h"
#include "world/terminal/pkp_terminal_story_drop.h"
#include "world/terminal/pkp_terminal_talk.h"
#include "world/terminal/pkp_terminal_talk_screen.h"
#include "world/terminal/pkp_terminal_town_name.h"
#include "world/terminal/pkp_terminal_travel.h"
#include "world/terminal/pkp_terminal_tunnel.h"
#include "world/terminal/pkp_terminal_wall.h"
#include "world/terminal/pkp_terminal_weather.h"
#include "world/terminal/pkp_terminal_world_items.h"

namespace nxrt::games::pkp {
namespace {

namespace fsapi = nxrt::services::fsapi;
namespace wc = nxrt::games::pkp::world::client;
using world::proto::kTag;

// A talk or a scene of somebody else can keep the server from saving. All of them have limits on the server, 15 minutes at most without a
// key from the player who reads; a server that is gone ends the wait much sooner, with the connection.
constexpr double kSnapshotWaitSeconds = 1200.0;
constexpr const char* kKeptLocal = "/S00";
constexpr const char* kKeptAlbum = "/G00/SCSHDAT.BIN";

struct State {
    uint64_t base = 0;
    bool lang_applied = false;
    std::unique_ptr<world::terminal::TerminalClient> client;
    std::atomic<world::terminal::TerminalClient*> client_ptr{nullptr};
};

State& st() {
    static State s;
    return s;
}

// Boot loads S00/SYDAT.BIN (kSaveLanguage) after the initial GetDesiredLanguage call. When the player explicitly chose a
// language in controls.ini or pkp.ini, re-apply it here before title identity runs; "auto" keeps the local S00 language.
void apply_text_language(::Ctx* c) {
    State& s = st();
    if (s.lang_applied || !s.base) return;
    if (!guest::deref(s.base + layout::kSaveRoot)) return;
    s.lang_applied = true;
    const uint32_t before = language::index(s.base);
    if (!nxrt::services::profile().language_explicit) {
        NXLOG_I(kTag, "recompia-world: text language %u (auto; from local S00 or system)", before);
        return;
    }
    guest::call(c, s.base + layout::kApplySystemLanguage, 0);
    const uint32_t after = language::index(s.base);
    if (after != before)
        NXLOG_I(kTag, "recompia-world: text language switched from local S00 (%u) to configured setting (%u)", before, after);
    else
        NXLOG_I(kTag, "recompia-world: text language %u matches configured setting", after);
}

double now_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool provide_save(const std::string& key, std::vector<fsapi::SaveImageFile>* files, std::string* why) {
    world::terminal::TerminalClient* c = st().client_ptr.load(std::memory_order_acquire);
    if (!c) {
        *why = "terminal client is gone";
        return false;
    }
    NXLOG_I(kTag, "terminal: save %s mounted from server snapshot", key.c_str());
    world::proto::Snapshot s;
    if (!c->await_snapshot(kSnapshotWaitSeconds, &s, why)) {
        NXLOG_E(kTag, "terminal: no snapshot (%s); quitting", why->c_str());
        play::request_quit("recompia-world: no snapshot from server");
        return false;
    }
    for (world::proto::SnapshotFile& f : s.files) {
        if (f.path == world::dream::kSidecarPath) {
            world::dream::State ds;
            std::string dwhy;
            if (world::dream::decode_sidecar(f.bytes.data(), f.bytes.size(), &ds, &dwhy)) {
                world::terminal::travel::set_join_dream(ds);
                NXLOG_I(kTag, "terminal: decoded join %s (%s)", world::dream::kSidecarPath, world::dream::describe(ds).c_str());
            } else {
                NXLOG_W(kTag, "terminal: failed to decode join %s: %s", world::dream::kSidecarPath, dwhy.c_str());
            }
            continue;
        }
        files->push_back({std::move(f.path), std::move(f.bytes)});
    }
    return true;
}

void install(const FeatureInstall& in) {
    State& s = st();
    s.base = in.base;
    world::terminal::Config c;
    c.address = settings::get_str(settings::Key::WorldConnect);
    c.default_port = static_cast<uint16_t>(settings::get_int(settings::Key::WorldPort));
    c.password = settings::get_str(settings::Key::WorldPassword);
    c.relay_address = settings::get_str(settings::Key::WorldRelay);
    c.server_id = settings::get_str(settings::Key::WorldServerId);
    NXLOG_I(kTag, "recompia-world: connecting to '%s' (clean-room terminal client; only %s and %s stay local)",
            c.address.c_str(), kKeptLocal, kKeptAlbum);
    s.client = std::make_unique<world::terminal::TerminalClient>(c, in.base);
    s.client_ptr.store(s.client.get(), std::memory_order_release);
    fsapi::set_save_image_provider(&provide_save, {kKeptLocal, kKeptAlbum});
    world::title::install(in.hooks, in.base, "client");
    world::title::set_before_identity(&apply_text_language);
    if (ported(Part::Habitats)) world::befriended::install(in.hooks, in.base, "client");
    world::creature_store::install(in.hooks, in.base, "client");
    world::terminal::frame::install(in.hooks, in.base);
    world::terminal::input::install(in.hooks, in.base);
    world::terminal::mode::install(in.base);
    if (ported(Part::Talks)) world::terminal::talk::install(in.hooks, in.base);
    if (ported(Part::Talks)) world::terminal::talk_screen::install(in.hooks, in.base);
    // Log only, in every build: a player must not lose the game over a write we missed. [world] wall = hard ends it instead.
    world::terminal::wall::Mode wmode = world::terminal::wall::Mode::DetectLog;
    const std::string wm = nxrt::config_get_str("world", "wall", "detect");
    if (wm == "hard") wmode = world::terminal::wall::Mode::HardFail;
    else if (wm == "census") wmode = world::terminal::wall::Mode::Census;
    else if (wm == "detect") wmode = world::terminal::wall::Mode::DetectLog;
    world::terminal::wall::install(in.hooks, in.base, wmode);
    world::ledger::start(world::ledger::Side::Client);
    world::terminal::tunnel::install(in.hooks, in.base);
    if (ported(Part::Talks)) world::terminal::story_drop::install(in.hooks, in.base);
    if (ported(Part::Items)) world::terminal::menu::install(in.hooks, in.base);
    if (ported(Part::Talks) || ported(Part::Shop)) world::terminal::pc::install(in.hooks, in.base);
    wc::own_player::install(in.hooks, in.base);
    wc::replica::start(in.base);
    wc::apply::start(in.base);
    if (ported(Part::Items)) {
        world::terminal::world_items::install(in.hooks, in.base);
        world::terminal::world_items::start(in.base);
    }
    if (ported(Part::Weather)) world::terminal::weather::start(in.base);
    if (ported(Part::Shop)) world::terminal::stands::start(in.base);
    if (ported(Part::Quests)) world::terminal::request_bubbles::start(in.base);
    if (ported(Part::Habitats)) world::terminal::habitats::install(in.hooks, in.base);
    if (ported(Part::Habitats)) world::terminal::house_text::install(in.hooks, in.base);
    if (ported(Part::Quests)) world::terminal::daily_finds::start(in.base);
    if (ported(Part::Quests)) world::terminal::photo_count::install(in.hooks, in.base);
    if (ported(Part::Talks)) wc::moments::start(in.base);
    wc::shared::start(in.base);
    wc::state_check::start(in.base);
    world::terminal::town_name::start(in.base);
    wc::state_check::set_unsent_edit(&world::terminal::box::unsent_edit);
    wc::shared::set_save_writer(&world::terminal::wall::write_save);
    if (ported(Part::Talks)) world::terminal::bubbles::start(in.base);
    if (ported(Part::Talks)) world::terminal::bubble_log::start(in.base);
    world::terminal::input::start(in.base);
    if (ported(Part::Abilities)) world::terminal::pp::start(in.base);
    world::trip::install(in.hooks, in.base, "client", &world::terminal::frame::stage_ready);
    if (ported(Part::Travel)) world::terminal::travel::install(in.hooks, in.base);
    if (ported(Part::Talks)) world::terminal::notice::install(in.base);
    world::terminal::roster::install(in.hooks, in.base);
    if (ported(Part::Items)) world::terminal::item_search::install(in.hooks, in.base);
    world::terminal::album::start(in.base);
    world::terminal::handy_bag::start(in.base);
    world::terminal::camera::start(in.base);
    if (ported(Part::Travel)) world::terminal::leave::install(in.hooks, in.base);
    if (ported(Part::Follow)) world::terminal::follow::install(in.hooks, in.base);
    world::terminal::hud::clear();
}

void frame(bool, double, play::GameFrame*) {
    State& s = st();
    if (s.client) s.client->frame(now_s());
}

void game_frame(::Ctx* c) {
    State& s = st();
    if (!s.base || !s.client) return;
    const bool ready = world::terminal::frame::stage_ready(s.base);
    if (ready) world::trip::finish_join();
    const bool up = ready && !world::terminal::travel::holding();   // on the way to another area nothing of the server's is applied
    const int member = s.client->member();
    world::terminal::wall::game_frame(up);
    {
        world::terminal::wall::OwnerScope own_scope;
        world::title::game_frame(up);
        wc::own_player::game_frame(c, up, member, world::terminal::return_home::arrival());
        wc::replica::game_frame(c, up, true, member);
        if (ported(Part::Talks)) wc::moments::game_frame(c, up);
        wc::shared::game_frame(c, up, member, world::terminal::wall::apply_pp);
    }
    // Sync native visitor tunnel outside OwnerScope, then merge replicated apply events (OwnerScope) and
    // native tunnel responses (narrow TunnelResponseScope) in exact wire FIFO order. Reading apply's
    // front wire_seq BEFORE tunnel's is race-free against the single main-thread receiver.
    // Pages released by OwnerScope are re-armed at the next frame boundary (matching HEAD);
    // TunnelResponseScope temporarily re-arms them during response dispatch and restores them on exit.
    world::terminal::tunnel::sync_state(c, ready, member);
    if (world::terminal::tunnel::active()) world::terminal::return_home::tell_entry(c, s.base);
    if (ported(Part::Travel)) world::terminal::travel::game_frame(c, ready);
    wc::apply::set_online_bag(world::terminal::tunnel::active());
    wc::apply::handle_stage_down(up);
    if (up) {
        // Check Bag 0x8d close before draining newly arrived tunnel responses so an in-flight pickup response
        // arriving on this frame applies cleanly onto the restored bag instead of being overwritten.
        if (ported(Part::Items)) world::terminal::item_requests::check_bag_close(c);
        for (;;) {
            const uint64_t a_seq = wc::apply::peek_wire_seq();
            const uint64_t t_seq = world::terminal::tunnel::peek_wire_seq();
            const uint64_t f_seq = !ported(Part::Items) ? 0 : world::terminal::world_items::peek_wire_seq();
            const uint64_t h_seq = !ported(Part::Habitats) ? 0 : world::terminal::habitats::peek_wire_seq();
            const uint64_t s_seq = wc::shared::peek_wire_seq();
            if (!a_seq && !t_seq && !f_seq && !h_seq && !s_seq) break;
            const auto before = [](uint64_t seq, uint64_t other) { return seq && (!other || seq < other); };
            if (before(s_seq, a_seq) && before(s_seq, t_seq) && before(s_seq, f_seq) && before(s_seq, h_seq)) {
                world::terminal::wall::OwnerScope own_scope;
                wc::shared::step_one(c);
            } else if (before(h_seq, a_seq) && before(h_seq, t_seq) && before(h_seq, f_seq)) {
                world::terminal::habitats::step_one(c);
            } else if (before(f_seq, a_seq) && before(f_seq, t_seq)) {
                world::terminal::world_items::step_one(c);
            } else if (t_seq && (!a_seq || t_seq < a_seq)) {
                world::terminal::tunnel::step_one(c);
            } else {
                world::terminal::wall::OwnerScope own_scope;
                wc::apply::step_one(c, true, true);
            }
        }
        {
            world::terminal::wall::OwnerScope own_scope;
            wc::apply::object_frame(c);
        }
        if (ported(Part::Items)) world::terminal::world_items::game_frame(c);
        if (ported(Part::Follow)) world::terminal::follow::game_frame(c);
        if (ported(Part::Habitats)) world::terminal::habitats::game_frame(c);   // after this frame's cells
        if (ported(Part::Quests)) world::terminal::daily_finds::game_frame();
        world::terminal::tunnel::check_deadline(c);
        if (wc::apply::has_deferred_bag()) {
            world::terminal::wall::TunnelResponseScope resp_scope;
            wc::apply::flush_deferred_bag(c);
        }
    } else {
        world::terminal::tunnel::check_deadline(c);
    }
    if (ported(Part::Talks)) world::terminal::story_drop::game_frame(c, up);
    if (ported(Part::Items)) world::terminal::own_waits::game_frame(c, s.base, up);   // after this frame's replies
    {
        world::terminal::wall::OwnerScope own_scope;
        if (ported(Part::Shop)) world::terminal::stands::game_frame(c, up);
    }
    if (ported(Part::Quests)) world::terminal::request_bubbles::game_frame(c, up);   // after this frame's records
    if (ported(Part::Items)) world::terminal::menu::game_frame(c, up);
    if (ported(Part::Talks) || ported(Part::Shop)) world::terminal::pc::game_frame(c, up);
    world::map_walk::game_frame(c, s.base, up);   // the map is the world's: the others' ground shows here at once
    world::terminal::town_name::game_frame();
    wc::state_check::game_frame(up, world::terminal::tunnel::active());   // reads only, after all of the above was applied
    // Input (including native 0x8d Bag open), and block outline / ability presentation
    // run OUTSIDE OwnerScope so the write-wall verifies zero server-owned R writes (own player's skill record is client-owned).
    world::terminal::input::game_frame(c, up);
    if (ported(Part::Talks)) world::terminal::talk::game_frame(c, s.base, up);
    if (ported(Part::Talks)) world::terminal::talk_screen::game_frame(c, up);
    if (ported(Part::Abilities)) world::terminal::pp::game_frame(up);
    world::terminal::character::game_frame(c, s.base, up);
    if (ported(Part::Talks)) world::terminal::notice::game_frame(c, up);
    if (ported(Part::Talks)) world::terminal::bubbles::game_frame(c, up);
    if (ported(Part::Talks)) world::terminal::bubble_log::game_frame(c, up);
    world::terminal::album::game_frame(c, up);
    world::terminal::handy_bag::game_frame(up);
    world::terminal::camera::game_frame(c, up);
    world::terminal::hud::game_frame(c, s.base, up);
}

void remove() {
    State& s = st();
    if (s.client) {
        fsapi::set_save_image_provider(nullptr, {});
        s.client_ptr.store(nullptr, std::memory_order_release);
        s.client->stop();
        wc::own_player::stop();
        wc::replica::stop();
        wc::moments::stop();
        wc::shared::set_save_writer(nullptr);
        wc::shared::stop();
        wc::state_check::stop();
        wc::apply::stop();
        world::terminal::world_items::stop();
        world::terminal::follow::stop();
        world::terminal::stands::stop();
        world::terminal::request_bubbles::stop();
        world::terminal::story_drop::stop();
        world::terminal::menu::stop();
        world::terminal::pc::stop();
        world::terminal::habitats::stop();
        world::terminal::daily_finds::stop();
        world::terminal::input::stop();
        world::terminal::bubbles::stop();
        world::terminal::bubble_log::stop();
        world::terminal::talk_screen::stop();
        world::terminal::pp::stop();
        world::terminal::album::stop();
        world::terminal::handy_bag::stop();
        world::terminal::camera::stop();
        world::terminal::carry::stop();
        world::terminal::character::stop();
        world::terminal::tunnel::stop();
        world::terminal::travel::stop();
        world::terminal::notice::stop();
        world::terminal::roster::stop();
        world::trip::reset();
        world::terminal::hud::clear();
        world::terminal::wall::remove();
        world::terminal::frame::remove();
        world::title::reset();
        s.lang_applied = false;
    }
    s.client.reset();
    s.base = 0;
}

// Closing the window ends the process without remove(), so the server would only notice when the connection times out.
void leaving(const char* why) {
    if (auto* c = st().client_ptr.load(std::memory_order_acquire)) c->goodbye(why);
}

}  // namespace

const Feature kTerminalClientFeature = {
    .name = "recompia_world",
    .install = &install,
    .remove = &remove,
    .frame = &frame,
    .game_frame = &game_frame,
    .leaving = &leaving,
};

#if NXRT_TESTTOOLS
int terminal_client_member() {
    auto* c = st().client_ptr.load(std::memory_order_acquire);
    return c ? c->member() : -1;
}
#endif

}  // namespace nxrt::games::pkp
