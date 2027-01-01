// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: menu actions the server runs for this player (pkp_terminal_menu.h).
#include "world/terminal/pkp_terminal_menu.h"

#include <array>
#include <mutex>
#include <utility>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/shared/pkp_world_container.h"
#include "world/shared/pkp_world_shop_log.h"
#include "world/terminal/pkp_terminal_input.h"
#include "world/terminal/pkp_terminal_tunnel.h"
#include "world/terminal/pkp_terminal_wall.h"

namespace nxrt::games::pkp::world::terminal::menu {
namespace {

namespace L = layout;
using proto::kTag;

struct Buy {
    uint32_t seq = 0;   // 0: none asked
    uint64_t since_ns = 0;
    uint32_t entry = 0, count = 0;
    bool again = false;   // it was given up once already
    bool done = false;    // given up, then the server's yes came
};
struct Claim {
    uint32_t seq = 0, id = 0;
    uint64_t since_ns = 0;
    bool late = false;   // said so in the log
};
uint64_t g_base = 0;
bool g_solo_only_said = false;   // game thread, as the next one
bool g_shop_open_said = false;
bool g_shop_visible = false;
Buy g_buy;
Buy g_late;   // the last buy the shop gave up at the deadline; the server may still do it
struct Stamp {
    uint32_t seq = 0;   // the pressed stamp whose answer the screen waits for. 0: none
    uint64_t since_ns = 0;
};
Stamp g_stamp;                 // game thread, as the next one
struct TakeOut {
    uint32_t seq = 0;   // the button of the Get Items page whose answer is awaited. 0: none
    uint64_t since_ns = 0;
    proto::TakeOut button{};
    uint32_t list = 0, screen_class = 0;
    uint64_t page = 0;
};
TakeOut g_take;                // game thread, as the next one
struct TakeResult {
    bool ready = false;   // the button that runs next takes it
    uint32_t result = 0, pieces = 0, cell = 0;
};
TakeResult g_taken;
uint64_t g_new_card_ns = 0;    // when a new card was asked for last
std::vector<Claim> g_claims;   // asked, no answer yet
std::mutex g_mu;
std::vector<proto::IntentAnswer> g_in;     // under g_mu
std::vector<proto::IntentAnswer> g_next;   // game thread: a record received just before an answer is applied by the frame after

double waited(uint64_t since_ns) { return static_cast<double>(qpc::now_ns() - since_ns) / 1e9; }

// The open screen of that class, or 0.
uint64_t open_screen(uint32_t screen_class) {
    const uint64_t ui = guest::deref(g_base + L::kUiOwner);
    if (!ui || !guest::ok(ui + L::kUiList, 16) || guest::rd<uint64_t>(ui + L::kUiCount) <= screen_class) return 0;
    const uint64_t holder = guest::deref(guest::deref(ui + L::kUiList) + screen_class * 8ull);
    const uint64_t open = guest::deref(holder);
    if (!open || !guest::ok(open, 16) || !guest::rd<uint64_t>(open + 8)) return 0;
    return guest::deref(guest::deref(open));
}

uint64_t shop_screen() { return open_screen(L::kShopUi); }

void release_shop(::Ctx* c, bool bought) {
    const uint64_t sp = guest::scratch(c);
    guest::wr<uint8_t>(sp + 0x80, bought ? 1 : 0);
    guest::call(c, g_base + L::kShopAnswer, sp + 0x80, 0, 0, 0, 0, sp);
    g_buy = {};
}

// kShopBuy(player, entry, count, as an order): its only caller off Cloud Island is the shop screen, which goes on at once with the result.
// With the wait set it stays where it is until kShopAnswer.
int on_buy(::Ctx* c, uint64_t, void*) {
    const uint32_t player = c->x[0] & 0xffu, entry = c->x[1] & 0xffffu, count = static_cast<uint32_t>(c->x[2]);
    const uint64_t screen = shop_screen();
    c->x[0] = 0;
    if (!tunnel::active() || !L::kShopAnswer || !screen || g_buy.seq) {
        NXLOG_W(kTag, "menu: buy of entry %u x%u not asked: %s", entry, count,
                !tunnel::active() ? "not in the world yet" : g_buy.seq ? "another buy waits for its answer" : "no open shop screen was found");
        return 1;
    }
    // Asking again for what the shop gave up could buy it twice.
    if (g_late.seq && g_late.entry == entry && g_late.count == count) {
        const Buy late = std::exchange(g_late, {});
        c->x[0] = 1;
        if (late.done) {   // a yes without a wait, as in solo
            NXLOG_I(kTag, "menu: buy %u of entry %u x%u is done already: the shop shows it, nothing more is asked", late.seq, entry, count);
            return 1;
        }
        g_buy = {late.seq, qpc::now_ns(), entry, count, true};
        guest::wr<uint8_t>(screen + L::kShopUiWaiting, 1);
        NXLOG_I(kTag, "menu: buy %u of entry %u x%u has no answer yet: the shop waits for that one again, nothing more is asked", late.seq, entry, count);
        return 1;
    }
    proto::Intent in;
    in.type = proto::IntentType::Buy;
    in.menu[0] = player;
    in.menu[1] = entry;
    in.menu[2] = count;
    g_buy = {input::queue_intent(in), qpc::now_ns(), entry, count};
    guest::wr<uint8_t>(screen + L::kShopUiWaiting, 1);
    NXLOG_I(kTag, "menu: buy %u of entry %u x%u asked of the server", g_buy.seq, entry, count);
    c->x[0] = 1;
    return 1;
}

// kShopSoloOnly(entry): only the shop's two list builders ask, to leave the entry out online. Every player here may buy it (the bag and
// ability point upgrades, habitat hints, recipes), so nothing is left out.
int on_solo_only(::Ctx* c, uint64_t, void*) {
    if (!g_solo_only_said) {
        g_solo_only_said = true;
        NXLOG_I(kTag, "menu: the shop also lists what the game keeps for solo play (first asked for entry %u)", static_cast<unsigned>(c->x[0] & 0xffffu));
    }
    c->x[0] = 0;
    return 1;
}

// kShopVisitorMay(entry): the PC menu's shop button. The game asks after it found goods to list, and only when it does not host.
int on_visitor_may(::Ctx* c, uint64_t, void*) {
    if (!tunnel::active()) return 0;
    if (!g_shop_open_said) {
        g_shop_open_said = true;
        NXLOG_I(kTag, "menu: the PC's shop is open to this player");
    }
    c->x[0] = 1;
    return 1;
}

// Challenge id's state in this game's copy of the world's records.
uint8_t claim_state(uint32_t id) {
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    return root ? guest::rd<uint8_t>(root + L::kSaveChallenges + id * L::kChallengeSize) : 0;
}

void set_claim_state(uint32_t id, uint8_t state) {
    wall::write_save(guest::deref(g_base + L::kSaveRoot), static_cast<uint32_t>(L::kSaveChallenges + id * L::kChallengeSize), &state, 1);
}

// kChallengeClaim(manager, id): its callers do not look at the result. They show the reward and draw the list again.
int on_claim(::Ctx* c, uint64_t, void*) {
    const uint32_t id = c->x[1] & 0xffffu;
    c->x[0] = 0;
    if (!id || id > L::kChallengeMax) return 1;
    const uint8_t state = claim_state(id);
    if (!tunnel::active() || state != L::kChallengeDone) {
        NXLOG_W(kTag, "menu: claim of challenge %u not asked: %s (state %u)", id, tunnel::active() ? "nothing to claim" : "not in the world yet", state);
        return 1;
    }
    proto::Intent in;
    in.type = proto::IntentType::Claim;
    in.menu[0] = id;
    g_claims.push_back({input::queue_intent(in), id, qpc::now_ns()});
    set_claim_state(id, L::kChallengeClaimed);   // the list the game draws next must not offer it again
    NXLOG_I(kTag, "menu: claim %u of challenge %u asked of the server", g_claims.back().seq, id);
    c->x[0] = 1;
    return 1;
}

uint32_t ask_stamp(proto::StampAction action, uint32_t place = 0) {
    std::array<uint8_t, L::kStampCurrentSize> card{};
    guest::read(guest::deref(g_base + L::kSaveRoot) + L::kStampCurrent, card.data(), card.size());
    proto::Intent in;
    in.type = proto::IntentType::Stamp;
    in.menu[0] = static_cast<uint32_t>(action);
    in.menu[1] = card[0] | card[1] << 8 | card[2] << 16 | uint32_t{card[3]} << 24;
    in.menu[2] = card[4];
    in.menu[3] = place;
    const uint32_t seq = input::queue_intent(in);
    NXLOG_I(kTag, "menu: stamp card: %s %u asked of the server, card here %u %u %u %u %u (place %u)",
            action == proto::StampAction::Press ? "a stamp" : action == proto::StampAction::Exchange ? "the exchange" : "a new card", seq, card[0], card[1],
            card[2], card[3], card[4], place);
    return seq;
}

void release_stamp(::Ctx* c, uint32_t result) {
    g_stamp = {};
    guest::call(c, g_base + L::kStampAnswer, result);
}

// kStampPress(rally, place): the screen shows that it waits before it calls this, and goes on when kStampAnswer was called.
int on_stamp(::Ctx* c, uint64_t, void*) {
    const uint32_t place = static_cast<uint32_t>(c->x[1]);
    if (tunnel::active() && !g_stamp.seq) g_stamp = {ask_stamp(proto::StampAction::Press, place), qpc::now_ns()};
    else if (!g_stamp.seq) release_stamp(c, L::kStampFailed);
    return 1;
}

// kStampExchangeSum(rally): only the screen's exchange asks, once, right before it hands out the coins and starts a new card.
int on_exchange(::Ctx*, uint64_t, void*) {
    if (tunnel::active()) ask_stamp(proto::StampAction::Exchange);
    return 0;
}

// A card that can neither be filled nor exchanged is replaced when someone opens the stamp screen. The dates it then shows come from the
// server, so it is asked for as early as the PC's top page.
void ask_new_card() {
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    if (!tunnel::active() || !root || guest::rd<uint8_t>(root + L::kStampFlags) & L::kStampWeeks) return;
    if (g_new_card_ns && waited(g_new_card_ns) < kAnswerSeconds) return;
    g_new_card_ns = qpc::now_ns();
    ask_stamp(proto::StampAction::NewCard);
}

int on_top_page(::Ctx*, uint64_t, void*) {
    ask_new_card();
    return 0;
}

int on_new_card(::Ctx*, uint64_t, void*) {   // after an exchange the server has done it already
    ask_new_card();
    return 1;
}

// The page the pressed button belongs to is still open, shows the same list and lets the player choose.
bool take_page_idle(const TakeOut& t) {
    return open_screen(t.screen_class) == t.page && guest::rd<uint32_t>(t.page + L::kGetItemsState) == 0 &&
           guest::rd<uint32_t>(t.page + L::kGetItemsList) == t.list;
}

void press_again(::Ctx* c, const TakeOut& t, proto::TakeOut button, const TakeResult& r) {
    g_taken = r;
    guest::call(c, g_base + L::kGetItemsButtons[static_cast<size_t>(button)], t.page);
}

// The bag and the list on the server are here already: the answer waits for them.
void answer_take_out(::Ctx* c, const proto::IntentAnswer& a) {
    const TakeOut t = std::exchange(g_take, {});
    const bool idle = take_page_idle(t);
    NXLOG_I(kTag, "menu: get items: button %u of list %u (%u) %s after %.2f s, result %u, %u pieces%s: %s", static_cast<unsigned>(t.button), t.list, a.seq,
            a.ok ? "done" : "refused", waited(t.since_ns), a.value & 0xffu, a.value >> 16, idle ? "" : ", the page is busy or shows another list",
            a.why.c_str());
    if (!idle) return;
    if (a.ok) press_again(c, t, t.button, {true, a.value & 0xffu, a.value >> 16, a.value >> 8 & 0xffu});
    // Result 0 of the stack button says nothing and draws the list again. Also for a held button that let its first run pass.
    if (!a.ok || g_taken.ready) press_again(c, t, proto::TakeOut::Stack, {true, 0, 0, 0});
    g_taken = {};
}

// The answer to a buy the shop gave up. The item is in the bag then and the shop shows nothing. The yes is kept while the shop stays open
// for that entry: a player who saw nothing asks for the same again (on_buy).
void late_buy(const proto::IntentAnswer& a) {
    NXLOG_W(kTag, "menu: buy %u of entry %u x%u %s %.2f s after it was last waited for, the shop had given it up: %s", a.seq, g_late.entry, g_late.count,
            a.ok ? "DONE, the item came without a word" : "refused", waited(g_late.since_ns), a.why.c_str());
    g_late.done = a.ok;
    if (!a.ok) g_late = {};
}

void forget_late_buy() {
    if (!g_late.done) return;
    const uint64_t screen = shop_screen();
    if (screen && guest::rd<uint16_t>(screen + L::kShopUiEntry) == g_late.entry) return;
    NXLOG_I(kTag, "menu: the shop left entry %u: the next buy of it is a new one", g_late.entry);
    g_late = {};
}

void apply(::Ctx* c, const proto::IntentAnswer& a) {
    for (auto it = g_claims.begin(); it != g_claims.end(); ++it) {
        if (a.type != proto::IntentType::Claim || a.seq != it->seq) continue;
        // Without a state from the server the challenge is open to claim again.
        const uint8_t state = a.value ? static_cast<uint8_t>(a.value) : L::kChallengeDone, here = claim_state(it->id);
        NXLOG_I(kTag, "menu: claim %u of challenge %u %s after %.2f s: %s (state here %u, on the server %u)", a.seq, it->id, a.ok ? "done" : "refused",
                waited(it->since_ns), a.why.c_str(), here, a.value);
        if (here != state) set_claim_state(it->id, state);
        g_claims.erase(it);
        return;
    }
    if (a.type == proto::IntentType::Buy && a.seq == g_buy.seq) {
        NXLOG_I(kTag, "menu: buy %u %s after %.2f s: %s", a.seq, a.ok ? "done" : "refused", waited(g_buy.since_ns), a.why.c_str());
        return release_shop(c, a.ok);
    }
    if (a.type == proto::IntentType::Buy && a.seq == g_late.seq) return late_buy(a);
    if (a.type == proto::IntentType::TakeOut && a.seq == g_take.seq) return answer_take_out(c, a);
    if (a.type == proto::IntentType::RotomCd) {
        NXLOG_I(kTag, "menu: rotom-cd %u %s: %s", a.seq, a.ok ? "done" : "refused", a.why.c_str());
        return;
    }
    if (a.type == proto::IntentType::StageClear) {
        NXLOG_I(kTag, "menu: stage-clear %u %s: %s", a.seq, a.ok ? "done" : "refused", a.why.c_str());
        return;
    }
    if (a.type == proto::IntentType::Stamp) {
        const bool pressed = g_stamp.seq && a.seq == g_stamp.seq;
        NXLOG_I(kTag, "menu: stamp card: %u %s%s: %s", a.seq, a.ok ? "done" : "refused", pressed ? "" : " (no screen waits for it)", a.why.c_str());
        if (pressed) release_stamp(c, a.ok ? 0 : a.value > 1 ? a.value : L::kStampFailed);   // 1, a full card, would show as stamped
        return;
    }
    NXLOG_W(kTag, "menu: an answer to %s %u nobody waits for any more (%s): %s", proto::intent_name(a.type), a.seq, a.ok ? "done" : "refused",
            a.why.c_str());
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    hooks.add_entry(base + L::kShopBuy, &on_buy);
    hooks.add_entry(base + L::kChallengeClaim, &on_claim);
    if (L::kShopSoloOnly) hooks.add_entry(base + L::kShopSoloOnly, &on_solo_only);
    if (L::kShopVisitorMay) hooks.add_entry(base + L::kShopVisitorMay, &on_visitor_may);
    if (L::kStampPress) {
        hooks.add_entry(base + L::kStampPress, &on_stamp);
        hooks.add_entry(base + L::kStampExchangeSum, &on_exchange);
        hooks.add_entry(base + L::kPcTopPopups, &on_top_page);
    }
    hooks.add_entry(base + L::kStampNewCard, &on_new_card);
}

void on_answer(proto::IntentAnswer a) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_in.push_back(std::move(a));
}

void game_frame(::Ctx* c, bool stage_up) {
    std::vector<proto::IntentAnswer> now = std::move(g_next);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_next = std::move(g_in);
        g_in.clear();
    }
    for (const proto::IntentAnswer& a : now) apply(c, a);
    forget_late_buy();
    const bool visible = stage_up && open_screen(L::kClassShop);
    if (visible && !g_shop_visible) {
        const uint64_t root = guest::deref(g_base + L::kSaveRoot);
        shop_log::Lineup shop;
        uint32_t day = 0;
        if (shop.read(g_base, root) && guest::read(root + L::kElapsedDays, day)) {
            // The game's own question for the list, asked once per opening: a listed entry it leaves out is lost on this side.
            uint32_t shown = 0;
            for (size_t i = 0; i < shop.entries.size(); ++i) {
                const uint16_t entry = shop.entries[i];
                if (entry && entry <= L::kShopEntryMax && guest::call_n<2>(c, g_base + L::kShopRowShown, {entry, 0}) & 1) shown |= 1u << i;
            }
            char t[32];
            std::snprintf(t, sizeof t, " shown mask 0x%x", shown);
            shop.log("visitor", day, t);
        }
    }
    g_shop_visible = visible;
    for (Claim& p : g_claims) {   // a late answer still counts: it carries the state on the server
        if (p.late || waited(p.since_ns) <= kAnswerSeconds) continue;
        p.late = true;
        set_claim_state(p.id, L::kChallengeDone);
        NXLOG_W(kTag, "menu: claim %u of challenge %u has no answer from the server after %.1f s: it can be claimed again here", p.seq, p.id,
                waited(p.since_ns));
    }
    if (g_buy.seq && (!stage_up || waited(g_buy.since_ns) > kAnswerSeconds)) {
        NXLOG_W(kTag, "menu: buy %u of entry %u x%u has no answer from the server after %.1f s (%s): the shop goes on as after a failed buy", g_buy.seq,
                g_buy.entry, g_buy.count, waited(g_buy.since_ns), stage_up ? "deadline" : "the area is gone");
        if (stage_up && !g_buy.again) g_late = g_buy;   // the same buy again waits for this answer once more, then it is asked anew
        release_shop(c, false);
    }
    if (g_stamp.seq && (!stage_up || waited(g_stamp.since_ns) > kAnswerSeconds)) {
        NXLOG_W(kTag, "menu: stamp %u has no answer from the server after %.1f s (%s): the screen goes on as after a failed one", g_stamp.seq,
                waited(g_stamp.since_ns), stage_up ? "deadline" : "the area is gone");
        release_stamp(c, L::kStampFailed);
    }
    if (g_take.seq) {
        const bool open = stage_up && open_screen(g_take.screen_class) == g_take.page;
        if (open && waited(g_take.since_ns) <= kAnswerSeconds) return;
        NXLOG_W(kTag, "menu: get items: button %u of list %u (%u) is forgotten after %.1f s without an answer (%s): the server may still do it",
                static_cast<unsigned>(g_take.button), g_take.list, g_take.seq, waited(g_take.since_ns), open ? "deadline" : "the page was closed");
        g_take = {};
    }
}

