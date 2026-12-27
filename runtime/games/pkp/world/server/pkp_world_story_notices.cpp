// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the players' notices to the story (pkp_world_story_notices.h).
#include "world/server/pkp_world_why.h"
#include "world/server/pkp_world_story_notices.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <deque>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/server/pkp_world_abilities.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_pc_lesson.h"
#include "world/server/pkp_world_story_players.h"
#include "world/server/pkp_world_story_reader.h"
#include "world/server/pkp_world_talks.h"
#include "world/shared/pkp_world_cells.h"
#include "world/shared/pkp_world_covers.h"
#include "world/shared/pkp_world_placing.h"
#include "world/shared/pkp_world_residents.h"
#include "world/shared/pkp_world_town.h"

namespace nxrt::games::pkp::world::server::story_notices {
namespace {

using proto::kTag;
using proto::StoryNoticeKind;
namespace L = layout;

constexpr size_t kMostWaiting = 256;
constexpr uint16_t kBlockId = 0x7ff;   // of a cell's u16
constexpr uint64_t kAskAgainNs = 250'000'000, kStandsNs = 5'000'000'000, kLongWaitNs = 60'000'000'000;
// The town's introduction: a press counts this long, and the second event must find no other talk or event this long after the first. A first start
// that did not come to its end is played once more with the next press; then the town goes on without the naming, and at last without both.
constexpr double kPressSeconds = 3.0, kWelcomeSeconds = 120.0;
constexpr unsigned kFirstStarts = 2, kTownPresses = 4;
constexpr double kLearnSeconds = 30.0;   // a learned move's event waits this long for another talk to end; then the move is learned without it

struct Notice {
    uint32_t seq = 0;
    unsigned slot = 0;
    std::string who;          // the seat's player then
    StoryNoticeKind kind{};
    uint32_t a = 0, b = 0, c = 0;
    uint64_t since_ns = 0;
    bool long_said = false;
    bool happened = false;    // this world shows what it tells of
};

void trace_notice(const Notice& n, const char* reason) {
    if (n.seq) NXLOG_I(kTag, "story trace slot=%u seq=%u kind=%u %s", n.slot, n.seq, unsigned(n.kind), reason);
}

uint64_t g_base = 0;
std::deque<Notice> g_waiting;
uint64_t g_next_ns = 0;       // when a notice that had to wait is tried again
bool g_posting = false;       // the notice that runs is one of these
uint32_t g_native = 0;
unsigned g_town_presses = 0;  // how often a press began the town's introduction since the server started
bool g_welcome_waits = false; // its second event is due
bool g_welcome_pc_waited = false;

struct Cell {
    int x, y, z;
};
Cell cell(uint32_t word) { return {static_cast<int>(word & 0xfff), static_cast<int>(word >> 12 & 0xff), static_cast<int>(word >> 20)}; }

std::string text(const Notice& n) {
    switch (n.kind) {
        case StoryNoticeKind::Placed: {
            const Cell at = cell(n.c);
            return std::string("placed ") + (n.b ? "object " : "block ") + std::to_string(n.a) + " at (" + std::to_string(at.x) + "," +
                   std::to_string(at.y) + "," + std::to_string(at.z) + ")";
        }
        case StoryNoticeKind::Got: return "got item " + std::to_string(n.a);
        case StoryNoticeKind::Broken: return "broke object " + std::to_string(n.b) + " with move " + std::to_string(n.a);
        case StoryNoticeKind::Used:
            return "used object " + std::to_string(n.b) + " of group " + std::to_string(n.a) + (n.c ? ", way " + std::to_string(n.c) : "");
        case StoryNoticeKind::AbilityHit:
            return std::string("hit ") + (n.b == proto::kHitObject ? "object " : n.b == proto::kHitBlock ? "block " : "creature ") + std::to_string(n.c) +
                   " with move " + std::to_string(n.a);
        case StoryNoticeKind::PcPage: return std::string("opened ") + (n.a ? "the shop" : "the challenges") + " at the computer";
        case StoryNoticeKind::Scene: return "gets scene " + std::to_string(n.a) + (n.b ? " about item " + std::to_string(n.b) : "");
        case StoryNoticeKind::Learned: return "learned move " + std::to_string(n.a) + " from a meal";
    }
    return "notice " + std::to_string(static_cast<unsigned>(n.kind));
}

// What `involved` says about the player when a scene follows.
const char* how(StoryNoticeKind kind) {
    switch (kind) {
        case StoryNoticeKind::Placed: return "placed a thing the story waited for";
        case StoryNoticeKind::Got: return "got an item the story waited for";
        case StoryNoticeKind::Broken: return "broke an object the story waited for";
        case StoryNoticeKind::Used: return "used an object the story waited for";
        case StoryNoticeKind::AbilityHit: return "used an ability on what the story waited for";
        case StoryNoticeKind::PcPage: return "opened the computer's page the story waited for";
        case StoryNoticeKind::Scene: return "did what the scene follows from";
        case StoryNoticeKind::Learned: return "learned a move from a meal";
    }
    return "did what the story waited for";
}

// The introduction of the free-build town (town_event). The story's records have no part in it.
bool of_town(const Notice& n) { return n.kind == StoryNoticeKind::Scene && (n.a == L::kTownFirstStart || n.a == L::kTownWelcome); }

// The talk of the machine behind the card reader's door (machine_talk).
bool of_machine(const Notice& n) { return L::kMachineTalk && n.kind == StoryNoticeKind::Scene && n.a == L::kMachineTalk; }

// The game's function that posts it, 0 for a kind this server does not know.
uint64_t poster(const Notice& n) {
    switch (n.kind) {
        case StoryNoticeKind::Placed: return n.b ? (L::kBlockPlacedNotice ? L::kPlacedNotice : 0) : L::kBlockPlacedNotice;
        case StoryNoticeKind::Got: return L::kGotNotice;
        case StoryNoticeKind::Broken: return L::kBrokenNotice;
        case StoryNoticeKind::Used: return n.c ? L::kUsedModeNotice : L::kUsedNotice;
        case StoryNoticeKind::AbilityHit:
            return n.b == proto::kHitObject ? L::kAbilityHitObjectNotice : n.b == proto::kHitBlock ? L::kAbilityHitBlockNotice : L::kAbilityHitNotice;
        case StoryNoticeKind::PcPage: return L::kPcPageNotice;
        case StoryNoticeKind::Scene:
            if (of_town(n) || of_machine(n)) return L::kEventQueueAdd;
            return L::player_scene(n.a) ? L::kSceneQueue : 0;
        case StoryNoticeKind::Learned: return n.a && n.a <= L::kMoveMaxId ? L::kMoveLearn : 0;
    }
    return 0;
}

bool on_creature(const Notice& n) { return n.kind == StoryNoticeKind::AbilityHit && n.b < proto::kHitObject; }

// The creature behind the number, 0 when it is not here or takes no hits now.
uint64_t hit_creature(::Ctx* c, uint32_t chara) {
    const uint64_t actor = residents::actor_of(g_base, chara), vt = actor ? guest::deref(actor) : 0;
    if (!vt || !guest::ok(vt + L::kActorCreature, L::kActorTakesHit - L::kActorCreature + 8)) return 0;
    if (!(guest::call(c, guest::rd<uint64_t>(vt + L::kActorTakesHit), actor) & 1)) return 0;
    const uint64_t creature = guest::call(c, guest::rd<uint64_t>(vt + L::kActorCreature), actor);
    return creature && guest::ok(creature + L::kPlayerActorId, 2) ? creature : 0;
}

// The mark of a scene the game plays only once, 0 for any other.
uint64_t once_at(const L::PlayerScene& s) {
    const uint64_t root = s.once ? guest::deref(g_base + L::kSaveRoot) : 0;
    return root && guest::ok(root + s.marks, 4) ? root + s.marks : 0;
}

// The game's own call for a scene without a creature. False while its queue is full.
bool queue_scene(::Ctx* c, uint32_t scene, uint32_t item, bool first_time) {
    const uint64_t sp = guest::scratch(c, 0x200), creature = sp + 0x40, none = guest::deref(g_base + L::kSceneActorPtr);
    std::memset(reinterpret_cast<void*>(sp), 0, 0x20);   // its last three arguments, on 3.0.0 also a fourth (0) and a fifth (-1)
    guest::wr<uint8_t>(sp, first_time);   // as the game's call for such a scene
    guest::wr<uint16_t>(sp + 8, static_cast<uint16_t>(item));
    guest::wr<uint32_t>(sp + 0x20, ~0u);
    guest::wr<uint16_t>(creature, guest::ok(none, 2) ? guest::rd<uint16_t>(none) : 0);
    return guest::call_n<8>(c, g_base + L::kSceneQueue, {0, scene, creature, ~uint64_t{0}, 0, 0, 0, 0}, sp) & 1;
}

// The same for an event that is no scene, with the number of the function it calls at its end.
bool queue_event(::Ctx* c, uint32_t event, uint32_t callback) {
    const uint64_t sp = guest::scratch(c, 0x200), creature = sp + 0x40, none = guest::deref(g_base + L::kSceneActorPtr);
    guest::wr<uint16_t>(creature, guest::ok(none, 2) ? guest::rd<uint16_t>(none) : 0);
    return guest::call_n<8>(c, g_base + L::kEventQueueAdd, {0, event, creature, callback, 0, 0, 0, 0}, sp) & 1;
}

// The introduction of the free-build town. The game leaves it out in a session, where it asks for the press and for the closed computer;
// here the press asks for it, and the first event's end waits for the player to close the computer before queueing the second. Whatever is
// refused here, the player has the computer's menu. False: not yet.
bool town_event(::Ctx* c, Notice& n) {
    const bool press = n.a == L::kTownFirstStart;
    const std::string taken = talks::taken();   // an event that starts within a talk becomes a part of it, with that talk's player
    if (!press && actions::who_in(n.slot) == n.who && town::is_new(g_base) && pc_lesson::in_menu(n.slot)) {
        if (!g_welcome_pc_waited) {
            g_welcome_pc_waited = true;
            NXLOG_I(kTag, "story notice: the town's introduction for %s: waiting for the computer's menu to close before the Professor's talk",
                    n.who.c_str());
        }
        n.since_ns = qpc::now_ns();
        return false;
    }
    const double waited = static_cast<double>(qpc::now_ns() - n.since_ns) / 1e9;
    const char* no = actions::who_in(n.slot) != n.who ? "the player has left"
                     : !town::is_new(g_base) ? "this area has none, or had it already"
                     : waited > (press ? kPressSeconds : kWelcomeSeconds) ? "it waited too long"
                     : press && !taken.empty() ? taken.c_str()
                     : press && g_welcome_waits ? "its second event is about to play"
                     : press && g_town_presses >= kTownPresses ? "it never came to its end, not again before the next start"
                     : nullptr;
    if (no) {
        trace_notice(n, no);
        NXLOG_I(kTag, "story notice: the town's introduction, event %u for %s: not played after %.2f s: %s%s%s", n.a, n.who.c_str(), waited, no,
                press || taken.empty() ? "" : ", behind: ", press ? "" : taken.c_str());
        if (!press) g_welcome_waits = g_welcome_pc_waited = false;
        return true;
    }
    if (!taken.empty()) return false;
    const bool first = press && g_town_presses < kFirstStarts;
    if (!queue_event(c, first ? L::kTownFirstStart : L::kTownWelcome, first ? L::kTownFirstStartCallback : L::kTownWelcomeCallback)) return false;
    trace_notice(n, "use town queued");
    if (press) ++g_town_presses;
    else g_welcome_waits = g_welcome_pc_waited = false;
    story_players::involved(n.slot, how(n.kind));
    NXLOG_I(kTag, "story notice: the town's introduction for %s: %s queued after %.2f s, press %u", n.who.c_str(),
            first ? "the first start of the computer" : "the Professor's talk", waited, g_town_presses);
    return true;
}

// The machine's talk gives one item and switches the machine off, for the whole world: of two players who press, the first has it. False: not yet.
bool machine_talk(::Ctx* c, const Notice& n) {
    const std::string taken = talks::taken();
    const double waited = static_cast<double>(qpc::now_ns() - n.since_ns) / 1e9;
    const char* no = actions::who_in(n.slot) != n.who ? "the player has left"
                     : waited > kPressSeconds ? (taken.empty() ? "it waited too long" : taken.c_str())
                     : !taken.empty() ? nullptr
                     : story_reader::machine_off(c, g_base) ? "the machine is off"
                     : nullptr;
    if (!no && (!taken.empty() || !queue_event(c, L::kMachineTalk, L::kMachineTalkCallback))) return false;
    trace_notice(n, no ? no : "use machine queued");
    if (!no) story_players::involved(n.slot, how(n.kind));
    NXLOG_I(kTag, "story notice: the talk of the machine behind the card reader's door for %s: %s%s after %.2f s", n.who.c_str(),
            no ? "not played, " : "queued", no ? no : "", waited);
    return true;
}

// The game's own move learn, for the whole world, with its event for the player who ate. An event that starts within a talk becomes a part of
// it, with that talk's player, so it waits for the talk's end. The story only needs the move: it is learned in any case. False: not yet.
bool learn_move(::Ctx* c, const Notice& n) {
    const std::string taken = talks::taken();
    const double waited = static_cast<double>(qpc::now_ns() - n.since_ns) / 1e9;
    const bool here = actions::who_in(n.slot) == n.who;
    if (here && !taken.empty() && waited < kLearnSeconds) return false;
    const bool event = here && taken.empty();
    const abilities::Learn result = abilities::learn(c, n.a, event);
    if (result == abilities::Learn::Learned && event) story_players::involved(n.slot, how(n.kind));   // the event starts later, with this player as its own
    trace_notice(n, result == abilities::Learn::Known ? "drop move known" : result == abilities::Learn::Failed ? "drop move unlearned" : "use move learned");
    NXLOG_I(kTag, "story notice: %s %s: %s after %.2f s%s%s", n.who.c_str(), text(n).c_str(),
            result == abilities::Learn::Known ? "the world knows it already"
            : result == abilities::Learn::Failed ? "the game's move learn left it UNLEARNED"
            : event ? "learned for the world, its event is queued" : "learned for the world, without its event",
            waited, event ? "" : ": ", event ? "" : here ? taken.c_str() : "the player has left");
    return true;
}

void post(::Ctx* c, const Notice& n, uint64_t scheduler) {
    const uint64_t fn = g_base + poster(n), sp = guest::scratch(c, 0x200);
    const Cell at = cell(n.c);
    switch (n.kind) {
        case StoryNoticeKind::Placed:
            guest::call_n<6>(c, fn, {scheduler, n.a, static_cast<uint64_t>(at.x), static_cast<uint64_t>(at.y), static_cast<uint64_t>(at.z),
                                     n.b ? n.b - 1 : 0}, sp);
            break;
        case StoryNoticeKind::Got: guest::call_n<2>(c, fn, {scheduler, n.a}, sp); break;
        case StoryNoticeKind::Broken: guest::call_n<3>(c, fn, {scheduler, n.a, n.b}, sp); break;
        case StoryNoticeKind::Used: guest::call_n<4>(c, fn, {scheduler, n.a, n.b, n.c}, sp); break;
        case StoryNoticeKind::PcPage: guest::call_n<2>(c, fn, {scheduler, n.a & 1}, sp); break;
        case StoryNoticeKind::Scene: break;   // queue_scene
        case StoryNoticeKind::Learned: break;   // learn_move
        case StoryNoticeKind::AbilityHit:
            if (!on_creature(n)) {
                guest::call_n<3>(c, fn, {scheduler, n.a, n.c}, sp);
                break;
            }
            // What the hit function asks of the creature first. The hit itself does not run here: the creature's reaction is another matter.
            if (const uint64_t creature = hit_creature(c, n.c)) guest::call_n<4>(c, fn, {scheduler, n.a, n.b, creature + L::kPlayerActorId}, sp);
            break;
    }
}

// These need no look at the area.
bool happened_without_area(StoryNoticeKind kind) { return kind != StoryNoticeKind::Placed; }

// Whether this world shows what the notice tells of. Anything standing in the cell will do: a turned or joined thing can have a number of
// its own there, and a cell where the server refused a placement stays empty.
bool happened(const Notice& n) {
    if (happened_without_area(n.kind)) return true;
    const Cell at = cell(n.c);
    if (n.b) return placing::part_at(g_base, at.x, at.y, at.z, false) != 0 || covers::any_at(g_base, at.x, at.y, at.z);
    uint16_t block = 0;
    uint8_t part = 0;
    const uint64_t w = cells::world(g_base);
    return w && cells::read(w, at.x, at.y, at.z, &block, &part) && (block & kBlockId);
}

using Queue = std::array<uint64_t, L::kStoryQueueCount>;
Queue queue(uint64_t scheduler) {
    Queue q{};
    for (size_t i = 0; i < q.size(); ++i) q[i] = guest::rd<uint64_t>(scheduler + L::kStoryQueue + i * L::kStoryQueueStride);
    return q;
}

// The story records the notice started, for the log.
std::string started(const Queue& before, const Queue& after) {
    std::string s;
    for (size_t i = 0; i < after.size(); ++i)
        if (after[i] && after[i] != before[i] && guest::ok(after[i], L::kContentsRecId + 4))
            s += (s.empty() ? "" : ", ") + std::to_string(guest::rd<uint32_t>(after[i] + L::kContentsRecId));
    return s;
}

enum class Result { Posted, Wait };

// As the player who acted; one who has left still counts, the story is everyone's.
Result deliver(::Ctx* c, Notice& n, uint64_t gm, uint64_t scheduler) {
    if (of_town(n)) return town_event(c, n) ? Result::Posted : Result::Wait;
    if (of_machine(n)) return machine_talk(c, n) ? Result::Posted : Result::Wait;
    if (n.kind == StoryNoticeKind::Learned) return learn_move(c, n) ? Result::Posted : Result::Wait;
    bool busy = false, no_creature = false, had = false;
    std::string records, why;
    // Its last command switches the machine over, not on: two players who press at once must not have it twice.
    const bool reader = n.kind == StoryNoticeKind::Scene && n.a == L::kReaderScene;
    if (reader && !talks::taken().empty()) return Result::Wait;
    const bool reader_done = reader && story_reader::door_open(c, g_base);
    const bool here = actions::who_in(n.slot) == n.who;
    const auto run = [&] {
        busy = guest::call(c, g_base + L::kContentsPlayerHold, gm) & 1;
        if (busy) return;
        if (n.kind == StoryNoticeKind::Scene) {
            const L::PlayerScene& s = *L::player_scene(n.a);
            const uint64_t mark = once_at(s);
            had = reader_done || (mark && (guest::rd<uint32_t>(mark) & s.once));
            if (had) return;
            busy = !queue_scene(c, n.a, n.b, s.once != 0);
            if (!busy && mark) guest::wr<uint32_t>(mark, guest::rd<uint32_t>(mark) | s.once);
            if (!busy && here) story_players::involved(n.slot, how(n.kind));
            return;
        }
        if (on_creature(n)) {
            if (guest::ok(scheduler + L::kAbilityHitPause, 4) && guest::rd<uint32_t>(scheduler + L::kAbilityHitPause)) {   // it takes no such notice now
                busy = true;
                return;
            }
            no_creature = !hit_creature(c, n.c);
        }
        const Queue before = queue(scheduler);
        g_posting = true;
        post(c, n, scheduler);
        g_posting = false;
        records = started(before, queue(scheduler));
        if (here && !records.empty()) story_players::involved(n.slot, how(n.kind));   // the records run later, with this player as theirs
    };
    const bool as_player = here && actions::act(c, n.slot, 0, "story notice", run, &why);
    if (!as_player) run();
    if (busy) return Result::Wait;
    trace_notice(n, had ? "drop already played" : no_creature ? "use without creature" :
                     n.kind == StoryNoticeKind::Scene ? "use scene queued" :
                     records.empty() ? "use no record started" : ("use records " + records).c_str());
    if (n.kind == StoryNoticeKind::Broken && records.empty()) {   // every tuft of grass comes here
        static uint32_t count = 0;
        if (const uint32_t i = ++count; i > 40 && i % 50) return Result::Posted;
    }
    NXLOG_I(kTag, "story notice: %s %s: %s%s (waited %.2f s%s)", n.who.c_str(), text(n).c_str(),
            had ? "not queued, this world had it already" : n.kind == StoryNoticeKind::Scene ? "queued"
            : no_creature ? "not posted, the creature is not here or takes no hits" : records.empty() ? "nothing waits for it" : "the story goes on with record ", records.c_str(),
            static_cast<double>(qpc::now_ns() - n.since_ns) / 1e9, as_player ? "" : here ? (", without the player: " + why).c_str() : ", the player has left");
    return Result::Posted;
}

void put(Notice n) {
    if (g_waiting.size() >= kMostWaiting) {
        NXLOG_W(kTag, "story notice: too many wait, the oldest is LOST: %s %s", g_waiting.front().who.c_str(), text(g_waiting.front()).c_str());
        trace_notice(g_waiting.front(), "drop queue full");
        g_waiting.pop_front();
    }
    n.who = actions::who_in(n.slot);
    n.since_ns = qpc::now_ns();
    g_waiting.push_back(std::move(n));
}

bool ours(uint32_t kind) {
    switch (static_cast<StoryNoticeKind>(kind)) {
        case StoryNoticeKind::Placed:
        case StoryNoticeKind::Got:
        case StoryNoticeKind::Broken:
        case StoryNoticeKind::Used:
        case StoryNoticeKind::AbilityHit:
        case StoryNoticeKind::PcPage: return true;
        case StoryNoticeKind::Scene:
        case StoryNoticeKind::Learned: break;
    }
    return false;
}

// The same kinds posted by the server's own game: with a player's notice of the same moment the story would hear one thing twice.
int on_notice(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    why::native(c->x[0], c->x[1]);
    if (g_posting) return 0;
    uint32_t kind = 0;
    if (!guest::read(c->x[0] + L::kContentsNoticeKind, kind)) return 0;
    if (!ours(kind)) {
        static thread_local unsigned unlisted[256]{};
        if (const auto n = ++unlisted[kind & 255]; n <= 3 || !(n & (n - 1)))
            NXLOG_W(kTag, "story notice: native kind=%u unlisted by duplicate observer (still runs), count=%u", kind, n);
        return 0;
    }
    const uint32_t n = ++g_native;
    if (n <= 40 || n % 50 == 0)
        NXLOG_I(kTag, "story notice: the server's own game posted kind %u itself, acting player %d (time %u)", kind, acting::current_slot(), n);
    return 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    stop();
    if (!L::kContentsNotifier) return;
    g_base = base;
    hooks.add_entry(base + L::kContentsNotifier, &on_notice);
}

void stop() {
    for (const Notice& n : g_waiting) trace_notice(n, "drop shutdown");
    for (const Notice& n : g_waiting)
        NXLOG_W(kTag, "story notice: %s %s is LOST: the server stops before the story listened", n.who.c_str(), text(n).c_str());
    g_base = 0;
    g_waiting.clear();
    g_next_ns = 0;
    g_native = 0;
    g_town_presses = 0;
    g_welcome_waits = false;
    g_welcome_pc_waited = false;
}

void add(unsigned slot, const proto::Intent& in) {
    Notice n;
    n.seq = in.seq;
    n.slot = slot;
    n.kind = static_cast<StoryNoticeKind>(in.menu[0]);
    n.a = in.menu[1], n.b = in.menu[2], n.c = in.menu[3];
    if (!g_base) return trace_notice(n, "drop story stopped");
    why::received(in.menu[0], slot, in.seq, n.a);
    if (const uint64_t fn = poster(n); !fn || !fn_lookup(g_base + fn)) {
        trace_notice(n, "drop no poster");
        NXLOG_W(kTag, "story notice: %s %s is LOST: the game has no function for it here", actions::who_in(slot).c_str(), text(n).c_str());
        return;
    }
    // The same hit, move or scene again while one still waits says nothing new.
    if ((n.kind == StoryNoticeKind::AbilityHit || n.kind == StoryNoticeKind::Learned || (n.kind == StoryNoticeKind::Scene && !of_town(n))) &&
        std::ranges::any_of(g_waiting, [&](const Notice& w) {
            return w.kind == n.kind && w.slot == n.slot && w.a == n.a && w.b == n.b && w.c == n.c;
        }))
        return trace_notice(n, "drop duplicate pending");
    put(std::move(n));
}

void got(unsigned slot, uint32_t item) {
    if (!g_base || !item) return;
    Notice n;
    n.slot = slot;
    n.kind = StoryNoticeKind::Got;
    n.a = item;
    put(std::move(n));
}

void broke(unsigned slot, uint8_t move, uint16_t object) {
    if (!g_base || !L::kBrokenNotice || !move || !object) return;
    // The same again while one still waits says nothing new, and a cut field must not push other notices out.
    if (std::ranges::any_of(g_waiting, [&](const Notice& w) { return w.kind == StoryNoticeKind::Broken && w.slot == slot && w.a == move && w.b == object; }))
        return;
    Notice n;
    n.slot = slot;
    n.kind = StoryNoticeKind::Broken;
    n.a = move, n.b = object;
    put(std::move(n));
}

void town_event_over(unsigned slot, uint32_t event, bool whole) {
    if (!g_base) return;
    const bool still_new = town::is_new(g_base);
    NXLOG_I(kTag, "story notice: the town's introduction, event %u is over%s: %s", event, whole ? "" : " before its end",
            !still_new ? "the town is started, its limited-time events may run"
            : event != L::kTownFirstStart ? "the town is NOT started, the next press asks again"
            : whole ? "the Professor's talk follows" : "the next press asks again");
    if (event != L::kTownFirstStart || !whole || !still_new) return;
    Notice n;
    n.slot = slot;
    n.kind = StoryNoticeKind::Scene;
    n.a = L::kTownWelcome;
    put(std::move(n));
    g_welcome_waits = true;
    g_welcome_pc_waited = false;
}

#if NXRT_TESTTOOLS
bool stage_scene(::Ctx* c, uint32_t scene) { return g_base && queue_scene(c, scene, 0, false); }
bool stage_event(::Ctx* c, uint32_t event, uint32_t callback) { return g_base && queue_event(c, event, callback); }
#endif

bool scene_waits(uint32_t scene) {
    return std::ranges::any_of(g_waiting, [&](const Notice& n) { return n.kind == StoryNoticeKind::Scene && n.a == scene; });
}

void game_frame(::Ctx* c, bool stage_up) {
    if (g_waiting.empty() || !g_base) return;
    if (!stage_up) {   // what has happened is told in the next area; the rest can no longer be seen
        std::erase_if(g_waiting, [](const Notice& n) {
            if (n.happened || happened_without_area(n.kind)) return false;
            trace_notice(n, "drop area changed");
            NXLOG_W(kTag, "story notice: %s %s is LOST: the area went before it stood here", n.who.c_str(), text(n).c_str());
            return true;
        });
        return;
    }
    const uint64_t now = qpc::now_ns();
    if (now < g_next_ns) return;
    const uint64_t gm = guest::deref(g_base + L::kGameState), scheduler = gm ? guest::deref(gm + L::kContentsScheduler) : 0;
    const bool off = !scheduler || !guest::ok(scheduler + L::kStoryQueue, L::kStoryQueueCount * L::kStoryQueueStride) ||
                     !(guest::rd<uint8_t>(gm + L::kStateStoryOn) & 1);
    const bool held = off || (guest::call(c, g_base + L::kContentsHold, 0) & 1);
    std::deque<Notice> later;
    for (Notice& n : g_waiting) {
        n.happened = n.happened || happened(n);
        if (!n.happened) {
            if (now - n.since_ns >= kStandsNs) trace_notice(n, "drop placement absent");
            if (now - n.since_ns < kStandsNs) later.push_back(std::move(n));
            else NXLOG_W(kTag, "story notice: %s %s not posted: it does not stand there on the server after %.0f s", n.who.c_str(), text(n).c_str(),
                         static_cast<double>(kStandsNs) / 1e9);
            continue;
        }
        // A move is learned while the story is held, too: it is not told to the story, which looks the move up itself.
        if ((!held || of_town(n) || n.kind == StoryNoticeKind::Learned) && deliver(c, n, gm, scheduler) == Result::Posted) continue;
        if (!n.long_said && now - n.since_ns > kLongWaitNs) {
            trace_notice(n, off ? "wait story off" : held ? "wait held" : "wait busy");
            n.long_said = true;
            NXLOG_W(kTag, "story notice: %s %s STILL WAITS after %.0f s: %s", n.who.c_str(), text(n).c_str(), static_cast<double>(now - n.since_ns) / 1e9,
                    off ? "the story is off" : held ? "the game holds the story" : "the player is busy, or the story takes no such notice yet");
        }
        later.push_back(std::move(n));
    }
    g_waiting.swap(later);
    g_next_ns = g_waiting.empty() ? 0 : now + kAskAgainNs;
}

}  // namespace nxrt::games::pkp::world::server::story_notices
