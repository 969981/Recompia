// SPDX-License-Identifier: GPL-3.0-or-later
// World server: script commands that run on the talking player's screen (pkp_world_talk_screen.h).
#include "world/server/pkp_world_talk_screen.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <map>
#include <optional>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_port.h"
#include "nxrt/log.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_shared_bags.h"
#include "world/server/pkp_world_talk_photo.h"
#include "world/server/pkp_world_talk_storage.h"
#include "world/server/pkp_world_talk_window.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::server::talk_screen {
namespace {

using proto::kTag;
namespace L = layout;
static_assert(proto::kRunnerImage == L::kRunnerSize, "a command carries one whole runner");

struct Held {
    Wait wait;
    uint64_t track = 0, command = 0;
    std::optional<proto::Answer> done;
    std::string cancelled;   // why it ended without the player
};

uint64_t g_base = 0;
uint32_t g_talk = 0;
std::vector<Held> g_held;   // one per track, oldest first
std::vector<proto::Present> g_out;
const std::string* g_typed = nullptr;   // the name for the command that asks for it (name_town)

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

bool open(const Held& h) { return !h.done && h.cancelled.empty(); }

// The command as the player's game needs it; false when the track is not part of its runner.
bool fill(uint64_t track, uint64_t command, proto::Present* p, std::string* args_line) {
    const uint64_t runner = guest::rd<uint64_t>(track + L::kTrackRunner);
    if (!guest::ok(runner, L::kRunnerSize) || track < runner + L::kRunnerTracks || track + proto::kTrackBytes > runner + L::kRunnerSlot) return false;
    p->type = proto::PresentType::Command;
    p->command = guest::rd<uint32_t>(command);
    p->track = static_cast<uint32_t>(track - runner);
    p->argc = guest::rd<uint32_t>(command + L::kCommandArgc);
    const uint64_t args = guest::rd<uint64_t>(command + L::kCommandArgs);
    const size_t n = size_t{p->argc} * 8;
    if (p->argc > proto::kCommandArgsMax || (n && !guest::ok(args, n))) return false;
    if (n) p->args.assign(reinterpret_cast<const uint8_t*>(args), reinterpret_cast<const uint8_t*>(args) + n);
    p->image.assign(reinterpret_cast<const uint8_t*>(runner), reinterpret_cast<const uint8_t*>(runner) + L::kRunnerSize);
    for (size_t i = 0; i < p->argc; ++i) {
        char t[40];
        std::snprintf(t, sizeof t, "%s%u:0x%x", i ? " " : "", guest::rd<uint32_t>(args + i * 8), guest::rd<uint32_t>(args + i * 8 + 4));
        *args_line += t;
    }
    return true;
}

// The place the talk's creature points at (proto::kPointsAt). Without one the player's game shows nothing and the script goes on.
void add_place(::Ctx* c, uint64_t runner, proto::Present* p, std::string* args_line) {
    const uint16_t creature = guest::rd<uint16_t>(runner + L::kRunnerSubject);
    const uint64_t at = residents::pointed_place(c, g_base, creature);
    if (!at) {
        NXLOG_W(kTag, "talk screen: creature 0x%x points at no place that can be read", creature);
        return;
    }
    p->argc = proto::kPlaceArgs;
    p->args.clear();
    *args_line = "the place";
    for (uint32_t i = 0; i < proto::kPlaceArgs; ++i) {
        const uint32_t arg[2] = {1, static_cast<uint32_t>(int32_t{guest::rd<int16_t>(at + i * 2)})};   // 1: a plain number
        const uint8_t* b = reinterpret_cast<const uint8_t*>(arg);
        p->args.insert(p->args.end(), b, b + sizeof arg);
        *args_line += " " + std::to_string(static_cast<int32_t>(arg[1]));
    }
}

// How many of the item all players hold (proto::kAsksSwaps). The player's game knows only its own bag.
void add_held(uint64_t runner, proto::Present* p, std::string* args_line) {
    const uint32_t item = guest::rd<uint32_t>(runner + L::kRunnerSwapItem) & 0x1fffu, all = shared_bags::count(item);
    const uint32_t arg[2] = {1, all};   // 1: a plain number
    const uint8_t* b = reinterpret_cast<const uint8_t*>(arg);
    p->argc = proto::kSwapArgs;
    p->args.assign(b, b + sizeof arg);
    char t[64];
    std::snprintf(t, sizeof t, "item 0x%x, all players hold %u", item, all);
    *args_line = t;
}

// Whom the server's game hides now, behind the command's own arguments (proto::kFadesOthers). The player's body is left as it is there.
void add_hidden(proto::Present* p, std::string* args_line) {
    p->args.resize(proto::kFadesOthersArgs * 8);   // an argument the script leaves out has tag 0
    std::map<uint32_t, uint16_t> all;
    size_t here = 0, left_out = 0;
    if (L::kBodyFades && residents::present(g_base, &all)) {
        for (const auto& [chara, id] : all) {
            const uint64_t at = residents::actor_by_id(g_base, id) + L::kBodyFades;
            if (at == L::kBodyFades || !guest::ok(at, 4) || !(guest::rd<uint32_t>(at) & (1u << L::kFadeBit | 1u << L::kFadeSoftBit))) continue;
            if (p->args.size() / 8 == proto::kCommandArgsMax) {
                ++left_out;
                continue;
            }
            const uint32_t arg[2] = {1, chara};   // 1: a plain number
            const uint8_t* b = reinterpret_cast<const uint8_t*>(arg);
            p->args.insert(p->args.end(), b, b + sizeof arg);
            ++here;
        }
    }
    p->argc = static_cast<uint32_t>(p->args.size() / 8);
    *args_line += "; hidden here: " + std::to_string(here) + " of " + std::to_string(all.size()) + " creatures" +
                  (left_out ? ", " + std::to_string(left_out) + " more do NOT fit" : "");
}

void write_field(uint64_t at, uint8_t size, uint32_t value) {
    if (!guest::ok(at, size)) return;
    if (size == 1) guest::wr<uint8_t>(at, static_cast<uint8_t>(value));
    else if (size == 2) guest::wr<uint16_t>(at, static_cast<uint16_t>(value));
    else if (size == 4) guest::wr<uint32_t>(at, value);
}

// The item the player picked, by its place in the bag here. A place that is empty here is no pick: the bags differed.
uint32_t checked_pick(uint32_t slot, std::string* line) {
    bag::Contents b;
    char t[96];
    if (slot == L::kNoItemSlot) {
        *line = "nothing picked";
        return slot;
    }
    const bool held = bag::read(g_base, &b) && slot < b.slots.size() && b.slots[slot].count;
    if (held) std::snprintf(t, sizeof t, "bag place %u: item 0x%x x%u", slot, b.slots[slot].item & 0x7fffffffu, static_cast<unsigned>(b.slots[slot].count));
    else std::snprintf(t, sizeof t, "bag place %u is EMPTY on the server: taken as nothing picked", slot);
    *line = t;
    return held ? slot : L::kNoItemSlot;
}

const L::UiCountField* count_field(uint32_t command) {
    const auto it = std::find_if(std::begin(L::kUiCountFields), std::end(L::kUiCountFields), [command](const L::UiCountField& f) { return f.command == command; });
    return it == std::end(L::kUiCountFields) ? nullptr : it;
}

// The game's keyboard. Nobody types here, and the wait for an answer would stop the server: it is the player's name, or nothing typed.
int on_ask_text(::Ctx* c, uint64_t, void*) {
    const uint64_t to = c->x[1], size = static_cast<uint32_t>(c->x[2]);
    const bool ok = g_typed && !g_typed->empty() && size && guest::ok(to, size);
    if (ok) {
        size_t n = std::min<size_t>(g_typed->size(), size - 1);
        while (n && n < g_typed->size() && (static_cast<uint8_t>((*g_typed)[n]) & 0xc0) == 0x80) --n;   // no half letter at the end
        std::memset(reinterpret_cast<void*>(to), 0, size);
        std::memcpy(reinterpret_cast<void*>(to), g_typed->data(), n);
    } else {
        NXLOG_I(kTag, "talk screen: the game asks for a text and gets none");
    }
    c->x[0] = ok;
    return 1;
}

// The game's own command stores the name.
std::string name_town(::Ctx* c, const Held& h, const std::string& name) {
    g_typed = &name;
    guest::call_n<2>(c, g_base + L::kScriptDispatch, {h.track, h.command});
    g_typed = nullptr;
    return name.empty() ? "no name typed, the town keeps the one it has" : "the town's name: \"" + name + "\"";
}

// What the player's game reported, where the script reads it. The handler's own result.
uint64_t apply(::Ctx* c, const Held& h, const proto::Answer& a) {
    const uint64_t runner = guest::rd<uint64_t>(h.track + L::kTrackRunner);
    const uint64_t t0 = h.track - runner, t1 = t0 + proto::kTrackBytes;
    size_t bytes = 0, left_out = 0;
    for (const proto::RunnerPatch& p : a.patches) {
        const uint64_t at = p.at, end = at + p.bytes.size();
        if (at < L::kRunnerPlayFrom || end > L::kRunnerSlot || (at < t1 && end > t0)) {
            ++left_out;
            continue;
        }
        std::memcpy(reinterpret_cast<void*>(runner + at), p.bytes.data(), p.bytes.size());
        bytes += p.bytes.size();
    }
    const uint64_t body = players::in_slot(g_base, 0);
    std::string picked;
    for (const L::UiBodyField& want : L::kUiBodyFields) {
        if (want.command != h.wait.command || !body) continue;
        const auto f = std::find_if(a.fields.begin(), a.fields.end(), [&](const proto::BodyField& x) { return x.at == want.at && x.size == want.size; });
        uint32_t value = f == a.fields.end() ? L::kNoItemSlot : f->value;
        if (want.at == L::kShowItemSlot) value = checked_pick(value, &picked);
        write_field(body + want.at, want.size, value);
    }
    if (const L::UiCountField* f = count_field(h.wait.command)) picked = "hands over " + std::to_string(guest::rd<int32_t>(runner + f->at));
    if ((h.wait.command == proto::kOpensStorage || h.wait.command == proto::kOpensRotomCd) && acting::current_slot() >= 0)
        picked = "storage: " + talk_storage::settle(c, g_base, static_cast<unsigned>(acting::current_slot()), guest::rd<uint16_t>(runner + L::kRunnerSubject), a);
    if (h.wait.command == proto::kPicksPhoto) talk_photo::apply(c, g_base, runner, a, &picked);
    if (h.wait.command == proto::kNamesTown) picked = name_town(c, h, a.text);
    if (!a.window_up) talk_window::closed_by_player();
    const uint64_t result = a.index == 1 ? 0 : a.index;   // 1 would mean "still waiting"
    NXLOG_I(kTag, "talk screen: talk %u command 0x%x (%u) done after %.1f s: result %llu, %zu runner bytes%s%s%s", g_talk, h.wait.command, h.wait.seq,
            now_s() - h.wait.since, static_cast<unsigned long long>(result), bytes, left_out ? ", some outside the work area left out" : "",
            picked.empty() ? "" : "; ", picked.c_str());
    return result;
}

}  // namespace

