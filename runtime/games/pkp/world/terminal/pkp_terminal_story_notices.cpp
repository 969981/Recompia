// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: this player's notices to the story (pkp_terminal_story_notices.h).
#include "world/terminal/pkp_terminal_story_notices.h"

#include <algorithm>
#include <array>
#include <optional>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_town.h"
#include "world/terminal/pkp_terminal_input.h"
#include "world/terminal/pkp_terminal_tunnel.h"

namespace nxrt::games::pkp::world::terminal::story_notices {
namespace {

namespace L = layout;
using proto::StoryNoticeKind;

constexpr uint64_t kSamePageNs = 2'000'000'000;
constexpr uint64_t kSameHitNs = 500'000'000;   // a jet hits the same creature with every frame

void dropped(unsigned kind, const char* reason) {
    static thread_local unsigned count[256]{};
    const unsigned n = ++count[kind & 255];
    if (n <= 3 || !(n & (n - 1)))
        NXLOG_W(proto::kTag, "story capture drop kind=%u reason=%s count=%u", kind, reason, n);
}

void send(proto::Intent in, StoryNoticeKind kind, const char* what) {
    in.type = proto::IntentType::StoryNotice;
    in.menu[0] = static_cast<uint32_t>(kind);
    const uint32_t seq = input::queue_intent(in);
    NXLOG_I(proto::kTag, "story trace seq=%u capture %s kind=%u args=%u,%u,%u", seq, what, in.menu[0], in.menu[1], in.menu[2], in.menu[3]);
}

uint32_t word(int16_t x, int16_t y, int16_t z) {
    return (static_cast<uint32_t>(x) & 0xfff) | (static_cast<uint32_t>(y) & 0xff) << 12 | (static_cast<uint32_t>(z) & 0xfff) << 20;
}

// The game tells of everything an ability touches, each time it touches it: a held jet the same few things many times a second.
bool told_just_now(uint32_t move, uint32_t what, uint32_t id) {
    struct Hit {
        uint32_t move = 0, what = 0, id = 0;
        uint64_t ns = 0;
    };
    static std::array<Hit, 32> hits{};
    const uint64_t now = qpc::now_ns();
    const auto known = std::ranges::find_if(hits, [&](const Hit& h) { return h.ns && h.move == move && h.what == what && h.id == id; });
    if (known != hits.end() && now - known->ns < kSameHitNs) return true;
    Hit& place = known != hits.end() ? *known : *std::ranges::min_element(hits, {}, &Hit::ns);
    place = {move, what, id, now};
    return false;
}

Use g_use;
thread_local std::optional<uint32_t> g_grant;   // the cell of the object whose Grant this thread is in
thread_local uint16_t g_hitter = 0;   // the actor id of who hit the cell this thread is at (cell_hit); hits come on several threads

// The actor behind an attacker, the player for a player's hit.
uint64_t actor_of(::Ctx* c, uint64_t attacker) {
    const uint64_t vt = attacker ? guest::deref(attacker) : 0, fn = vt ? guest::deref(vt + L::kActorOfAttacker) : 0;
    return fn ? guest::call(c, fn, attacker) : 0;
}

uint64_t cell_hitter(::Ctx* c, uint64_t base) {
    const uint64_t pm = players::manager(base);
    if (!pm || !g_hitter) return 0;
    const uint64_t sp = guest::scratch(c, 0x40);
    guest::wr<uint16_t>(sp, g_hitter);
    return actor_of(c, guest::call(c, base + L::kActorFind, pm, sp, 0, 0, 0, sp));
}

// An ability touched an object or a block. On a creature the notice is cut before it comes here (hit).
void touched(::Ctx* c, uint64_t base, uint64_t story) {
    if (!guest::ok(story + L::kAbilityHitBlock, L::kAbilityHitMove + 1 - L::kAbilityHitBlock) || guest::rd<uint16_t>(story + L::kAbilityHitCreature))
        return dropped(unsigned(StoryNoticeKind::AbilityHit), "unreadable hit or handled by creature hook");
    const uint16_t object = guest::rd<uint16_t>(story + L::kAbilityHitObject);
    proto::Intent in;
    in.menu[1] = guest::rd<uint8_t>(story + L::kAbilityHitMove);
    in.menu[2] = object ? proto::kHitObject : proto::kHitBlock;
    in.menu[3] = object ? object : guest::rd<uint16_t>(story + L::kAbilityHitBlock);
    const uint64_t own = players::in_slot(base, 0);
    const uint64_t hitter = cell_hitter(c, base);
    if (hitter && own && hitter != own) {   // the game posts another player's hit as this player's: it is for their game to tell
        static uint32_t count = 0;
        if (const uint32_t n = ++count; n <= 20 || n % 200 == 0)
            NXLOG_I(proto::kTag, "story notice: hit %s %u, not by this player (actor %u, own %u), not sent, number %u", object ? "object" : "block",
                    in.menu[3], unsigned(g_hitter), unsigned(guest::rd<uint16_t>(own + L::kPlayerActorId)), n);
        return;
    }
    if (!hitter || !own) {   // unknown hitter: send as before so no own hit is ever lost, and log it
        static uint32_t count = 0;
        if (const uint32_t n = ++count; n <= 20 || n % 200 == 0)
            NXLOG_I(proto::kTag, "story notice: hit %s %u, hitter unknown (actor %u, own %u), sent as before, number %u", object ? "object" : "block",
                    in.menu[3], unsigned(g_hitter), own ? unsigned(guest::rd<uint16_t>(own + L::kPlayerActorId)) : 0u, n);
    }
    // Log when the ability of the player's last cast differs from the ability currently selected, without replacing the game's own number.
    const uint8_t used = own && guest::ok(own + L::kPlayerAbilityUsed, 1) ? guest::rd<uint8_t>(own + L::kPlayerAbilityUsed) : 0;
    if (used && used <= L::kLastMove && used != in.menu[1]) {
        static uint32_t count = 0;
        if (const uint32_t n = ++count; n <= 20 || n % 200 == 0)
            NXLOG_I(proto::kTag, "story notice: hit %s %u with the used move %u, selected is %u, number %u", object ? "object" : "block", in.menu[3],
                    unsigned(used), in.menu[1], n);
    }
    if (told_just_now(in.menu[1], in.menu[2], in.menu[3])) return dropped(static_cast<unsigned>(StoryNoticeKind::AbilityHit), "repeat");
    send(in, StoryNoticeKind::AbilityHit, object ? "hit an object with an ability" : "hit a block with an ability");
}

}  // namespace

void cell_hit(const ::Ctx* c) { g_hitter = guest::ok(c->x[1], 2) ? guest::rd<uint16_t>(c->x[1]) : 0; }

Use last_use() { return g_use; }

void forward(::Ctx* c, uint64_t base) {
    const uint64_t story = c->x[0], list = c->x[1] - story;
    uint32_t kind = 0;
    if (!tunnel::active()) return dropped(0, "inactive tunnel");
    if (!guest::read(story + L::kContentsNoticeKind, kind)) return dropped(0, "unreadable kind");
    if (kind == static_cast<uint32_t>(StoryNoticeKind::Used) && guest::ok(story + L::kUsedNoticeObject, 8)) {
        // One use posts to two lists, one of them with the way it was used. Each has its own function, so each is sent.
        proto::Intent in;
        in.menu[1] = guest::rd<uint16_t>(story + L::kUsedNoticeGroup);
        in.menu[2] = guest::rd<uint16_t>(story + L::kUsedNoticeObject);
        in.menu[3] = list == L::kContentsUsedModeList ? guest::rd<uint32_t>(story + L::kUsedNoticeMode) : 0;
        send(in, StoryNoticeKind::Used, "used an object");
        g_use = {qpc::now_ns(), L::kWinNumbers ? guest::rd<int32_t>(base + L::kWinNumbers) : 0};
    } else if (kind == static_cast<uint32_t>(StoryNoticeKind::Placed) && guest::ok(story + L::kPlacedNoticeCell, 6)) {   // a block
        const uint64_t cell = story + L::kPlacedNoticeCell;
        proto::Intent in;
        in.menu[1] = guest::rd<uint16_t>(story + L::kPlacedNoticeBlock);
        in.menu[3] = word(guest::rd<int16_t>(cell), guest::rd<int16_t>(cell + 2), guest::rd<int16_t>(cell + 4));
        send(in, StoryNoticeKind::Placed, "placed a block");
    } else if (kind == static_cast<uint32_t>(StoryNoticeKind::PcPage) && guest::ok(story + L::kPcPageNoticePage, 1)) {
        // The page asks with every frame until the server takes the lesson off.
        static uint64_t last_ns = 0;
        const uint64_t now = qpc::now_ns();
        if (last_ns && now - last_ns < kSamePageNs) return dropped(static_cast<unsigned>(StoryNoticeKind::PcPage), "repeat");
        last_ns = now;
        proto::Intent in;
        in.menu[1] = guest::rd<uint8_t>(story + L::kPcPageNoticePage);
        send(in, StoryNoticeKind::PcPage, "opened the page of a lesson at the computer");
    } else if (kind == static_cast<uint32_t>(StoryNoticeKind::AbilityHit)) {
        touched(c, base, story);
    } else dropped(kind, "unlisted notice or unreadable arguments");
}

Grant::Grant(uint32_t cell) { g_grant = cell; }
Grant::~Grant() { g_grant.reset(); }

void in_grant(::Ctx* c, uint64_t base) {
    if (!g_grant) return dropped(0, "grant without local request");
    const uint64_t story = c->x[0];
    uint32_t kind = 0;
    const bool used = guest::read(story + L::kContentsNoticeKind, kind) && kind == static_cast<uint32_t>(StoryNoticeKind::Used) &&
                      guest::ok(story + L::kUsedNoticeObject, 8);
    NXLOG_I(proto::kTag, "story notice: kind %u (object %u of group %u) within the answer that gave the object at %08x: %s", kind,
            used ? unsigned(guest::rd<uint16_t>(story + L::kUsedNoticeObject)) : 0u, used ? unsigned(guest::rd<uint16_t>(story + L::kUsedNoticeGroup)) : 0u,
            *g_grant, used ? "this player's use, sent on" : "not sent");
    if (used) forward(c, base);
}

void in_grant(const char* what, uint32_t id) {
    if (!g_grant) return dropped(id, what);
    NXLOG_I(proto::kTag, "story notice: %s %u within the answer that gave the object at %08x: not sent", what, id, *g_grant);
}

void placed(const ::Ctx* c) {
    if (!tunnel::active()) return dropped(unsigned(StoryNoticeKind::Placed), "inactive tunnel");
    proto::Intent in;
    in.menu[1] = static_cast<uint16_t>(c->x[1]);
    in.menu[2] = 1 + static_cast<uint8_t>(c->x[5]);
    in.menu[3] = word(static_cast<int16_t>(c->x[2]), static_cast<int16_t>(c->x[3]), static_cast<int16_t>(c->x[4]));
    send(in, StoryNoticeKind::Placed, "placed an object");
}

void scene(::Ctx* c, uint64_t base) {
    if (!tunnel::active()) return dropped(unsigned(StoryNoticeKind::Scene), "inactive tunnel");
    const uint32_t scene = static_cast<uint32_t>(c->x[1]) & 0xffff, item = guest::ok(c->x[31] + 8, 2) ? guest::rd<uint16_t>(c->x[31] + 8) : 0;
    if (!L::player_scene(scene)) {
        dropped(scene, "unlisted scene");
        static uint32_t count = 0;
        if (const uint32_t n = ++count; n <= 40 || n % 50 == 0)
            NXLOG_I(proto::kTag, "story notice: this player's game queued scene %u (from +0x%llx; player %u, about %u, creature %u, item %u, callback %d): "
                    "not played here and not sent, number %u", scene, static_cast<unsigned long long>(c->x[30] - base), unsigned(c->x[0] & 0xff),
                    guest::ok(c->x[2], 2) ? unsigned(guest::rd<uint16_t>(c->x[2])) : 0u, unsigned(c->x[6] & 0xffff), item,
                    static_cast<int32_t>(c->x[3]), n);
        return;
    }
    proto::Intent in;
    in.menu[1] = scene, in.menu[2] = item;
    send(in, StoryNoticeKind::Scene, "a scene for this player");
}

void computer_pressed(uint64_t base) {
    if (!tunnel::active() || !town::is_new(base)) return;
    proto::Intent in;
    in.menu[1] = L::kTownFirstStart;
    send(in, StoryNoticeKind::Scene, "pressed the computer of a town without its introduction");
}

bool machine_pressed() {
    if (!tunnel::active()) return false;
    proto::Intent in;
    in.menu[1] = L::kMachineTalk;
    send(in, StoryNoticeKind::Scene, "pressed the machine behind the card reader's door");
    return true;
}

void learned(uint32_t move) {
    proto::Intent in;
    in.menu[1] = move;
    send(in, StoryNoticeKind::Learned, "a meal taught a move");
}

void hit(::Ctx* c, uint64_t base, uint32_t chara) {
    const auto move = static_cast<uint8_t>(c->x[4]), kind = static_cast<uint8_t>(c->x[6]);
    const uint64_t attacker = c->x[1], own = players::in_slot(base, 0);
    if (!tunnel::active() || !move || move > L::kLastMove || kind == L::kNoStoryHit || !attacker || !own)
        return dropped(unsigned(StoryNoticeKind::AbilityHit), !tunnel::active() ? "inactive tunnel" :
                       !attacker || !own ? "no actor" : "excluded move or hit");
    const uint64_t actor = actor_of(c, attacker);
    if (actor != own) {   // another player's hit shown here is for their game to tell
        static uint32_t count = 0;
        if (const uint32_t n = ++count; n <= 20 || n % 200 == 0)
            NXLOG_I(proto::kTag, "story notice: move %u hit creature %u, not by this player (actor %u, own %u), not sent, number %u", unsigned(move), chara,
                    actor && guest::ok(actor + L::kPlayerActorId, 2) ? guest::rd<uint16_t>(actor + L::kPlayerActorId) : 0u,
                    unsigned(guest::rd<uint16_t>(own + L::kPlayerActorId)), n);
        return;
    }
    static uint32_t last_move = 0, last_chara = 0;
    static uint64_t last_ns = 0;
    const uint64_t now = qpc::now_ns();
    if (move == last_move && chara == last_chara && now - last_ns < kSameHitNs) return dropped(static_cast<unsigned>(StoryNoticeKind::AbilityHit), "repeat");
    last_move = move, last_chara = chara, last_ns = now;
    proto::Intent in;
    in.menu[1] = move;
    in.menu[2] = static_cast<uint32_t>(c->x[7]) & 1;
    in.menu[3] = chara;
    send(in, StoryNoticeKind::AbilityHit, "hit a creature with an ability");
}

}  // namespace nxrt::games::pkp::world::terminal::story_notices
