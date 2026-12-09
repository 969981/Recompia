// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the feature (pkp_world.h). Owns this launch's server or client; nothing of either exists with world_mode = off.
#include "world/pkp_world.h"

#include <atomic>
#include <chrono>
#include <memory>

#include "core/pkp_hook_set.h"
#include "core/pkp_settings.h"
#include "nxrt/log.h"
#include "nxrt/play.h"
#include "nxrt/services_api.h"
#include "world/client/pkp_world_apply.h"
#include "world/client/pkp_world_building_cuts.h"
#include "world/client/pkp_world_client.h"
#include "world/client/pkp_world_craft.h"
#include "world/client/pkp_world_cuts.h"
#include "world/client/pkp_world_drift.h"
#include "world/client/pkp_world_follow_call.h"
#include "world/client/pkp_world_glows.h"
#include "world/client/pkp_world_digest.h"
#include "world/client/pkp_world_leave.h"
#include "world/client/pkp_world_logic_off.h"
#include "world/client/pkp_world_menu_cuts.h"
#include "world/client/pkp_world_moments.h"
#include "world/client/pkp_world_objects.h"
#include "world/client/pkp_world_outcomes.h"
#include "world/client/pkp_world_own_player.h"
#include "world/client/pkp_world_photo.h"
#include "world/client/pkp_world_replica.h"
#include "world/client/pkp_world_shared.h"
#include "world/client/pkp_world_talk.h"
#include "world/client/pkp_world_travel.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_bodies.h"
#include "world/server/pkp_world_building.h"
#include "world/server/pkp_world_console.h"
#include "world/server/pkp_world_followers.h"
#include "world/server/pkp_world_passcode.h"
#include "world/server/pkp_world_event_watch.h"
#include "world/server/pkp_world_craft.h"
#include "world/server/pkp_world_friends.h"
#include "world/server/pkp_world_import.h"
#include "world/server/pkp_world_mode_stack.h"
#include "world/server/pkp_world_moments.h"
#include "world/server/pkp_world_own_scenes.h"
#include "world/server/pkp_world_digest.h"
#include "world/server/pkp_world_dirty.h"
#include "world/server/pkp_world_domain_writers.h"
#include "world/server/pkp_world_entities.h"
#include "world/server/pkp_world_player_data.h"
#include "world/server/pkp_world_pause.h"
#include "world/server/pkp_world_photo.h"
#include "world/server/pkp_world_regions.h"
#include "world/server/pkp_world_requests.h"
#include "world/server/pkp_world_server.h"
#include "world/server/pkp_world_server_config.h"
#include "world/server/pkp_world_snapshot.h"
#include "world/server/pkp_world_talks.h"
#include "world/server/pkp_world_tick.h"
#include "world/server/pkp_world_travel.h"
#include "world/server/pkp_world_weather.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_title.h"