void start(HookSet& hooks, uint64_t base) {
    stop();
    g_base = base;
    hooks.add_entry(base + L::kAskText, &on_ask_text);
}

void stop() {
    g_base = 0;
    end();
}

void begin(uint32_t talk) {
    end();
    g_talk = talk;
}

void end() {
    g_talk = 0;
    g_held.clear();
    g_out.clear();
}

uint64_t run(::Ctx* c, uint64_t track, uint64_t command) {
    const auto it = std::find_if(g_held.begin(), g_held.end(), [track](const Held& h) { return h.track == track; });
    if (it == g_held.end()) {
        proto::Present p;
        std::string args;
        const uint32_t id = guest::rd<uint32_t>(command);
        // None until the player says a number: the player's game reports only what changed, and a command that is cut short reports nothing.
        const uint64_t runner = guest::rd<uint64_t>(track + L::kTrackRunner);
        if (const L::UiCountField* f = count_field(id); f && guest::ok(runner, L::kRunnerSize)) guest::wr<uint32_t>(runner + f->at, 0);
        if (id == proto::kPicksPhoto && guest::ok(runner, L::kRunnerSize)) talk_photo::prepare(runner);
        if (!fill(track, command, &p, &args)) {
            NXLOG_W(kTag, "talk screen: talk %u command 0x%x cannot be sent (its track or arguments cannot be read): the script goes on without it", g_talk, id);
            return 0;
        }
        if (id == proto::kPointsAt) add_place(c, runner, &p, &args);
        if (id == proto::kAsksSwaps && ported(Part::Items)) add_held(runner, &p, &args);
        if (id == proto::kOpensRotomCd) talk_window::close_before_screen();
        p.seq = talk_window::next_seq();
        NXLOG_I(kTag, "talk screen: talk %u command 0x%x (%u) runs in the player's game, arguments [%s]", g_talk, id, p.seq, args.c_str());
        g_held.push_back({Wait{p.seq, id, now_s()}, track, command, std::nullopt, {}});
        g_out.push_back(std::move(p));
        return 1;
    }
    if (it->command != command) {   // the track went on without its answer: only a forced end does that
        NXLOG_W(kTag, "talk screen: talk %u command 0x%x (%u) was left behind by its script", g_talk, it->wait.command, it->wait.seq);
        g_held.erase(it);
        return run(c, track, command);
    }
    if (open(*it)) return 1;
    const Held h = std::move(*it);
    g_held.erase(it);
    if (h.done) return apply(c, h, *h.done);
    NXLOG_I(kTag, "talk screen: talk %u command 0x%x (%u) counts as cancelled after %.1f s: %s", g_talk, h.wait.command, h.wait.seq,
            now_s() - h.wait.since, h.cancelled.c_str());
    proto::Answer none;   // no fields: nothing picked
    return apply(c, h, none);
}

