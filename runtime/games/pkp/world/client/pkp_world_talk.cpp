// SPDX-License-Identifier: GPL-3.0-or-later
// World client: talks the server runs, shown here (pkp_world_talk.h).
#include "world/client/pkp_world_talk.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <optional>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/notices.h"
#include "world/client/pkp_world_talk_text.h"
#include "world/client/pkp_world_talk_ui.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::client::talk {
namespace {

using proto::kTag;
namespace L = layout;
constexpr const char* kNotice = "world-talk";
constexpr double kNoticeSeconds = 6.0;
constexpr uint64_t kScreen = 0;   // this PC's message window: slot 0

enum class Wait : uint8_t { None, Advance, Choice };

uint64_t g_base = 0;
// shared (g_mu)
std::mutex g_mu;
std::deque<proto::Present> g_in;
std::vector<proto::Intent> g_intents;
std::vector<proto::Answer> g_answers;
uint32_t g_seq = 0;
// game thread
std::deque<proto::Present> g_todo;
uint32_t g_talk = 0;                  // the talk of this player running on the server (0: none)
uint16_t g_chara = 0;
bool g_asking = false, g_queued = false;   // asked for (no Start yet); the server queued it
double g_ask_s = 0, g_blocked_s = 0;
Wait g_wait = Wait::None;
uint32_t g_wait_seq = 0;
bool g_wait_timed = false, g_seen_showing = false;
double g_wait_s = 0;
constexpr double kShowSeconds = 2.0;
uint64_t g_win_state = ~uint64_t{0};
uint64_t g_swallowed = 0, g_other_callers = 0, g_cues = 0, g_not_resident = 0;

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

uint64_t win(::Ctx* c, uint64_t fn, uint64_t a1 = 0, uint64_t sp = 0) { return guest::call(c, g_base + fn, kScreen, a1, 0, 0, 0, sp); }

void send_answer(proto::Answer a) {
    a.talk = g_talk;
    std::lock_guard<std::mutex> lk(g_mu);
    g_answers.push_back(std::move(a));
}

int on_talk_start(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    if (c->x[30] != g_base + L::kTalkStartFromPress) {
        if (++g_other_callers <= 5 || g_other_callers % 100 == 0)
            NXLOG_I(kTag, "talk: talk start from 0x%llx (not the A press; let through, %llu so far)", static_cast<unsigned long long>(c->x[30] - g_base),
                    static_cast<unsigned long long>(g_other_callers));
        return 0;
    }
    c->x[0] = 0;   // the press handler: no talk started here
    if (g_talk || g_asking) {
        if (++g_swallowed <= 5 || g_swallowed % 50 == 0)
            NXLOG_I(kTag, "talk: A press at a resident while talk %u %s: swallowed (%llu)", g_talk, g_asking ? "is asked for" : "runs",
                    static_cast<unsigned long long>(g_swallowed));
        return 1;
    }
    const uint16_t id = guest::ok(c->x[2], 2) ? guest::rd<uint16_t>(c->x[2]) : 0;
    const uint64_t actor = residents::actor_by_id(g_base, id);
    const uint32_t chara = residents::chara_of(g_base, actor);
    if (chara >= L::kCharaCount) {
        if (++g_not_resident <= 5 || g_not_resident % 50 == 0)
            NXLOG_I(kTag, "talk: A press at actor id 0x%x (lane %llu), not a resident: no talk (talks with other targets are a later phase; %llu)", id,
                    static_cast<unsigned long long>(c->x[1]), static_cast<unsigned long long>(g_not_resident));
        return 1;
    }
    proto::Intent in;
    in.type = proto::IntentType::Talk;
    in.chara = static_cast<uint16_t>(chara);
    in.actor = id;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        in.seq = kSeqBase | ++g_seq;
        g_intents.push_back(in);
    }
    g_asking = true;
    g_ask_s = now_s();
    g_chara = in.chara;
    NXLOG_I(kTag, "talk: A press at resident %u (actor 0x%llx id 0x%x, lane %llu): sent as talk intent %u, not started here", chara,
            static_cast<unsigned long long>(actor), id, static_cast<unsigned long long>(c->x[1]), in.seq);
    return 1;
}