namespace nxrt::games::pkp {
namespace {

using world::proto::kTag;
namespace fsapi = nxrt::services::fsapi;
constexpr double kSnapshotWaitSeconds = 180.0;   // the boot load's wait for the join snapshot (the server may be loading its world)
constexpr const char* kKeptLocal = "/S00";            // the system data (options, player identity) stays this PC's own
constexpr const char* kKeptAlbum = "/G00/SCSHDAT.BIN"; // H15: each player owns their personal photo album & 3D printer references (pass-through)
constexpr double kLeaveWaitSeconds = 60.0;       // a client leaving the server's world: longest wait for a stage to leave from

struct State {
    uint64_t base = 0;
    std::unique_ptr<world::server::Server> server;
    std::unique_ptr<world::server::Console> console;
    std::unique_ptr<world::client::Client> client;
    std::atomic<world::client::Client*> client_ptr{nullptr};   // the save provider's view (any thread)
    std::atomic<uint64_t> ticks{0};   // game frames (the game thread counts, the main thread reads)
    bool stopping = false, quit_asked = false;
    // a client whose session ended in the server's world: its layers are off (leaving) and then the leave scene is in (left)
    bool leaving = false, left = false;
    double leave_s = 0;
};
State& st() {
    static State s;
    return s;
}

double now_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// The runtime's save image provider (the save mount's thread, in the boot load): the server's world, from the join snapshot.
bool provide_save(const std::string& key, std::vector<fsapi::SaveImageFile>* files, std::string* why) {
    world::client::Client* c = st().client_ptr.load(std::memory_order_acquire);
    if (!c) {
        *why = "the world client is gone";
        return false;
    }
    NXLOG_I(kTag, "world client: save %s mounted: its world comes from the server", key.c_str());
    world::proto::Snapshot s;
    if (!c->await_snapshot(kSnapshotWaitSeconds, &s, why)) {
        NXLOG_E(kTag, "world client: no world for the save (%s); the game quits", why->c_str());
        play::request_quit("world client: no world from the server");
        return false;
    }
    for (world::proto::SnapshotFile& f : s.files) files->push_back({std::move(f.path), std::move(f.bytes)});
    return true;
}

// A client whose session ended in the server's world (game thread): its layers go off at once, the save image is released (the title's
// next load reads this PC's own save), the title waits for the player's press, then the leave scene goes in once a stage is up (an area
// load in progress finishes first). No stage within kLeaveWaitSeconds: the game quits, logged.
void leave_world(::Ctx* c, bool up) {
    State& s = st();
    if (!s.leaving) {
        s.leaving = true;
        s.leave_s = now_s();
        NXLOG_I(kTag, "world client: leaving the server's world: client layers off, save image released, title held");
        world::client::logic_off::remove();
        world::client::own_player::stop();
        world::client::replica::stop();
        world::client::cuts::remove();
        world::client::talk::remove();
        world::client::menu_cuts::remove();
        world::client::follow_call::remove();
        world::client::building_cuts::remove();
        world::client::objects::remove();
        world::client::outcomes::remove();
        world::client::craft::remove();
        world::client::photo::remove();
        world::client::moments::stop();
        world::client::shared::set_write_observer(nullptr);
        world::client::shared::stop();
        world::client::drift::stop();
        world::client::glows::stop();
        world::client::apply::stop();
        world::client::digest::stop();
        world::client::travel::remove();
        world::title::hold();
        fsapi::set_save_image_provider(nullptr, {});
        fsapi::release_save_images();
    }
    if (up) {
        std::string why;
        if (world::client::leave::to_title(c, s.base, &why)) {
            s.left = true;
            return;
        }
        NXLOG_W(kTag, "world client: the leave scene cannot go in yet (%s)", why.c_str());
    }
    if (now_s() - s.leave_s > kLeaveWaitSeconds) {
        NXLOG_E(kTag, "world client: no stage to leave from %.0f s after the session ended (stage up %d); the game quits", kLeaveWaitSeconds, up ? 1 : 0);
        s.left = true;
        play::request_quit("world client: could not go back to the title");
    }
}

void install_server(const FeatureInstall& in) {
    State& s = st();
    const world::server::server_config::Values scfg = world::server::server_config::load();
    world::server::Config c;
    c.port = static_cast<uint16_t>(settings::get_int(settings::Key::WorldPort));
    c.max_players = static_cast<int>(settings::get_int(settings::Key::WorldMaxPlayers));
    c.password = settings::get_str(settings::Key::WorldPassword);
    c.autosave_minutes = static_cast<int>(settings::get_int(settings::Key::WorldAutosaveMinutes));
    c.backup_every = static_cast<int>(settings::get_int(settings::Key::WorldBackupEvery));
    c.backups_kept = static_cast<int>(settings::get_int(settings::Key::WorldBackupsKept));
    c.relay_address = settings::get_str(settings::Key::WorldRelay);
    c.server_id = settings::get_str(settings::Key::WorldServerId);
    NXLOG_I(kTag, "world server: starting '%s'", scfg.world_name.c_str());
    auto srv = std::make_unique<world::server::Server>();
    std::string err;
    if (!srv->start(c, in.base, &err)) {
        NXLOG_E(kTag, "world server: cannot start: %s; this launch runs no server", err.c_str());
        return;
    }
    s.server = std::move(srv);
    s.console = std::make_unique<world::server::Console>();
    world::server::snapshot::start(in.base);
    world::server::world_import::start(in.base, settings::get_str(settings::Key::WorldImportUuid));
    world::server::bodies::start(in.base);
    world::server::entities::start(in.base);
    world::server::tick::start(in.base);
    world::server::pause::install(in.hooks, in.base, settings::get_bool(settings::Key::WorldPauseWhenEmpty));
    world::server::actions::start(in.base);
    world::server::acting::install(in.hooks, in.base);   // H18: 49 B identity + lane-1 PM[0] swap and test logs
    world::server::building::start(in.base);
    world::server::craft::start(in.base);                // H14: crafting result replay
    world::server::photo::start(in.base);                // H15: photo history & island photo slots
    world::server::regions::start(in.base);
    world::server::requests::install(in.hooks, in.base);
    world::server::dirty::install(in.hooks, in.base);
    world::server::talks::install(in.hooks, in.base);
    world::server::moments::install(in.hooks, in.base);  // H16: forward dex/recipe/habitat scenes to acting client
    world::server::friends::install(in.hooks, in.base);
    world::server::followers::install(in.hooks, in.base);   // P7 people: who follows whom, restored after moves and rejoins
    world::server::passcode::install(in.hooks, in.base);    // P7 people: a passcode box is its placer's
    world::server::event_watch::start(in.base);             // P7 people: held events logged per lane
    world::server::digest::start(in.base);                // H13: drift detection & resync
    world::server::travel::install(in.hooks, in.base);   // P7: the filers' funnel and the move's progress lines
    world::server::domain_writers::install(in.hooks, in.base);   // P7w: the world-state domains' writers and digests, logged
    world::server::weather::start(in.base);                      // P7w: the console's weather
    world::title::install(in.hooks, in.base, "server");
}

void install_client(const FeatureInstall& in, uint16_t port) {
    State& s = st();
    world::client::Config c;
    c.address = settings::get_str(settings::Key::WorldConnect);
    c.default_port = port;
    c.password = settings::get_str(settings::Key::WorldPassword);
    c.relay_address = settings::get_str(settings::Key::WorldRelay);
    c.server_id = settings::get_str(settings::Key::WorldServerId);
    NXLOG_I(kTag, "world client: this launch joins the world server at '%s'; the save's world comes from it, only %s and %s stay local",
            c.address.c_str(), kKeptLocal, kKeptAlbum);
    s.client = std::make_unique<world::client::Client>(c, in.base);
    s.client_ptr.store(s.client.get(), std::memory_order_release);
    fsapi::set_save_image_provider(&provide_save, {kKeptLocal, kKeptAlbum});
    world::title::install(in.hooks, in.base, "client");
    world::client::logic_off::install(in.hooks, in.base);
    world::client::own_player::install(in.hooks, in.base);
    world::client::replica::start(in.base);
    world::client::apply::start(in.base);
    world::client::cuts::install(in.hooks, in.base);
    world::client::talk::install(in.hooks, in.base);
    world::client::menu_cuts::install(in.hooks, in.base);
    world::client::follow_call::install(in.hooks, in.base);
    world::client::building_cuts::install(in.hooks, in.base);
    world::client::objects::install(in.hooks, in.base);
    world::client::outcomes::install(in.hooks, in.base);
    world::client::craft::install(in.hooks, in.base);    // H14: crafting result intent
    world::client::photo::install(in.hooks, in.base);    // H15: photo histories & island photo slots
    world::client::moments::start(in.base);              // H16: play server-forwarded moments
    world::client::shared::start(in.base);
    world::client::shared::set_write_observer(&world::client::drift::note);
    world::client::glows::start(in.base);
    world::client::drift::start(in.base);   // P7w: this client's own writes into the shared state, put back
    world::client::digest::start(in.base);                // H13: drift detection & resync
    world::client::travel::install(in.hooks, in.base);   // P7
}

void install(const FeatureInstall& in) {
    State& s = st();
    const std::string mode = settings::get_str(settings::Key::WorldMode);
    if (mode == "off") return;
    if (mode != "server" && mode != "client") {
        NXLOG_W(kTag, "world: [pkp] world_mode = '%s' is not off, server or client; this launch plays alone", mode.c_str());
        return;
    }
    s.base = in.base;
    if (mode == "server") install_server(in);
    else install_client(in, static_cast<uint16_t>(settings::get_int(settings::Key::WorldPort)));
}

void frame(bool, double, play::GameFrame*) {
    State& s = st();
    if (s.server) {
        s.server->frame(now_s(), s.ticks.load(std::memory_order_relaxed));
        world::server::pause::set_players(s.server->players());
        if (s.console && !s.stopping && s.console->frame(*s.server)) {
            s.stopping = true;
            s.server->begin_stop();   // the world is saved before the quit (P4: changed cells)
        }
        if (s.stopping && !s.quit_asked && s.server->stop_ready()) {
            s.quit_asked = true;
            s.server->stop(world::proto::kByeServerStopping, "the server is stopping");
            play::request_quit("world server: stop from the console");
        }
    }
    if (s.client) s.client->frame(now_s());
}

void game_frame(::Ctx* c) {
    State& s = st();
    const uint64_t tick = s.ticks.fetch_add(1, std::memory_order_relaxed) + 1;
    if (!s.base) return;
    const bool up = world::players::world_up(s.base);
    if (s.server) {
        world::server::bodies::game_frame(c, up);
        world::server::entities::game_frame(c, up);
        world::server::tick::game_frame(up);
        world::server::pause::game_frame(up);
        world::server::actions::game_frame(c, up);
        world::server::craft::game_frame(c, up);   // H14: replay crafting world-state writes before regions::game_frame
        world::server::photo::game_frame(c, up);   // H15: replay photo history & island photo slots before regions::game_frame
        world::server::talks::game_frame(c, up);   // after the actions: a player seated this frame has its bag for the talk's scope
        world::server::own_scenes::game_frame(s.base);   // P7: after the talks, which may have taken lane 0 this frame
        world::server::dirty::game_frame(c, up);   // after the intents and talks: their cells go out in the same frame
        world::server::regions::game_frame(up);    // P6a: the shared save regions, after everything that writes them this frame
        world::server::requests::game_frame(up);   // P6b: request and quest changes logged (they reach clients as field deltas)
        world::server::building::game_frame(up);   // H6: building record state/step changes logged
        world::server::followers::game_frame(c, up);   // P7 people: after the bodies were made this frame
        world::server::passcode::game_frame(c, up);
        world::server::event_watch::game_frame(c, up);
        world::server::weather::game_frame(c, up);              // P7w: a console weather, before the next scan carries it
        world::server::domain_writers::game_frame(up, now_s());   // P7w: the world domains' digests
        world::server::player_data::game_frame(now_s());
        world::server::digest::game_frame(up);             // H13: tick-boundary digests after regions/dirty/entities/player_data
        world::server::world_import::game_frame(up, now_s());
        world::server::travel::game_frame(c, up);   // P7: files an agreed move once the frame's other work is done
        world::server::mode_stack::game_frame(s.base);   // P7: before the snapshot, whose saves pass the gate only with a mode set
        world::server::snapshot::game_frame(c, tick);
    }
    if (s.client && !s.left && s.client->ended_in_world()) leave_world(c, up);
    if (s.client && !s.leaving) {
        world::client::logic_off::game_frame(up);
        world::client::own_player::game_frame(c, up, s.client->member(), world::client::logic_off::event_running());
        world::client::replica::game_frame(c, up, world::client::logic_off::on(), s.client->member());
        world::client::apply::game_frame(c, up, world::client::logic_off::on());
        world::client::cuts::game_frame(c, up, world::client::logic_off::on());
        world::client::objects::game_frame(up);
        world::client::outcomes::game_frame(c, up);
        world::client::craft::game_frame(up, now_s());   // H14: expire timed-out in-flight craft tags
        world::client::photo::game_frame(up, now_s());   // H15: apply island photo broadcasts & expire in-flight tags
        world::client::talk::game_frame(c, up);
        world::client::moments::game_frame(c, up);   // H16: play dex/recipe/habitat moments from server
        world::client::shared::game_frame(up);
        world::client::drift::game_frame(up, now_s());   // P7w: after the shared layer's writes of this frame
        world::client::glows::game_frame(c, up, now_s());   // after the shared layer: the found bits and relic save entries are in
        world::client::digest::game_frame(c, up, world::client::logic_off::on());   // H13
        world::client::building_cuts::game_frame(c, up, world::client::logic_off::on());
        world::client::travel::game_frame(c, up);
    }
}

void remove() {
    State& s = st();
    if (s.server) {
        s.server->stop(world::proto::kByeServerStopping, "the server is stopping");
        world::server::snapshot::stop();
        world::server::world_import::stop();
        world::server::bodies::stop();
        world::server::entities::stop();
        world::server::tick::stop();
        world::server::pause::stop();
        world::server::talks::stop();
        world::server::moments::stop();
        world::server::actions::stop();
        world::server::acting::stop();
        world::server::building::stop();
        world::server::followers::stop();
        world::server::passcode::stop();
        world::server::event_watch::stop();
        world::server::craft::stop();
        world::server::photo::stop();
        world::server::dirty::stop();
        world::server::regions::stop();
        world::server::digest::stop();
        world::server::requests::stop();
        world::server::travel::stop();
        world::server::domain_writers::stop();
        world::server::weather::stop();
        world::server::player_data::flush(0, true, "server stop");
    }
    if (s.client) {
        fsapi::set_save_image_provider(nullptr, {});
        s.client_ptr.store(nullptr, std::memory_order_release);
        s.client->stop();
        world::client::logic_off::remove();
        world::client::own_player::stop();
        world::client::replica::stop();
        world::client::cuts::remove();
        world::client::talk::remove();
        world::client::menu_cuts::remove();
        world::client::follow_call::remove();
        world::client::building_cuts::remove();
        world::client::objects::remove();
        world::client::outcomes::remove();
        world::client::craft::remove();
        world::client::photo::remove();
        world::client::moments::stop();
        world::client::shared::set_write_observer(nullptr);
        world::client::shared::stop();
        world::client::drift::stop();
        world::client::glows::stop();
        world::client::apply::stop();
        world::client::digest::stop();
        world::client::travel::remove();
    }
    if (s.server || s.client) world::title::reset();
    s.console.reset();
    s.server.reset();
    s.client.reset();
    s.base = 0;
    s.stopping = s.quit_asked = false;
    s.leaving = s.left = false;
}

}  // namespace

const Feature kWorldFeature = {.name = "world", .install = &install, .remove = &remove, .frame = &frame, .game_frame = &game_frame};

}  // namespace nxrt::games::pkp