void stop() {
    g_take = {};
    g_taken = {};
    g_buy = {};
    g_late = {};
    g_shop_open_said = false;
    g_shop_visible = false;
    g_stamp = {};
    g_new_card_ns = 0;
    g_claims.clear();
    g_next.clear();
    std::lock_guard<std::mutex> lk(g_mu);
    g_in.clear();
}

bool take_out(::Ctx* c, proto::TakeOut button) {
    const bool all = button == proto::TakeOut::All, stack = button == proto::TakeOut::Stack;
    const uint64_t page = c->x[19], ui = guest::deref(g_base + L::kUiOwner);
    const uint32_t list = static_cast<uint32_t>(c->x[1]), index = all ? 0 : static_cast<uint32_t>(c->x[2]);
    container::Slice box;
    const bool readable = list < std::size(L::kGetItemsBox) && container::world_slice(c, g_base, L::kGetItemsBox[list], 0, false, &box);
    if (!all && readable && !g_taken.ready && !g_take.seq) {
        // Another player took something since the page was drawn: the place may hold another thing now. This press only draws the list again.
        const uint32_t drawn = guest::rd<uint32_t>(page + L::kGetItemsDrawn);
        if (container::filled(box, drawn).item || (drawn && !container::filled(box, drawn - 1).item)) {
            NXLOG_I(kTag, "menu: get items: button %u of list %u, place %u draws the list again: it no longer has the %u things shown",
                    static_cast<unsigned>(button), list, index, drawn);
            g_taken = {true, 0, 0, stack ? 0 : guest::rd<uint32_t>(c->x[4])};
        }
    }
    if (g_taken.ready) {
        const uint64_t out = c->x[all ? 2 : stack ? 3 : 5];
        guest::wr<uint32_t>(out, g_taken.result);
        if (!all) guest::wr<uint32_t>(out + 4, g_taken.pieces);
        if (!all && !stack) guest::wr<uint32_t>(c->x[4], g_taken.cell);
        g_taken = {};
        return true;
    }
    if (g_take.seq) return false;
    const uint32_t classes = ui ? static_cast<uint32_t>(guest::rd<uint64_t>(ui + L::kUiCount)) : 0;
    uint32_t screen_class = 0;
    while (screen_class < classes && open_screen(screen_class) != page) ++screen_class;
    const proto::BagSlot there = readable ? container::filled(box, index) : proto::BagSlot{};
    if (!tunnel::active() || screen_class == classes || (!all && !there.item)) {
        NXLOG_W(kTag, "menu: get items: button %u of list %u, place %u not asked: %s", static_cast<unsigned>(button), list, index,
                !tunnel::active() ? "not in the world yet" : screen_class == classes ? "its page was not found" : "nothing is there");
        return false;
    }
    proto::Intent in;
    in.type = proto::IntentType::TakeOut;
    in.menu[0] = static_cast<uint32_t>(button) | list << 8;
    in.menu[1] = index;
    in.menu[2] = all || stack ? 0 : guest::rd<uint32_t>(c->x[4]);
    in.menu[3] = all ? 0 : there.item;
    g_take = {input::queue_intent(in), qpc::now_ns(), button, list, screen_class, page};
    NXLOG_I(kTag, "menu: get items: button %u of list %u, place %u (item word 0x%x x%u) asked of the server (%u, page class 0x%x)",
            static_cast<unsigned>(button), list, index, there.item, there.count, g_take.seq, screen_class);
    return false;
}

