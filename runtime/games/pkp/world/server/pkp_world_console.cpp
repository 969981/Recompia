// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the terminal console (pkp_world_console.h).
#include "world/server/pkp_world_why.h"
#include "world/server/pkp_world_console.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_followers.h"
#include "world/server/pkp_world_import.h"
#include "world/server/pkp_world_requests.h"
#include "world/server/pkp_world_server.h"
#include "world/server/pkp_world_talks.h"
#include "world/server/pkp_world_weather.h"
#include "world/server/pkp_world_abilities.h"
#include "world/shared/pkp_world_players.h"

#include <atomic>
#include <csignal>
#include <cstdio>
#include <deque>
#include <mutex>
#include <thread>

#include "core/pkp_layout.h"
#include "nxrt/log.h"
#if NXRT_TESTTOOLS
#include "nxrt/services_api.h"
#endif
#include "nxrt/text.h"

#if defined(_WIN32)
#include <windows.h>
#else
#include <cerrno>
#include <unistd.h>
#endif

namespace nxrt::games::pkp::world::server {

struct Console::Queue {
    std::mutex mu;
    std::deque<std::string> lines;
    bool closed = false;   // stdin ended
};

namespace {

constexpr const char* kTag = "world";

// Ctrl+C, or the stop of a service manager (SIGTERM). The first one is the `stop` command; a second one ends the program at once.
std::atomic<int> g_stop_signal{0};
static_assert(std::atomic<int>::is_always_lock_free);

void on_stop_signal(int sig) {
    g_stop_signal.store(sig, std::memory_order_relaxed);
    std::signal(sig, SIG_DFL);
}

void say(const std::string& line) {
    std::printf("%s\n", line.c_str());
    std::fflush(stdout);
    NXLOG_I(kTag, "console: %s", line.c_str());
}

void read_lines(std::shared_ptr<Console::Queue> q) {
#if defined(_WIN32)
    // pkp.exe is a GUI-subsystem program: started from a terminal it attaches to that console for its output (pkp_main.cpp) but has no
    // stdin of its own; read the console then. A pipe or a file given as stdin is used as it is.
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    if ((!in || in == INVALID_HANDLE_VALUE) && GetConsoleWindow()) std::freopen("CONIN$", "r", stdin);
    char buf[1024];
    while (std::fgets(buf, sizeof buf, stdin)) {
        std::lock_guard<std::mutex> lk(q->mu);
        q->lines.emplace_back(buf);
    }
#else
    // Not through stdio: a blocked fgets holds stdin's lock, and the flush of all files at the end of the program waits for it, so the
    // server saved and never closed (#1648).
    std::string line;
    char buf[1024];
    for (;;) {
        const ssize_t n = read(STDIN_FILENO, buf, sizeof buf);
        if (n < 0 && errno == EINTR) continue;
        if (n > 0) line.append(buf, static_cast<size_t>(n));
        std::lock_guard<std::mutex> lk(q->mu);
        for (size_t end; (end = line.find('\n')) != std::string::npos; line.erase(0, end + 1)) q->lines.emplace_back(line, 0, end + 1);
        if (n > 0) continue;
        if (!line.empty()) q->lines.emplace_back(std::move(line));   // a last line without its end
        break;
    }
#endif
    std::lock_guard<std::mutex> lk(q->mu);
    q->closed = true;
}

}  // namespace

Console::Console() : q_(std::make_shared<Queue>()) {
    std::signal(SIGINT, on_stop_signal);
    std::signal(SIGTERM, on_stop_signal);
    std::thread(read_lines, q_).detach();   // blocked until a line comes; nothing joins it (see the header)
    NXLOG_I(kTag, "console: reading commands from stdin (list, status, kick <name>, save, backup, gather-logs, setblock <x> <y> <z> <block>, say <text>, stop, help)");
}

Console::~Console() = default;

bool Console::frame(Server& s) {
    std::deque<std::string> lines;
    bool closed = false;
    {
        std::lock_guard<std::mutex> lk(q_->mu);
        lines.swap(q_->lines);
        closed = q_->closed;
        q_->closed = false;   // reported once
    }
    if (closed) NXLOG_I(kTag, "console: stdin ended; no more commands (Ctrl+C or a service stop still saves the world and stops the server)");
    if (const int sig = g_stop_signal.exchange(0, std::memory_order_relaxed)) {
        say("stopping the server (signal " + std::to_string(sig) + ")");
        return true;
    }
    for (const std::string& n : s.take_notes()) say(n);
    for (const std::string& n : world_import::take_notes()) say(n);
    for (const std::string& raw : lines) {
        const std::string line = text::trim(raw);
        if (line.empty()) continue;
        const size_t sp = line.find(' ');
        const std::string cmd = text::lower(line.substr(0, sp));
        const std::string arg = sp == std::string::npos ? std::string() : text::trim(line.substr(sp + 1));
        NXLOG_I(kTag, "console: > %s", line.c_str());
        if (cmd == "list") {
            for (const std::string& l : s.list_lines()) say(l);
        } else if (cmd == "status") {
            for (const std::string& l : s.status_lines()) say(l);
        } else if (cmd == "say") {
            if (arg.empty()) say("say: nothing to say");
            else say("[server] " + arg + " (logged only: chat reaches players in a later phase)");
        } else if (cmd == "kick") {
            say(s.kick(arg));
        } else if (cmd == "save") {
            say(s.save());
        } else if (cmd == "backup") {
            say(s.backup());
        } else if (cmd == "gather-logs" || cmd == "gatherlogs") {
            say(s.gather_logs());
        } else if (cmd == "import") {
            say(world_import::request(arg));
        } else if (cmd == "setblock") {
            int x = 0, y = 0, z = 0;
            unsigned block = 0;
            if (std::sscanf(arg.c_str(), "%d %d %d %i", &x, &y, &z, &block) != 4 || block > 0x7ff) {
                say("setblock: give x y z block (block id up to 0x7ff)");
            } else {
                actions::edit_cell(x, y, z, static_cast<uint16_t>(block));
                say("setblock: cell (" + std::to_string(x) + "," + std::to_string(y) + "," + std::to_string(z) + ") gets block " +
                    std::to_string(block) + " on the next game frame (the game's cell writer; every client gets the change)");
            }
        } else if (cmd == "tpnpc") {
            unsigned chara = 0, slot = 0;
            if (std::sscanf(arg.c_str(), "%u %u", &chara, &slot) != 2 || slot >= players::kSlots) {
                say("tpnpc: give the resident's chara and a player slot (0..3)");
            } else {
                say(s.place_resident(chara, slot));
            }
        } else if (cmd == "tp") {
            unsigned slot = 0;
            float pos[3] = {}, heading = 0;
            if (std::sscanf(arg.c_str(), "%u %f %f %f %f", &slot, &pos[0], &pos[1], &pos[2], &heading) != 5 || slot >= players::kSlots) {
                say("tp: give a player slot (0..3), x y z and a heading (radians)");
            } else {
                say(s.place_player(slot, pos, heading));
            }
        } else if (cmd == "why") {
            for (const auto& l : why::lines(arg)) say(l);
        } else if (cmd == "requests") {
            for (const std::string& l : requests::lines()) say(l);
        } else if (cmd == "give") {
            unsigned slot = 0, item = 0, count = 0;
            if (std::sscanf(arg.c_str(), "%u %i %u", &slot, &item, &count) != 3 || slot >= players::kSlots || !item || item > 0x1fff || !count || count > 255) {
                say("give: give a player slot (0..3), an item id (1..0x1fff) and a count (1..255)");
            } else {
                actions::give(slot, item, static_cast<uint8_t>(count));
                say("give: item " + std::to_string(item) + " x" + std::to_string(count) + " goes into slot " + std::to_string(slot) +
                    "'s bag on the next game frame (its record; the player gets it as a bag record)");
            }
        } else if (cmd == "putaside") {   // test worlds: the PC's Get Items page
            unsigned list = 0, item = 0, count = 0;
            if (std::sscanf(arg.c_str(), "%u %i %u", &list, &item, &count) != 3 || list > 1 || !item || item > 0x1fff || !count || count > 99) {
                say("putaside: give a list (0 ordered, 1 put aside), an item id (1..0x1fff) and a count (1..99)");
            } else {
                actions::put_aside(list, item, static_cast<uint8_t>(count));
                say("putaside: item " + std::to_string(item) + " x" + std::to_string(count) + " goes into list " + std::to_string(list) +
                    " of the PC's Get Items page on the next game frame");
            }
        } else if (cmd == "travel" || cmd == "travelgate") {   // as the map does it (by area), or as an area gate does (by destination)
            unsigned to = 0;
            if (std::sscanf(arg.c_str(), "%u", &to) != 1 || to > trip::kMaxStage) {
                say(cmd + ": give an area number (0..31)");
            } else {
                trip::Move m;
                if (cmd == "travel") {
                    const uint8_t target = static_cast<uint8_t>(to);
                    // Single player only enters an unvisited story area through a gate (ByIndex), which sets the arrival-gate index
                    // instead of 0xff (-1). Pick the area's first native gate here before announcing the move so every side gets the
                    // same ByIndex move and negated arrival-gate story checks (e.g. stage 4's two entrance intros) never both fire.
                    const uint8_t gate = (target != layout::kPaletteTown && target != layout::kStageDreamIsland &&
                                          target != layout::kStageCloudIsland && !trip::visited(target))
                                             ? trip::first_gate_index(target)
                                             : 0xff;
                    if (gate <= trip::kMaxStage) {
                        m.filer = trip::Filer::ByIndex;
                        m.stage = target;
                        m.index = gate;
                        m.w[0] = 0;
                        NXLOG_I(kTag, "console: travel %u: unvisited area, using its native gate destination %u", to, gate);
                    } else {
                        m.filer = trip::Filer::ByStage;
                        m.stage = target;
                        m.w[1] = 1;
                    }
                } else {
                    m.filer = trip::Filer::ByIndex;
                    m.index = to;
                    m.w[0] = 0;
                }
                say(s.travel(m));
            }
        } else if (cmd == "weather") {   // P7w
            unsigned id = 0, lock = 0;
            if (std::sscanf(arg.c_str(), "%u %u", &id, &lock) < 1) say("weather: give an id (1..4) and optionally 1 to lock it");
            else say(weather::set(id, lock != 0));
        } else if (cmd == "abilities") {   // test saves: every ability
            say(abilities::command(arg));
        } else if (cmd == "endtalk") {   // a talk that keeps its player
            say(talks::end_now());
        } else if (cmd == "followers") {   // P7 people (rig aid)
            say(followers::command());
#if NXRT_TESTTOOLS
        } else if (cmd == "clock") {   // the game's clock moved on, as if that much time had passed
            namespace tt = nxrt::services::timetravel;
            int minutes = 0;
            if (std::sscanf(arg.c_str(), "%d", &minutes) != 1 || minutes < 1 || minutes > 60 * 24 * 366) {
                say("clock: give the minutes to move the game's clock on (1..527040)");
            } else {
                tt::set_offset(tt::offset() + int64_t{60} * minutes);
                say("clock: moved on by " + std::to_string(minutes) + " min, now " + std::to_string(tt::offset()) + " s from the PC's clock");
            }
#endif
        } else if (cmd == "stop") {
            say("stopping the server");
            return true;
        } else if (cmd == "help") {
            say("commands: list | status | kick <name or UUID start> | save | backup | gather-logs | import [uuid] | setblock <x> <y> <z> <block> | tpnpc <chara> <slot> | tp <slot> <x> <y> <z> <heading> | requests | why [quest id] | "
                "give <slot> <item> <count> | putaside <list> <item> <count> | weather <id> [lock] | abilities all|show|set <id>|clear <id> | "
                "endtalk | followers | travel <area> | travelgate <destination> | say <text> | stop");
        } else {
            say("unknown command '" + cmd + "' (help lists them)");
        }
    }
    return false;
}

}  // namespace nxrt::games::pkp::world::server
