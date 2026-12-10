// SPDX-License-Identifier: GPL-3.0-or-later
// World server: script command classification for talks (pkp_world_talk_ui.h).
// Stub and unmigrated remote UI commands end immediately with result 0 (no Present::Ui runner-image execution,
// no AnswerType::UiDone Outcome mutation). Presentation cues (camera / fade) emit Present::Cue and return 0.
#include "world/server/pkp_world_talk_ui.h"

#include <algorithm>
#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"

namespace nxrt::games::pkp::world::server::talk_ui {
namespace {

using proto::kTag;
namespace L = layout;

constexpr uint32_t kWindow[] = {0x03, 0x04, 0x1e, 0x68, 0xa4, 0xb3};
constexpr uint32_t kServer[] = {0x79, 0x7e};
constexpr uint32_t kStub[] = {0x44, 0x76, 0x82, 0x83};
constexpr uint32_t kRemote[] = {0x05, 0x25, 0x26, 0x29, 0x2a, 0x2b, 0x39, 0x3a, 0x42, 0x43, 0x4a, 0x4b, 0x57, 0x65,
                                0x71, 0x81, 0x88, 0x8a, 0x8b, 0x8c, 0x8d, 0x8e, 0x97, 0x9b, 0xad, 0xca, 0xcf};
constexpr uint32_t kCue[] = {0x06, 0x07, 0x08, 0x0a, 0x1a, 0x1b, 0x59, 0x5a, 0x5b, 0x60, 0x61, 0x62, 0x64, 0x6d};
constexpr uint64_t kCmdArgs = 8, kCmdCount = 0x10;

bool fill_image(uint64_t track, uint64_t cmd, proto::Present* p, std::string* args_text) {
    const uint64_t runner = guest::rd<uint64_t>(track + L::kTrackRunner);
    if (!guest::ok(runner, proto::kRunnerImage) || track < runner || track + proto::kTrackBytes > runner + proto::kRunnerImage) return false;
    p->ui_track = static_cast<uint32_t>(track - runner);
    const uint64_t args = guest::rd<uint64_t>(cmd + kCmdArgs);
    p->ui_argc = guest::rd<uint32_t>(cmd + kCmdCount);
    const size_t k = std::min<size_t>(p->ui_argc, proto::kUiArgsMax) * 8;
    if (args && k && guest::ok(args, k)) p->ui_args.assign(reinterpret_cast<const uint8_t*>(args), reinterpret_cast<const uint8_t*>(args) + k);
    p->ui_image.assign(reinterpret_cast<const uint8_t*>(runner), reinterpret_cast<const uint8_t*>(runner) + proto::kRunnerImage);
    for (size_t i = 0; i + 8 <= p->ui_args.size(); i += 8) {
        uint32_t tag, v;
        std::memcpy(&tag, p->ui_args.data() + i, 4);
        std::memcpy(&v, p->ui_args.data() + i + 4, 4);
        *args_text += (args_text->empty() ? "" : ", ") + std::to_string(tag) + ":" + std::to_string(v);
    }
    return true;
}

uint64_t g_cues = 0;

template <size_t N>
bool in(const uint32_t (&set)[N], uint32_t id) { return std::find(std::begin(set), std::end(set), id) != std::end(set); }

}  // namespace

Kind kind(uint32_t id) {
    if (in(kWindow, id)) return Kind::Window;
    if (in(kServer, id)) return Kind::Server;
    if (in(kStub, id)) return Kind::Stub;
    if (in(kRemote, id)) return Kind::Remote;
    if (in(kCue, id)) return Kind::Cue;
    return Kind::Other;
}

const char* kind_name(Kind k) {
    switch (k) {
        case Kind::Window: return "window";
        case Kind::Server: return "server";
        case Kind::Stub: return "stub";
        case Kind::Remote: return "remote";
        case Kind::Cue: return "cue";
        case Kind::Other: return "other";
    }
    return "?";
}

uint64_t dispatch(uint32_t talk, unsigned lane, uint64_t track, uint64_t cmd, uint32_t id, const Emit& emit) {
    if (kind(id) == Kind::Stub) {
        NXLOG_I(kTag, "talk ui: talk %u lane %u command 0x%x not run in server play (%s): ends at once", talk, lane, id,
                id == 0x44 ? "the name entry: a player's name is its join name"
                : id == 0x76 ? "town name entry writes local save directly"
                             : "a Link Play screen inside a script");
        return 0;
    }
    if (kind(id) == Kind::Cue) {
        proto::Present p;
        p.type = proto::PresentType::Cue;
        p.value = id;
        std::string a;
        const bool img = fill_image(track, cmd, &p, &a);
        ++g_cues;
        if (g_cues <= 20 || g_cues % 100 == 0)
            NXLOG_I(kTag, "talk ui: talk %u lane %u command 0x%x (camera / fade) not run here: ends at once; %s (%u args [%s]; %llu cues so far)", talk,
                    lane, id, img ? "cue sent to speaker" : "track outside runner, sent for log only",
                    p.ui_argc, a.c_str(), static_cast<unsigned long long>(g_cues));
        emit(std::move(p));
        return 0;
    }
    // Kind::Remote: remote runner-image execution and AnswerType::UiDone are removed; end immediately with 0.
    NXLOG_I(kTag, "talk ui: talk %u lane %u remote UI command 0x%x ended immediately with 0 (no UiDone)", talk, lane, id);
    return 0;
}

void stop() {
    g_cues = 0;
}

}  // namespace nxrt::games::pkp::world::server::talk_ui
