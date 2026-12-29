// SPDX-License-Identifier: GPL-3.0-or-later
// Dedicated world server feature (pkp_server_feature.h).
#include "world/server/program/pkp_server_feature.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_hook_set.h"
#include "core/pkp_language.h"
#include "core/pkp_layout.h"
#include "core/pkp_port.h"
#include "core/pkp_save_files.h"
#include "core/pkp_settings.h"
#include "nxrt/log.h"
#include "nxrt/text.h"
#include "nxrt/play.h"
#include "nxrt/services.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_ability_credit.h"
#include "world/server/pkp_world_photo_count.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_carry.h"
#include "world/server/pkp_world_bodies.h"
#include "world/server/pkp_world_building.h"
#include "world/server/pkp_world_console.h"
#include "world/server/pkp_world_dirty.h"
#include "world/server/pkp_world_domain_writers.h"
#include "world/server/pkp_world_entities.h"
#include "world/server/pkp_world_event_watch.h"
#include "world/server/pkp_world_executor.h"
#include "world/server/pkp_world_followers.h"
#include "world/server/pkp_world_friends.h"
#include "world/server/pkp_world_game_version.h"
#include "world/server/pkp_world_import.h"
#include "world/server/pkp_world_mode_stack.h"
#include "world/server/pkp_world_moments.h"
#include "world/server/pkp_world_party_sync.h"
#include "world/server/pkp_world_stand_sync.h"
#include "world/server/pkp_world_bubble_sync.h"
#include "world/server/pkp_world_passcode.h"
#include "world/server/pkp_world_part_source.h"
#include "world/server/pkp_world_pause.h"
#include "world/server/pkp_world_player_data.h"
#include "world/server/pkp_world_menu_ops.h"
#include "world/server/pkp_world_regions.h"
#include "world/server/pkp_world_request_watch.h"
#include "world/server/pkp_world_records.h"
#include "world/server/pkp_world_requests.h"
#include "world/server/pkp_world_scene_limits.h"
#include "world/server/pkp_world_server.h"
#include "world/server/pkp_world_server_config.h"
#include "world/server/pkp_world_shared_bags.h"
#include "world/server/pkp_world_story_notices.h"
#include "world/server/pkp_world_story_reader.h"
#include "world/server/pkp_world_pc_lesson.h"
#include "world/server/pkp_world_story_drop.h"
#include "world/server/pkp_world_story_actors.h"
#include "world/server/pkp_world_story_gate.h"
#include "world/server/pkp_world_story_hints.h"
#include "world/server/pkp_world_story_moves.h"
#include "world/server/pkp_world_story_items.h"
#include "world/server/pkp_world_story_players.h"
#include "world/server/pkp_world_snapshot.h"
#include "world/server/pkp_world_spot_return.h"
#include "world/server/pkp_world_state_check.h"
#include "world/server/pkp_world_strength.h"
#include "world/server/pkp_world_tick.h"
#include "world/server/pkp_world_talks.h"
#include "world/server/pkp_world_travel.h"
#include "world/server/pkp_world_habitat_sync.h"
#include "world/server/pkp_world_item_records.h"
#include "world/server/pkp_world_item_search.h"
#include "world/server/pkp_world_items_sync.h"
#include "world/server/pkp_world_tunnel.h"
#include "world/server/pkp_world_weather.h"
#include "world/server/pkp_world_abilities.h"
#include "world/shared/pkp_world_befriended.h"
#include "world/shared/pkp_world_creature_store.h"
#include "world/shared/pkp_world_ledger.h"
#include "world/shared/pkp_world_map_walk.h"
#include "world/shared/pkp_world_msg_policy.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_title.h"

