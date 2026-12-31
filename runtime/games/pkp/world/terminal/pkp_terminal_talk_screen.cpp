// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: script commands on this player's screen (pkp_terminal_talk_screen.h).
#include "world/terminal/pkp_terminal_talk_screen.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "ui/pkp_screens.h"
#include "world/client/pkp_world_apply.h"
#include "world/shared/pkp_world_anim.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_container.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_residents.h"
#include "world/terminal/pkp_terminal_choice_marker.h"
#include "world/terminal/pkp_terminal_item_requests.h"
#include "world/terminal/pkp_terminal_keyboard.h"
#include "world/terminal/pkp_terminal_pc.h"
#include "world/terminal/pkp_terminal_talk.h"
#include "world/terminal/pkp_terminal_town_name.h"
#include "world/terminal/pkp_terminal_wall.h"

namespace nxrt::games::pkp::world::terminal::talk_screen {
namespace {

using proto::kTag;
namespace L = layout;
static_assert(proto::kRunnerImage == L::kRunnerSize, "a command carries one whole runner");

constexpr size_t kPatchGap = 8;               // changed bytes closer than this go as one piece
constexpr uint32_t kIdle = 0xffffffffu;       // the state words of a runner that runs nothing
constexpr uint32_t kFadeOut = 0x1b, kDexCard = 0x25, kStatusPanel = 0x3a;
constexpr double kOwnFirstSeconds = 0.25;     // an own event that waits starts within a frame or two, or it cannot start yet
constexpr uint32_t kSceneActorFrom = 1024;    // actor codes from here on name a part in the scene, those below it a creature

// What a command puts on the screen and how the game takes it away again.
struct Screen {
    uint32_t command;
    bool player;          // the player answers it: it may take long
    bool bag;             // it shows the bag, which must be the server's by then
    uint64_t abort;       // closes it when the talk ends under it (0: it closes by itself)
    uint64_t after;       // takes away at the talk's end what it leaves by design
    const char* what;
    bool playing = false;   // it works only while its event plays, and this game's runner is idle
    void (*let_go)(::Ctx*) = nullptr;   // like after, for what one call of the game cannot tell
    bool once = false;   // only the step it came at: the server runs the others
    bool figure = false;   // it shows a figure too: the game takes that away with a call of its own after `abort`
};
constexpr Screen kScreens[] = {
    {0x05, true, false, L::kTipPopupClose, 0, "a tip"},
    {0x25, true, false, L::kInfoCardClose, 0, "a card", false, nullptr, false, true},
    {0x26, true, false, 0, 0, "a card"},
    {0x2a, true, false, 0, 0, "a card"},
    {0x39, true, false, L::kInfoCardClose, 0, "a card"},
    {kStatusPanel, false, false, 0, L::kStatusPanelClose, "the creature's status panel"},
    {proto::kOpensStorage, true, true, L::kBagUiClose, 0, "a creature's storage", false, &item_requests::drop_box_edit},
    {0x42, true, true, L::kBagUiClose, 0, "the bag picker"},
    {0x43, true, true, 0, 0, "the number picker for a creature's work", true},
    {0x4a, true, true, 0, 0, "the variant picker"},
    {0x4b, true, false, 0, 0, "a card"},
    {0x4d, false, false, 0, 0, "the town computer", false, &pc::let_go},
    {0x31, false, false, 0, 0, "a page of the town computer"},
    {0x32, false, false, 0, 0, "a page of the town computer"},
    {0x57, true, false, 0, L::kUiInputFree, "what the town computer tells when it opens"},
    {0xad, false, false, 0, 0, "the wait for the town computer"},
    {0x71, true, true, 0, 0, "the number picker"},
    {proto::kNamesTown, true, false, 0, 0, "the keyboard for the town's name"},
    {proto::kPointsAt, true, false, 0, 0, "the card of what a creature points at"},
    {proto::kOpensRotomCd, true, true, L::kRotomCdClose, 0, "Rotom's CD menu", false, &item_requests::drop_box_edit},
    {0xa8, true, false, 0, 0, "the credits screen"},
    {0x8a, false, false, 0, L::kMaterialsDropClose, "the materials panel"},
    {0x97, true, false, 0, 0, "a card"},
    {0xca, true, false, L::kInfoCardClose, 0, "a card", false, nullptr, false, true},
    {0xcf, true, true, 0, 0, "the number picker"},
    {0xd1, true, false, 0, 0, "a list to pick from"},   // from here on 3.0.0 only
    {0xd2, true, false, 0, 0, "a page"},
    {0xda, true, false, 0, 0, "a card"},
    {0xdd, true, true, 0, 0, "the number picker"},
    {0xe1, true, false, L::kInfoCardClose, 0, "a card"},
    {0x06, false, false, 0, L::kEventCamRestore, "the event camera"},
    {0x07, false, false, 0, L::kEventCamRestore, "the event camera"},
    {0x08, false, false, 0, L::kEventCamRestore, "the event camera"},
    {proto::kCameraTo, false, false, 0, L::kEventCamRestore, "the event camera"},
    {0x59, false, false, 0, L::kEventCamRestore, "the event camera"},
    {0x5a, false, false, 0, L::kEventCamRestore, "the event camera"},
    {0x5b, false, false, 0, L::kEventCamRestore, "the event camera"},
    {0x60, false, false, 0, L::kEventCamRestore, "the event camera"},
    {0x61, false, false, 0, L::kEventCamRestore, "the event camera"},
    {0x62, false, false, 0, L::kEventCamRestore, "the event camera"},
    {0x63, false, false, 0, L::kEventCamRestore, "the event camera"},
    {0x64, false, false, 0, L::kEventCamRestore, "the event camera"},
    {0xb9, false, false, 0, L::kEventCamRestore, "the event camera"},
    {0xdf, false, false, 0, L::kEventCamRestore, "the event camera"},   // looks itself whether its creature is here
    {proto::kMakesCreature, false, false, 0, L::kEventCamRestore, "the event camera, to the new creature", false, nullptr, true},
};
constexpr Screen kShown = {0, false, false, 0, 0, "something to look at"};   // a banner, a wait for one, a camera shake
const Screen& screen_of(uint32_t command) {
    const auto it = std::find_if(std::begin(kScreens), std::end(kScreens), [command](const Screen& s) { return s.command == command; });
    return it == std::end(kScreens) ? kShown : *it;
}

struct Run {
    proto::Present p;
    const Screen* screen = &kShown;
    std::vector<uint8_t> kept, began;   // the runner before, and as the command found it
    double since = 0;
    double seen_s = 0, sign_s = 0;      // its screen was up; the server heard that the command still runs
    uint64_t frames = 0;
    uint32_t step = kIdle;
    std::optional<std::array<int16_t, proto::kPlaceArgs>> place;   // proto::kPointsAt: what the server's creature points at
    std::optional<uint32_t> held;   // proto::kAsksSwaps: how many of the item all players hold
    std::string typed;              // proto::kNamesTown
    bool kept_waiting = false;      // an event of this game's own waits for the runner
};

uint64_t g_base = 0;
// shared
std::mutex g_mu;
std::vector<proto::Present> g_in;
std::vector<proto::Answer> g_answers;
bool g_clear = false;
// game thread
std::deque<proto::Present> g_queue;
double g_front_since = 0;                // the first of the queue waits for the bag since then
std::optional<Run> g_run;
std::vector<const Screen*> g_left;       // what this talk's commands left on the screen
bool g_left_black = false;
uint64_t g_under = 0;                    // the screen that was up before the player's commands, the town computer for one: not their own
std::vector<uint32_t> g_seen;            // the kCommandAtOnce commands to undo as the game does at the end of their event or of the talk
uint16_t g_seen_event = 0;
// For each creature its event made fade away: the same command that lets it be seen again, and the creature's number, 0 when it is not known.
struct Faded {
    proto::Present undo;
    uint32_t chara;
};
std::vector<Faded> g_faded;
std::array<uint32_t, L::kRunnerSoundCount> g_sounds;   // the looped sounds this talk plays here; valid while g_seen holds kPlaysSound
std::optional<proto::Present> g_lit;     // its event has the scene's light on: the same command that puts it off
std::optional<proto::Present> g_lit_preset;   // its event set a scene light preset (0x84): 0x85 clears it
std::vector<uint32_t> g_effects;         // the visual effects its event shows here, as the game notes them
std::vector<uint16_t> g_world_sounds;    // the sound handles command 0xa2 started here
std::vector<proto::Present> g_actor_resets;   // face, emote, look-flag and held-item clears to run if an event ends before its own clear
struct Pose {
    proto::Present p;
    double since = 0, sign_s = 0, came_s = 0;   // since: when it could begin
    uint64_t frames = 0;
};
std::vector<Pose> g_poses;               // proto::kPlayerPoses that run now: each belongs to another track, so none waits for another
bool g_no_poses = false;                 // one of this talk did not end in time: no other of it is tried
uint32_t g_own_wait = 0, g_own_card = 0;   // the card's number while this game plays its event itself, and once that event had its card up
double g_own_seen_s = 0, g_own_sign_s = 0;
uint32_t g_behind = 0;                    // the command that waits behind another event of this game's own
double g_behind_sign_s = 0;
uint64_t g_own_first = 0;                 // the event of this game's own that waits while the runner is free (its queue node)
double g_own_first_s = 0;                 // since then
bool g_after_player = false;             // the command before was one the player answers: its screen may still be closing

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

uint64_t runner() {
    const uint64_t r = guest::deref(g_base + L::kEventRunners);
    return r && guest::ok(r, L::kRunnerSize) ? r : 0;
}

void answer(proto::Answer a) {
    if (!a.seq) return;   // proto::kCommandNoWait: nothing waits for it
    std::lock_guard<std::mutex> lk(g_mu);
    g_answers.push_back(std::move(a));
}

proto::Answer answer_to(::Ctx* c, const proto::Present& p) {
    proto::Answer a;
    a.type = proto::AnswerType::CommandDone;
    a.talk = p.talk;
    a.seq = p.seq;
    a.text_id = static_cast<uint16_t>(p.command);
    a.window_up = guest::call(c, g_base + L::kWinUp, 0) & 1;
    return a;
}

std::vector<uint8_t> runner_bytes(uint64_t r) {
    return {reinterpret_cast<const uint8_t*>(r), reinterpret_cast<const uint8_t*>(r) + L::kRunnerSize};
}

uint16_t event_of(const proto::Present& p) {
    uint16_t event = 0;
    if (p.image.size() == L::kRunnerSize) std::memcpy(&event, p.image.data() + L::kRunnerEvent, sizeof event);
    return event;
}

// Why a command cannot go into the runner at `r`; null when it can.
const char* unfit(uint64_t r, const proto::Present& p) {
    return !r ? "there is no event runner"
           : p.command >= L::kScriptCommands ? "no such command"
           : p.image.size() != L::kRunnerSize || p.argc > proto::kCommandArgsMax || p.args.size() != size_t{p.argc} * 8 ? "it came incomplete"
           : p.track < L::kRunnerTracks || p.track + proto::kTrackBytes > L::kRunnerSlot ? "its track is not in the runner"
           : nullptr;
}

// The server's work area into the runner. Pointers of the server's process mean nothing here.
void load(uint64_t r, const proto::Present& p) {
    std::memcpy(reinterpret_cast<void*>(r + L::kRunnerPlayFrom), p.image.data() + L::kRunnerPlayFrom, L::kRunnerSlot - L::kRunnerPlayFrom);
    guest::wr<uint64_t>(r + p.track + L::kTrackRunner, r);
    guest::wr<uint64_t>(r + p.track + L::kTrackScript, 0);
    guest::wr<uint32_t>(r + p.track + L::kTrackCommandIndex, 0);
    guest::wr<uint64_t>(r + L::kRunnerActorArray, r + L::kRunnerActorStore);   // no actors, and never a read from address 0
    guest::wr<uint32_t>(r + L::kRunnerActorCount, 0);
    guest::wr<uint64_t>(r + L::kRunnerObject, 0);
    choice_marker::keep(r);
}

// The command and a script of just this command on the stack at `sp`, made again for every call. The command's address.
constexpr uint64_t kCallStack = 0x600;
uint64_t put_command(uint64_t sp, uint64_t track, const proto::Present& p) {
    const uint64_t command = sp + 0x10, script = sp + 0x30, args = sp + 0x60;
    static_assert(L::kScriptCommandSize <= 0x20 && L::kScriptCommandCount + 4 <= 0x28 && 0x60 + proto::kCommandArgsMax * 8 <= kCallStack, "it fits");
    std::memset(reinterpret_cast<void*>(sp), 0, 0x60);
    if (!p.args.empty()) std::memcpy(reinterpret_cast<void*>(args), p.args.data(), p.args.size());
    guest::wr<uint32_t>(command, p.command);
    guest::wr<uint64_t>(command + L::kCommandArgs, p.args.empty() ? 0 : args);
    guest::wr<uint32_t>(command + L::kCommandArgc, p.argc);
    guest::wr<uint64_t>(script + L::kScriptCommandArray, command);
    guest::wr<uint32_t>(script + L::kScriptCommandCount, 1);
    guest::wr<uint64_t>(track + L::kTrackScript, script);
    guest::wr<uint32_t>(track + L::kTrackCommandIndex, 0);
    return command;
}

// Whether the creature or player a command names with `code` is here. The runner holds the command's work area by now.
bool target_found(::Ctx* c, uint64_t track, int32_t code, uint64_t sp, uint16_t* actor = nullptr) {
    const uint64_t id = sp + 0x58, pm = guest::deref(g_base + L::kPlayerManager);
    guest::wr<uint16_t>(id, 0);
    guest::call_n<9>(c, g_base + L::kActorResolve, {track, static_cast<uint64_t>(code), 0, 0, 0, 0, 0, 0, id}, sp);   // the answer goes where x8 points
    const uint16_t found = guest::rd<uint16_t>(id);
    if (!pm || !found || !guest::call_n<2>(c, g_base + L::kActorFind, {pm, id}, sp)) return false;
    if (actor) *actor = found;
    return true;
}

// Closes the running command's screen before its own end, with the calls its handler makes when a scene is cancelled. A figure left behind
// would still be stepped while the next area loads, over ground that is not there yet: the game crashes.
void close_screen(::Ctx* c) {
    const Screen& s = *g_run->screen;
    if (s.abort) guest::call(c, g_base + s.abort, 0);
    if (!s.figure) return;
    const uint64_t shown = guest::deref(g_base + L::kPreviewModelMgr);
    if (shown) guest::call(c, g_base + L::kPreviewModelUnload, shown);
    NXLOG_I(kTag, "talk screen: command 0x%x (%u): the figure of %s %s", g_run->p.command, g_run->p.seq, s.what, shown ? "is asked to go" : "has no owner here");
}

// The runner as it was. The player is held by the talk itself (pkp_terminal_talk.cpp), so nothing of the body is kept here.
void put_back() {
    keyboard::close();
    const uint64_t r = runner();
    if (r) std::memcpy(reinterpret_cast<void*>(r), g_run->kept.data(), g_run->kept.size());
    g_run.reset();
}

// The bytes the handler changed, outside its own track.
std::vector<proto::RunnerPatch> changes(uint64_t r) {
    std::vector<proto::RunnerPatch> v;
    const uint8_t* now = reinterpret_cast<const uint8_t*>(r);
    const size_t t0 = g_run->p.track, t1 = t0 + proto::kTrackBytes;
    size_t last = 0;   // one past the last changed byte
    for (size_t i = L::kRunnerPlayFrom; i < L::kRunnerSlot; ++i) {
        if ((i >= t0 && i < t1) || now[i] == g_run->began[i]) continue;
        const bool joins = !v.empty() && i - last < kPatchGap && !(last <= t0 && i >= t1);
        if (!joins) {
            if (v.size() == proto::kPatchMax) {
                NXLOG_W(kTag, "talk screen: command 0x%x changed too much of the runner: the rest is not reported", g_run->p.command);
                break;
            }
            v.push_back({static_cast<uint16_t>(i), {}});
        }
        v.back().bytes.assign(now + v.back().at, now + i + 1);
        last = i + 1;
    }
    return v;
}

// The bag and the creature's storage as the player left them go with the answer. Here both are the server's again at once: what the server
// takes over comes back from it.
void hand_over_storage(::Ctx* c, uint64_t r, proto::Answer* a) {
    const uint16_t creature = guest::rd<uint16_t>(r + L::kRunnerSubject);
    container::Slice place;
    const bool ok = container::slice(c, g_base, proto::kStoragePanel, proto::kStorageType, creature, &place) && place.count <= proto::kStoragePlacesMax &&
                    bag::read_online(g_base, &a->bag) && a->bag.size() == proto::kBagSlots;
    if (ok) a->storage = container::read(place);
    else a->bag.clear();
    NXLOG_I(kTag, "talk screen: the storage of creature 0x%x, %u places: %s", creature, place.count,
            ok ? ("sent with " + std::to_string(bag::used(a->bag)) + " stacks in the bag and " + std::to_string(bag::used(a->storage)) + " in it").c_str()
               : "NOT readable here, nothing is sent");
    item_requests::drop_box_edit(c);
}

// The picked photo's album number and 0xf8-byte row go with the answer to command 0xd1 (empty on cancel).
void hand_over_photo(::Ctx* c, uint64_t r, proto::Answer* a) {
    if (!L::kRunnerPhotoPick || !L::kPhotoListOff) return;
    const int32_t idx = guest::rd<int32_t>(r + L::kRunnerPhotoPick);
    if (idx < 0) {
        NXLOG_I(kTag, "talk screen: photo picker cancelled");
        return;
    }
    const uint64_t mgr = guest::deref(g_base + L::kRenderViewMgr);
    const uint64_t list = mgr ? mgr + L::kPhotoListOff : 0;
    if (!list || !guest::ok(list + L::kPhotoListCount, 8)) {
        NXLOG_W(kTag, "talk screen: photo list not readable here, nothing is sent");
        return;
    }
    const uint32_t num = static_cast<uint32_t>(guest::call(c, g_base + L::kPhotoIndexToNum, list, static_cast<uint32_t>(idx)));
    const uint64_t row = guest::call(c, g_base + L::kPhotoIndexToRow, list, static_cast<uint32_t>(idx));
    if (num > proto::kPhotoMaxNumber || !row || !guest::ok(row, proto::kPhotoRowBytes)) {
        NXLOG_W(kTag, "talk screen: picked photo index %d (number %u) is not readable here, nothing is sent", idx, num);
        return;
    }
    a->photo_number = static_cast<uint16_t>(num);
    a->photo_row.assign(reinterpret_cast<const uint8_t*>(row), reinterpret_cast<const uint8_t*>(row) + proto::kPhotoRowBytes);
    NXLOG_I(kTag, "talk screen: photo index %d -> number %u (%zu bytes) sent for contest judging", idx, num, a->photo_row.size());
}

// The picker shows this player's bag, which the game may sort while it is up, on opening too ([pkp] inventory_autosort). A sort in a talk
// never reaches the server, whose bag is back by now: the picked place is where the same item lies there.
uint32_t place_there(uint32_t place) {
    std::vector<proto::BagSlot> seen = client::apply::take_edited_bag(), server;
    if (seen.empty() && !bag::read_online(g_base, &seen)) return place;
    if (!client::apply::server_bag(&server) || place >= seen.size() || place >= server.size()) return place;
    const proto::BagSlot& picked = seen[place];
    if (!picked.count || server[place] == picked) return place;
    const auto same = std::find(server.begin(), server.end(), picked);
    const int at = same != server.end() ? static_cast<int>(same - server.begin()) : bag::find(server, picked.item);
    NXLOG_I(kTag, "talk screen: the bag was sorted here: item 0x%x x%u at place %u lies at place %d of the server's bag", picked.item, picked.count, place, at);
    return at < 0 ? L::kNoItemSlot : static_cast<uint32_t>(at);
}

void finish(::Ctx* c, uint64_t r, uint64_t result) {
    proto::Answer a = answer_to(c, g_run->p);
    a.index = static_cast<uint8_t>(result);
    a.text = std::move(g_run->typed);
    a.patches = changes(r);
    if (g_run->p.command == proto::kOpensStorage || g_run->p.command == proto::kOpensRotomCd) hand_over_storage(c, r, &a);
    if (g_run->p.command == proto::kPicksPhoto) hand_over_photo(c, r, &a);
    std::string line;
    const uint64_t body = players::in_slot(g_base, 0);
    for (const L::UiBodyField& f : L::kUiBodyFields) {
        if (f.command != g_run->p.command || !body || !guest::ok(body + f.at, f.size)) continue;
        uint32_t v = f.size == 1 ? guest::rd<uint8_t>(body + f.at) : f.size == 2 ? guest::rd<uint16_t>(body + f.at) : guest::rd<uint32_t>(body + f.at);
        if (f.at == L::kShowItemSlot) {
            v = place_there(v);
            guest::wr<uint16_t>(body + f.at, static_cast<uint16_t>(v));
        }
        a.fields.push_back({f.at, f.size, v});
        line += ", " + std::to_string(v);
    }
    NXLOG_I(kTag, "talk screen: command 0x%x (%u) done after %.1f s, %llu frames: result %llu, %zu runner changes%s%s", g_run->p.command, g_run->p.seq,
            now_s() - g_run->since, static_cast<unsigned long long>(g_run->frames), static_cast<unsigned long long>(result), a.patches.size(),
            line.empty() ? "" : ", picked place", line.empty() ? "" : line.c_str() + 1);
    put_back();
    answer(std::move(a));
}

// Is the bag this player sees the server's? No request under way and no difference.
bool bag_settled() {
    std::vector<proto::BagSlot> server, here;
    return !client::apply::online_bag_held() && !client::apply::has_deferred_bag() && client::apply::server_bag(&server) &&
           bag::read_online(g_base, &here) && server == here;
}

// The place out of the arguments, which are then the game's own again: none.
void take_place(Run* run) {
    proto::Present& p = run->p;
    if (p.argc == proto::kPlaceArgs) {
        run->place.emplace();
        for (uint32_t i = 0; i < proto::kPlaceArgs; ++i) {
            uint32_t v;
            std::memcpy(&v, p.args.data() + i * 8 + 4, 4);
            (*run->place)[i] = static_cast<int16_t>(v);
        }
    }
    p.args.clear();
    p.argc = 0;
}

// The same for the number of items all players hold.
void take_held(Run* run) {
    proto::Present& p = run->p;
    uint32_t v = 0;
    if (p.argc == proto::kSwapArgs) {
        std::memcpy(&v, p.args.data() + 4, 4);
        run->held = v;
    }
    NXLOG_I(kTag, "talk screen: how many swaps: %s",
            run->held ? ("all players hold " + std::to_string(v)).c_str() : "the server sent no number, only this bag counts");
    p.args.clear();
    p.argc = 0;
}

// The number picker of a swap counted this player's bag: every player's bag counts.
int on_swaps_counted(::Ctx* c, uint64_t, void*) {
    if (g_run && g_run->p.command == proto::kAsksSwaps && g_run->held) c->x[20] = std::min<uint32_t>(*g_run->held, 0xffff);
    return 0;
}

// The creature the server's script has just made, as its runner names it. The camera's move to it does not look whether it is there.
bool new_creature_here(::Ctx* c, const proto::Present& p) {
    uint16_t actor = 0;
    std::memcpy(&actor, p.image.data() + L::kRunnerNewActor, sizeof actor);
    const uint64_t sp = guest::scratch(c), id = sp + 0x10, pm = guest::deref(g_base + L::kPlayerManager);
    guest::wr<uint16_t>(id, actor);
    return pm && actor && guest::call_n<2>(c, g_base + L::kActorFind, {pm, id}, sp);
}

// Whether a camera command began a move. Without one the picture stays as it was, and the command's result does not tell.
void log_camera(const proto::Present& p) {
    const uint64_t cam = guest::deref(g_base + L::kLaneStates);   // the first entry: this player's
    if (!cam || !guest::ok(cam + L::kLaneStateBusy, 1)) return;
    NXLOG_I(kTag, "talk screen: command 0x%x (%u): the camera %s (mode %u)", p.command, p.seq,
            guest::rd<uint8_t>(cam + L::kLaneStateBusy) ? "is moving" : "does NOT move", guest::rd<uint32_t>(cam + L::kLaneStateMode));
}

void still_up();

// A new Pokédex entry: this game plays the same event as a whole (client::moments), with the card between the player's two motions. The
// talk waits for that one, and the card is not shown a second time. True while the command waits or when it is answered.
bool own_card(::Ctx* c, uint64_t r, bool plays) {
    const proto::Present& p = g_queue.front();
    if (p.command != kDexCard) return false;
    const uint16_t event = event_of(p);
    const double now = now_s();
    if (plays && guest::rd<uint16_t>(r + L::kRunnerEvent) == event) {
        if (g_own_wait != p.seq)
            NXLOG_I(kTag, "talk screen: command 0x%x (%u) waits: this game plays event %u itself, its card is for creature %u (0: none, no card)",
                    p.command, p.seq, event, guest::rd<uint32_t>(r + L::kRunnerDexCreature));
        g_own_wait = p.seq;
        if (guest::call(c, g_base + L::kInfoCardCheck, 0) & 1) {
            if (g_own_card != p.seq) NXLOG_I(kTag, "talk screen: event %u here has its card up after %.1f s", event, now - g_front_since);
            g_own_card = p.seq;
            g_own_seen_s = now;
        }
        if (now - (g_own_card == p.seq ? g_own_seen_s : g_front_since) >= kPlayerSeconds) return false;   // begin() gives it up
        if (now - g_own_sign_s >= proto::kStillUpSeconds) {
            g_own_sign_s = now;
            still_up();
        }
        return true;
    }
    if (g_own_wait != p.seq) return false;
    const bool shown = g_own_card == p.seq;
    NXLOG_I(kTag, "talk screen: command 0x%x (%u): this game's own event %u is over after %.1f s, %s", p.command, p.seq, event, now - g_front_since,
            shown ? "it showed the card" : "it showed NO card: the card comes now");
    g_own_wait = 0;
    if (!shown) return false;
    answer(answer_to(c, p));
    g_queue.pop_front();
    g_front_since = now;
    return true;
}

// An event of this game's own waits and the runner is free: it goes first, as in the game, where the queue starts it before anything else
// can use the runner. One that cannot start yet is waited for once, not at every command.
bool own_first() {
    const uint64_t q = guest::deref(g_base + L::kEventQueue);
    const uint64_t node = q && guest::rd<uint32_t>(q + L::kQueuePending) ? guest::rd<uint64_t>(q + L::kQueuePendingList) : 0;
    const double now = now_s();
    if (node != g_own_first) g_own_first_s = now;
    g_own_first = node;
    return node && now - g_own_first_s < kOwnFirstSeconds;
}

// The game here still plays another event than the command's, a new Pokédex entry before a scene for one: the command comes after it, as in the
// game, where one event follows the other. The server hears that it is not forgotten.
bool behind_own(uint64_t r, const proto::Present& p, double waited) {
    if (guest::rd<uint16_t>(r + L::kRunnerEvent) == event_of(p) || waited >= kPlayerSeconds) return false;
    const double now = now_s();
    if (g_behind != p.seq)
        NXLOG_I(kTag, "talk screen: command 0x%x (%u) of event %u waits: this game still plays event %u", p.command, p.seq, event_of(p),
                guest::rd<uint16_t>(r + L::kRunnerEvent));
    g_behind = p.seq;
    if (now - g_behind_sign_s >= proto::kStillUpSeconds) {
        g_behind_sign_s = now;
        still_up();
    }
    return true;
}

// What `s` leaves on the screen is taken away at the talk's end.
void leaves(const Screen& s) {
    const auto same = [&s](const Screen* x) { return x->after == s.after && x->let_go == s.let_go; };
    if ((s.after || s.let_go) && std::none_of(g_left.begin(), g_left.end(), same)) g_left.push_back(&s);
}

// The first command of the queue into the runner. False while it has to wait.
bool begin(::Ctx* c) {
    const proto::Present& p = g_queue.front();
    const Screen& s = screen_of(p.command);
    const uint64_t r = runner();
    const uint32_t now = r ? guest::rd<uint32_t>(r + L::kRunnerNow) : 0, next = r ? guest::rd<uint32_t>(r + L::kRunnerNext) : 0;
    const char* bad = unfit(r, p);
    const double waited = now_s() - g_front_since;
    const bool plays = now < L::kRunnerIdleFrom || next < L::kRunnerIdleFrom;
    if (!bad && own_card(c, r, plays)) return false;
    if (plays) g_own_first = 0;   // another may wait behind it
    if (!bad && plays) {   // the game plays an event of its own here
        if (waited < kSettleSeconds || behind_own(r, p, waited)) return false;
        bad = "this game plays an event of its own";
    }
    if (!bad && own_first()) return false;
    if (!bad && s.bag && !bag_settled()) {
        if (waited < kSettleSeconds) return false;
        bad = "the bag here still differs from the server's, so a picked place could mean another item";
    }
    if (!bad && p.command == proto::kMakesCreature && !new_creature_here(c, p)) {
        if (waited < kSettleSeconds) return false;
        bad = "the new creature is not here";
    }
    if (bad) {
        NXLOG_W(kTag, "talk screen: command 0x%x (%u) cannot run here: %s (runner states %u/%u)", p.command, p.seq, bad, now, next);
        answer(answer_to(c, p));
        g_queue.pop_front();
        return false;
    }
    client::apply::take_edited_bag();   // an earlier one
    Run run;
    run.p = std::move(g_queue.front());
    g_queue.pop_front();
    run.screen = &s;
    if (run.p.command == proto::kPointsAt) take_place(&run);
    if (run.p.command == proto::kAsksSwaps) take_held(&run);
    run.since = run.seen_s = run.sign_s = now_s();
    if (!g_after_player) g_under = screens::top(g_base, 0).screen;
    g_after_player = s.player;
    run.kept = runner_bytes(r);
    load(r, run.p);
    run.began = runner_bytes(r);
    leaves(s);
    if (run.p.command == kFadeOut) g_left_black = true;
    NXLOG_I(kTag, "talk screen: command 0x%x (%u) of talk %u: %s, %u arguments, creature 0x%x%s", run.p.command, run.p.seq, run.p.talk, s.what, run.p.argc,
            guest::rd<uint16_t>(r + L::kRunnerSubject), s.bag ? (waited > 0.1 ? ", after the bag settled" : ", the bag is the server's") : "");
    g_run = std::move(run);
    return true;
}

// Some camera commands use the creature they aim at without looking whether it exists. True when it does, or when they name none.
bool target_here(::Ctx* c, uint64_t track, uint64_t sp) {
    const proto::Present& p = g_run->p;
    const auto number = [&](size_t i, int32_t* out) {
        if ((i + 1) * 8 > p.args.size()) return false;
        uint32_t tag, value;
        std::memcpy(&tag, p.args.data() + i * 8, 4);
        std::memcpy(&value, p.args.data() + i * 8 + 4, 4);
        *out = static_cast<int32_t>(value);
        return (tag & 5u) == 1u;
    };
    int32_t code = 0, by = 0, other = 0;
    bool named = false;
    switch (p.command) {
        case 0x07: case 0x08: case 0x59: case 0x62: case 0x64: named = number(0, &code); break;
        case 0x0a: named = number(1, &by) && by >= 1 && (!number(3, &other) || other < 1) && number(5, &code); break;
        default: break;
    }
    if (!named || code < 1 || code > L::kCueActorCodeMax) return true;
    return target_found(c, track, code, sp);
}

// The server hears that the command it waits for still runs, or stands behind the one that does.
void still_up() {
    const auto waits = [](const proto::Present& p) { return !(p.flags & proto::kCommandNoWait); };
    const proto::Present* first = g_run && waits(g_run->p) ? &g_run->p : nullptr;
    for (const proto::Present& p : g_queue)
        if (!first && waits(p)) first = &p;
    if (!first) return;
    proto::Answer a;
    a.type = proto::AnswerType::StillUp;
    a.talk = first->talk;
    a.seq = first->seq;
    const bool key = talk::pressed();   // the keys of a keyboard do not come to the game
    a.index = key || keyboard::asked();
    answer(std::move(a));
}

void step(::Ctx* c) {
    const uint64_t r = runner();
    if (!r) {
        put_back();
        return;
    }
    const proto::Present& p = g_run->p;
    // Who picks or reads takes as long as they like: a player's command has its limit only while no screen of its own is up.
    const double limit = g_run->screen->player ? kPlayerSeconds : kShowSeconds, now_at = now_s();
    const screens::Top top = screens::top(g_base, 0);
    if (g_run->screen->player && top.cls && top.kind != screens::Kind::Talk && top.screen != g_under) g_run->seen_s = now_at;
    if (now_at - g_run->sign_s >= proto::kStillUpSeconds) {
        g_run->sign_s = now_at;
        still_up();
    }
    if (keyboard::asked()) {   // it has a limit of its own
        if (!keyboard::typed(&g_run->typed)) return;
        town_name::typed(g_run->typed);   // only the town is named so (proto::kNamesTown)
        finish(c, r, 0);
        return;
    }
    if (now_at - g_run->seen_s > limit) {
        NXLOG_W(kTag, "talk screen: command 0x%x (%u), %s, is not done after %.0f s: given up", p.command, p.seq, g_run->screen->what, limit);
        proto::Answer a = answer_to(c, p);
        if (p.command == proto::kOpensStorage || p.command == proto::kOpensRotomCd) hand_over_storage(c, r, &a);
        close_screen(c);
        put_back();
        answer(a);
        return;
    }
    // Must not happen: something started an event past queue_step(). Starting one clears the tracks and names its own event.
    if (guest::rd<uint64_t>(r + p.track + L::kTrackRunner) != r || guest::rd<uint16_t>(r + L::kRunnerEvent) != event_of(p)) {
        NXLOG_E(kTag, "talk screen: command 0x%x (%u) LOST THE RUNNER after %llu frames: event %u runs in it (states %u/%u): the command ends, the "
                      "event keeps it", p.command, p.seq, static_cast<unsigned long long>(g_run->frames), guest::rd<uint16_t>(r + L::kRunnerEvent),
                guest::rd<uint32_t>(r + L::kRunnerNow), guest::rd<uint32_t>(r + L::kRunnerNext));
        const proto::Answer a = answer_to(c, p);
        close_screen(c);
        keyboard::close();
        g_run.reset();   // not put_back(): that would write over the event
        answer(a);
        return;
    }
    const uint64_t sp = guest::scratch(c, kCallStack), track = r + p.track, command = put_command(sp, track, p);
    if (!g_run->frames && !target_here(c, track, sp)) {
        NXLOG_W(kTag, "talk screen: command 0x%x (%u) aims at a creature that is not here: not shown", p.command, p.seq);
        const proto::Answer a = answer_to(c, p);
        put_back();
        answer(a);
        return;
    }
    // Playing for this call only: nothing else here may take the runner for busy.
    const uint32_t now = guest::rd<uint32_t>(r + L::kRunnerNow), next = guest::rd<uint32_t>(r + L::kRunnerNext);
    if (g_run->screen->playing) {
        guest::wr<uint32_t>(r + L::kRunnerNow, L::kRunnerScript);
        guest::wr<uint32_t>(r + L::kRunnerNext, L::kRunnerScript);
    }
    // The creature here points where the server's does, for this call only.
    const uint64_t place = g_run->place ? residents::pointed_place(c, g_base, guest::rd<uint16_t>(r + L::kRunnerSubject)) : 0;
    std::array<int16_t, proto::kPlaceArgs> own{};
    if (place) {
        std::memcpy(own.data(), reinterpret_cast<const void*>(place), residents::kPlaceBytes);
        std::memcpy(reinterpret_cast<void*>(place), g_run->place->data(), residents::kPlaceBytes);
    }
    if (p.command == proto::kPointsAt && !g_run->frames)
        NXLOG_I(kTag, "talk screen: creature 0x%x points at %d %d %d%s", guest::rd<uint16_t>(r + L::kRunnerSubject), g_run->place ? (*g_run->place)[0] : -1,
                g_run->place ? (*g_run->place)[1] : -1, g_run->place ? (*g_run->place)[2] : -1,
                !g_run->place ? ": the server sent no place" : place ? "" : ": the creature is not here, no card");
    const pc::State pc_before = p.command == 0x4d && !g_run->frames ? pc::state() : pc::State{};
    std::optional<wall::OwnerScope> owner;   // the status panel marks what it shows as seen in this game's copy of the creature's comfort
    if (p.command == kStatusPanel) owner.emplace();
    keyboard::take_calls(p.command == proto::kNamesTown);
    const uint64_t result = guest::call_n<2>(c, g_base + L::kScriptDispatch, {track, command}, sp) & 0xff;
    owner.reset();
    keyboard::take_calls(false);
    if (place) std::memcpy(reinterpret_cast<void*>(place), own.data(), residents::kPlaceBytes);
    if (g_run->screen->playing) {
        guest::wr<uint32_t>(r + L::kRunnerNow, now);
        guest::wr<uint32_t>(r + L::kRunnerNext, next);
    }
    guest::wr<uint64_t>(track + L::kTrackScript, 0);   // it was on this frame's stack
    ++g_run->frames;
    const uint32_t at = guest::rd<uint32_t>(track + L::kTrackHandlerStep);
    if (at != g_run->step) NXLOG_I(kTag, "talk screen: command 0x%x (%u) step %u, returned %llu", p.command, p.seq, at, static_cast<unsigned long long>(result));
    g_run->step = at;
    if (g_run->frames == 1 && g_run->screen->after == L::kEventCamRestore) log_camera(p);
    // The credits' names came over a black picture although their movie ran to its end (#1659).
    if (L::kMovieManager && p.command == 0xa8 && (g_run->frames == 1 || g_run->frames == 60 || g_run->frames % 600 == 0)) {
        const uint64_t movie = guest::deref(g_base + L::kMovieManager);
        const bool there = movie && guest::ok(movie, L::kMovieState + 4);
        NXLOG_I(kTag, "talk screen: credits (%u) frame %llu: faded out %d, fade runs %d, movie on %d state %d", p.seq,
                static_cast<unsigned long long>(g_run->frames), int(guest::call(c, g_base + L::kFadeIsOut, 0) & 1), int(guest::call(c, g_base + L::kFadeBusy, 0) & 1),
                there ? guest::rd<uint8_t>(movie + L::kMovieOn) : -1, there ? int(guest::rd<uint32_t>(movie + L::kMovieState)) : -1);
    }
    if (g_run->frames == 1 && p.command == 0x4d) {
        const auto arg = [&](size_t i) -> uint32_t {
            if ((i + 1) * 8 > p.args.size()) return 0;
            uint32_t tag = 0, val = 0;
            std::memcpy(&tag, p.args.data() + i * 8, 4);
            std::memcpy(&val, p.args.data() + i * 8 + 4, 4);
            return (tag & 5u) == 1u ? val : 0;
        };
        pc::log_command(p.talk, p.command, p.seq, p.causer, arg(0), arg(1), pc_before);
    }
    if (keyboard::asked()) return;
    if (result != 1 || g_run->screen->once) finish(c, r, result);
}

bool seen(uint32_t command) { return std::find(g_seen.begin(), g_seen.end(), command) != g_seen.end(); }

bool tracks_effects(uint32_t command) {
    return command == proto::kShowsEffect || command == proto::kPartEffect || command == proto::kActorEffect;
}

// One call of the game's handler for `p`, on a runner that is put back whole, whatever it does meanwhile.
// `on`, when given, gets the command's track as the call left it: the next call goes on from there. `actor`: the id of the actor `creature` names.
uint64_t call_once(::Ctx* c, uint64_t r, const proto::Present& p, std::optional<int32_t> creature = {}, proto::Present* on = nullptr,
                   uint16_t* actor = nullptr) {
    const std::vector<uint8_t> kept = runner_bytes(r);
    load(r, p);
    if (!seen(proto::kPlaysSound)) g_sounds.fill(L::kRunnerNoSound);
    if (L::kRunnerSounds) std::memcpy(reinterpret_cast<void*>(r + L::kRunnerSounds), g_sounds.data(), sizeof g_sounds);   // the server's handles are not ours
    const uint64_t sp = guest::scratch(c, kCallStack), track = r + p.track, command = put_command(sp, track, p);
    if (tracks_effects(p.command))   // nor are its effects
        for (uint32_t i = 0; i < L::kTrackEffectCount; ++i) guest::wr<uint32_t>(track + i * 4, L::kTrackNoEffect);
    if (p.command == proto::kWorldEffect) {
        for (uint32_t i = 0; i < L::kTrackWorldEffectCount; ++i) {
            const uint64_t e = track + L::kTrackWorldEffectAt + i * L::kTrackWorldEffectStride;
            guest::wr<uint32_t>(e, L::kTrackNoEffect);
            guest::wr<uint8_t>(e + 4, 0);
            guest::wr<uint16_t>(track + L::kTrackWorldSoundAt + i * 2, static_cast<uint16_t>(L::kTrackWorldSoundNo));
        }
    }
    const uint64_t result = guest::call_n<2>(c, g_base + L::kScriptDispatch, {track, command}, sp) & 0xff;
    if (tracks_effects(p.command))
        for (uint32_t i = 0; i < L::kTrackEffectCount; ++i)
            if (const uint32_t e = guest::rd<uint32_t>(track + i * 4); e != L::kTrackNoEffect) g_effects.push_back(e);
    if (p.command == proto::kWorldEffect) {
        for (uint32_t i = 0; i < L::kTrackWorldEffectCount; ++i) {
            const uint64_t e = track + L::kTrackWorldEffectAt + i * L::kTrackWorldEffectStride;
            if (const uint32_t v = guest::rd<uint32_t>(e); v != L::kTrackNoEffect) g_effects.push_back(v);
            if (const uint16_t s = guest::rd<uint16_t>(track + L::kTrackWorldSoundAt + i * 2); s <= L::kSoundHandleMax) g_world_sounds.push_back(s);
        }
    }
    if (on) {
        std::memcpy(on->image.data() + p.track, reinterpret_cast<const void*>(track), proto::kTrackBytes);
        if (p.command == proto::kMarksChoice)
            std::memcpy(on->image.data() + L::kRunnerPlace, reinterpret_cast<const void*>(r + L::kRunnerPlace), L::kRunnerPlaceLit + 4 - L::kRunnerPlace);
    }
    if (creature && *creature >= 1 && *creature <= L::kCueActorCodeMax)
        NXLOG_I(kTag, "talk screen: command 0x%x names creature %d: %s", p.command, *creature, target_found(c, track, *creature, sp, actor) ? "it is here" : "it is NOT here");
    if (L::kRunnerSounds) std::memcpy(g_sounds.data(), reinterpret_cast<const void*>(r + L::kRunnerSounds), sizeof g_sounds);
    std::memcpy(reinterpret_cast<void*>(r), kept.data(), kept.size());
    return result;
}

// The number of the creature a scene's actor code names. Codes below kSceneActorFrom are creature numbers; of the others the game's own
// lookup gave `actor`. 0: not known.
uint32_t creature_of(uint32_t code, uint16_t actor) {
    if (code < kSceneActorFrom) return code;
    std::map<uint32_t, uint16_t> all;
    if (actor && residents::present(g_base, &all))
        for (const auto& [chara, id] : all)
            if (id == actor) return chara;
    return 0;
}

// Keep the game's own clear command for a face, emote or look flag until the script clears it or the event ends.
void keep_actor_reset(const proto::Present& p, uint32_t clear_cmd, uint32_t actor, bool keep, bool two_args = false) {
    std::erase_if(g_actor_resets, [&](const proto::Present& r) {
        return r.command == clear_cmd && r.args.size() >= 8 && std::memcmp(r.args.data() + 4, &actor, 4) == 0;
    });
    if (!keep) return;
    proto::Present clr = p;
    clr.command = clear_cmd;
    if (two_args) {
        const uint32_t args[4] = {1, actor, 1, 0};
        clr.argc = 2;
        clr.args.assign(reinterpret_cast<const uint8_t*>(args), reinterpret_cast<const uint8_t*>(args) + sizeof args);
    } else {
        const uint32_t args[2] = {1, actor};
        clr.argc = 1;
        clr.args.assign(reinterpret_cast<const uint8_t*>(args), reinterpret_cast<const uint8_t*>(args) + sizeof args);
    }
    g_actor_resets.push_back(std::move(clr));
}

// A creature fades away or comes back: what undoes it is kept until the event is over.
void keep_fade(const proto::Present& p, uint32_t creature, uint32_t chara) {
    std::erase_if(g_faded, [&](const Faded& f) { return std::memcmp(f.undo.args.data() + 4, &creature, 4) == 0 || (chara && f.chara == chara); });
    if (p.args.size() < 16) return;
    uint32_t away = 0;
    std::memcpy(&away, p.args.data() + 12, 4);
    if (!away) return;
    const uint32_t seen_again = 0;
    g_faded.push_back({p, chara});
    std::memcpy(g_faded.back().undo.args.data() + 12, &seen_again, 4);
}

// The number at place `i` of the arguments, 0 without one.
uint32_t number_at(const proto::Present& p, size_t i) {
    uint32_t v = 0;
    if (p.args.size() >= (i + 1) * 8) std::memcpy(&v, p.args.data() + i * 8 + 4, 4);
    return v;
}

bool light_here() { return L::kSceneLightMgr && guest::deref(g_base + L::kSceneLightMgr); }

// proto::kFadesOthers: the creatures the server's game hides go one by one with the game's own command for one. When it lets them
// be seen again, whoever was hidden here and is not hidden there comes back: the command shows everybody the scene does not use, those a command
// for one hid as well, so the server's list decides. A creature that is not known here stays until its own command or the event's end.
uint64_t fade_others(::Ctx* c, uint64_t r, const proto::Present& p) {
    size_t n = 0, before = 0, unknown = 0;
    if (static_cast<int32_t>(number_at(p, 0)) > 0) {
        std::map<uint32_t, uint16_t> all;
        if (!L::kBodyFades || !residents::present(g_base, &all)) all.clear();
        const auto hidden = [&all](uint32_t chara) {
            const auto it = all.find(chara);
            const uint64_t body = it == all.end() ? 0 : residents::actor_by_id(g_base, it->second);
            return body && guest::ok(body + L::kBodyFades, 4) && guest::rd<uint32_t>(body + L::kBodyFades) & (1u << L::kFadeBit | 1u << L::kFadeSoftBit);
        };
        proto::Present one = p;
        one.command = proto::kFadesOne;
        one.argc = 3;
        for (size_t i = proto::kFadesOthersArgs; i < p.args.size() / 8; ++i) {
            const uint32_t chara = number_at(p, i);
            if (hidden(chara)) {   // by something else, which also ends it
                ++before;
                continue;
            }
            ++n;
            const uint32_t args[6] = {1, chara, 1, 1, 1, 0};   // whom, away, the fade that works on a body of the server's
            const uint8_t* b = reinterpret_cast<const uint8_t*>(args);
            one.args.assign(b, b + sizeof args);
            call_once(c, r, one);
            keep_fade(one, chara, chara);
        }
    } else {
        for (const Faded& f : std::exchange(g_faded, {})) {
            bool still = !f.chara;
            unknown += still;
            for (size_t i = proto::kFadesOthersArgs; i < p.args.size() / 8; ++i) still |= number_at(p, i) == f.chara;
            if (still) g_faded.push_back(f);
            else call_once(c, r, f.undo), ++n;
        }
    }
    NXLOG_I(kTag, "talk screen: command 0x%x of talk %u: %zu creatures %s, %zu were hidden before, %zu not known here stay hidden", p.command, p.talk, n,
            static_cast<int32_t>(number_at(p, 0)) > 0 ? "fade away" : "are seen again", before, unknown);
    return 0;
}

// proto::kCommandAtOnce: music, a sound, an effect, the scene's light, a creature that fades.
void see(::Ctx* c, const proto::Present& p) {
    const uint64_t r = runner();
    const char* bad = unfit(r, p);
    const bool plays = r && (guest::rd<uint32_t>(r + L::kRunnerNow) < L::kRunnerIdleFrom || guest::rd<uint32_t>(r + L::kRunnerNext) < L::kRunnerIdleFrom);
    if (!bad && plays && guest::rd<uint16_t>(r + L::kRunnerEvent) == event_of(p)) bad = "this game plays the same event itself";
    if (!bad && (p.command == proto::kSceneLight || p.command == proto::kSceneLightPreset || p.command == proto::kSceneLightPresetOff) && !light_here())
        bad = "there is no scene light";
    if (bad) {
        NXLOG_W(kTag, "talk screen: command 0x%x of talk %u is not seen or heard here: %s", p.command, p.talk, bad);
        return;
    }
    const uint32_t first = number_at(p, 0);
    const std::optional<int32_t> whom = p.command == proto::kFadesOne ? std::optional(static_cast<int32_t>(first)) : std::nullopt;
    uint16_t actor = 0;
    const uint64_t result = p.command == proto::kFadesOthers ? fade_others(c, r, p) : call_once(c, r, p, whom, nullptr, &actor);
    if (!seen(p.command)) g_seen.push_back(p.command);
    if (p.command == proto::kFadesOne && p.args.size() >= 8) keep_fade(p, first, creature_of(first, actor));
    if (p.command == proto::kSetsFace && p.args.size() >= 8) keep_actor_reset(p, proto::kClearsFace, first, true);
    if (p.command == proto::kClearsFace && p.args.size() >= 8) keep_actor_reset(p, proto::kClearsFace, first, false);
    if (p.command == proto::kShowsEmote && p.args.size() >= 8) keep_actor_reset(p, proto::kClearsEmote, first, true);
    if (p.command == proto::kClearsEmote && p.args.size() >= 8) keep_actor_reset(p, proto::kClearsEmote, first, false);
    if (p.command == proto::kLookFlag && p.args.size() >= 8) keep_actor_reset(p, proto::kLookFlag, first, static_cast<int32_t>(number_at(p, 1)) > 0, true);
    if (p.command == proto::kHoldsItem && p.args.size() >= 8) keep_actor_reset(p, proto::kDropsHeld, first, true);
    if (p.command == proto::kDropsHeld && p.args.size() >= 8) keep_actor_reset(p, proto::kDropsHeld, first, false);
    if (p.command == proto::kSceneLight) {
        g_lit.reset();
        if (first && p.args.size() >= 8) {
            g_lit = p;
            std::memset(g_lit->args.data() + 4, 0, 4);
        }
    }
    if (p.command == proto::kSceneLightPreset) {
        g_lit_preset = p;
        g_lit_preset->command = proto::kSceneLightPresetOff;
        g_lit_preset->argc = 0;
        g_lit_preset->args.clear();
    }
    if (p.command == proto::kSceneLightPresetOff) g_lit_preset.reset();
    g_seen_event = event_of(p);
    NXLOG_I(kTag, "talk screen: command 0x%x of talk %u, event %u: run at once, first argument 0x%x, returned %llu%s", p.command, p.talk, g_seen_event,
            first, static_cast<unsigned long long>(result), result == 1 ? " (it wants more calls and gets none)" : "");
    if (p.command == proto::kHoldsItem || p.command == proto::kDropsHeld) {
        if (const uint64_t own = players::in_slot(g_base, 0)) {
            const uint64_t comp = own + L::kActorOffModelPostB;
            const unsigned ready = (L::kHeldReady && guest::ok(comp + L::kHeldReady, 1)) ? guest::rd<uint8_t>(comp + L::kHeldReady) : 0xffu;
            const unsigned mode = guest::ok(own + L::kPlayerPickupStateOff, 1) ? guest::rd<uint8_t>(own + L::kPlayerPickupStateOff) : 0xffu;
            const proto::Held h = anim::held(own);
            NXLOG_I(kTag, "talk screen: held diag (cmd 0x%x, arg0=0x%x, chara=%u): own motion=%u action=%u mode=%u ready=%u held=(kind %u slot %u id %u)",
                    p.command, first, p.chara, anim::motion_index(c, g_base, own), anim::action(own), mode, ready, h.kind, h.slot, h.id);
        }
    }
}

// What the game itself puts back when an event ends: who faded away is seen again, the script's sound mix is let go, its light goes off and
// its effects end.
void unsee_event(::Ctx* c, bool stage_up, const char* why) {
    const bool mixed = std::erase(g_seen, proto::kMixesSound) != 0;
    const std::vector<Faded> faded = std::exchange(g_faded, {});
    const std::optional<proto::Present> lit = std::exchange(g_lit, std::nullopt);
    const std::optional<proto::Present> lit_preset = std::exchange(g_lit_preset, std::nullopt);
    const std::vector<uint32_t> effects = std::exchange(g_effects, {});
    const std::vector<uint16_t> world_sounds = std::exchange(g_world_sounds, {});
    const std::vector<proto::Present> actor_resets = std::exchange(g_actor_resets, {});
    if (!mixed && faded.empty() && !lit && !lit_preset && effects.empty() && world_sounds.empty() && actor_resets.empty()) return;
    const uint64_t r = runner();
    if (r && lit && light_here()) call_once(c, r, *lit);
    if (r && lit_preset && light_here()) call_once(c, r, *lit_preset);
    for (const uint32_t e : effects) {
        if (!stage_up || !L::kEffectEnd || (e & 0xffff) > L::kEffectHandleMax) continue;
        const uint64_t sp = guest::scratch(c), entry = sp + 0x10;
        guest::wr<uint32_t>(entry, e);
        guest::call_n<2>(c, g_base + L::kEffectEnd, {entry, 1}, sp);
    }
    for (const uint16_t s : world_sounds) {
        if (!stage_up || !L::kGlowKill || s > L::kSoundHandleMax) continue;
        const uint64_t sp = guest::scratch(c), handle = sp + 0x10;
        guest::wr<uint16_t>(handle, s);
        guest::call_nf<1, 1>(c, g_base + L::kGlowKill, {handle}, {-1.0f}, nullptr, sp);
    }
    if (lit || lit_preset || !effects.empty() || !world_sounds.empty())
        NXLOG_I(kTag, "talk screen: event %u is over (%s): %s%s%zu visual effects, %zu sounds end", g_seen_event, why, lit ? "its light goes off, " : "",
                lit_preset ? "its light preset clears, " : "", effects.size(), world_sounds.size());
    if (r && stage_up) {   // without a stage the bodies are made anew
        for (const Faded& f : faded) call_once(c, r, f.undo);
        for (const proto::Present& p : actor_resets) call_once(c, r, p);
    }
    if (mixed) guest::call_nf<1, 1>(c, g_base + L::kSlotHoldRelease, {0}, {-1.0f});
    NXLOG_I(kTag, "talk screen: event %u is over (%s): %zu faded creatures are seen again%s%s", g_seen_event, why, faded.size(),
            stage_up || faded.empty() ? "" : " with the next area", mixed ? ", its sound mix is let go" : "");
}

// The same for the end of the talk: its music and its looped sounds stop.
void unsee_talk(::Ctx* c, bool stage_up, const char* why) {
    unsee_event(c, stage_up, why);
    if constexpr (L::kMusicStop != 0) {
        const uint64_t music = guest::deref(g_base + L::kMusicMgr);
        const bool played = seen(proto::kStartsMusic) || seen(proto::kStopsMusic);
        if (played && music) guest::call_n<3>(c, g_base + L::kMusicStop, {music, 0, 1});
        unsigned sounds = 0;
        for (const uint32_t s : g_sounds) {
            if (!seen(proto::kPlaysSound) || (s >> 16) > L::kSoundHandleMax) continue;
            const uint64_t sp = guest::scratch(c), handle = sp + 0x10;
            guest::wr<uint16_t>(handle, static_cast<uint16_t>(s >> 16));
            guest::call_nf<1, 1>(c, g_base + L::kGlowKill, {handle}, {-1.0f}, nullptr, sp);
            ++sounds;
        }
        if (played || sounds) NXLOG_I(kTag, "talk screen: the talk is over (%s): %s, %u looped sounds stopped", why, played ? "its music ends" : "no music", sounds);
    }
    g_seen.clear();
}

// The player's own motions and turns, each once per frame on a runner that is put back, until the game says they are done.
bool is_pose(uint32_t command) { return std::find(std::begin(proto::kPlayerPoses), std::end(proto::kPlayerPoses), command) != std::end(proto::kPlayerPoses); }
void step_poses(::Ctx* c) {
    const uint64_t r = runner();
    for (Pose& pose : g_poses) {
        proto::Present& p = pose.p;
        const double now = now_s(), ran = now - pose.since;
        const bool plays = r && (guest::rd<uint32_t>(r + L::kRunnerNow) < L::kRunnerIdleFrom || guest::rd<uint32_t>(r + L::kRunnerNext) < L::kRunnerIdleFrom);
        const char* bad = unfit(r, p);
        if (!bad && event_of(p) == L::kDexEvent) bad = "this game plays that event itself";   // as a whole (client::moments), sooner or later
        if (!bad && g_no_poses) bad = "one before was not done in time";
        const bool behind = !bad && plays;   // another event of this game's own comes first, as for the commands in the queue
        if (behind && (guest::rd<uint16_t>(r + L::kRunnerEvent) == event_of(p) || now - pose.came_s >= kPlayerSeconds)) bad = "this game plays an event of its own";
        uint64_t result = behind;
        if (behind) pose.since = now;
        if (!bad && !behind) {
            if (p.command == 0x1c) g_left_black = true;
            result = call_once(c, r, p, {}, &p);
            ++pose.frames;
        }
        const bool begins = p.command == proto::kPlayerPoses[0];
        if (!bad && result == 1 && ran > (begins ? kPoseSeconds : kShowSeconds)) {
            bad = "it is not done in time";
            g_no_poses = true;
        }
        if (!bad && result == 1) {
            if (now - pose.sign_s >= proto::kStillUpSeconds) {
                pose.sign_s = now;
                proto::Answer a;
                a.type = proto::AnswerType::StillUp;
                a.talk = p.talk;
                a.seq = p.seq;
                answer(std::move(a));
            }
            continue;
        }
        if (bad) NXLOG_W(kTag, "talk screen: the player's pose 0x%x (%u), 0x%x: given up after %.1f s: %s", p.command, p.seq, number_at(p, 1), ran, bad);
        else NXLOG_I(kTag, "talk screen: the player's pose 0x%x (%u), 0x%x: done after %.1f s, %llu frames: result %llu", p.command, p.seq, number_at(p, 1), ran,
                     static_cast<unsigned long long>(pose.frames), static_cast<unsigned long long>(result));
        proto::Answer a = answer_to(c, p);
        a.index = static_cast<uint8_t>(bad ? 0 : result);
        a.window_up = true;   // a pose closes no window, and the server's next text may still be on its way
        answer(std::move(a));
        p.talk = 0;           // done
    }
    std::erase_if(g_poses, [](const Pose& pose) { return !pose.p.talk; });
}

bool plays_own(uint64_t r) {
    return r && (guest::rd<uint32_t>(r + L::kRunnerNow) < L::kRunnerIdleFrom || guest::rd<uint32_t>(r + L::kRunnerNext) < L::kRunnerIdleFrom);
}

uint64_t mark_once(::Ctx* c, uint64_t r, proto::Present& p) { return call_once(c, r, p, {}, &p); }

void end_marker(::Ctx* c, bool stage_up, const char* why) {
    const uint64_t r = runner();
    for (const uint32_t e : choice_marker::end(c, r, plays_own(r), stage_up, &mark_once, why)) g_effects.push_back(e);
}

void forget_marker(::Ctx* c, bool stage_up, const char* why) {
    end_marker(c, stage_up, why);
    choice_marker::forget(runner(), plays_own(runner()));
}

// The talk is over: nothing of it stays on the screen.
void over(::Ctx* c, bool stage_up, const char* why) {
    g_after_player = g_no_poses = false;
    g_own_wait = g_own_card = g_behind = 0;
    g_poses.clear();
    if (g_run) {
        const Screen& s = *g_run->screen;
        NXLOG_I(kTag, "talk screen: the talk ended (%s) under command 0x%x: %s closed", why, g_run->p.command, s.what);
        close_screen(c);
        put_back();
    }
    forget_marker(c, stage_up, why);
    unsee_talk(c, stage_up, why);
    g_queue.clear();
    for (const Screen* s : g_left) {
        if (s->let_go) s->let_go(c);
        if (s->after) guest::call(c, g_base + s->after, 0);
        if (s->after == L::kEventCamRestore) {
            const uint64_t cm = guest::deref(guest::deref(g_base + L::kGotCameraMgr));
            const int idx = (cm && guest::ok(cm + V300(0xd08, 0xcc8), 1)) ? static_cast<int>(static_cast<int8_t>(guest::rd<uint8_t>(cm + V300(0xd08, 0xcc8)))) : -1;
            const uint64_t cam = (cm && idx >= 0 && idx < 16 && guest::ok(cm + V300(0xc98, 0xc58) + uint64_t(idx) * 8, 8))
                                     ? guest::rd<uint64_t>(cm + V300(0xc98, 0xc58) + uint64_t(idx) * 8) : 0;
            const uint64_t vt = (cam && guest::ok(cam, 8)) ? guest::rd<uint64_t>(cam) : 0;
            const uint64_t ls = guest::deref(g_base + L::kLaneStates);
            const int busy = (ls && guest::ok(ls + L::kLaneStateBusy, 1)) ? int(guest::rd<uint8_t>(ls + L::kLaneStateBusy)) : -1;
            const uint32_t mode = (ls && guest::ok(ls + L::kLaneStateMode, 4)) ? guest::rd<uint32_t>(ls + L::kLaneStateMode) : 0xffffffffu;
            NXLOG_I(kTag, "talk screen: camera after restore (%s): cm idx=%d vt=+0x%llx lane_busy=%d lane_mode=%u",
                    why, idx, static_cast<unsigned long long>(vt >= g_base ? vt - g_base : 0), busy, mode);
        }
        NXLOG_I(kTag, "talk screen: the talk is over (%s): %s %s", why, s->what, s->after ? "taken away" : "let go");
    }
    g_left.clear();
    if (g_left_black && (guest::call(c, g_base + L::kFadeIsOut, 0) & 1)) {
        guest::call_nf<4, 1>(c, g_base + L::kFadeIn, {0, 0, 0, 0}, {1.0f});
        NXLOG_I(kTag, "talk screen: the talk is over (%s): the screen was still black, faded in", why);
    }
    g_left_black = false;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    if (L::kSwapsCounted) hooks.add_mid(base + L::kSwapsCounted, &on_swaps_counted);
    keyboard::install(hooks, base);
    choice_marker::install(hooks, base);
}

void stop() {
    if (g_run) put_back();
    choice_marker::stop();
    g_base = 0;
    g_queue.clear();
    g_left.clear();
    g_left_black = false;
    g_seen.clear();
    g_faded.clear();
    g_lit.reset();
    g_lit_preset.reset();
    g_effects.clear();
    g_world_sounds.clear();
    g_actor_resets.clear();
    g_poses.clear();
    g_no_poses = false;
    clear();
}

void on_present(const proto::Present& p) {
    if (p.type != proto::PresentType::Command && p.type != proto::PresentType::End) return;
    std::lock_guard<std::mutex> lk(g_mu);
    g_in.push_back(p);
}

std::vector<proto::Answer> take_answers() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<proto::Answer> v;
    v.swap(g_answers);
    return v;
}

void clear() {
    std::lock_guard<std::mutex> lk(g_mu);
    g_in.clear();
    g_answers.clear();
    g_clear = true;
}

bool holds_runner() { return g_run.has_value(); }

void queue_step(::Ctx* c, uint64_t queue) {
    const uint64_t r = g_run ? runner() : 0;
    if (!r) {
        guest::call(c, g_base + L::kQueueStep, queue);
        return;
    }
    if (const uint32_t n = guest::rd<uint32_t>(queue + L::kQueuePending); n && !g_run->kept_waiting) {
        g_run->kept_waiting = true;
        const uint64_t node = guest::rd<uint64_t>(queue + L::kQueuePendingList), rec = node ? guest::rd<uint64_t>(node + L::kQueueNodeRec) : 0;
        NXLOG_I(kTag, "talk screen: %u of this game's own events wait for command 0x%x (%u) to end, the first is event %u kind %u", n,
                g_run->p.command, g_run->p.seq, rec ? guest::rd<uint16_t>(rec + L::kQueueRecId) : 0,
                rec ? guest::rd<uint32_t>(rec + L::kQueueRecKind) : 0);
    }
    // The queue's own test for a busy runner reads these two words. Everything else the step does goes on as always.
    const uint32_t now = guest::rd<uint32_t>(r + L::kRunnerNow), next = guest::rd<uint32_t>(r + L::kRunnerNext);
    guest::wr<uint32_t>(r + L::kRunnerNow, L::kRunnerScript);
    guest::wr<uint32_t>(r + L::kRunnerNext, L::kRunnerScript);
    guest::call(c, g_base + L::kQueueStep, queue);
    guest::wr<uint32_t>(r + L::kRunnerNow, now);
    guest::wr<uint32_t>(r + L::kRunnerNext, next);
}

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base) return;
    std::vector<proto::Present> in;
    bool gone = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        in.swap(g_in);
        gone = std::exchange(g_clear, false);
    }
    const auto any = [] { return g_run || choice_marker::active() || !g_queue.empty() || !g_poses.empty() || g_no_poses || !g_left.empty() || g_left_black || !g_seen.empty(); };
    if (gone && any()) over(c, stage_up, "the connection is gone");
    for (proto::Present& p : in) {
        if (p.type == proto::PresentType::End) {
            if (p.talk && p.value && p.value - 1 <= proto::kPhotoMaxNumber && L::kPhotoSetEntered) {
                guest::call(c, g_base + L::kPhotoSetEntered, 0, p.value - 1, 1);
                NXLOG_I(kTag, "talk screen: photo %u marked as entered in this player's album", p.value - 1);
            }
            if (p.talk) over(c, stage_up, p.why.c_str());   // talk 0: a refused ask, nothing ran
            continue;
        }
        if (!g_seen.empty() && event_of(p) != g_seen_event) unsee_event(c, stage_up, "the talk's next event runs");
        if (choice_marker::other_event(event_of(p))) forget_marker(c, stage_up, "the talk's next event runs");
        if (choice_marker::ends_before(p)) end_marker(c, stage_up, "its script goes on");
        if (p.command == proto::kMarksChoice) {
            leaves(screen_of(proto::kCameraTo));
            choice_marker::begin(std::move(p));
            continue;
        }
        if (p.flags & proto::kCommandAtOnce) {
            if (stage_up) see(c, p);
            else NXLOG_W(kTag, "talk screen: command 0x%x of talk %u is not seen or heard here: no area is up", p.command, p.talk);
            continue;
        }
        if (is_pose(p.command)) {
            const double now = now_s();
            g_poses.push_back({std::move(p), now, now, now, 0});
            continue;
        }
        if (g_queue.empty()) g_front_since = now_s();
        g_queue.push_back(std::move(p));
    }
    if (!stage_up) {
        if (any()) over(c, false, "the area went away");   // what came just now too: it must not run in the next area
        return;
    }
    if (!g_poses.empty()) step_poses(c);
    if (!g_run)
        for (const uint32_t e : choice_marker::frame(c, runner(), plays_own(runner()), &mark_once)) g_effects.push_back(e);
    if (!g_run && !g_queue.empty()) {
        if (!begin(c)) return;
        g_front_since = now_s();
    }
    if (g_run) step(c);
}

}  // namespace nxrt::games::pkp::world::terminal::talk_screen