void also_show(uint64_t track, uint64_t command) {
    const uint32_t id = guest::rd<uint32_t>(command), at = guest::rd<uint32_t>(track + L::kTrackHandlerStep);
    const bool marks = id == proto::kMarksChoice && at == 0;   // before its first step
    if (!marks && (id != proto::kMakesCreature || at != proto::kMakesCreatureLooks)) return;
    proto::Present p;
    std::string args;
    if (!fill(track, command, &p, &args)) {
        NXLOG_W(kTag, "talk screen: talk %u: %s cannot be sent (its track or arguments cannot be read)", g_talk,
                marks ? "the marker of the lit answer" : "the camera's move to the new creature");
        return;
    }
    p.flags = proto::kCommandNoWait;
    if (marks) {
        NXLOG_I(kTag, "talk screen: talk %u command 0x%x: the player's game marks the place of the lit answer", g_talk, p.command);
        g_out.push_back(std::move(p));
        return;
    }
    NXLOG_I(kTag, "talk screen: talk %u command 0x%x: the camera's move to the new creature 0x%x runs in the player's game too", g_talk, p.command,
            guest::rd<uint32_t>(guest::rd<uint64_t>(track + L::kTrackRunner) + L::kRunnerNewActor));
    g_out.push_back(std::move(p));
}