// The press handler (layout kPressHandler, run every frame): what decides whether an A press reaches the talk start, logged when the
// talk target (flag, id) or the player's busy / state / camera gate changes, then the handler runs as it is.
uint64_t g_press_calls = 0, g_press_key = ~uint64_t{0};

int on_press(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    ++g_press_calls;
    const uint64_t comp = c->x[0], pl = c->x[1];
    if (!guest::ok(comp + L::kPressPopSlot, 4) || !guest::ok(pl + L::kPressMover, 8)) return 0;
    const uint64_t cams0 = guest::rd<uint64_t>(g_base + L::kLaneStates);
    const uint32_t pop = guest::rd<uint32_t>(comp + L::kPressPopSlot);
    const uint64_t key = uint64_t{guest::rd<uint8_t>(comp + L::kPressTalk)} | uint64_t{guest::rd<uint16_t>(comp + L::kPressTarget)} << 8 |
                         uint64_t{guest::rd<uint8_t>(pl + L::kPressBusy)} << 24 | uint64_t{guest::rd<uint32_t>(pl + L::kPressState) & 0xff} << 32 |
                         uint64_t{cams0 ? guest::rd<uint8_t>(cams0 + L::kPressCameraBusy) : 0xffu} << 40 | uint64_t{pop & 0xff} << 48;
    if (key == g_press_key) return 0;
    g_press_key = key;
    const uint64_t mover = guest::rd<uint64_t>(pl + L::kPressMover);
    float speed2 = -1;
    if (mover && guest::ok(mover + 0x48, 4)) {
        const float vx = guest::rd<float>(mover + 0x40), vz = guest::rd<float>(mover + 0x48);
        speed2 = vx * vx + vz * vz;
    }
    const uint64_t cams = guest::rd<uint64_t>(g_base + L::kLaneStates);
    const int cam_busy = cams ? guest::rd<uint8_t>(cams + L::kPressCameraBusy) : -1;
    const uint16_t target = guest::rd<uint16_t>(comp + L::kPressTarget);
    NXLOG_I(kTag, "talk: press handler (frame %llu): talk target %u (id 0x%x), pickup %u, carry %u, flags 0x33 %u 0x32 %u 0x4cf %u; player "
            "moving %.3f, busy %u, state %u, camera busy %d; population target slot 0x%x (the newcomer branch: a slot here means the "
            "game would play the appear, not a talk)", static_cast<unsigned long long>(g_press_calls), guest::rd<uint8_t>(comp + L::kPressTalk), target,
            guest::rd<uint8_t>(comp + L::kPressPickup), guest::rd<uint8_t>(comp + L::kPressCarry), guest::rd<uint8_t>(comp + 0x33),
            guest::rd<uint8_t>(comp + 0x32), guest::rd<uint8_t>(comp + 0x4cf), speed2, guest::rd<uint8_t>(pl + L::kPressBusy),
            guest::rd<uint32_t>(pl + L::kPressState), cam_busy, pop);
    return 0;
}

// The own player turned to the resident (heading = atan2(x, z)).
void face(::Ctx* c, uint16_t chara) {
    const uint64_t own = players::in_slot(g_base, 0), a = residents::actor_of(g_base, chara);
    float p[4] = {}, q[4] = {};
    if (!a || !players::position(own, p)) return;
    std::memcpy(q, reinterpret_cast<const void*>(a + L::kPosition), sizeof q);
    const float h = std::atan2(q[0] - p[0], q[2] - p[2]);
    players::set_heading(c, own, h);
    NXLOG_I(kTag, "talk: the own player turns to resident %u (heading %.2f, %.0f units away)", chara, h,
            std::sqrt((q[0] - p[0]) * (q[0] - p[0]) + (q[2] - p[2]) * (q[2] - p[2])));
}