namespace nxrt::games::pkp {
namespace {

using world::proto::kTag;

// A stuck scene keeps the world from saving, and nobody can join a world that cannot be saved. With nobody connected this long, a restart
// from the last save is the only way on. Not 0, so that a service manager starts the server again; the launcher explains the number
// (world-server-model.js).
constexpr double kStuckAloneSeconds = 30.0;
constexpr int kExitStuck = 75;

#if NXRT_TESTTOOLS
struct PendingTp {
    unsigned slot = 0;
    float pos[3] = {};
    float heading = 0;
};
#endif

struct State {
    uint64_t base = 0;
    std::unique_ptr<world::server::Server> server;
    std::unique_ptr<world::server::Console> console;
    std::atomic<uint64_t> ticks{0};
#if NXRT_TESTTOOLS
    std::atomic<int> player_count{0};
    std::mutex tp_mu;
    std::vector<PendingTp> pending_tp;
#endif
    bool stopping = false;
    bool quit_asked = false;
    bool lang_applied = false;
    double stuck_alone_s = 0;   // a scene is stuck and nobody is connected since then; 0: not so
    int exit_code = 0;
};

State& st() {
    static State s;
    return s;
}

double now_s() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void install(const FeatureInstall& in) {
    State& s = st();
    s.base = in.base;
    const world::server::server_config::Values scfg = world::server::server_config::load();
    world::server::Config c;
    c.port = static_cast<uint16_t>(settings::get_int(settings::Key::WorldPort));
    c.experimental_four_players = scfg.experimental_four_players;
    c.max_players = static_cast<int>(settings::get_int(settings::Key::WorldMaxPlayers));
    c.password = settings::get_str(settings::Key::WorldPassword);
    c.autosave_minutes = static_cast<int>(settings::get_int(settings::Key::WorldAutosaveMinutes));
    c.backup_every = static_cast<int>(settings::get_int(settings::Key::WorldBackupEvery));
    c.backups_kept = static_cast<int>(settings::get_int(settings::Key::WorldBackupsKept));
    c.relay_address = settings::get_str(settings::Key::WorldRelay);
    c.server_id = settings::get_str(settings::Key::WorldServerId);
    c.v2_group = scfg.v2_group;
    c.owner = text::lower(text::trim(settings::get_str(settings::Key::WorldImportUuid)));
    NXLOG_I(kTag, "recompia-server: starting '%s'", scfg.world_name.c_str());
    auto srv = std::make_unique<world::server::Server>();
    std::string err;
    // With no saved world the game would begin its opening, which waits for a player at this machine and never saves.
    std::error_code ec;
    const std::filesystem::path account = save_files::account_dir();
    const bool has_world = std::filesystem::is_regular_file(account / "G00" / "CMNDAT.BIN", ec) || save_files::commit_pending();
    if (!has_world)
        err = "there is no world in " + save_files::u8(account) + ": play its opening once (Co-op page: Set up fresh world), or copy a world folder here";
    const bool may_open = has_world && world::server::game_version::may_open(account / "G00", scfg.game_version, &err);
    if (!may_open || !srv->start(c, in.base, &err)) {
        NXLOG_E(kTag, "recompia-server: cannot start: %s; quitting", err.c_str());
        play::request_quit("recompia-server: server failed to start");
        return;
    }
    s.server = std::move(srv);
    s.console = std::make_unique<world::server::Console>();
    world::server::snapshot::start(in.base);
    world::server::world_import::start(in.base, settings::get_str(settings::Key::WorldImportUuid));
    world::server::bodies::start(in.base);
    world::server::entities::start(in.base);
    world::server::tick::install(in.hooks, in.base);
    world::server::tick::start(in.base);
    world::server::pause::install(in.hooks, in.base, settings::get_bool(settings::Key::WorldPauseWhenEmpty));
    world::server::actions::start(in.base);
    world::server::carry::start(in.base);
    world::server::executor::start(in.base);
    world::server::acting::install(in.hooks, in.base);
    world::server::executor::install(in.hooks, in.base);
    world::ledger::start(world::ledger::Side::Server);
    world::msg_policy::configure(scfg.closed_messages);
    world::msg_policy::report("server");
    world::server::tunnel::install(in.hooks, in.base);
    if (ported(Part::Items)) world::server::items_sync::install(in.hooks, in.base);
    if (ported(Part::Follow)) world::server::party_sync::start(in.base);
    if (ported(Part::Shop)) world::server::stand_sync::start(in.base);
    if (ported(Part::Talks)) world::server::bubble_sync::start(in.base);
    if (ported(Part::Habitats)) world::server::habitat_sync::install(in.hooks, in.base);
    if (ported(Part::Buildings)) {
        world::server::building::start(in.base);
        world::server::building::install(in.hooks, in.base);
    }
    world::server::regions::start(in.base);
    world::server::state_check::start(in.base);
    if (ported(Part::Quests)) world::server::requests::start(in.base);
    if (ported(Part::Quests)) world::server::spot_return::start(in.base);
    if (ported(Part::Items)) world::server::shared_bags::install(in.hooks, in.base);
    if (ported(Part::Items)) world::server::item_search::install(in.hooks, in.base);   // needs the bags above
    if (ported(Part::Items)) world::server::item_records::install(in.hooks, in.base);
    for (const world::server::records::Record* r : world::server::records::all())
        if (ported(Part::Items) && r->has_bag) world::server::shared_bags::offline(r->uuid, r->bag);
    world::server::story_players::install(in.hooks, in.base);
    if (ported(Part::Talks)) world::server::story_gate::install(in.hooks, in.base);
    if (ported(Part::Talks)) world::server::story_notices::install(in.hooks, in.base);
    if (ported(Part::Talks)) world::server::story_items::install(in.hooks, in.base);
    if (ported(Part::Talks)) world::server::story_drop::install(in.hooks, in.base);
    if (ported(Part::Talks)) world::server::story_hints::install(in.hooks, in.base);
    if (ported(Part::Talks)) world::server::story_moves::install(in.hooks, in.base);
    if (ported(Part::Shop)) world::server::pc_lesson::install(in.hooks, in.base);
    if (ported(Part::Quests)) world::server::request_watch::install(in.hooks, in.base);   // before the talks: both watch the script, and the talks' hook takes it over
    if (ported(Part::Talks)) world::server::talks::install(in.hooks, in.base);
    world::server::dirty::install(in.hooks, in.base);
    if (ported(Part::Talks)) world::server::moments::install(in.hooks, in.base);
    if (ported(Part::Habitats)) world::server::friends::install(in.hooks, in.base);
    if (ported(Part::Follow)) world::server::followers::install(in.hooks, in.base);
    if (ported(Part::Travel)) world::server::passcode::install(in.hooks, in.base);
    if (ported(Part::Talks)) world::server::event_watch::start(in.base);
    if (ported(Part::Travel)) world::server::travel::install(in.hooks, in.base);
    else world::trip::install(in.hooks, in.base, "server");   // the loading of the area itself
    world::server::domain_writers::install(in.hooks, in.base);
    world::server::part_source::install(in.hooks, in.base);
    if (ported(Part::Weather)) world::server::weather::start(in.base);
    world::server::abilities::start(in.base);   // the console only: it uses the game's own setters and is needed for test worlds, so it is part of the base
    world::title::install(in.hooks, in.base, "server");
    if (ported(Part::Habitats)) world::befriended::install(in.hooks, in.base, "server");
    world::creature_store::install(in.hooks, in.base, "server");
}

// Players still connected decide for themselves when to stop.
bool stuck_alone(State& s, int players, double now) {
    if (players || !world::server::scene_limits::stuck()) {
        s.stuck_alone_s = 0;
        return false;
    }
    if (s.stuck_alone_s == 0) {
        s.stuck_alone_s = now;
        NXLOG_W(kTag, "recompia-server: a scene is stuck and nobody is connected: the server stops in %.0f s unless that changes", kStuckAloneSeconds);
    }
    if (now - s.stuck_alone_s < kStuckAloneSeconds) return false;
    NXLOG_E(kTag, "recompia-server: a scene is stuck and nobody is connected: STOPPING with exit code %d; start again to go on from the last save", kExitStuck);
    return true;
}

void frame(bool, double, play::GameFrame*) {
    State& s = st();
    if (!s.server) return;
    world::server::world_import::frame(now_s());
    s.server->frame(now_s(), s.ticks.load(std::memory_order_relaxed));
    const int pcount = s.server->players();
#if NXRT_TESTTOOLS
    s.player_count.store(pcount, std::memory_order_relaxed);
    {
        std::vector<PendingTp> tps;
        {
            std::lock_guard<std::mutex> lk(s.tp_mu);
            tps.swap(s.pending_tp);
        }
        for (const PendingTp& tp : tps) {
            const std::string r = s.server->place_player(tp.slot, tp.pos, tp.heading);
            NXLOG_I(kTag, "recompia-server: bridge tp slot %u -> %s", tp.slot, r.c_str());
        }
    }
#endif
    world::server::pause::set_players(pcount ? pcount : world::server::talks::busy() ? 1 : 0);   // a leaver's talk still plays to its end
    if (s.console && !s.stopping && s.console->frame(*s.server)) {
        s.stopping = true;
        s.server->begin_stop();
    }
    if (!s.stopping && stuck_alone(s, pcount, now_s())) {
        s.exit_code = kExitStuck;
        s.stopping = true;
        s.server->begin_stop();
    }
    if (s.stopping && !s.quit_asked && s.server->stop_ready()) {
        s.quit_asked = true;
        s.server->stop(world::proto::kByeServerStopping, "the server is stopping");
        play::request_quit(s.exit_code ? "recompia-server: a scene is stuck and nobody is connected" : "recompia-server: stop from the console", s.exit_code);
    }
}

void apply_text_language(::Ctx* c, State& s) {
    s.lang_applied = true;
    const uint32_t before = language::index(s.base);
    if (!nxrt::services::profile().language_explicit) {
        NXLOG_I(kTag, "recompia-server: text language %u (auto; kept from world save)", before);
        return;
    }
    const uint64_t r = guest::deref(s.base + layout::kSaveRoot);
    uint32_t saved_lang = 0;
    const bool has_save_lang = r && guest::read(r + layout::kSaveLanguage, saved_lang);
    guest::call(c, s.base + layout::kApplySystemLanguage, 0);
    if (has_save_lang) guest::wr<uint32_t>(r + layout::kSaveLanguage, saved_lang);
    const uint32_t after = language::index(s.base);
    if (after != before)
        NXLOG_I(kTag, "recompia-server: text language switched from save (%u) to server setting (%u); world save language field (%u) kept",
                before, after, saved_lang);
    else
        NXLOG_I(kTag, "recompia-server: text language %u matches server setting", after);
}

void game_frame(::Ctx* c) {
    State& s = st();
    const uint64_t tick = s.ticks.fetch_add(1, std::memory_order_relaxed) + 1;
    if (!s.base || !s.server) return;
    const bool up = world::players::world_up(s.base);
    if (up && !s.lang_applied) apply_text_language(c, s);
    if (const uint32_t save = world::server::snapshot::watch()) {   // before any bag or balance changes
        world::server::actions::mark_save(save);
        world::server::player_data::hold();
    }
    world::server::world_import::game_frame(up);   // before the seats: a new player starts with what is left in the world's own bag
    if (ported(Part::Abilities)) world::server::strength::game_frame(c, s.base, up, world::server::tunnel::active());   // before bodies: fenced seats keep theirs
    world::server::bodies::game_frame(c, up);
    world::server::player_data::sync_pp(c, s.base, up);
    if (ported(Part::Talks)) world::server::story_actors::game_frame(c, s.base, up);   // before entities: no player sees what goes here
    if (ported(Part::Talks)) world::server::story_reader::game_frame(c, s.base, up);
    world::server::entities::game_frame(c, up);
    world::server::tick::game_frame(up);
    world::server::pause::game_frame(c, up);
    world::server::actions::game_frame(c, up);
    world::server::carry::game_frame(c, up);
    if (ported(Part::Talks)) world::server::talks::game_frame(c, up);
    if (ported(Part::Talks)) world::server::story_gate::game_frame(c, up);
    if (ported(Part::Talks)) world::server::story_hints::game_frame(up);
    if (ported(Part::Shop)) world::server::pc_lesson::game_frame(c, up);
    world::server::executor::game_frame(c, up);
    if (ported(Part::Abilities)) world::server::ability_credit::game_frame(c, s.base, up);
    if (ported(Part::Quests)) world::server::photo_count::game_frame(c, s.base, up);
    world::server::tunnel::game_frame(c, up);
    if (ported(Part::Talks)) world::server::story_notices::game_frame(c, up);
    if (ported(Part::Items)) world::server::items_sync::game_frame(c, up);
    if (ported(Part::Habitats)) world::server::habitat_sync::game_frame(c, up);
    if (ported(Part::Quests)) world::server::spot_return::game_frame(c, up);
    world::server::dirty::game_frame(c, up, world::server::travel::building_island());
    world::server::regions::game_frame(up);
    if (ported(Part::Items)) world::server::menu_ops::game_frame(up);
    world::server::state_check::game_frame(up);
    if (ported(Part::Quests)) world::server::requests::game_frame(up);
    if (ported(Part::Buildings)) world::server::building::game_frame(c, up);
    if (ported(Part::Follow)) world::server::followers::game_frame(c, up);
    if (ported(Part::Follow)) world::server::party_sync::game_frame(c, up);
    if (ported(Part::Shop)) world::server::stand_sync::game_frame(c, up);
    if (ported(Part::Talks)) world::server::bubble_sync::game_frame(c, up);
    if (ported(Part::Travel)) world::server::passcode::game_frame(c, up);
    if (ported(Part::Talks)) world::server::event_watch::game_frame(c, up);
    if (ported(Part::Weather)) world::server::weather::game_frame(c, up);
    world::server::abilities::game_frame(c, up);
    world::server::domain_writers::game_frame(c, up, now_s());
    world::server::player_data::game_frame(now_s());
    if (ported(Part::Travel)) world::server::travel::game_frame(c, up);
    if (ported(Part::Quests)) world::server::request_watch::game_frame(up, now_s());
    world::server::mode_stack::game_frame(s.base);
    world::map_walk::game_frame(c, s.base, up);   // before the save
    world::server::snapshot::game_frame(c, tick);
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
        world::server::moments::stop();
        world::server::talks::stop();
        world::server::carry::stop();
        world::server::actions::stop();
        world::server::executor::stop();
        world::server::ability_credit::stop();
        world::server::photo_count::stop();
        world::server::items_sync::stop();
        world::server::party_sync::stop();
        world::server::stand_sync::stop();
        world::server::bubble_sync::stop();
        world::server::habitat_sync::stop();
        world::server::tunnel::stop();
        world::server::strength::stop();
        world::server::acting::stop();
        world::server::building::stop();
        world::server::followers::stop();
        world::server::passcode::stop();
        world::server::event_watch::stop();
        world::server::dirty::stop();
        world::server::menu_ops::stop();
        world::server::regions::stop();
        world::server::state_check::stop();
        world::server::requests::stop();
        world::server::item_search::stop();
        world::server::shared_bags::stop();
        world::server::story_notices::stop();
        world::server::story_players::stop();
        world::server::story_gate::stop();
        world::server::story_items::stop();
        world::server::story_drop::stop();
        world::server::story_hints::stop();
        world::server::story_moves::stop();
        world::server::pc_lesson::stop();
        world::server::request_watch::stop();
        world::server::spot_return::stop();
        world::server::travel::stop();
        world::server::domain_writers::stop();
        world::server::weather::stop();
        world::server::abilities::stop();
        world::server::player_data::flush(0, true, "server stop");
        world::title::reset();
    }
    s.console.reset();
    s.server.reset();
    s.base = 0;
    s.stopping = s.quit_asked = s.lang_applied = false;
    s.stuck_alone_s = 0;
    s.exit_code = 0;
}

}  // namespace

const Feature kServerFeature = {
    .name = "recompia_server",
    .install = &install,
    .remove = &remove,
    .frame = &frame,
    .game_frame = &game_frame,
};

#if NXRT_TESTTOOLS
int server_player_count() { return st().player_count.load(std::memory_order_relaxed); }

std::string server_queue_tp(unsigned slot, const float pos[3], float heading) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.tp_mu);
    s.pending_tp.push_back({slot, {pos[0], pos[1], pos[2]}, heading});
    return "queued tp for slot " + std::to_string(slot);
}
#endif

}  // namespace nxrt::games::pkp
