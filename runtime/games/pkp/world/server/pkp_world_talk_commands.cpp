// SPDX-License-Identifier: GPL-3.0-or-later
// World server: which side runs a script command of a talk (pkp_world_talk_commands.h).
#include "world/server/pkp_world_talk_commands.h"

#include <algorithm>
#include <cstdio>
#include <iterator>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::server::talk_commands {
namespace {

namespace L = layout;

constexpr uint32_t kUnread = 0xffffffffu;
constexpr uint32_t kFilledLine = 0xd4;   // 0x04 with one more argument in front of the answers: which values of the game's go into the text
constexpr uint32_t kThePlayer = 0x400;   // the actor code of the talking player in a command's first argument

// The rows from 0xd1 on are 3.0.0's; on 2.0.1a no script has them. Every number below 0xd1 is the same command in both.
constexpr uint32_t kWindow[] = {0x03, 0x04, 0x1e, 0x68, proto::kMarksChoice, 0xb3, kFilledLine, 0xd6};
constexpr uint32_t kPickers[] = {proto::kOpensStorage, 0x42, 0x43, 0x4a, 0x71, proto::kNamesTown, 0x86, 0xa8, 0xcf, 0xd1, 0xdd};
constexpr uint32_t kCards[] = {0x05, 0x25, 0x26, 0x2a, 0x39, 0x4b, 0x57, proto::kPointsAt, 0x8a, 0x8b, 0x8c, 0x8d, 0x8e, 0x97, 0xca, 0xd2, 0xda, 0xe1};
constexpr uint32_t kTownPc[] = {0x31, 0x32, 0x4d, 0xad};   // its pages, its menu, the wait for the menu
constexpr uint32_t kView[] = {0x06, 0x07, 0x08, 0x0a, 0x1a, 0x1b, 0x59, 0x5a, 0x5b, 0x60, 0x61, 0x62, 0x64, 0x65, 0x6d, 0xb9, 0xd5,
                              // hides a creature or shows it again; the clothes it always wears; marks a place; the camera to a creature
                              0xd3, 0xd9, 0xdc, 0xdf};
// Commands that move or pose a creature and wait until it is done. Aimed at the player they would wait for a body that only the player's
// own game moves: that game runs proto::kPlayerPoses, these others are left out.
constexpr uint32_t kPoses[] = {0x0d, 0x5e, 0x63};
// Puts somebody at another place. Aimed at the player it works on parts that only the body in the player's own game has, and the script goes
// on with the player standing there: that game runs it, and the new place comes back with the player's position.
constexpr uint32_t kPlaces[] = {0x1d, 0xe4};   // one function of the game's for both
// Only to be seen and heard, but the script waits by the server's own run of it. The waits for music and sounds (0x2d, 0xd0) stay here.
constexpr uint32_t kAlsoSeen[] = {proto::kHoldsItem, proto::kDropsHeld,
                                  proto::kSetsFace, proto::kLooksAt, proto::kLookFlag, proto::kShowsEmote, proto::kClearsEmote,
                                  proto::kStartsMusic, proto::kStopsMusic, proto::kPartEffect, proto::kPlaysSound, proto::kStopsSound,
                                  proto::kMixesSound, proto::kClearsFace, proto::kShowsEffect, proto::kFadesOne, proto::kSceneLightPreset,
                                  proto::kSceneLightPresetOff, proto::kSceneLight, proto::kWorldEffect, proto::kFadesOthers, proto::kActorEffect};
constexpr uint32_t kStatusPanel = 0x3a;
// 0x21 and 0x3c advance environment time on the server and skip host-only placement online; they do not travel to another area.
constexpr uint32_t kTravels[] = {0x9b};

constexpr uint32_t kAsksVote = 0x79;
constexpr uint32_t kDreamVotes = 2;   // its first argument: 0 a trip to a Dream Island, 1 the trip home. Both count as agreed (pkp_world_dream_vote.h)

struct Closed {
    uint32_t id;
    const char* what;
};
constexpr Closed kClosed[] = {
    {0x2b, "opens a shop"},
    {0x44, "asks for the player's name"},
    {kAsksVote, "asks every player to vote"},
    {0x7a, "moves the players together"},
    {0x7e, "waits for the players' votes"},
    {0x81, "opens a screen that is not mapped"},
    {0x82, "opens the link play screen"},
    {0x83, "opens the link play screen"},
    {0x9b, "lets the player pick a destination"},
    {0xa5, "queues an event for a visitor's host"},
    {0xd7, "opens a storage that is not mapped"},   // what the player moves there would never reach the world
};

template <size_t N>
bool in(const uint32_t (&set)[N], uint32_t id) { return std::find(std::begin(set), std::end(set), id) != std::end(set); }

// A plain number among the arguments.
uint32_t arg(uint32_t argc, const uint32_t* args, uint32_t i) {
    return args && i < argc && (args[i * 2] & 5u) == 1u ? args[i * 2 + 1] : kUnread;
}

}  // namespace