// The server's message object into this stack's scratch, its args pointer pointed at the copy.
uint64_t put_message(::Ctx* c, const proto::Present& p, uint64_t* sp) {
    *sp = guest::scratch(c, 0x1800);
    const uint64_t m = *sp + 0x10;
    std::memset(reinterpret_cast<void*>(m), 0, proto::kMessageBytes);
    std::memcpy(reinterpret_cast<void*>(m), p.msg.data(), p.msg.size() < proto::kMessageBytes ? p.msg.size() : proto::kMessageBytes);
    const uint64_t off = guest::rd<uint64_t>(m + proto::kMessageArgsPtr);
    guest::wr<uint64_t>(m + proto::kMessageArgsPtr, off && off < proto::kMessageBytes ? m + off : 0);
    return m;
}

// True when applied (or given up); false: try again next frame.
bool apply_message(::Ctx* c, const proto::Present& p) {
    uint64_t sp = 0;
    const uint64_t m = put_message(c, p, &sp);
    const char* how = nullptr;
    uint64_t r = 0;
    if (p.mode == 2) {
        r = guest::call_nf<4, 1>(c, g_base + L::kWinOpenTimed, {kScreen, m, 1, 1}, {L::kWinTimedSeconds}, nullptr, sp);
        how = "timed window";
    } else if (p.mode == 0 && (win(c, L::kWinCanOpen, 0, sp) & 1)) {
        r = win(c, L::kWinOpen, m, sp);
        how = "new window";
    } else if (win(c, L::kWinCanNext, m, sp) & 1) {
        win(c, L::kWinNext, m, sp);
        how = "next text";
    } else if (p.mode == 1 && (win(c, L::kWinCanOpen, 0, sp) & 1)) {
        r = win(c, L::kWinOpen, m, sp);
        how = "new window (none was up for the next text)";
    }
    if (!how) return false;
    if (g_wait != Wait::None) NXLOG_I(kTag, "talk: message %u replaces the wait on %u (the server answered it itself)", p.seq, g_wait_seq);
    g_wait = Wait::Advance;
    g_wait_seq = p.seq;
    g_wait_timed = p.mode == 2;
    g_seen_showing = false;
    g_wait_s = now_s();
    NXLOG_I(kTag, "talk: talk %u message %u shown (%s, handle %llu): text kind 0x%x id 0x%x", p.talk, p.seq, how, static_cast<unsigned long long>(r),
            guest::rd<uint32_t>(m), guest::rd<uint16_t>(m + 8));
    return true;
}

bool apply_choices(::Ctx* c, const proto::Present& p) {
    const uint64_t sp = guest::scratch(c, 0x1800);
    const uint64_t list = sp + 0x10;
    std::memset(reinterpret_cast<void*>(list), 0, proto::kChoiceListBytes);
    guest::call(c, g_base + L::kChoiceListInit, list, 0, 0, 0, 0, sp);
    for (size_t i = 0; i < p.choice_ids.size(); ++i) {
        guest::wr<uint32_t>(list + i * proto::kChoiceEntry + proto::kChoiceKind, p.choice_kinds[i]);
        guest::wr<uint16_t>(list + i * proto::kChoiceEntry + proto::kChoiceId, p.choice_ids[i]);
        guest::wr<uint32_t>(list + L::kChoiceIds + 4 * i, p.choice_ids[i]);
    }
    std::memcpy(reinterpret_cast<void*>(list + proto::kChoiceTailAt), p.choice_tail, sizeof p.choice_tail);
    const uint64_t r = win(c, L::kWinChoices, list, sp);
    if (!(r & 1)) {
        NXLOG_W(kTag, "talk: talk %u choices %u: the own window refused the list (%zu entries); the server's deadline answers it", p.talk, p.seq,
                p.choice_ids.size());
        return true;
    }
    win(c, L::kWinChoiceArg, p.value, sp);
    g_wait = Wait::Choice;
    g_wait_seq = p.seq;
    g_wait_s = now_s();
    std::string ids;
    for (uint16_t id : p.choice_ids) {
        char b[16];
        std::snprintf(b, sizeof b, "%s0x%x", ids.empty() ? "" : ", ", id);
        ids += b;
    }
    NXLOG_I(kTag, "talk: talk %u choices %u shown: [%s], tail count %u cancel %u", p.talk, p.seq, ids.c_str(), p.choice_tail[0],
            p.choice_tail[4] | (p.choice_tail[5] << 8));
    return true;
}

