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
#include "world/client/pkp_world_client.h"
#include "world/client/pkp_world_logic_off.h"
#include "world/client/pkp_world_own_player.h"
#include "world/client/pkp_world_replica.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_bodies.h"
#include "world/server/pkp_world_console.h"
#include "world/server/pkp_world_entities.h"
#include "world/server/pkp_world_server.h"
#include "world/server/pkp_world_snapshot.h"
#include "world/server/pkp_world_tick.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_title.h"

namespace nxrt::games::pkp {
namespace {

using world::proto::kTag;
namespace fsapi = nxrt::services::fsapi;
constexpr double kSnapshotWaitSeconds = 180.0;   // the boot load's wait for the join snapshot (the server may be loading its world)
constexpr const char* kKeptLocal = "/S00";       // the system data (options, player identity) stays this PC's own

struct State {
    uint64_t base = 0;
    std::unique_ptr<world::server::Server> server;
    std::unique_ptr<world::server::Console> console;
    std::unique_ptr<world::client::Client> client;
    std::atomic<world::client::Client*> client_ptr{nullptr};   // the save provider's view (any thread)
    std::atomic<uint64_t> ticks{0};   // game frames (the game thread counts, the main thread reads)
    bool stopping = false;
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

void install_server(const FeatureInstall& in, uint16_t port) {
    State& s = st();
    world::server::Config c;
    c.port = port;
    c.max_players = static_cast<int>(settings::get_int(settings::Key::WorldMaxPlayers));
    c.password = settings::get_str(settings::Key::WorldPassword);
    auto srv = std::make_unique<world::server::Server>();
    std::string err;
    if (!srv->start(c, in.base, &err)) {
        NXLOG_E(kTag, "world server: cannot start: %s; this launch runs no server", err.c_str());
        return;
    }
    s.server = std::move(srv);
    s.console = std::make_unique<world::server::Console>();
    world::server::snapshot::start(in.base);
    world::server::bodies::start(in.base);
    world::server::entities::start(in.base);
    world::server::tick::start(in.base);
    world::title::install(in.hooks, in.base, "server");
}

void install_client(const FeatureInstall& in, uint16_t port) {
    State& s = st();
    world::client::Config c;
    c.address = settings::get_str(settings::Key::WorldConnect);
    c.default_port = port;
    c.password = settings::get_str(settings::Key::WorldPassword);
    NXLOG_I(kTag, "world client: this launch joins the world server at '%s'; the save's world comes from it, only %s stays local",
            c.address.c_str(), kKeptLocal);
    s.client = std::make_unique<world::client::Client>(c, in.base);
    s.client_ptr.store(s.client.get(), std::memory_order_release);
    fsapi::set_save_image_provider(&provide_save, {kKeptLocal});
    world::title::install(in.hooks, in.base, "client");
    world::client::logic_off::install(in.hooks, in.base);
    world::client::own_player::start(in.base);
    world::client::replica::start(in.base);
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
    const uint16_t port = static_cast<uint16_t>(settings::get_int(settings::Key::WorldPort));
    if (mode == "server") install_server(in, port);
    else install_client(in, port);
}

void frame(bool, double, play::GameFrame*) {
    State& s = st();
    if (s.server) {
        s.server->frame(now_s(), s.ticks.load(std::memory_order_relaxed));
        if (s.console && !s.stopping && s.console->frame(*s.server)) {
            s.stopping = true;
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
        world::server::snapshot::game_frame(c, tick);
    }
    if (s.client) {
        world::client::logic_off::game_frame(up);
        world::client::own_player::game_frame(c, up, s.client->member());
        world::client::replica::game_frame(c, up, world::client::logic_off::on(), s.client->member());
    }
}

void remove() {
    State& s = st();
    if (s.server) {
        s.server->stop(world::proto::kByeServerStopping, "the server is stopping");
        world::server::snapshot::stop();
        world::server::bodies::stop();
        world::server::entities::stop();
        world::server::tick::stop();
    }
    if (s.client) {
        fsapi::set_save_image_provider(nullptr, {});
        s.client_ptr.store(nullptr, std::memory_order_release);
        s.client->stop();
        world::client::logic_off::remove();
        world::client::own_player::stop();
        world::client::replica::stop();
    }
    if (s.server || s.client) world::title::reset();
    s.console.reset();
    s.server.reset();
    s.client.reset();
    s.base = 0;
    s.stopping = false;
}

}  // namespace

const Feature kWorldFeature = {.name = "world", .install = &install, .remove = &remove, .frame = &frame, .game_frame = &game_frame};

}  // namespace nxrt::games::pkp