const char* closed_reason(uint32_t id) {
    for (const Closed& c : kClosed)
        if (c.id == id) return c.what;
    return id < layout::kScriptCommands ? nullptr : "is no command of this game";
}

Run command_run(uint32_t id, uint32_t argc, const uint32_t* args) {
    if (id == kAsksVote && arg(argc, args, 0) < kDreamVotes) return Run::Server;
    if (closed_reason(id)) return Run::Closed;
    if (in(kWindow, id)) return Run::Window;
    if (in(kPickers, id) || in(kCards, id) || in(kTownPc, id) || in(kView, id)) return Run::Screen;
    if (id == kStatusPanel) {   // closing it needs no screen
        const uint32_t open = arg(argc, args, 1);
        return open == 0 || open == kUnread ? Run::Server : Run::Screen;
    }
    if (in(kPlaces, id) && arg(argc, args, 0) == kThePlayer) return Run::Screen;
    if (in(proto::kPlayerPoses, id) && arg(argc, args, 0) == kThePlayer) return Run::Screen;
    if (in(kPoses, id) && arg(argc, args, 0) == kThePlayer) return Run::Skip;
    return Run::Server;
}

bool also_seen(uint32_t id) { return in(kAlsoSeen, id); }

const char* run_name(Run r) {
    switch (r) {
        case Run::Server: return "server";
        case Run::Window: return "window";
        case Run::Screen: return "screen";
        case Run::Skip: return "skipped";
        case Run::Closed: return "closed";
    }
    return "?";
}

Run run_of(uint64_t cmd) {
    const uint32_t argc = guest::rd<uint32_t>(cmd + L::kCommandArgc);
    const uint64_t args = guest::rd<uint64_t>(cmd + L::kCommandArgs);
    const bool ok = argc && argc <= proto::kCommandArgsMax && guest::ok(args, argc * 8);
    return command_run(guest::rd<uint32_t>(cmd), argc, ok ? reinterpret_cast<const uint32_t*>(args) : nullptr);
}

bool asks(uint64_t cmd) {
    const uint32_t id = guest::rd<uint32_t>(cmd), argc = guest::rd<uint32_t>(cmd + L::kCommandArgc);
    const uint32_t first = id == 0x04 ? 4 : id == kFilledLine ? 5 : id == 0x1e ? 2 : kUnread;   // the texts of the answers; the first ones say enough
    const uint64_t args = guest::rd<uint64_t>(cmd + L::kCommandArgs);
    if (first == kUnread || !argc || argc > proto::kCommandArgsMax || !guest::ok(args, argc * 8)) return false;
    for (uint32_t i = first; i < first + 4; ++i)
        if (arg(argc, reinterpret_cast<const uint32_t*>(args), i) != kUnread) return true;
    return false;
}

bool possible(Run r) { return r == Run::Server || r == Run::Window || r == Run::Screen || r == Run::Skip; }

std::string closed_text(uint32_t id, Run r) {
    char b[32];
    std::snprintf(b, sizeof b, "0x%x (%s", id, run_name(r));
    const char* what = closed_reason(id);
    return std::string(b) + (what ? ": it " : "") + (what ? what : "") + ")";
}

Scan scan(uint64_t runner) {
    Scan s;
    const uint32_t tracks = std::min(guest::rd<uint32_t>(runner + L::kRunnerTrackCount), L::kRunnerTrackMax);
    for (uint32_t i = 0; i < tracks; ++i) {
        const uint64_t script = guest::rd<uint64_t>(runner + L::kRunnerTracks + i * proto::kTrackBytes + L::kTrackScript);
        if (!guest::ok(script, L::kScriptCommandCount + 4)) continue;
        const uint64_t cmds = guest::rd<uint64_t>(script + L::kScriptCommandArray);
        const uint32_t n = guest::rd<uint32_t>(script + L::kScriptCommandCount);
        s.list += (i ? "; " : "") + std::to_string(n) + ":";
        for (uint32_t k = 0; k < n && guest::ok(cmds + k * L::kScriptCommandSize, L::kScriptCommandSize); ++k) {
            const uint64_t cmd = cmds + k * L::kScriptCommandSize;
            const uint32_t id = guest::rd<uint32_t>(cmd);
            const Run run = run_of(cmd);
            char b[16];
            std::snprintf(b, sizeof b, " %02x", id);
            if (s.list.size() < 220) s.list += b;
            s.shown |= run != Run::Server;
            s.trip |= in(kTravels, id);
            if (!possible(run) && s.closed.empty()) s.closed = closed_text(id, run);
        }
    }
    return s;
}

}  // namespace nxrt::games::pkp::world::server::talk_commands