void close_window(::Ctx* c, uint8_t mode, const char* why) {
    if (!(win(c, L::kWinUp) & 1)) return;
    if (mode == 1) win(c, L::kWinCloseStyle);
    else if (win(c, L::kWinUpClosable) & 1) win(c, L::kWinClose);
    else {
        NXLOG_I(kTag, "talk: the own window is up but says it cannot close (%s)", why);
        return;
    }
    NXLOG_I(kTag, "talk: the own window closed (%s)", why);
}

void end_talk(::Ctx* c, const proto::Present& p) {
    talk_ui::talk_ended(c, p.talk, "the talk ended");
    close_window(c, 0, "the talk ended");
    talk_text::clear("the talk ended");
    NXLOG_I(kTag, "talk: talk %u with resident %u over: %s (%llu cues)", p.talk, p.chara ? p.chara : g_chara, p.why.c_str(),
            static_cast<unsigned long long>(g_cues));
    if (p.why != "done") notices::post(kNotice, "Talk ended: " + p.why, kNoticeSeconds);
    g_talk = 0;
    g_asking = false;
    g_queued = false;
    g_wait = Wait::None;
    g_cues = 0;
}

// True when the front present is done with.
bool apply(::Ctx* c, const proto::Present& p) {
    if (p.flags & proto::kPresentWatcher) {
        if (p.type == proto::PresentType::Start) {
            NXLOG_I(kTag, "talk: player %u talks with resident %u nearby (talk %u, lane %u)", p.causer, p.chara, p.talk, p.lane);
            notices::post(kNotice, "Another player is talking with someone nearby", kNoticeSeconds);
        } else NXLOG_D(kTag, "talk: watcher present %s of talk %u", proto::present_name(p.type), p.talk);
        return true;
    }
    switch (p.type) {
        case proto::PresentType::Start:
            g_talk = p.talk;
            g_asking = false;
            g_queued = false;
            g_chara = p.chara;
            NXLOG_I(kTag, "talk: talk %u with resident %u started on the server (lane %u), %.2f s after the press", p.talk, p.chara, p.lane,
                    now_s() - g_ask_s);
            face(c, p.chara);
            return true;
        case proto::PresentType::Queued:
            NXLOG_I(kTag, "talk: talk %u waits on the server: place %u (%s)", p.talk, p.value, p.why.c_str());
            notices::post(kNotice, "Waiting to talk: " + p.why, kNoticeSeconds);
            g_ask_s = now_s();   // the server holds it now (its own deadline; kQueuedSeconds here)
            g_queued = true;
            return true;
        case proto::PresentType::End:
            if (g_talk && p.talk && p.talk != g_talk) {
                NXLOG_I(kTag, "talk: end of talk %u while %u runs here: dropped", p.talk, g_talk);
                return true;
            }
            end_talk(c, p);
            return true;
        default: break;
    }
    if (p.talk != g_talk) {
        NXLOG_I(kTag, "talk: present %s of talk %u, not the talk here (%u): dropped", proto::present_name(p.type), p.talk, g_talk);
        return true;
    }
    switch (p.type) {
        case proto::PresentType::Message: talk_text::set(p.talk, p.texts); return apply_message(c, p);
        case proto::PresentType::Choices: talk_text::set(p.talk, p.texts); return apply_choices(c, p);
        case proto::PresentType::Ui:
            if (!talk_ui::begin(c, p.talk, p)) {
                proto::Answer a;
                a.seq = p.seq;
                a.type = proto::AnswerType::UiDone;
                a.text_id = static_cast<uint16_t>(p.value);
                a.window_up = win(c, L::kWinUp) & 1;
                NXLOG_I(kTag, "talk: talk %u ui wait %u (command 0x%x) not run here: answered result 0, no change", p.talk, p.seq, p.value);
                send_answer(a);
            }
            g_wait = Wait::None;
            return true;
        case proto::PresentType::Close: close_window(c, p.mode, "the server's window closed"); return true;
        case proto::PresentType::Cue:
            ++g_cues;
            NXLOG_D(kTag, "talk: talk %u cue: command 0x%x%s", p.talk, p.value, p.ui_image.empty() ? "" : " (played here)");
            if (!p.ui_image.empty()) talk_ui::cue(c, p.talk, p);
            return true;
        default: return true;
    }
}

