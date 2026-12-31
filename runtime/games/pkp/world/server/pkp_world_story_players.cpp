// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the players as the world's story sees them (pkp_world_story_players.h).
#include "world/server/pkp_world_why.h"
#include "world/server/pkp_world_story_players.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <map>
#include <mutex>
#include <set>
#include <utility>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_port.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_acting.h"
#include "world/server/pkp_world_actions.h"
#include "world/server/pkp_world_bodies.h"
#include "world/server/pkp_world_entities.h"
#include "world/server/pkp_world_scene_limits.h"
#include "world/server/pkp_world_story_followers.h"
#include "world/shared/pkp_world_party.h"
#include "world/shared/pkp_world_players.h"

namespace nxrt::games::pkp::world::server::story_players {
namespace {

using proto::kTag;
namespace L = layout;

using Cell = std::array<int16_t, 3>;
using Box = std::array<int16_t, 6>;   // lowest x y z, highest x y z (not part of it)

// The instruction after the game read the player's cell for an area condition: w0 bit 0 = it has one, the cell at a register + `cell`,
// the area in six registers.
struct AreaSite {
    uint64_t at;
    unsigned base, cell;
    std::array<uint8_t, 6> box;
    const char* what;
};
constexpr std::array kAreaSites{
    AreaSite{L::kStoryAreaCell, 29, 0x18, {24, 23, 21, 25, 22, 20}, "story"},
    AreaSite{L::kQuestAreaCell, 31, 0x10, {23, 21, 19, 24, 22, 20}, "quest"},
};
// Whole conditions about where the player is: x0 the condition, x8 the answer's u32.
struct Whole {
    uint64_t at;
    const char* what;
};
constexpr std::array kWholes{
    Whole{L::kStoryCamera, "looks at the story target"},
    Whole{L::kStoryMood, "meets the party mood in the area"},
    Whole{L::kStoryInYard, "stands in someone's area"},
    Whole{L::kStoryThingNear, "stands near a placed thing"},
    Whole{L::kStoryCreatureNear, "has a creature nearby"},
};

// The creature requests' questions about where the player is, in the order server_request_near_300.py numbers them: the answer is w0 bit 0.
constexpr std::array kRequestNears{
    Whole{L::kRequestNearCreature, "stands near the creature of a request"},
    Whole{L::kRequestNearBoth, "stands near a creature that stands near the one of a request"},
    Whole{L::kRequestNearScene, "is near enough for the scene of a fulfilled request"},
};
constexpr size_t kNearScene = 2;

// Conditions about what a player does, not where they stand: x0 the condition (u32 +8 what it asks for), x8 the answer's u32.
struct Doing {
    uint64_t at;
    uint32_t cond;
    const char* what;    // with the number asked for behind it
};
constexpr std::array kDoings{
    Doing{L::kStoryFollowed, L::kCondFollowed, "leads creature"},
    Doing{L::kStoryFollowedBySkill, L::kCondFollowedBySkill, "leads a creature with specialty"},
    Doing{L::kStoryLook, L::kCondLook, "is disguised (1), rolls (2) or surfs (3):"},
    Doing{L::kStoryHand, L::kCondHand, "holds a liquid of kind"},
};

uint64_t g_base = 0;
bool g_asking = false;                    // one of the game's functions is being asked again here
std::map<Box, int> g_area;                // who was in it at the last look, -1 nobody
std::map<std::pair<uint32_t, int>, int> g_near;   // creature data id and distance -> who was that near at the last look
std::array<int, kWholes.size()> g_whole{-1, -1, -1, -1, -1};
std::array<int, kRequestNears.size()> g_request_near{-1, -1, -1};
std::map<std::pair<uint32_t, uint32_t>, int> g_doing;       // condition and what it asks for -> who did it at the last look
std::map<std::string, uint64_t> g_told;    // a question -> when its answer was last told in the log
std::array<uint64_t, 5> g_count{};        // how often it was asked: the story's areas, the quests' areas, near a creature, the others, what they do
uint64_t g_record = 0;                    // the story record looked at last
int g_owner = -1;
std::string g_how;
std::array<double, players::kSlots> g_since{};              // main thread: when the seat's player came into the world, 0 = is not in it
std::array<std::atomic<bool>, players::kSlots> g_here{};
std::array<std::atomic<bool>, players::kSlots> g_choosing{};   // in the world, but its look is not confirmed yet: not here
std::array<std::atomic<bool>, players::kSlots> g_arrived{};    // it has been in the world since it took the seat: the questions find it
std::array<std::atomic<uint16_t>, players::kSlots> g_hand{};   // the liquid the seat's player holds
uint64_t g_held = 0;                      // the record that waits before its scene

// The body of a seated player, also inside a talk, where the player table is turned round.
uint64_t body_of(unsigned slot) {
    if (acting::current_slot() == static_cast<int>(slot)) return acting::acting_body();
    if (!slot) return bodies::slot0_seated() ? acting::server_own_body(g_base) : 0;
    const uint64_t body = players::in_slot(g_base, slot);
    return body == acting::server_own_body(g_base) ? 0 : body;
}
// Here, and with everything a talk needs.
bool can_talk(unsigned slot) {
    bag::Contents b;
    return g_here[slot] && body_of(slot) && actions::bag_of(slot, &b);
}

// While the game asks about a player, that player's body stands where the player's own game says. The server's copy of the body can be
// left behind far away (players::catch_up), and the game would then find nobody anywhere.
class AtOwnPlace {
public:
    AtOwnPlace(unsigned slot, uint64_t body) {
        float now[3];
        if (!slot || !guest::ok(body + L::kPosition, sizeof was_) || !guest::read(body + L::kPosition, was_, sizeof was_) ||
            !bodies::driven_position(slot, now)) return;
        const float dx = now[0] - was_[0], dy = now[1] - was_[1], dz = now[2] - was_[2];
        if (dx * dx + dy * dy + dz * dz < kSamePlace * kSamePlace) return;
        at_ = body + L::kPosition;
        guest::wr(at_, std::array<float, 3>{now[0], now[1], now[2]});
    }
    ~AtOwnPlace() {
        if (at_) guest::wr(at_, std::array<float, 3>{was_[0], was_[1], was_[2]});
    }
    AtOwnPlace(const AtOwnPlace&) = delete;
    AtOwnPlace& operator=(const AtOwnPlace&) = delete;

private:
    static constexpr float kSamePlace = 1.f;
    uint64_t at_ = 0;   // 0: the body stood there already
    float was_[3] = {};
};

// The same for the look and the hands: the server's copy of the body never transforms, puts on a disguise or takes up water.
class AsTheyLook {
public:
    AsTheyLook(unsigned slot, uint64_t body) {
        const proto::Anim look = entities::reported(slot);
        if (!look.form || !L::kPlayerCarried) return;   // nothing reported yet
        const uint64_t carried = body + L::kPlayerCarried;
        put(body + L::kPlayerForm, look.form);
        put(carried + L::kCarriedBlock, look.carried.block);
        put(carried + L::kCarriedPart, look.carried.part);
        put(carried + L::kCarriedItem, look.carried.item);
        const uint16_t liquid = g_hand[slot];
        put(body + L::kPlayerHandState, liquid ? L::kHandHolds : 0);   // small numbers in a u32
        put(body + L::kPlayerHandItem, liquid);
    }
    ~AsTheyLook() {
        for (const auto& [at, was] : was_) guest::wr<uint16_t>(at, was);
    }
    AsTheyLook(const AsTheyLook&) = delete;
    AsTheyLook& operator=(const AsTheyLook&) = delete;

private:
    void put(uint64_t at, uint16_t v) {
        if (!guest::ok(at, 2)) return;
        was_.emplace_back(at, guest::rd<uint16_t>(at));
        guest::wr<uint16_t>(at, v);
    }
    std::vector<std::pair<uint64_t, uint16_t>> was_;
};

// Asks for one player after the other, the acting one first, with that player as the game's own. The first who fits (slot), or -1.
template <class F>
int first_who(F&& fits) {
    const uint64_t pm = players::manager(g_base);
    if (!pm) return -1;
    const uint64_t at = pm + L::kManagerPlayer, own = guest::rd<uint64_t>(at);
    const int first = acting::current_slot();
    int who = -1;
    g_asking = true;
    for (unsigned i = 0; i < players::kSlots && who < 0; ++i) {
        const unsigned f = static_cast<unsigned>(first), slot = first < 0 ? i : !i ? f : i <= f ? i - 1 : i;
        const uint64_t body = g_arrived[slot] ? body_of(slot) : 0;
        if (!body) continue;
        guest::wr<uint64_t>(at, body);
        const AtOwnPlace place(slot, body);
        const bool yes = fits(slot);
        why::asked(slot, yes);
        if (yes) who = static_cast<int>(slot);
    }
    guest::wr<uint64_t>(at, own);
    g_asking = false;
    return who;
}

void set_owner(int slot, std::string how) {
    g_owner = slot;
    g_how = std::move(how);
}

// Notes who fits; a change to someone is logged and makes the story theirs.
void note(int& was, int who, const std::string& where) {
    if (was == who) return;
    was = who;
    if (who < 0) return;
    set_owner(who, where);
    NXLOG_I(kTag, "story: %s %s", actions::who_in(static_cast<unsigned>(who)).c_str(), where.c_str());
}

// A question asked now goes to the log with where everyone stands, the first time and once in a while.
constexpr uint64_t kTellAgainNs = 10'000'000'000;
bool tell(const std::string& question) {
    if (std::none_of(g_here.begin(), g_here.end(), [](const auto& here) { return here.load(); })) return false;
    const uint64_t now = qpc::now_ns();
    uint64_t& last = g_told[question];
    if (last && now - last < kTellAgainNs) return false;
    last = now;
    return true;
}

std::string at_text(uint64_t actor) {
    float p[4] = {};
    if (!actor || !guest::ok(actor + L::kPosition, sizeof p) || !guest::read(actor + L::kPosition, p, sizeof p)) return "(not here)";
    return "(" + std::to_string(static_cast<int>(p[0])) + " " + std::to_string(static_cast<int>(p[1])) + " " + std::to_string(static_cast<int>(p[2])) + ")";
}

void tell_answer(const std::string& question, int who, const std::string& seen) {
    NXLOG_I(kTag, "story: asked whether a player %s: %s;%s", question.c_str(), who < 0 ? "no" : actions::who_in(static_cast<unsigned>(who)).c_str(),
            seen.empty() ? " nobody has a body here" : seen.c_str());
}

std::string box_text(const Box& b) {
    std::string s = "(";
    for (size_t i = 0; i < b.size(); ++i) s += (i ? i == 3 ? " to " : " " : "") + std::to_string(b[i]);
    return s + ")";
}

// An axis with a negative bound is open.
bool inside(const Box& b, const Cell& p) {
    for (size_t i = 0; i < 3; ++i)
        if (b[i] >= 0 && b[i + 3] >= 0 && (p[i] < b[i] || p[i] >= b[i + 3])) return false;
    return true;
}

// The game compares the cell with the area right after this: it gets the cell of a player who is in it.
int on_area(::Ctx* c, uint64_t, void* user) {
    if (!g_base || g_asking) return 0;
    const AreaSite& s = *static_cast<const AreaSite*>(user);
    Box box;
    for (size_t i = 0; i < box.size(); ++i) box[i] = static_cast<int16_t>(c->x[s.box[i]]);
    const uint64_t out = guest::scratch(c) + 0x10;
    ++g_count[static_cast<size_t>(&s - kAreaSites.data())];
    const std::string question = std::string("stands in the ") + s.what + "'s area " + box_text(box);
    const bool telling = tell(question);
    std::string seen;
    Cell cell{};
    const int who = first_who([&](unsigned) {
        guest::wr(out, Cell{});
        const bool has = (guest::call(c, g_base + L::kPlayerCell, out, 0, 0, 0, 0, out - 0x10) & 1) != 0;
        cell = guest::rd<Cell>(out);
        if (telling) {
            const uint64_t body = guest::rd<uint64_t>(players::manager(g_base) + L::kManagerPlayer);
            seen += " one at " + at_text(body) + (has ? ", cell " + std::to_string(cell[0]) + " " + std::to_string(cell[1]) + " " + std::to_string(cell[2]) : ", which the game gives no cell");
        }
        return has && inside(box, cell);
    });
    if (telling) tell_answer(question, who, seen);
    note(g_area.try_emplace(box, -1).first->second, who, question);
    c->x[0] = who >= 0;
    if (who >= 0) guest::wr(c->x[s.base] + s.cell, cell);
    return 0;
}

int on_near(::Ctx* c, uint64_t, void*) {
    if (!g_base || g_asking) return 0;
    const uint32_t id = static_cast<uint32_t>(c->x[0]) & 0xffff;
    const float radius = c->v[0].f[0];
    ++g_count[2];
    const int within = static_cast<int>(radius);
    const std::string question = "stands within " + std::to_string(within) + " of creature " + std::to_string(id);
    const bool telling = tell(question);
    std::string seen;
    const int who = first_who([&](unsigned) {
        const bool close = (guest::call_nf<1, 1>(c, g_base + L::kPlayerNearCreature, {id}, {radius}) & 1) != 0;
        if (telling) seen += " one at " + at_text(guest::rd<uint64_t>(players::manager(g_base) + L::kManagerPlayer));
        return close;
    });
    if (telling) {
        const uint64_t creature = guest::call(c, g_base + L::kFirstResidentOf, players::manager(g_base), id);
        tell_answer(question, who, seen + ", the creature at " + at_text(creature));
    }
    note(g_near.try_emplace({id, within}, -1).first->second, who, question);
    c->x[0] = who >= 0;
    return 1;
}

// Legendary encounter box (0x7e2408): caller passes the server's own body cell. Run it for every arrived player; the game's
// own fired bit (+0x4da bit 2) ensures the encounter event (3946) queues once.
int on_legend_encounter(::Ctx* c, uint64_t, void*) {
    if (!g_base || g_asking || (c->x[1] & 0xff) != 0) return 0;
    const uint64_t obj = c->x[0], paused = c->x[1];
    if ((guest::rd<uint8_t>(obj + L::kLegendFiredOff) & L::kLegendFiredBit) != 0) return 0;
    const uint64_t out = guest::scratch(c) + 0x10;
    const int who = first_who([&](unsigned) {
        guest::wr(out, Cell{});
        if ((guest::call(c, g_base + L::kPlayerCell, out, 0, 0, 0, 0, out - 0x10) & 1) == 0) return false;
        guest::call_n<3>(c, g_base + L::kLegendEncounter, {obj, paused, out}, out - 0x10);
        return (guest::rd<uint8_t>(obj + L::kLegendFiredOff) & L::kLegendFiredBit) != 0;
    });
    if (who >= 0) {
        set_owner(who, "entered a legendary encounter");
        NXLOG_I(kTag, "story: %s entered a legendary encounter", actions::who_in(static_cast<unsigned>(who)).c_str());
    }
    return 1;
}

struct Ray {
    float eye[3]{}, dir[3]{};
    bool valid = false;
};
std::mutex g_ray_mu;
std::array<Ray, players::kSlots> g_rays{};
const Ray* g_question_ray = nullptr;   // game thread, only during this native question

// After the game subtracts eye from look-at, before it normalizes either vector.
void on_camera_vectors(::Ctx* c) {
    if (g_question_ray) {
        std::copy_n(g_question_ray->eye, 3, c->v[3].f);
        std::copy_n(g_question_ray->dir, 3, c->v[0].f);
    }
}

int on_whole(::Ctx* c, uint64_t, void* user) {
    if (!g_base || g_asking) return 0;
    const auto i = static_cast<size_t>(static_cast<const Whole*>(user) - kWholes.data());
    ++g_count[3];
    const uint64_t out = c->x[8];
    std::array<uint64_t, 9> args;
    std::copy_n(c->x, args.size(), args.begin());
    const bool camera = kWholes[i].at == L::kStoryCamera;
    const int actor = acting::current_slot();
    const int who = first_who([&](unsigned slot) {
        Ray ray;
        if (camera) {
            if (actor >= 0 && slot != static_cast<unsigned>(actor)) return false;
            {
                std::lock_guard<std::mutex> lk(g_ray_mu);
                ray = g_rays[slot];
            }
            if (!ray.valid) return false;
            g_question_ray = &ray;
        }
        guest::call_n<9>(c, g_base + kWholes[i].at, args);
        g_question_ray = nullptr;
        return guest::rd<uint32_t>(out) != 0;
    });
    if (camera && tell(kWholes[i].what))
        NXLOG_I(kTag, "story: camera question matched slot %d (-1 none), acting slot %d", who, actor);
    note(g_whole[i], who, kWholes[i].what);
    guest::wr<uint32_t>(out, who >= 0);
    return 1;
}

// The game's own function again for each player. True: answered here.
bool on_request_near(::Ctx* c, unsigned which) {
    if (!g_base || g_asking || which >= kRequestNears.size() || !kRequestNears[which].at) return false;
    if (std::none_of(g_arrived.begin(), g_arrived.end(), [](const auto& arrived) { return arrived.load(); })) return false;
    ++g_count[3];
    const Whole& q = kRequestNears[which];
    std::array<uint64_t, 4> args;
    std::copy_n(c->x, args.size(), args.begin());
    const bool telling = tell(q.what);
    std::string seen;
    int who = -1;
    unsigned asked = 0, fit = 0;
    first_who([&](unsigned slot) {
        const bool yes = (guest::call_n<4>(c, g_base + q.at, args) & 1) != 0;
        ++asked;
        if (yes && ++fit == 1) who = static_cast<int>(slot);
        if (telling) seen += " one at " + at_text(guest::rd<uint64_t>(players::manager(g_base) + L::kManagerPlayer)) + (yes ? " yes" : " no");
        return yes && which != kNearScene;   // the scene's question is put to everyone, see below
    });
    if (telling) tell_answer(q.what, who, seen);
    // A scene that asks for nobody's place is answered yes for everyone: that says nothing about whose it is.
    if (which == kNearScene && who >= 0 && (fit < asked || asked == 1)) {
        if (g_request_near[which] != who || g_owner != who)
            NXLOG_I(kTag, "story: %s %s", actions::who_in(static_cast<unsigned>(who)).c_str(), q.what);
        set_owner(who, q.what);
    }
    g_request_near[which] = who;
    c->x[0] = who >= 0;
    return true;
}

// The players' followers are on the game's lists of the members. Its own list holds what the story sent along: asked last, as it is.
int on_doing(::Ctx* c, uint64_t, void* user) {
    if (!g_base || g_asking) return 0;
    const Doing& d = *static_cast<const Doing*>(user);
    ++g_count[4];
    const uint64_t out = c->x[8];
    std::array<uint64_t, 9> args;
    std::copy_n(c->x, args.size(), args.begin());
    const uint32_t asked_for = guest::rd<uint32_t>(args[0] + 8);
    const auto holds = [&] {
        guest::call_n<9>(c, g_base + d.at, args);
        return guest::rd<uint32_t>(out) != 0;
    };
    const std::string question = std::string(d.what) + " " + std::to_string(asked_for);
    int who = first_who([&](unsigned slot) {
        const party::AsOwnList theirs(g_base, slot);
        const AsTheyLook look(slot, body_of(slot));
        return holds();
    });
    bool yes = who >= 0;
    if (!yes) {
        g_asking = true;
        yes = holds();
        g_asking = false;
        if (yes && d.cond == L::kCondFollowed) who = story_followers::player_of(c, static_cast<uint16_t>(asked_for));
    }
    if (tell(question)) {
        std::string extra = yes && who < 0 ? " a creature of the story does, without a player" : " asked every player here and the story's own list";
        if (d.cond == L::kCondLook) {
            extra += " (forms:";
            for (unsigned s = 0; s < players::kSlots; ++s) {
                if (!g_arrived[s]) continue;
                const proto::Anim a = entities::reported(s);
                extra += " s" + std::to_string(s) + "=" + std::to_string(a.form);
            }
            extra += ")";
        }
        tell_answer(question, who, extra);
    }
    note(g_doing.try_emplace({d.cond, asked_for}, -1).first->second, who, question);
    guest::wr<uint32_t>(out, yes);
    return 1;
}

// The escort check has the resident's leader but looks near the server's own player. Give it that leader's
// body instead. The next instruction already handles a missing body. The game tests the area and updates progress.
int on_escort_player(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    uint16_t leader = 0;
    guest::read(c->x[23] + L::kFollowLeader, leader);
    uint64_t body = 0;
    for (unsigned slot = 0; slot < players::kSlots; ++slot) {
        if (party::actor_of_member(slot) != leader) continue;
        if (g_arrived[slot]) body = body_of(slot);
        break;
    }
    if (tell("escort leader " + std::to_string(leader)))
        NXLOG_I(kTag, "story: escort checks leader 0x%x at %s (own player at %s)", leader, at_text(body).c_str(), at_text(c->x[20]).c_str());
    c->x[20] = body;
    return 0;
}

// Inline condition 0x889: whether the asked player holds any liquid (right before cmp w8, #kHandHolds).
int on_holding(::Ctx* c, uint64_t, void*) {
    if (!g_base || g_asking) return 0;
    ++g_count[4];
    const int who = first_who([&](unsigned slot) { return g_hand[slot].load() != 0; });
    const std::string question = "holds any liquid";
    if (tell(question)) tell_answer(question, who, " asked every player here");
    note(g_doing.try_emplace({L::kCondHolding, 0}, -1).first->second, who, question);
    c->x[8] = who >= 0 ? L::kHandHolds : 0;
    return 0;
}

// An action that is about a player: a scene, an item given to them, a hint they are to see. Its name for the log, nullptr for the others.
const char* needs_player(uint32_t action) {
    switch (action) {
        case L::kActCellWarp:
        case L::kActPointWarp: return "warp";
        case L::kActPush: return "push";
        case L::kActPlayScene: return "scene";
        case L::kActGiveItem: return "gift of item";
        case L::kActGiveLot: return "gift of reward lot";
        case L::kActTutorial: return "tutorial";
        case L::kActHint: return "hint";
        default: return nullptr;
    }
}

struct Ahead {
    const char* what = nullptr;   // nullptr: none
    uint32_t id = 0;
};
// The first such action among those the record has not run yet.
Ahead player_ahead(::Ctx* c, uint64_t run) {
    const int32_t at = guest::rd<int32_t>(run + L::kStoryRunAt), n = std::min(guest::rd<int32_t>(run + L::kStoryRunCount), 127);
    uint64_t action = guest::rd<uint64_t>(run + L::kStoryRunAction);
    for (int32_t i = std::max(at, 0); i < n && guest::ok(action, 8); ++i) {
        if (const char* what = needs_player(guest::rd<uint32_t>(action))) return {what, guest::rd<uint32_t>(action + 4)};
        const uint64_t next = guest::call(c, g_base + L::kStoryNextAction, 0, action);
        if (next == action) break;
        action = next;
    }
    return {};
}

// Whether the record waits before what is about a player. Nothing of what is left of it runs then.
bool waits(::Ctx* c, uint64_t rec) {
    std::string how;
    const bool stopping = scene_limits::is_stopping();
    if (!stopping && ported(Part::Talks) && owner(&how) >= 0) {
        if (std::exchange(g_held, 0) == rec) NXLOG_I(kTag, "story: record %u goes on, a player is here", guest::rd<uint32_t>(rec + L::kContentsRecId));
        return false;
    }
    if (g_held == rec) return true;
    const Ahead ahead = player_ahead(c, c->x[0]);
    if (!ahead.what) return false;
    const bool chooses = std::any_of(g_choosing.begin(), g_choosing.end(), [](const auto& it) { return it.load(); });
    g_held = rec;
    NXLOG_I(kTag, "story: record %u waits before its %s %u (%s)%s", guest::rd<uint32_t>(rec + L::kContentsRecId),
            ahead.what, ahead.id,
            stopping ? "the server is stopping" : !ported(Part::Talks) ? "talks and scenes are switched off in this version" : chooses ? "the only player here still chooses a look" : "nobody is here",
            guest::rd<uint64_t>(rec + L::kContentsRecProgress) ? "" : "; it has no place in the save: it starts from its condition after a restart");
    return true;
}

// A story record starts its actions. If it asked what a player does, its scenes are for the player who did it, else for the one who stood
// where it asked.
int on_record(::Ctx* c, uint64_t, void*) {
    const uint64_t rec = g_base ? guest::deref(c->x[0]) : 0;
    if (rec && guest::ok(rec, L::kContentsRecProgress + 8) && waits(c, rec)) {
        c->x[0] = 1;   // not finished, as when the game itself lets it wait
        return 1;
    }
    if (!rec || rec == g_record || !guest::ok(rec, L::kContentsRecCond + 8)) return 0;
    g_record = rec;
    const uint64_t cond = guest::rd<uint64_t>(rec + L::kContentsRecCond);
    std::array<uint32_t, 256> w{};
    if (!guest::read(cond, w.data(), 16)) return 0;
    const bool group = w[0] == L::kContentsCondAnd || w[0] == L::kContentsCondOr;
    const size_t n = group ? std::min<size_t>(w.size(), size_t{4} + w[3]) : 8;
    if (!guest::read(cond, w.data(), n * 4)) return 0;
    int who = -1;
    std::string how;
    for (size_t i = 0; i + 2 < n; ++i) {
        const auto doing = std::find_if(kDoings.begin(), kDoings.end(), [&](const Doing& d) { return d.at && d.cond == w[i]; });
        if (doing == kDoings.end() || w[i + 1] >= 2) continue;
        const auto it = g_doing.find({w[i], w[i + 2]});
        if (it == g_doing.end() || it->second < 0) continue;
        who = it->second;
        how = std::string(doing->what) + " " + std::to_string(w[i + 2]);
        break;
    }
    for (size_t i = 0; i + 3 < n && who < 0; ++i) {
        if (w[i] == L::kCondPlayerInArea && w[i + 1] < 2 && i + 8 <= n) {
            Box box;
            for (size_t k = 0; k < box.size(); ++k) box[k] = static_cast<int16_t>(w[i + 2 + k]);
            const auto it = g_area.find(box);
            if (it != g_area.end()) who = it->second;
            how = "stood in its area " + box_text(box);
        } else if (w[i] == L::kCondPlayerNear && w[i + 1] < 2) {
            const auto it = g_near.find({w[i + 2] & 0xffff, static_cast<int>(w[i + 3])});
            if (it != g_near.end()) who = it->second;
            how = "stood near creature " + std::to_string(w[i + 2]);
        }
    }
    if (who < 0) return 0;
    set_owner(who, how);
    NXLOG_I(kTag, "story: record %u runs for %s, who %s", guest::rd<uint32_t>(rec + L::kContentsRecId),
            actions::who_in(static_cast<unsigned>(who)).c_str(), how.c_str());
    return 0;
}

// Any thread: the game's updates of its creatures run side by side.
int on_thank_ready(::Ctx* c, uint64_t, void*) {
    static thread_local bool inside = false;
    static std::mutex mu;
    static std::set<uint32_t> told;
    if (inside || !g_base) return 0;
    const uint64_t part = c->x[0];
    inside = true;
    const uint64_t r = guest::call(c, g_base + L::kResidentThankReady, part);
    inside = false;
    if ((r & 1) && guest::ok(part + L::kResidentThankWho, 4)) {
        const uint32_t who = guest::rd<uint32_t>(part + L::kResidentThankWho);
        const std::lock_guard<std::mutex> lk(mu);
        if (told.insert(who).second) NXLOG_I(kTag, "story: resident %u wants to bring a thank-you gift", who);
    }
    c->x[0] = r;
    return 1;
}

}  // namespace

// For recomp/games/pkp/server_resident_player_300.py: the player nearest to `creature`, for the game's own one (`own`, the server's body).
// AI thread: reads only, and the player table only as the game's own code there does.
extern "C" uint64_t pkp_resident_player(uint64_t own, uint64_t creature) {
    if (!g_base || !own || bodies::slot0_seated() || !guest::ok(creature + L::kPosition, 12)) return own;
    float at[3], to[4];
    if (!guest::read(creature + L::kPosition, at, sizeof at)) return own;
    uint64_t best = own;
    unsigned best_slot = 0;
    float best_d2 = 0.f;
    for (unsigned slot = 1; slot < players::kSlots; ++slot) {
        const uint64_t body = g_arrived[slot] ? players::in_slot(g_base, slot) : 0;
        if (!body || !players::position(body, to)) continue;
        const float dx = to[0] - at[0], dy = to[1] - at[1], dz = to[2] - at[2], d2 = dx * dx + dy * dy + dz * dz;
        if (best != own && d2 >= best_d2) continue;
        best = body;
        best_slot = slot;
        best_d2 = d2;
    }
    if (best != own) {
        static std::atomic<unsigned> logged{0};
        if (logged.fetch_add(1, std::memory_order_relaxed) < 16)
            NXLOG_I(kTag, "story: resident AI picked slot %u (%.1f blocks away) instead of server body", best_slot,
                    std::sqrt(best_d2) / 100.f);
    }
    // Tangrowth walks around the Pokémon Center of Rocky Ridges and never arrives (#1601): where it is and whom it goes by.
    if (L::kResidentCharaField && guest::ok(creature + L::kResidentCharaField, 2) && guest::rd<uint16_t>(creature + L::kResidentCharaField) == 44) {
        static std::atomic<uint64_t> last_ns{0};
        uint64_t was = last_ns.load(std::memory_order_relaxed);
        const uint64_t now = qpc::now_ns();
        if (now - was >= 5'000'000'000ull && last_ns.compare_exchange_strong(was, now, std::memory_order_relaxed))
            NXLOG_I(kTag, "story: Tangrowth at %.0f %.0f %.0f goes by slot %u, %.0f away", at[0], at[1], at[2], best_slot, std::sqrt(best_d2));
    }
    return best;
}

void install(HookSet& hooks, uint64_t base) {
    stop();
    g_base = base;
    hooks.add_entry(base + L::kStoryRecordRun, &on_record);
    if (!ported(Part::Talks)) {   // no scene can be played: a queued one would keep the world from saving
        NXLOG_W(kTag, "story: talks are switched off: the story waits before every scene, hint and gift, also while a player is here");
        return;
    }
    for (const AreaSite& s : kAreaSites) hooks.add_mid(base + s.at, &on_area, const_cast<AreaSite*>(&s));
    for (const Whole& w : kWholes)   // the camera's question comes from the lift edit, not from a hook point
        if (w.at && w.at != L::kStoryCamera) hooks.add_entry(base + w.at, &on_whole, const_cast<Whole*>(&w));
    for (const Doing& d : kDoings)
        if (d.at && !hooks.add_entry(base + d.at, &on_doing, const_cast<Doing*>(&d)))
            NXLOG_E(kTag, "story: a hook point is missing: the story never notices when a player '%s'", d.what);
    if (L::kUniqueEscortPlayer && !hooks.add_mid(base + L::kUniqueEscortPlayer, &on_escort_player))
        NXLOG_E(kTag, "story: missing escort leader hook, escort requests may check the wrong player");
    if (L::kStoryHolding) hooks.add_mid(base + L::kStoryHolding, &on_holding);
    if (L::kLegendEncounter) hooks.add_entry(base + L::kLegendEncounter, &on_legend_encounter);
    if (L::kResidentThankReady) hooks.add_entry(base + L::kResidentThankReady, &on_thank_ready);
    hooks.add_entry(base + L::kPlayerNearCreature, &on_near);
    NXLOG_I(kTag, "story: up, its questions about the player are asked for every player");
}

void stop() {
    g_base = 0;
    g_asking = false;
    g_area.clear();
    g_near.clear();
    g_whole.fill(-1);
    g_request_near.fill(-1);
    {
        std::lock_guard<std::mutex> lk(g_ray_mu);
        g_rays = {};
    }
    g_doing.clear();
    g_told.clear();
    g_count.fill(0);
    g_record = 0;
    g_owner = -1;
    g_how.clear();
    g_held = 0;
}

void seat(unsigned slot, bool seated, bool in_world, bool choosing, double now_s) {
    if (slot >= players::kSlots) return;
    choosing = choosing && in_world;
    if (g_choosing[slot].exchange(choosing) != choosing)
        NXLOG_I(kTag, "story: slot %u %s", slot, choosing ? "still chooses its look: not here for the story yet"
                                              : in_world ? "has chosen its look: here for the story soon" : "left while it chose its look");
    const bool here = in_world && !choosing;
    if (!seated || choosing) g_arrived[slot] = false;
    else if (here) g_arrived[slot] = true;
    if (!here) g_since[slot] = 0;
    else if (g_since[slot] == 0) g_since[slot] = now_s;
    g_here[slot] = here && now_s - g_since[slot] >= kSettleSeconds;
    if (!here) {
        g_hand[slot] = 0;
        std::lock_guard<std::mutex> lk(g_ray_mu);
        g_rays[slot] = {};
    }
}

void camera(unsigned slot, const float eye[3], const float dir[3], bool present) {
    if (slot >= players::kSlots) return;
    Ray ray;
    ray.valid = present;
    for (unsigned i = 0; i < 3 && ray.valid; ++i) {
        ray.eye[i] = eye[i];
        ray.dir[i] = dir[i];
        ray.valid = std::isfinite(eye[i]) && std::isfinite(dir[i]);
    }
    std::lock_guard<std::mutex> lk(g_ray_mu);
    g_rays[slot] = ray;
}

void holds(unsigned slot, uint16_t item) {
    if (slot >= players::kSlots) return;
    if (item >= L::kCarriedItems) item = 0;   // no item's number
    if (const uint16_t was = g_hand[slot].exchange(item); was != item)
        NXLOG_I(kTag, "story: slot %u holds liquid item %u, before %u", slot, item, was);
}

void involved(unsigned slot, const char* how) { set_owner(static_cast<int>(slot), how); }

void for_everyone(const std::function<void(unsigned slot)>& f) {
    if (!g_base) return;
    first_who([&f](unsigned slot) {
        if (g_here[slot]) f(slot);
        return false;
    });
}

std::string asked() {
    return "for the story's areas " + std::to_string(g_count[0]) + ", the quests' areas " + std::to_string(g_count[1]) + ", near a creature " +
           std::to_string(g_count[2]) + ", what a player does " + std::to_string(g_count[4]) + ", the others " + std::to_string(g_count[3]);
}

bool here(unsigned slot) { return slot < players::kSlots && g_here[slot]; }

int starter(std::string* how) {
    if (!g_base || g_owner < 0 || !can_talk(static_cast<unsigned>(g_owner))) return -1;
    *how = g_how;
    return g_owner;
}

int owner(std::string* how) {
    if (!g_base) return -1;
    if (const int who = starter(how); who >= 0) return who;
    for (unsigned i = 0; i < players::kSlots; ++i)
        if (can_talk(i)) {
            *how = "is the first player here";
            return static_cast<int>(i);
        }
    return -1;
}

}  // namespace nxrt::games::pkp::world::server::story_players

// The game's test whether its player looks at a target (server_story_camera_300.py): the question itself, true when it was answered here, and
// the two places it takes the camera from.
namespace story_players = nxrt::games::pkp::world::server::story_players;
extern "C" bool pkp_story_camera(::Ctx* c) {
    static_assert(story_players::kWholes[0].at == nxrt::games::pkp::layout::kStoryCamera);
    return story_players::on_whole(c, 0, const_cast<story_players::Whole*>(&story_players::kWholes[0])) != 0;
}
// The three questions of the creature requests about the player's place (server_request_near_300.py); true when it was answered here.
extern "C" bool pkp_request_near(::Ctx* c, unsigned which) {
    return story_players::on_request_near(c, which);
}
extern "C" void pkp_story_camera_vectors(::Ctx* c) {
    story_players::on_camera_vectors(c);
}
