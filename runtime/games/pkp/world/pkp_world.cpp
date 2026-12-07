// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the feature (pkp_world.h). Owns this launch's server or client; nothing of either exists with world_mode = off.
#include "world/pkp_world.h"

#include <atomic>
#include <chrono>
#include <memory>

#include "core/pkp_settings.h"
#include "nxrt/log.h"
#include "nxrt/play.h"
#include "world/client/pkp_world_client.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_console.h"
#include "world/server/pkp_world_server.h"

namespace nxrt::games::pkp {
namespace {

using world::proto::kTag;

struct State {
    uint64_t base = 0;
    std::unique_ptr<world::server::Server> server;
    std::unique_ptr<world::server::Console> console;
    std::unique_ptr<world::client::Client> client;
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
    if (mode == "server") {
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
        return;
    }
    world::client::Config c;
    c.address = settings::get_str(settings::Key::WorldConnect);
    c.default_port = port;
    c.password = settings::get_str(settings::Key::WorldPassword);
    NXLOG_I(kTag, "world client: this launch joins the world server at '%s'", c.address.c_str());
    s.client = std::make_unique<world::client::Client>(c);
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
    if (s.client) s.client->frame(now_s(), s.base);
}

void game_frame(::Ctx*) { st().ticks.fetch_add(1, std::memory_order_relaxed); }

void remove() {
    State& s = st();
    if (s.server) s.server->stop(world::proto::kByeServerStopping, "the server is stopping");
    if (s.client) s.client->stop();
    s.console.reset();
    s.server.reset();
    s.client.reset();
    s.base = 0;
    s.stopping = false;
}

}  // namespace

const Feature kWorldFeature = {.name = "world", .install = &install, .remove = &remove, .frame = &frame, .game_frame = &game_frame};

}  // namespace nxrt::games::pkp