void poll_wait(::Ctx* c) {
    if (g_wait == Wait::Advance) {
        bool done;
        if (g_wait_timed) done = static_cast<int32_t>(win(c, L::kWinPicked)) >= 0;
        else {
            // The window comes up over the next frames: showing must have been seen before its end counts (kShowSeconds: never seen).
            const bool showing = win(c, L::kWinShowing) != 0;
            g_seen_showing = g_seen_showing || showing;
            done = (g_seen_showing && !showing) || (win(c, L::kWinAuto) & 1) || (!g_seen_showing && now_s() - g_wait_s > kShowSeconds);
            if (done && !g_seen_showing) NXLOG_I(kTag, "talk: message %u never showed on the own window within %.0f s: advanced", g_wait_seq, kShowSeconds);
        }
        if (!done) return;
        proto::Answer a;
        a.seq = g_wait_seq;
        a.type = proto::AnswerType::Advance;
        NXLOG_I(kTag, "talk: talk %u message %u advanced here after %.1f s: advance sent", g_talk, g_wait_seq, now_s() - g_wait_s);
        send_answer(a);
        g_wait = Wait::None;
        return;
    }
    if (g_wait != Wait::Choice) return;
    const int32_t picked = static_cast<int32_t>(win(c, L::kWinPicked));
    if (picked < 0) return;
    const uint32_t idx = static_cast<uint32_t>(win(c, L::kWinPickedIndex));
    proto::Answer a;
    a.seq = g_wait_seq;
    a.type = proto::AnswerType::Choice;
    a.index = static_cast<uint8_t>(idx);
    a.text_id = static_cast<uint16_t>(picked);
    NXLOG_I(kTag, "talk: talk %u choices %u: pick %u (text 0x%x) after %.1f s: sent", g_talk, g_wait_seq, idx, static_cast<unsigned>(picked),
            now_s() - g_wait_s);
    send_answer(a);
    g_wait = Wait::None;
    if (win(c, L::kWinChoiceDone) & 1) win(c, L::kWinChoiceClose);
    if (win(c, L::kWinChoiceDone2) & 1) win(c, L::kWinChoiceClose2);
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    hooks.add_entry(base + L::kTalkStart, &on_talk_start);
    hooks.add_entry(base + L::kPressHandler, &on_press);
    talk_text::install(hooks, base);
    talk_ui::start_base(base);
    NXLOG_I(kTag, "talk: up (the A press's talk start 0x%llx becomes a talk intent; the server's talks play on this PC's window)",
            static_cast<unsigned long long>(L::kTalkStart));
}

void remove() {
    talk_ui::stop();
    talk_text::remove();
    g_base = 0;
    g_todo.clear();
    g_talk = 0;
    g_asking = false;
    g_queued = false;
    g_wait = Wait::None;
    g_press_key = ~uint64_t{0};
    std::lock_guard<std::mutex> lk(g_mu);
    g_in.clear();
}

void on_present(const proto::Present& p) {
    if (p.type != proto::PresentType::Cue)
        NXLOG_I(kTag, "talk: present %s of talk %u from the server (seq %u, lane %u, causer %u%s)", proto::present_name(p.type), p.talk, p.seq, p.lane,
                p.causer, p.flags & proto::kPresentWatcher ? ", watcher" : "");
    std::lock_guard<std::mutex> lk(g_mu);
    g_in.push_back(p);
}