bool rotom_cd(const ::Ctx* c, uint32_t op) {
    if (!tunnel::active() || op < 1 || op > 2) return false;
    const uint64_t part = c->x[0];
    const uint32_t slot = static_cast<uint32_t>(c->x[1]) & 0xffu;
    if (!part || !guest::ok(part, 16) || slot >= 4) return false;
    const uint16_t actor_id = guest::rd<uint16_t>(part + 8);
    if (!actor_id) return false;
    uint32_t payload = 0;
    if (op == 1) {
        const uint64_t src = c->x[2];
        if (!src || !guest::ok(src, 4)) return false;
        payload = guest::rd<uint32_t>(src);
    } else if (op == 2) {
        payload = (static_cast<uint32_t>(c->x[2]) & 0xffffu) | ((static_cast<uint32_t>(c->x[3]) & 1u) << 16);
    }
    proto::Intent in;
    in.type = proto::IntentType::RotomCd;
    in.menu[0] = op | (slot << 8) | (uint32_t{actor_id} << 16);
    in.menu[1] = payload;
    const uint32_t seq = input::queue_intent(in);
    NXLOG_I(kTag, "menu: rotom-cd %u asked of the server (op=%u actor=0x%x slot=%u payload=0x%x)", seq, op, actor_id, slot, payload);
    return true;
}