void also_seen(uint64_t track, uint64_t command) {
    proto::Present p;
    std::string args;
    if (!fill(track, command, &p, &args)) {
        NXLOG_W(kTag, "talk screen: talk %u command 0x%x cannot be sent (its track or arguments cannot be read): the player does not see or hear it",
                g_talk, guest::rd<uint32_t>(command));
        return;
    }
    if (p.command == proto::kPlaysSound && p.argc > 1) {   // the second one is a delay, and the server has waited it out
        p.argc = 1;
        p.args.resize(8);
    }
    if (p.command == proto::kFadesOthers) add_hidden(&p, &args);
    p.flags = proto::kCommandNoWait | proto::kCommandAtOnce;
    NXLOG_I(kTag, "talk screen: talk %u command 0x%x is seen or heard in the player's game too, arguments [%s]", g_talk, p.command, args.c_str());
    g_out.push_back(std::move(p));
}

std::vector<proto::Present> take() {
    std::vector<proto::Present> v;
    v.swap(g_out);
    return v;
}

bool waiting(Wait* w) {
    const auto it = std::find_if(g_held.begin(), g_held.end(), open);
    if (it == g_held.end()) return false;
    *w = it->wait;
    return true;
}

bool answer(const proto::Answer& a, std::string* why) {
    const auto it = std::find_if(g_held.begin(), g_held.end(), [&](const Held& h) { return open(h) && h.wait.seq == a.seq; });
    if (it == g_held.end() || a.text_id != it->wait.command) {
        *why = "no such command waits";
        return false;
    }
    it->done = a;
    return true;
}

unsigned cancel(const char* why) {
    unsigned n = 0;
    for (Held& h : g_held)
        if (open(h)) {
            h.cancelled = why;
            ++n;
        }
    return n;
}

}  // namespace nxrt::games::pkp::world::server::talk_screen