std::vector<proto::Intent> take_intents() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<proto::Intent> v;
    v.swap(g_intents);
    return v;
}

std::vector<proto::Answer> take_answers() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<proto::Answer> v;
    v.swap(g_answers);
    return v;
}

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base) return;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        while (!g_in.empty()) {
            g_todo.push_back(std::move(g_in.front()));
            g_in.pop_front();
        }
    }
    if (!stage_up) return;
    const double now = now_s();
    const double ask_limit = g_queued ? kQueuedSeconds : kAskSeconds;
    if (g_asking && now - g_ask_s > ask_limit) {
        NXLOG_I(kTag, "talk: talk intent for resident %u got no %s from the server within %.0f s: given up here", g_chara,
                g_queued ? "start after it was queued" : "answer", ask_limit);
        g_asking = false;
        g_queued = false;
    }
    while (!g_todo.empty()) {
        if (apply(c, g_todo.front())) {
            g_todo.pop_front();
            g_blocked_s = 0;
            continue;
        }
        if (g_blocked_s == 0) g_blocked_s = now;
        if (now - g_blocked_s > kApplySeconds) {
            // Dropped without an answer, the server waited its 120 s for an advance that never came: from the player's side "the menu
            // closed and nothing happens" (#1275, the appraisal). Answered here with the default, the window state named for the cause.
            const proto::Present& p = g_todo.front();
            const bool answer = p.talk == g_talk && (p.type == proto::PresentType::Message || p.type == proto::PresentType::Choices);
            NXLOG_W(kTag, "talk: present %s %u of talk %u could not go in for %.0f s (own window: up %llu, can open %llu, showing %llu; ui run %s): "
                          "dropped%s",
                    proto::present_name(p.type), p.seq, p.talk, kApplySeconds, static_cast<unsigned long long>(win(c, L::kWinUp) & 1),
                    static_cast<unsigned long long>(win(c, L::kWinCanOpen) & 1), static_cast<unsigned long long>(win(c, L::kWinShowing) != 0),
                    talk_ui::active() ? "active" : "none", answer ? ", its default answer sent so the server does not wait" : "");
            if (answer) {
                proto::Answer a;
                a.seq = p.seq;
                if (p.type == proto::PresentType::Choices) {
                    a.type = proto::AnswerType::Choice;
                    const unsigned cancel = p.choice_tail[4] | (p.choice_tail[5] << 8);
                    a.index = static_cast<uint8_t>(cancel < p.choice_ids.size() ? cancel : 0);
                    a.text_id = a.index < p.choice_ids.size() ? p.choice_ids[a.index] : 0;
                } else {
                    a.type = proto::AnswerType::Advance;
                }
                send_answer(a);
                if (g_wait_seq == p.seq) g_wait = Wait::None;
            }
            g_todo.pop_front();
            g_blocked_s = 0;
            continue;
        }
        break;
    }
    if (!g_talk) return;
    // The own window's state, logged when it changes (what up / showing / picked mean in play, P5-NOTES).
    const uint64_t st = (win(c, L::kWinUp) & 1) | ((win(c, L::kWinShowing) != 0) << 1) | (uint64_t{static_cast<uint32_t>(win(c, L::kWinPicked))} << 32);
    if (st != g_win_state) {
        NXLOG_I(kTag, "talk: own window: up %llu, showing %llu, picked %d (talk %u, waiting %s %u)", static_cast<unsigned long long>(st & 1),
                static_cast<unsigned long long>((st >> 1) & 1), static_cast<int32_t>(st >> 32), g_talk,
                g_wait == Wait::Advance ? "advance" : g_wait == Wait::Choice ? "pick" : "nothing", g_wait_seq);
        g_win_state = st;
    }
    const bool ui = talk_ui::active();   // a Ui command holds the talk; a cue plays beside the window
    if (std::optional<proto::Answer> a = talk_ui::frame(c)) send_answer(std::move(*a));
    if (ui) return;
    poll_wait(c);
}

}  // namespace nxrt::games::pkp::world::client::talk