bool stage_clear(uint64_t obj) {
    if (!tunnel::active() || !obj || !guest::ok(obj + L::kStageClearFlags, 2)) return false;
    const uint16_t flags = guest::rd<uint16_t>(obj + L::kStageClearFlags);
    if ((flags & 0x60u) != 0x20u) return true;   // nothing to clear yet; skip native body on client
    const int16_t x = guest::rd<int16_t>(obj + L::kStageCell);
    const int16_t y = guest::rd<int16_t>(obj + L::kStageCell + 2);
    const int16_t z = guest::rd<int16_t>(obj + L::kStageCell + 4);
    guest::wr<uint16_t>(obj + L::kStageClearFlags, static_cast<uint16_t>(flags | 0x40u));
    proto::Intent in;
    in.type = proto::IntentType::StageClear;
    in.menu[0] = static_cast<uint32_t>(int32_t{x});
    in.menu[1] = static_cast<uint32_t>(int32_t{y});
    in.menu[2] = static_cast<uint32_t>(int32_t{z});
    const uint32_t seq = input::queue_intent(in);
    NXLOG_I(kTag, "menu: stage-clear %u asked of the server at (%d,%d,%d)", seq, int(x), int(y), int(z));
    return true;
}

}  // namespace nxrt::games::pkp::world::terminal::menu

extern "C" bool pkp_take_out(Ctx* c, uint32_t button) {
    return nxrt::games::pkp::world::terminal::menu::take_out(c, static_cast<nxrt::games::pkp::world::proto::TakeOut>(button));
}

extern "C" bool pkp_client_rotom_cd(const Ctx* c, uint32_t op) {
    return nxrt::games::pkp::world::terminal::menu::rotom_cd(c, op);
}

extern "C" bool pkp_client_stage_clear(Ctx*, uint64_t obj) {
    return nxrt::games::pkp::world::terminal::menu::stage_clear(obj);
}
