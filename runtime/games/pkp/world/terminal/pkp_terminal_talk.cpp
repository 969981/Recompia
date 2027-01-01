// SPDX-License-Identifier: GPL-3.0-or-later
// Co-op client: talks (pkp_terminal_talk.h).
#include "world/terminal/pkp_terminal_talk.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_language.h"
#include "core/pkp_layout.h"
#include "nxrt/input_source.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "ui/pkp_screens.h"
#include "world/client/pkp_world_replica.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_item_out.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_residents.h"
#include "world/shared/pkp_world_search.h"
#include "world/shared/pkp_world_text_args.h"
#include "world/terminal/pkp_terminal_input.h"
#include "world/terminal/pkp_terminal_notice.h"
#include "world/terminal/pkp_terminal_pc.h"
#include "world/terminal/pkp_terminal_story_notices.h"

namespace nxrt::games::pkp::world::terminal::talk {
namespace {

namespace L = layout;
using proto::kTag;

constexpr double kAskSeconds = 5.0;    // Start or End must follow an ask by then
constexpr double kOpenSeconds = 5.0;   // the game must be able to open its window by then
constexpr double kTypeSeconds = 5.0, kTypeAgainSeconds = 10.0;   // a text still not up after this long is logged, then this often
constexpr uint64_t kStoryAnswerNs = 3'000'000'000;   // a story talk that starts this soon after the player used an object answers that use
constexpr int kSettleFrames = 2;       // a window needs this long before it tells whether its text is up
constexpr double kStuckAdvanceSeconds = 5.0;   // repeated A/B presses on an unchanged page that does not advance
constexpr double kStuckStillSeconds = 2.0;     // unchanged writer time before A/B presses can escape a non-finished state
constexpr unsigned kStuckAdvancePresses = 3;
constexpr double kStuckChoiceSeconds = 15.0;   // the same for a list that gets no button: a card in front of it may take its own reading
constexpr double kHudGraceSeconds = 0.30;      // keep only the HUD hidden briefly after a normal end so consecutive scenes do not flash the bars

constexpr uint64_t kObjectAt = 0x10, kMessageRoom = 0x400, kChoiceRoom = 0x1500;
constexpr size_t kChoiceTextRoom = 0x400;

enum class Wait : uint8_t { None, Advance, Choice };

// between the threads
std::mutex g_mu;
std::deque<proto::Present> g_in;
std::vector<proto::Answer> g_out;
std::string g_clear;                       // why everything is to be let go, empty when not
std::atomic<bool> g_line_busy{false};      // the server's line, as last heard
std::atomic<bool> g_own{false};            // this player asks or talks

// game thread only
double g_ask_s = 0;                        // 0: no ask is under way
uint32_t g_talk = 0;                       // this player's running talk
uint16_t g_chara = 0;
bool g_asked = false, g_seen = false;      // the talk follows this player's press; it showed the player something
double g_start_s = 0;
float g_start_pos[3] = {};
Wait g_wait = Wait::None;
uint32_t g_wait_seq = 0;
int g_wait_frames = 0;
double g_text_s = 0;                       // when the front message was put in its window
double g_text_log_s = 0;                   // when its next "not up yet" line is due, 0 once its text was up
unsigned g_laid_out = 0;                   // how often the game laid its text out
double g_sign_s = 0;                       // when the server last heard that the front message or list is up
uint64_t g_shown = 0;                      // how much of the front message was typed then
bool g_pressed = false;                    // a button was pressed since the server last heard
bool g_prev_confirm = false;               // A/B state on the previous poll frame
unsigned g_ignored_presses = 0;            // A/B press edges on an unchanged finished page
double g_first_ignored_s = 0;              // timestamp of the first ignored A/B press
bool g_stuck_has_writer = false;           // whether the writer snapshot below is valid
uint64_t g_stuck_read = 0, g_stuck_shown = 0;
uint16_t g_stuck_state = 0;
double g_stuck_still_s = 0;                // timestamp when read/shown/state last changed
double g_stuck_log_s = 0;                  // next diagnostic log if the writer stalls mid-page after page 1 came up
uint64_t g_choice_cover = 0;               // the screen in front of the list when the presses above began to count
double g_open_s = 0;                       // since when the front message waits for a window

void reset_stuck_advance() {
    g_ignored_presses = 0;
    g_first_ignored_s = 0;
    g_prev_confirm = false;
    g_stuck_has_writer = false;
    g_stuck_read = g_stuck_shown = 0;
    g_stuck_state = 0;
    g_stuck_still_s = 0;
    g_stuck_log_s = 0;
    g_choice_cover = 0;
}
bool g_unseen = false;                     // the last message was answered without a window
std::vector<uint16_t> g_ids;
unsigned g_cancel = 0;
// The one window this module opened (its talk), 0 when none is up. The same slot also shows windows this player's own game opens (the undo
// question of an ability); a Close or End from the server never closes one of those.
uint32_t g_window = 0;
uint64_t g_base = 0;
std::vector<uint8_t> g_msg_image;          // server runner register image for the open message window (inline tag actor resolution)
bool g_in_tag_actor = false;
uint32_t g_tag_actor_logs = 0;
std::optional<int32_t> g_before_use;       // the talk answers this player's use of an object: the last window's number before that use
uint64_t g_held_body = 0;                  // the body whose busy byte and lock this module set
bool g_set_busy = false, g_set_lock = false;
double g_hud_until = 0;                    // 0: no HUD grace hold; else when the HUD comes back if no next scene starts
bool g_hud_left = false;                   // that body went away with the lock on: the lock's hold on the item bar and the hints is still there

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

void own(bool on) { g_own.store(on, std::memory_order_relaxed); }

void answer(proto::AnswerType type, uint32_t seq, uint8_t index = 0, uint16_t text_id = 0) {
    proto::Answer a;
    a.talk = g_talk;
    a.seq = seq;
    a.type = type;
    a.index = index;
    a.text_id = text_id;
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.push_back(std::move(a));
}
void answer_cancel(uint32_t seq) {
    const uint8_t i = static_cast<uint8_t>(g_cancel < g_ids.size() ? g_cancel : 0);
    answer(proto::AnswerType::Choice, seq, i, i < g_ids.size() ? g_ids[i] : 0);
}

bool win(::Ctx* c, uint64_t base, uint64_t fn) { return guest::call(c, base + fn, 0) & 1; }

// The game keeps only the address of a string argument and reads it again whenever it lays the window out anew. So the words stay here for as
// long as a window may show them: game thread only, one window at a time.
char g_message_text[proto::kTextMax + 1];
char g_choice_text[proto::kChoiceMax][kChoiceTextRoom];
// Temporary client-side storage for kTextArgTypePtr strings during local kTextExpand (game thread only).
char g_arg_text[proto::kMessageArgCount][proto::kTextMax + 1];
// Texts of a server in another language, written here or not: the first lines of a session and then every 100th, each with its count.
unsigned g_texts_local = 0, g_texts_server = 0;
constexpr unsigned kTextLogFirst = 40, kTextLogEvery = 100;

constexpr const char* kNoRegisters = "no script registers to expand it with";
constexpr uint64_t kExpandArgsAt = 0x10, kExpandOutAt = 0x100, kExpandRoom = kExpandOutAt + L::kTextBuf + 0x100;

// Temporarily installs the server's lane-0 runner script registers on the client for local kTextExpand, then restores.
struct RunnerRegsScope {
    uint64_t base = 0, er = 0;
    bool active = false;
    uint32_t saved_now = 0, saved_next = 0;
    uint16_t saved_event = 0;
    std::array<uint8_t, L::kRunnerRegsBytes> saved_regs{};

    RunnerRegsScope(uint64_t at, const std::vector<uint8_t>& image) : base(at) {
        if (image.size() != proto::kRunnerRegsImage) return;
        er = guest::deref(base + L::kEventRunners);
        if (!er || !guest::ok(er, L::kRunnerSize)) return;
        saved_now = guest::rd<uint32_t>(er + L::kRunnerNow);
        saved_next = guest::rd<uint32_t>(er + L::kRunnerNext);
        saved_event = guest::rd<uint16_t>(er + L::kRunnerEvent);
        std::memcpy(saved_regs.data(), reinterpret_cast<const void*>(er + L::kRunnerRegsFrom), L::kRunnerRegsBytes);
        uint16_t ev = 0;
        std::memcpy(&ev, image.data(), sizeof ev);
        guest::wr<uint32_t>(er + L::kRunnerNow, L::kRunnerScript);
        guest::wr<uint32_t>(er + L::kRunnerNext, L::kRunnerScript);
        guest::wr<uint16_t>(er + L::kRunnerEvent, ev);
        std::memcpy(reinterpret_cast<void*>(er + L::kRunnerRegsFrom), image.data() + 2, L::kRunnerRegsBytes);
        guest::wr<uint64_t>(er + L::kRunnerActorArray, er + L::kRunnerActorStore);   // the talk's actors came with the registers
        guest::wr<uint64_t>(er + L::kRunnerPartArray, er + L::kRunnerPartStore);     // and who takes part in it
        guest::wr<uint64_t>(er + L::kRunnerObject, 0);
        for (const L::RunnerTable& t : L::kRunnerTables)   // this runner's own: they point into themselves, and the server sends them empty
            std::memcpy(reinterpret_cast<void*>(er + t.at), saved_regs.data() + (t.at - L::kRunnerRegsFrom), t.bytes);
        active = true;
    }

    ~RunnerRegsScope() {
        if (!active) return;
        guest::wr<uint32_t>(er + L::kRunnerNow, saved_now);
        guest::wr<uint32_t>(er + L::kRunnerNext, saved_next);
        guest::wr<uint16_t>(er + L::kRunnerEvent, saved_event);
        std::memcpy(reinterpret_cast<void*>(er + L::kRunnerRegsFrom), saved_regs.data(), L::kRunnerRegsBytes);
        // The game keeps the last text it expanded and hands it out again for the same words, here with the server's registers in it.
        text_args::forget_last(base, 0);
    }
};

// Reconstructs a text ref at `dst` from a packed wire blob, repointing any kTextArgTypePtr arg to client memory.
void unpack_text_ref(uint64_t dst, size_t dst_bytes, const std::vector<uint8_t>& blob, const std::vector<std::string>& arg_strs) {
    std::memset(reinterpret_cast<void*>(dst), 0, dst_bytes);
    const size_t n = std::min(dst_bytes, blob.size());
    if (n) std::memcpy(reinterpret_cast<void*>(dst), blob.data(), n);
    const uint64_t off = guest::rd<uint64_t>(dst + proto::kMessageArgsPtr);
    const bool valid_off = off && off < n;
    guest::wr<uint64_t>(dst + proto::kMessageArgsPtr, valid_off ? dst + off : 0);
    if (!valid_off) return;
    const uint64_t argc = std::min<uint64_t>(guest::rd<uint64_t>(dst + L::kTextRefArgsCount), proto::kMessageArgCount);
    for (uint64_t i = 0; i < argc; ++i) {
        const uint64_t e_off = off + i * proto::kMessageArgSize;
        if (e_off + proto::kMessageArgSize > n) break;
        if (guest::rd<uint32_t>(dst + e_off) == L::kTextArgTypePtr) {
            if (i < arg_strs.size()) {
                const std::string& src = arg_strs[static_cast<size_t>(i)];
                size_t len = std::min(src.size(), sizeof g_arg_text[i] - 1);
                while (len < src.size() && len && (static_cast<uint8_t>(src[len]) & 0xc0) == 0x80) --len;
                if (len) std::memcpy(g_arg_text[i], src.data(), len);
                g_arg_text[i][len] = '\0';
                guest::wr<uint64_t>(dst + e_off + L::kTextArgPtrOff, reinterpret_cast<uint64_t>(g_arg_text[i]));
            } else {
                guest::wr<uint64_t>(dst + e_off + L::kTextArgPtrOff, 0);
            }
        }
    }
}

// True when the client should treat the text as the same language as the server (including unknown/out-of-range).
bool same_language(uint64_t base, uint8_t server_lang) {
    const uint64_t p = guest::rd<uint64_t>(base + L::kLanguage);
    const uint32_t my_lang = p && guest::ok(p, 4) ? guest::rd<uint32_t>(p) : language::kCount;
    return server_lang >= language::kCount || my_lang >= language::kCount || server_lang == my_lang;
}

void log_local(uint32_t talk, uint32_t seq, uint16_t text_id) {
    if (const unsigned n = ++g_texts_local; n <= kTextLogFirst || n % kTextLogEvery == 0)
        NXLOG_I(kTag, "talk: talk %u seq %u text id 0x%x: written in this game's language (%u so far)", talk, seq, text_id, n);
}

void log_server_text(uint32_t talk, uint32_t seq, uint16_t text_id, const std::string& why) {
    if (const unsigned n = ++g_texts_server; n <= kTextLogFirst || n % kTextLogEvery == 0)
        NXLOG_W(kTag, "talk: talk %u seq %u text id 0x%x: the server's text in its language: %s (%u so far)", talk, seq, text_id, why.c_str(), n);
}

// Expands `ref` in this client's own language via kTextLookup + kTextExpand using scratch `s` (disjoint from `ref`).
// Returns why not when lookup or expand is empty or an unexpanded tag remains, else an empty string with the text in `out`.
std::string expand_local(::Ctx* c, uint64_t base, uint64_t s, uint64_t ref, const std::string& server_expanded, std::string* out) {
    const uint64_t raw_ptr = guest::call(c, base + L::kTextLookup, ref, 0, 0, 0, 0, s);
    const std::string raw = text_args::read_str(raw_ptr, proto::kTextMax);
    if (raw.empty()) return "this game has no text for it";
    const unsigned n = text_args::put(base, ref, s + kExpandArgsAt);
    text_args::forget_last(base, 0);
    std::memcpy(reinterpret_cast<void*>(s + kExpandOutAt), raw.c_str(), raw.size() + 1);
    guest::call_n<8>(c, base + L::kTextExpand, {0, 0, s + kExpandOutAt, L::kTextBuf, s + kExpandOutAt, s + kExpandArgsAt, n, 0}, s);
    std::string local = text_args::read_str(s + kExpandOutAt, proto::kTextMax);
    if (local.empty()) return "the text expanded to nothing here";
    std::string bad_tag;
    const unsigned local_tags = text_args::count_tags(local, &bad_tag);
    const unsigned server_tags = text_args::count_tags(server_expanded);
    if (local_tags > server_tags) return "a tag was left unexpanded here: " + bad_tag;
    *out = std::move(local);
    return {};
}

// The text ref at `ref` shows `text` as it is: a plain string argument in place of a text the game would look up and expand.
void put_text(uint64_t ref, char* room_at, size_t room, const std::string& text) {
    const uint64_t at = reinterpret_cast<uint64_t>(room_at);
    size_t n = std::min(text.size(), room - 1);
    while (n < text.size() && n && (static_cast<uint8_t>(text[n]) & 0xc0) == 0x80) --n;   // never half a character
    if (n) std::memcpy(reinterpret_cast<void*>(at), text.data(), n);
    guest::wr<uint8_t>(at + n, 0);
    const uint64_t args = ref + proto::kMessageArgs;
    guest::wr<uint32_t>(ref, 0);
    guest::wr<uint16_t>(ref + L::kTextRefTextId, static_cast<uint16_t>(L::kStringText));
    guest::wr<uint64_t>(ref + proto::kMessageArgsPtr, args);
    guest::wr<uint64_t>(ref + L::kTextRefArgsCount, 1);
    guest::wr<uint64_t>(ref + L::kTextRefArgsCap, proto::kMessageArgCount);
    guest::wr<uint32_t>(args, L::kTextArgTypePtr);
    guest::wr<uint64_t>(args + L::kTextArgPtrOff, at);
}

// The game leaves out a string argument of more than 383 bytes, which is shorter than many messages. So where it expands one of ours, the
// words take the place of the text around them, as they do when the game shows its own text.
int expand_ours(::Ctx* c, uint64_t, void*) {
    const uint64_t in = c->x[2], room = c->x[3], args = c->x[5];
    if (!args || !static_cast<uint32_t>(c->x[6]) || !guest::ok(args, L::kTextArgSize)) return 0;
    const char* words = reinterpret_cast<const char*>(guest::rd<uint64_t>(args + 16));
    const bool ours = words == g_message_text || std::any_of(std::begin(g_choice_text), std::end(g_choice_text), [&](const auto& t) { return words == t; });
    if (!ours || !guest::ok(in, room)) return 0;
    if (words == g_message_text) ++g_laid_out;
    const size_t n = std::strlen(words);
    if (n >= room) return 0;
    std::memcpy(reinterpret_cast<void*>(in), words, n + 1);
    c->x[6] = 0;
    return 0;
}

// Resolves inline dialogue tag actor slots (<$motion>, <$comeff>, <$facial>, <$voicel>) against the server's runner registers while a
// server talk message is opening or open on an otherwise idle client lane 0 runner (#1706, #1743).
// Gate on !g_msg_image.empty() rather than g_window so tags parsed during kWinOpen on the first message resolve too, and remap the
// server's resident actor id to this client's local actor id when they differ.
int resolve_tag_actor(::Ctx* c, uint64_t, void*) {
    if (g_in_tag_actor || !g_base || g_msg_image.empty() || (c->x[0] & 0xff) != 0) return 0;
    const uint64_t er = guest::deref(g_base + L::kEventRunners);
    if (!er || !guest::ok(er, L::kRunnerNext + 4)) return 0;
    if (guest::rd<uint32_t>(er + L::kRunnerNow) < L::kRunnerIdleFrom || guest::rd<uint32_t>(er + L::kRunnerNext) < L::kRunnerIdleFrom) return 0;
    RunnerRegsScope regs(g_base, g_msg_image);
    if (!regs.active) return 0;
    g_in_tag_actor = true;
    guest::call_n<2>(c, g_base + L::kTalkTagActor, {c->x[0], c->x[1]});
    g_in_tag_actor = false;
    if (guest::ok(c->x[8], 2)) {
        const uint16_t srv = guest::rd<uint16_t>(c->x[8]);
        uint16_t loc = srv;
        std::vector<client::replica::EntitySummary> alive;
        client::replica::alive_summary(&alive);
        for (const auto& e : alive) {
            if (e.kind != proto::EntityKind::Resident || e.actor_id != srv) continue;
            if (const uint64_t a = residents::actor_of(g_base, e.key); a && guest::ok(a + L::kPlayerActorId, 2))
                loc = guest::rd<uint16_t>(a + L::kPlayerActorId);
            break;
        }
        if (loc != srv) guest::wr<uint16_t>(c->x[8], loc);
        if (++g_tag_actor_logs <= 40)
            NXLOG_I(kTag, "talk: tag actor slot %u -> 0x%x (server 0x%x, #%u)", static_cast<unsigned>(c->x[1]), loc, srv, g_tag_actor_logs);
    }
    return 1;
}

void close_window(::Ctx* c, uint64_t base, uint8_t mode, const char* why);

// Which of the game's locks on the buttons of all screens are set.
uint8_t input_off(uint64_t base) {
    const uint64_t owner = guest::deref(base + L::kUiOwner);
    return owner && guest::ok(owner + L::kUiInputOff, 1) ? guest::rd<uint8_t>(owner + L::kUiInputOff) & L::kUiInputOffBits : 0;
}

// The game's message command does this behind the window it opens: what ran before a message may have locked the buttons for it.
void free_input(::Ctx* c, uint64_t base, const char* when) {
    const uint8_t off = input_off(base);
    if (!off) return;
    for (uint32_t bit = 0; bit < L::kUiInputMessageBits; ++bit) guest::call(c, base + L::kUiInputFree, bit);
    NXLOG_I(kTag, "talk: talk %u: the buttons of all screens were locked (0x%x), free again %s (0x%x)", g_talk, off, when, input_off(base));
}

// An object the story waits for says nothing itself: the story's text takes the place of its own. This game runs no story, so the object has
// already put its own text up when the server's story answers. That one window goes, once, and only if it opened after the use.
void close_object_text(::Ctx* c, uint64_t base) {
    if (!L::kWinCloseNumber || !g_before_use) return;
    const int32_t before = *g_before_use, number = guest::rd<int32_t>(base + L::kWinNumbers);
    if (number == before || !win(c, base, L::kWinUp) || win(c, base, L::kWinChoiceDone)) return;
    guest::call_n<2>(c, base + L::kWinCloseNumber, {0, static_cast<uint32_t>(number)}, guest::scratch(c, 0x200));
    NXLOG_I(kTag, "talk: talk %u: the used object's own text (window %d, %d before the use) closed for the story's text", g_talk, number, before);
    g_before_use.reset();
}

// The game's window for this player's messages and the writer that types its text, 0 for what is not there.
struct TextPlace { uint64_t window = 0, writer = 0; };
TextPlace text_place(::Ctx* c, uint64_t base) {
    TextPlace t;
    const uint64_t owner = guest::deref(base + L::kUiOwner);
    uint64_t count = 0;
    if (!owner || !guest::read(owner + L::kUiCount, count) || count <= L::kTalkClass) return t;
    const uint64_t entry = guest::deref(guest::deref(owner + L::kUiList) + L::kTalkClass * 8);
    const uint64_t screen = guest::deref(guest::deref(guest::deref(entry)));   // the first of its kind, as every window call for slot 0 takes it
    if (!screen) return t;
    t.window = guest::call(c, base + L::kTalkWindowOf, screen);
    if (!guest::ok(t.window, L::kTalkWindowBytes)) return t = {};
    const uint64_t pane = guest::deref(t.window + L::kTalkWindowPane), id_of = guest::deref(guest::deref(t.window) + L::kTalkWindowTextId);
    if (!pane || !id_of) return t;
    t.writer = guest::call(c, base + L::kTextWriterOf, pane, guest::call(c, id_of, t.window, 0));
    if (!guest::ok(t.writer, L::kTextWriterBytes)) t.writer = 0;
    return t;
}

// Diagnostic offsets inside the message struct (proto::kMessageBytes), talk window (kTalkWindowBytes), and text writer (kTextWriterBytes).
constexpr uint64_t kMsgSpeaker = 0x358, kMsgStyle = 0x35a, kMsgVoice = 0x360;
constexpr uint64_t kTalkWindowStyle = 0xb2, kTalkWindowVoice = 0xb8, kTalkWindowVoiceWait = 0xbc;
constexpr uint64_t kTextWriterFlagA = 0x1f15, kTextWriterFlagB = 0x1f16;

// The game's own message window with the server's text. False while the game cannot open one yet.
bool show_message(::Ctx* c, uint64_t base, const proto::Present& p) {
    // The server went on without this player. The game itself puts a next text only behind one that was read to its end: behind one that
    // still waits for its key it stays empty until that key comes. A new window starts it from the beginning.
    if (g_wait == Wait::Advance) {
        close_window(c, base, 0, "the next text came before this one was read");
        g_wait = Wait::None;
    }
    const bool up = g_window && win(c, base, L::kWinUp);   // a window this player's own game has up is not ours to write in: wait
    if (!up && !win(c, base, L::kWinCanOpen)) {
        close_object_text(c, base);
        return false;
    }
    g_before_use.reset();   // a window that opens from here on is not the object's answer
    const uint64_t expand_sp = guest::scratch(c, kMessageRoom + kExpandRoom), sp = expand_sp + kExpandRoom, m = sp + kObjectAt;
    unpack_text_ref(m, proto::kMessageBytes, p.msg, p.msg_arg_strs);
    const std::string server_text = !p.texts.empty() ? p.texts[0].expanded : std::string{};
    const bool same_lang = same_language(base, p.lang);
    std::string local_text;
    bool local_ok = false;
    if (!same_lang && p.msg.size() == proto::kMessageBytes) {
        const uint16_t text_id = guest::rd<uint16_t>(m + L::kTextRefTextId);
        RunnerRegsScope regs(base, p.image);
        const std::string why = regs.active ? expand_local(c, base, expand_sp, m, server_text, &local_text) : kNoRegisters;
        local_ok = why.empty();
        if (local_ok) log_local(p.talk, p.seq, text_id);
        else log_server_text(p.talk, p.seq, text_id, why);
    } else if (!same_lang) {
        log_server_text(p.talk, p.seq, 0, "the message came incomplete");
    }
    const std::string& shown_text = local_ok ? local_text : server_text;
    const bool text = !shown_text.empty();
    if (text) put_text(m, g_message_text, sizeof g_message_text, shown_text);
    g_laid_out = 0;
    guest::wr<uint8_t>(m + L::kMsgClosable, 1);   // the server's Close and End must be able to take it down
    const TextPlace pre = text_place(c, base);
    const unsigned can_next = up ? static_cast<unsigned>(guest::call(c, base + L::kWinCanNext, 0, m, 0, 0, 0, sp) & 1) : 0u;
    if (up && !can_next) {
        NXLOG_I(kTag, "talk: talk %u message %u cannot continue: style %u, window style %u saw %u; retrying in a new window",
                p.talk, p.seq, guest::rd<uint8_t>(m + kMsgStyle),
                pre.window ? guest::rd<uint8_t>(pre.window + kTalkWindowStyle) : 0u,
                pre.window ? guest::rd<uint16_t>(pre.window + L::kTalkWindowSaw) : 0u);
        close_window(c, base, 0, "the window cannot take the next text");
        return false;
    }
    g_msg_image = p.image;
    uint64_t win_ret = 0;
    if (up) win_ret = guest::call(c, base + L::kWinNext, 0, m, 0, 0, 0, sp);
    else if (p.mode == 2) win_ret = guest::call_nf<4, 1>(c, base + L::kWinOpenTimed, {0, m, 1, 1}, {L::kWinTimedSeconds}, nullptr, sp);
    else win_ret = guest::call(c, base + L::kWinOpen, 0, m, 0, 0, 0, sp);
    const TextPlace post = text_place(c, base);
    if (!up) free_input(c, base, "with the message's window");
    using guest::rd;
    NXLOG_I(kTag,
            "talk: talk %u message %u shown (%s, mode %u, can_next %u, ret %lld, %zu bytes%s; msg spk 0x%x style %u voice %u; "
            "pre win %u/%u/0x%x/s%u wr %u -> post win %u/%u/0x%x/s%u wr %u)",
            p.talk, p.seq, up ? "next text" : p.mode == 2 ? "timed window" : "new window", p.mode, can_next,
            static_cast<long long>(static_cast<int32_t>(win_ret)), shown_text.size(),
            text ? (local_ok ? " (local)" : same_lang ? " (server, same lang)" : " (server fallback)")
                 : ": no text from the server, the game looks it up itself",
            rd<uint16_t>(m + kMsgSpeaker), rd<uint8_t>(m + kMsgStyle), rd<uint16_t>(m + kMsgVoice),
            pre.window ? rd<uint32_t>(pre.window + L::kTalkWindowState) : 0u,
            pre.window ? rd<uint16_t>(pre.window + L::kTalkWindowSaw) : 0u,
            pre.window ? rd<uint32_t>(pre.window + L::kTalkWindowFlags) : 0u,
            pre.window ? rd<uint8_t>(pre.window + kTalkWindowStyle) : 0u,
            pre.writer ? rd<uint16_t>(pre.writer + L::kTextWriterState) : 0u,
            post.window ? rd<uint32_t>(post.window + L::kTalkWindowState) : 0u,
            post.window ? rd<uint16_t>(post.window + L::kTalkWindowSaw) : 0u,
            post.window ? rd<uint32_t>(post.window + L::kTalkWindowFlags) : 0u,
            post.window ? rd<uint8_t>(post.window + kTalkWindowStyle) : 0u,
            post.writer ? rd<uint16_t>(post.writer + L::kTextWriterState) : 0u);
    return true;
}

void show_choices(::Ctx* c, uint64_t base, const proto::Present& p) {
    const uint64_t expand_sp = guest::scratch(c, kChoiceRoom + kExpandRoom), sp = expand_sp + kExpandRoom, list = sp + kObjectAt;
    guest::call(c, base + L::kChoiceListInit, list, 0, 0, 0, 0, sp);
    std::memcpy(reinterpret_cast<void*>(list + proto::kChoiceTailAt), p.choice_tail, proto::kChoiceTail);
    const bool same_lang = same_language(base, p.lang);
    {
        std::optional<RunnerRegsScope> regs;
        if (!same_lang) regs.emplace(base, p.image);
        for (size_t i = 0; i < p.choice_ids.size() && i < proto::kChoiceMax; ++i) {
            const uint64_t ref = list + i * proto::kChoiceEntry + proto::kChoiceKind;
            guest::wr<uint32_t>(list + L::kChoiceIds + i * 4, p.choice_ids[i]);
            const std::string server_text = i < p.texts.size() ? p.texts[i].expanded : std::string{};
            const bool has_ref = i < p.choice_refs.size() && p.choice_refs[i].size() == proto::kTextRefBytes;
            if (has_ref) {
                static const std::vector<std::string> kEmptyStrs;
                unpack_text_ref(ref, proto::kTextRefBytes, p.choice_refs[i], i < p.choice_arg_strs.size() ? p.choice_arg_strs[i] : kEmptyStrs);
            }
            std::string local_text;
            bool local_ok = false;
            if (!same_lang) {
                const std::string why = !has_ref        ? "the entry came without its text"
                                        : !regs->active ? kNoRegisters
                                                        : expand_local(c, base, expand_sp, ref, server_text, &local_text);
                local_ok = why.empty();
                if (local_ok) log_local(p.talk, p.seq, p.choice_ids[i]);
                else log_server_text(p.talk, p.seq, p.choice_ids[i], why);
            }
            const std::string& shown = local_ok ? local_text : server_text;
            if (!shown.empty()) {
                put_text(ref, g_choice_text[i], kChoiceTextRoom, shown);
            } else {
                guest::wr<uint32_t>(ref, i < p.choice_kinds.size() ? p.choice_kinds[i] : 0);
                guest::wr<uint16_t>(ref + L::kTextRefTextId, p.choice_ids[i]);
            }
        }
    }
    guest::call(c, base + L::kWinChoices, 0, list, 0, 0, 0, sp);
    if (p.value) guest::call(c, base + L::kWinChoiceArg, 0, p.value, 0, 0, 0, sp);
    NXLOG_I(kTag, "talk: talk %u choices %u shown (%zu entries, cancel index %u)", p.talk, p.seq, p.choice_ids.size(), g_cancel);
}

// Everything the game asks before it types on, for a text that does not come up.
void log_text(uint64_t base, const TextPlace& t, const char* when) {
    using guest::rd;
    if (!t.window || !t.writer) {
        NXLOG_W(kTag, "talk: talk %u message %u %s after %.1f s: %s", g_talk, g_wait_seq, when, now_s() - g_text_s,
                t.window ? "its window has no text writer" : "the game has no message window");
        return;
    }
    const uint64_t w = t.window, x = t.writer, runner = guest::deref(base + L::kEventRunners);
    uint32_t now = ~0u, next = ~0u;
    if (runner) guest::read(runner + L::kRunnerNow, now), guest::read(runner + L::kRunnerNext, next);
    NXLOG_W(kTag,
            "talk: talk %u message %u %s after %.1f s: window state %u opened 0x%x flags 0x%x ended %d saw %u style %u voice %u/%.2f; "
            "writer state %u, read to %llu, %llu shown, speed %.3f budget %.3f, waits %.2f %.2f %.2f %.2f, held %u fast %u skip %u key %u "
            "flags %u/%u; frame time %.4f, laid out %u times, runner %u/%u, top screen %u",
            g_talk, g_wait_seq, when, now_s() - g_text_s, rd<uint32_t>(w + L::kTalkWindowState), rd<uint8_t>(w + L::kTalkWindowOpened),
            rd<uint32_t>(w + L::kTalkWindowFlags), rd<int32_t>(w + L::kTalkWindowEnded), rd<uint16_t>(w + L::kTalkWindowSaw),
            rd<uint8_t>(w + kTalkWindowStyle), rd<uint16_t>(w + kTalkWindowVoice), rd<float>(w + kTalkWindowVoiceWait),
            rd<uint16_t>(x + L::kTextWriterState), static_cast<unsigned long long>(rd<uint64_t>(x + L::kTextWriterRead)),
            static_cast<unsigned long long>(rd<uint64_t>(x + L::kTextWriterShown)), rd<float>(x + L::kTextWriterSpeed),
            rd<float>(x + L::kTextWriterBudget), rd<float>(x + L::kTextWriterWaits), rd<float>(x + L::kTextWriterWaits + 4),
            rd<float>(x + L::kTextWriterWaits + 8), rd<float>(x + L::kTextWriterDelay), rd<uint8_t>(x + L::kTextWriterHeld),
            rd<uint8_t>(x + L::kTextWriterFast), rd<uint8_t>(x + L::kTextWriterSkip), rd<uint8_t>(x + L::kTextWriterKey),
            rd<uint8_t>(x + kTextWriterFlagA), rd<uint8_t>(x + kTextWriterFlagB),
            rd<float>(base + L::kTextFrameTime), g_laid_out, now, next, screens::top(base, 0).cls);
}

// The server waits as long as it hears this: a player may read and think as long as they like.
void still_up() {
    if (now_s() - g_sign_s < proto::kStillUpSeconds) return;
    g_sign_s = now_s();
    answer(proto::AnswerType::StillUp, g_wait_seq, pressed());
}

// Until the text waits for its reader: says when it was up, and why not while it is not. True while there is something to read: the text is up,
// or more of it was typed since the server last heard.
bool watch_text(::Ctx* c, uint64_t base) {
    if (!g_text_log_s) return true;
    const TextPlace t = text_place(c, base);
    const uint16_t state = t.writer ? guest::rd<uint16_t>(t.writer + L::kTextWriterState) : 0;
    const uint64_t shown = t.writer ? guest::rd<uint64_t>(t.writer + L::kTextWriterShown) : 0;
    if (state == L::kTextWriterDone || (state == L::kTextWriterWaitsForKey && shown)) {   // waiting for a key with nothing shown is the empty window
        NXLOG_I(kTag, "talk: talk %u message %u text up after %.2f s (writer state %u, %llu shown, laid out %u times)", g_talk, g_wait_seq,
                now_s() - g_text_s, state, static_cast<unsigned long long>(shown), g_laid_out);
        g_text_log_s = 0;
        return true;
    } else if (now_s() >= g_text_log_s) {
        log_text(base, t, "is not up");
        g_text_log_s = now_s() + kTypeAgainSeconds;
    }
    if (now_s() - g_sign_s < proto::kStillUpSeconds) return false;
    return std::exchange(g_shown, shown) < shown;
}

void close_window(::Ctx* c, uint64_t base, uint8_t mode, const char* why) {
    if (!g_window) return;
    if (g_wait == Wait::Advance) log_text(base, text_place(c, base), "was not read to its end, closed");
    if (win(c, base, L::kWinChoiceDone)) guest::call(c, base + L::kWinChoiceClose, 0);
    if (win(c, base, L::kWinUp)) guest::call(c, base + (mode ? L::kWinCloseStyle : L::kWinClose), 0);
    NXLOG_I(kTag, "talk: talk %u window closed (%s)", g_window, why);
    g_window = 0;
    g_msg_image.clear();
}

// The lock of a running script by the game's own setter, which also hides the item bar, the ability wheel and the button hints.
void script_lock(::Ctx* c, uint64_t base, uint64_t body, bool on) {
    guest::call_n<6>(c, base + L::kPlayerInputLockCall, {body, on, L::kScriptLock, 0, 0, 0}, guest::scratch(c, 0x200));
    NXLOG_I(kTag, "talk: talk %u: the script's lock is %s", g_talk, on ? "on, the item bar and the hints go" : "off, they come back");
}

// While the talk runs the player stays where the server's body stands: the same byte and lock the game's own busy states use. Only what was
// clear is set, and only what was set here is cleared.
void hold(::Ctx* c, uint64_t base, uint64_t body) {
    if (!body || !guest::ok(body + L::kPlayerLocks, 1)) return;
    if (body != g_held_body) g_set_busy = g_set_lock = false;
    g_held_body = body;
    if (!guest::rd<uint8_t>(body + L::kPressBusy)) guest::wr<uint8_t>(body + L::kPressBusy, 1), g_set_busy = true;
    if (!(guest::rd<uint8_t>(body + L::kPlayerLocks) & 1u << L::kScriptLock)) script_lock(c, base, body, true), g_set_lock = true;
    g_hud_until = 0;   // the script's lock now owns the HUD hold
}
void let_go(::Ctx* c, uint64_t base, uint64_t body) {
    if (body && body == g_held_body) {
        if (g_set_busy) guest::wr<uint8_t>(body + L::kPressBusy, 0);
        if (g_set_lock) script_lock(c, base, body, false);
    } else if (g_set_lock) {
        g_hud_left = true;
    }
    g_held_body = 0;
    g_set_busy = g_set_lock = false;
}

// Keep only the HUD hidden for a short grace window after the input lock is released, using the game's own hide/show calls.
void hold_hud_grace(::Ctx* c, uint64_t base) {
    const uint64_t ui = guest::deref(base + L::kUiOwner);
    if (!ui || !L::kHudHide || !L::kHudShow) return;
    guest::call_n<3>(c, base + L::kHudHide, {ui, 0, L::kScriptLock}, guest::scratch(c));
    g_hud_until = now_s() + kHudGraceSeconds;
}
void release_hud_grace(::Ctx* c, uint64_t base, bool stage_up, const char* why) {
    if (!g_hud_until) return;
    g_hud_until = 0;
    const uint64_t body = stage_up ? players::in_slot(base, 0) : 0, ui = guest::deref(base + L::kUiOwner);
    if (!body || !ui || !guest::ok(body + L::kPlayerLocks, 1)) {
        g_hud_left = true;
        return;
    }
    const bool locked = guest::rd<uint8_t>(body + L::kPlayerLocks) & 1u << L::kScriptLock;
    if (!locked && L::kHudShow) guest::call_n<4>(c, base + L::kHudShow, {ui, 0, L::kHudScriptReason, 0}, guest::scratch(c));
    NXLOG_I(kTag, "talk: the HUD grace hold ended (%s): the item bar and the hints %s", why, locked ? "wait for a script of this game" : "come back");
}

// The next area is up without a talk: the item bar and the hints may come back. A script of this game's own that runs by then lets go itself.
void free_hud(::Ctx* c, uint64_t base) {
    const uint64_t body = players::in_slot(base, 0), ui = guest::deref(base + L::kUiOwner);
    if (!body || !ui || !guest::ok(body + L::kPlayerLocks, 1)) return;
    g_hud_left = false;
    const bool locked = guest::rd<uint8_t>(body + L::kPlayerLocks) & 1u << L::kScriptLock;
    if (!locked && L::kHudShow) guest::call_n<4>(c, base + L::kHudShow, {ui, 0, L::kHudScriptReason, 0}, guest::scratch(c));
    NXLOG_I(kTag, "talk: the talk ended with its area: the item bar and the hints %s", locked ? "wait for a script of this game" : "come back");
}

bool position(uint64_t body, float out[3]) {
    float p[4] = {};
    if (!body || !players::position(body, p)) return false;
    std::copy_n(p, 3, out);
    return true;
}

void finish(::Ctx* c, uint64_t base, bool stage_up, const char* why, bool keep_lock = false, bool grace = false) {
    const uint64_t body = stage_up ? players::in_slot(base, 0) : 0;
    if (g_talk) {
        float at[3] = {};
        const bool ok = position(body, at);
        NXLOG_I(kTag, "talk: talk %u with creature %u over after %.1f s (%s); the player moved %.1f units meanwhile%s", g_talk, g_chara,
                now_s() - g_start_s, why, ok ? std::hypot(at[0] - g_start_pos[0], at[2] - g_start_pos[2]) : 0.0f, ok ? "" : " (position unknown)");
    }
    if (stage_up) close_window(c, base, 0, why);
    g_window = 0;   // an area that is gone took its windows along
    g_msg_image.clear();
    if (keep_lock && body && body == g_held_body) {
        g_hud_until = 0;
    } else {
        const bool had_lock = g_set_lock && body && body == g_held_body;
        let_go(c, base, body);
        if (grace && had_lock) hold_hud_grace(c, base);
        else release_hud_grace(c, base, stage_up, why);
    }
    g_talk = 0;
    g_wait = Wait::None;
    reset_stuck_advance();
    g_open_s = g_ask_s = 0;
    g_unseen = false;
    g_before_use.reset();
    g_ids.clear();
    own(false);
}

// One Present. False: not yet, keep it first in line.
bool step(::Ctx* c, uint64_t base, const proto::Present& p) {
    using T = proto::PresentType;
    if (p.type == T::Start) {
        if (g_talk) finish(c, base, true, "another talk started", /*keep_lock=*/true);
        NXLOG_I(kTag, "talk: talk %u with creature %u started, %.2f s after the ask", p.talk, p.chara, g_ask_s ? now_s() - g_ask_s : 0.0);
        g_asked = g_ask_s != 0;
        g_seen = false;
        g_ask_s = 0;
        pc::make_way(c);
        g_talk = p.talk;
        g_chara = p.chara;
        g_start_s = now_s();
        const story_notices::Use use = story_notices::last_use();
        g_before_use.reset();
        if (!g_asked && !g_chara && use.ns && qpc::now_ns() - use.ns < kStoryAnswerNs) g_before_use = use.window;
        position(players::in_slot(base, 0), g_start_pos);
        own(true);
        return true;
    }
    if (p.type == T::End && !p.talk) {
        NXLOG_I(kTag, "talk: the server refused the ask for creature %u: %s", p.chara, p.why.c_str());
        if (g_ask_s && p.value == proto::kEndPlayerTalks) notice::others_busy("another player is talking");
        else if (g_ask_s) notice::too_busy("the server refused the ask for a talk");
        g_ask_s = 0;
        if (!g_talk) own(false);
        return true;
    }
    if (p.type == T::End && p.search != proto::kSearchKept) {
        uint16_t before = 0;
        const uint64_t body = players::in_slot(base, 0);
        const bool there = search::read(body, &before);
        if (there) search::write(body, p.search);
        NXLOG_I(kTag, "talk: talk %u changed this player's search: creature %u -> %u (0: none)%s", p.talk, before, p.search,
                there ? "" : ", NOT written: no own body here");
    }
    if (!g_talk || p.talk != g_talk) {
        NXLOG_W(kTag, "talk: %s %u of talk %u dropped: this player is in talk %u", proto::present_name(p.type), p.seq, p.talk, g_talk);
        return true;
    }
    switch (p.type) {
        case T::Message: {
            const double now = now_s();
            if (!g_open_s) g_open_s = now;
            if (!show_message(c, base, p)) {
                if (now - g_open_s < kOpenSeconds) return false;
                NXLOG_W(kTag, "talk: talk %u message %u: the game could not open a window for %.0f s: answered unseen", p.talk, p.seq, kOpenSeconds);
                answer(proto::AnswerType::Advance, p.seq);
                g_open_s = 0;
                g_unseen = true;
                return true;
            }
            g_open_s = 0;
            g_unseen = false;
            g_seen = true;
            g_window = p.talk;
            g_wait = Wait::Advance;
            g_text_s = now;
            g_text_log_s = now + kTypeSeconds;
            break;
        }
        case T::Choices:
            g_ids = p.choice_ids;
            std::memcpy(&g_cancel, p.choice_tail + 4, sizeof g_cancel);
            if (g_unseen) {   // its message could not be shown, so there is nothing to put the list on
                NXLOG_W(kTag, "talk: talk %u choices %u follow a message that could not be shown: answered with the cancel entry", p.talk, p.seq);
                answer_cancel(p.seq);
                return true;
            }
            show_choices(c, base, p);
            g_window = p.talk;
            g_wait = Wait::Choice;
            break;
        case T::Close:
            close_window(c, base, p.mode, "the server's close");
            g_wait = Wait::None;
            return true;
        case T::End:
            if (g_asked && !g_seen) notice::refused("the talk this player asked for ended with nothing to see");
            finish(c, base, true, p.why.c_str(), /*keep_lock=*/false, /*grace=*/p.why == "done");
            return true;
        case T::Command: g_seen = true; return true;   // world/terminal/pkp_terminal_talk_screen runs it
        default: NXLOG_W(kTag, "talk: %s of talk %u is not handled by this client", proto::present_name(p.type), p.talk); return true;
    }
    g_wait_seq = p.seq;
    g_wait_frames = 0;
    reset_stuck_advance();
    g_sign_s = now_s();
    g_shown = 0;
    return true;
}

// The game gives the buttons to the player's top screen only, and to none while they are locked. A list behind another screen or behind the
// lock can never be answered. Once the player has pressed A or B often and long enough at one, the lock goes, or this is true for the screen.
bool choice_stuck(::Ctx* c, uint64_t base) {
    const bool confirm = (hid::sampled_buttons() & (hid::btn(hid::kBtnA) | hid::btn(hid::kBtnB))) != 0;
    const bool edge = confirm && !g_prev_confirm;
    g_prev_confirm = confirm;
    const screens::Top top = screens::top(base, 0);
    const uint8_t off = input_off(base);
    const bool covered = top.screen && top.cls != L::kTalkClass;
    if ((!covered && !off) || top.screen != g_choice_cover) {
        g_choice_cover = top.screen;
        g_ignored_presses = 0;
        g_first_ignored_s = 0;
    }
    if (!covered && !off) return false;
    if (edge && !g_ignored_presses++) g_first_ignored_s = now_s();
    if (g_ignored_presses < kStuckAdvancePresses || now_s() - g_first_ignored_s < kStuckChoiceSeconds) return false;
    NXLOG_W(kTag, "talk: talk %u choices %u got no button for %.1f s and %u A/B presses (top screen 0x%x, buttons locked 0x%x): %s", g_talk, g_wait_seq,
            now_s() - g_first_ignored_s, g_ignored_presses, top.cls, off, off ? "unlocked" : "closed, answered with the cancel entry");
    if (!off) return true;
    free_input(c, base, "for the list");   // the player can answer it then
    g_ignored_presses = 0;
    g_first_ignored_s = 0;
    return false;
}

// Has the player read on, or picked?
void poll(::Ctx* c, uint64_t base) {
    if (g_wait == Wait::None || ++g_wait_frames < kSettleFrames) return;
    if (g_wait == Wait::Advance) {
        const int32_t showing = static_cast<int32_t>(guest::call(c, base + L::kWinShowing, 0));
        const bool up = win(c, base, L::kWinUp);
        if (showing == -1 && up) {
            bool up_ok = watch_text(c, base);
            const bool confirm = (hid::sampled_buttons() & (hid::btn(hid::kBtnA) | hid::btn(hid::kBtnB))) != 0;
            const bool edge = confirm && !g_prev_confirm;
            g_prev_confirm = confirm;
            const TextPlace t = text_place(c, base);
            if (!t.writer) {
                g_ignored_presses = 0;
                g_first_ignored_s = 0;
                g_stuck_has_writer = false;
                g_stuck_still_s = 0;
                g_stuck_log_s = 0;
            } else {
                const double now = now_s();
                const uint64_t read = guest::rd<uint64_t>(t.writer + L::kTextWriterRead);
                const uint64_t shown = guest::rd<uint64_t>(t.writer + L::kTextWriterShown);
                const uint16_t state = guest::rd<uint16_t>(t.writer + L::kTextWriterState);
                const bool moved = !g_stuck_has_writer || read != g_stuck_read || shown != g_stuck_shown || state != g_stuck_state;
                const bool finished = state == L::kTextWriterDone || (state == L::kTextWriterWaitsForKey && shown);
                g_stuck_has_writer = true;
                g_stuck_read = read;
                g_stuck_shown = shown;
                g_stuck_state = state;
                if (moved) {
                    g_stuck_still_s = now;
                    g_stuck_log_s = 0;
                    g_ignored_presses = 0;
                    g_first_ignored_s = 0;
                } else {
                    // After page 1 has come up (g_text_log_s == 0), a later page can still stall in a non-finished state
                    // (e.g. a held inline tag wait). Log it and stop sending StillUp so the server's unseen timeout can recover.
                    if (!finished && !g_text_log_s && g_stuck_still_s > 0 && now - g_stuck_still_s >= kTypeSeconds) {
                        up_ok = false;
                        if (now >= g_stuck_log_s) {
                            log_text(base, t, "stalled mid-page");
                            g_stuck_log_s = now + kTypeAgainSeconds;
                        }
                    }
                    const bool can_escape = finished || (g_stuck_still_s > 0 && now - g_stuck_still_s >= kStuckStillSeconds);
                    if (!can_escape) {
                        g_ignored_presses = 0;
                        g_first_ignored_s = 0;
                    } else if (edge) {
                        if (!g_ignored_presses) g_first_ignored_s = now;
                        ++g_ignored_presses;
                    }
                    if (g_ignored_presses >= kStuckAdvancePresses && now - g_first_ignored_s >= kStuckAdvanceSeconds) {
                        NXLOG_W(kTag, "talk: talk %u message %u did not advance after %u A/B presses over %.1f s (writer state %u, top screen 0x%x): closing stuck window",
                                g_talk, g_wait_seq, g_ignored_presses, now - g_first_ignored_s, state, screens::top(base, 0).cls);
                        close_window(c, base, 0, "window did not answer A/B presses");
                        g_wait = Wait::None;
                        reset_stuck_advance();
                        return answer(proto::AnswerType::Advance, g_wait_seq);
                    }
                }
            }
            if (up_ok) still_up();
            return;
        }
        NXLOG_I(kTag, "talk: talk %u message %u read on after %.2f s (showing %d, window %s)", g_talk, g_wait_seq, now_s() - g_text_s, showing,
                up ? "up" : "gone");
        if (!up) g_window = 0;   // it went down by itself: a later window in this slot is not the server's
        g_wait = Wait::None;
        return answer(proto::AnswerType::Advance, g_wait_seq);
    }
    const int32_t picked = static_cast<int32_t>(guest::call(c, base + L::kWinPicked, 0));
    const bool open = win(c, base, L::kWinChoiceDone);
    if (picked < 0 && open && !choice_stuck(c, base)) return still_up();
    const uint32_t index = static_cast<uint32_t>(guest::call(c, base + L::kWinPickedIndex, 0));
    if (open) guest::call(c, base + L::kWinChoiceClose, 0);
    if (win(c, base, L::kWinChoiceDone2)) guest::call(c, base + L::kWinChoiceClose2, 0);
    NXLOG_I(kTag, "talk: talk %u choices %u: picked text 0x%x index %d (list %s)", g_talk, g_wait_seq, picked < 0 ? 0u : unsigned(picked),
            static_cast<int32_t>(index), open ? "open" : "gone");
    g_wait = Wait::None;
    if (picked < 0 || index >= g_ids.size()) return answer_cancel(g_wait_seq);
    answer(proto::AnswerType::Choice, g_wait_seq, static_cast<uint8_t>(index), static_cast<uint16_t>(picked));
}

// The item this player has selected: the server's game cannot know it.
void put_hand(uint64_t base, proto::Intent* in) {
    item_out::Hand h;
    std::vector<proto::BagSlot> bag;
    in->bar = item_out::kNoPlaceSent;
    if (!item_out::read(base, players::in_slot(base, 0), &h) || !bag::read_online(base, &bag) || h.place >= bag.size()) return;
    in->bar = static_cast<uint8_t>(h.place);
    in->item = bag[h.place].count ? bag[h.place].item : 0;
    in->count = in->item && h.out ? 1 : 0;
}

// An event of this game's own runs or waits, such as a tutorial.
bool lane_busy(uint64_t base) {
    const uint64_t q = guest::deref(base + L::kEventQueue), r = guest::deref(base + L::kEventRunners);
    if (!q || !r) return false;
    return guest::rd<uint32_t>(q + L::kQueuePending) || guest::rd<uint32_t>(r + L::kRunnerNow) < L::kRunnerIdleFrom ||
           guest::rd<uint32_t>(r + L::kRunnerNext) < L::kRunnerIdleFrom;
}

// The first Inspect at a doll queues its tutorial and then the question. The game's own queue shows one after the other; the question comes
// from the server here, so it is asked for once the tutorial is closed. Both at once leave two windows that wait for each other.
struct Inspect {
    proto::Intent in;
    uint16_t actor = 0;
    double since_s = 0;   // 0: none
};
Inspect g_inspect;
Inspect g_plate;   // the talk about food on a plate, until the talk line is free
constexpr double kInspectSeconds = 120.0;

void send_ask(uint64_t base, uint16_t actor, proto::Intent in) {
    if (g_talk || g_ask_s) {
        NXLOG_I(kTag, "talk: press at actor 0x%x ignored: %s", actor, g_talk ? "a talk runs" : "an ask is under way");
        return;
    }
    // The server refuses it and the player is told, but it then knows that somebody waits for the talk that runs.
    if (g_line_busy.load(std::memory_order_relaxed))
        NXLOG_I(kTag, "talk: press at actor 0x%x: the talk line is taken by somebody else, asked anyway", actor);
    const uint64_t creature = residents::actor_by_id(base, actor);
    // A doll names nobody while Drifloon is not here: the server's scene makes it.
    const uint32_t nobody = in.swap == proto::Intent::kTalkCraftInspect ? L::kDrifloonChara : L::kCharaCount;
    const uint32_t chara = creature ? residents::chara_of(base, creature) : nobody;
    if (chara >= L::kCharaCount) {
        NXLOG_W(kTag, "talk: press at actor 0x%x: no creature has that number here, nothing asked", actor);
        return;
    }
    in.type = proto::IntentType::Talk;
    in.chara = static_cast<uint16_t>(chara);
    in.actor = actor;
    put_hand(base, &in);
    search::read(players::in_slot(base, 0), &in.search);   // the server's game cannot know that either
    input::queue_intent(in);
    g_ask_s = now_s();
    own(true);
    NXLOG_I(kTag, "talk: asked for a talk with creature %u (actor 0x%x); selected bag place %u, item 0x%x, %s; searching for creature %u",
            chara, actor, in.bar, in.item, in.count ? "held out" : "not held out", in.search);
}
}  // namespace

void install(HookSet& hooks, uint64_t base) {
    g_base = base;
    hooks.add_entry(base + L::kTextExpand, &expand_ours);
    if constexpr (L::kTalkTagActor != 0) hooks.add_entry(base + L::kTalkTagActor, &resolve_tag_actor);
}

void clear(const char* why) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_in.clear();
    g_out.clear();
    g_clear = why;
    g_line_busy.store(false, std::memory_order_relaxed);
}

void on_present(const proto::Present& p) {
    if (p.type == proto::PresentType::Line) {
        const bool busy = p.value != 0;
        if (g_line_busy.exchange(busy, std::memory_order_relaxed) != busy)
            NXLOG_I(kTag, "talk: the talk line is %s", busy ? "taken: a press only gets the busy line" : "free");
        return;
    }
    std::lock_guard<std::mutex> lk(g_mu);
    g_in.push_back(p);
}

void ask(uint64_t base, uint16_t actor) { send_ask(base, actor, {}); }

void ask_swap(uint64_t base, uint16_t actor, uint8_t swap, const uint32_t (&items)[4]) {
    proto::Intent in;
    in.swap = swap;
    std::copy(std::begin(items), std::end(items), std::begin(in.swap_items));
    NXLOG_I(kTag, "talk: swap %u at the stand of actor 0x%x: item 0x%x x%u for item 0x%x x%u", swap, actor, items[0], items[1], items[2], items[3]);
    send_ask(base, actor, in);
}

void ask_craft_inspect(uint64_t base, uint16_t actor, uint16_t param) {
    proto::Intent in;
    in.swap = proto::Intent::kTalkCraftInspect;
    in.swap_items[0] = param;
    const bool wait = lane_busy(base);
    NXLOG_I(kTag, "talk: craft-station inspect at actor 0x%x (param 0x%x)%s", actor, param, wait ? ": asked after the tutorial that is shown first" : "");
    if (wait) g_inspect = {in, actor, now_s()};
    else send_ask(base, actor, in);
}

void ask_worn_take(uint64_t base, uint16_t actor) {
    proto::Intent in;
    in.swap = proto::Intent::kTalkWornTake;
    NXLOG_I(kTag, "talk: take back worn items from actor 0x%x", actor);
    send_ask(base, actor, in);
}

void ask_plate_food(uint16_t actor, uint32_t item) {
    proto::Intent in;
    in.swap = proto::Intent::kTalkPlateFood;
    in.swap_items[0] = item;
    NXLOG_I(kTag, "talk: creature actor 0x%x noticed the food 0x%x on a plate%s", actor, item, g_plate.since_s ? "; it replaces the one that waited" : "");
    g_plate = {in, actor, now_s()};
}

void game_frame(::Ctx* c, uint64_t base, bool stage_up) {
    if (!c || !base) return;
    std::string why;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        why.swap(g_clear);
    }
    if (why.empty() && !stage_up && (g_talk || g_ask_s || g_held_body || g_hud_until)) why = "the area went away";
    if (!why.empty() && (g_talk || g_ask_s || g_window || g_held_body || g_hud_until)) finish(c, base, stage_up, why.c_str());
    if (!stage_up || !why.empty()) g_inspect = g_plate = {};
    if (!stage_up) return;
    if (g_inspect.since_s && now_s() - g_inspect.since_s > kInspectSeconds) {
        NXLOG_W(kTag, "talk: the tutorial before the question at actor 0x%x is open for %.0f s: the question is dropped", g_inspect.actor, kInspectSeconds);
        g_inspect = {};
    } else if (g_inspect.since_s && !lane_busy(base)) {
        const Inspect next = std::exchange(g_inspect, {});
        send_ask(base, next.actor, next.in);
    }
    if (g_plate.since_s && now_s() - g_plate.since_s > kInspectSeconds) {
        NXLOG_W(kTag, "talk: the talk line was not free for %.0f s: the talk about food 0x%x on a plate is dropped, put the food there again", kInspectSeconds,
                g_plate.in.swap_items[0]);
        g_plate = {};
    } else if (g_plate.since_s && !g_talk && !g_ask_s && !g_line_busy.load(std::memory_order_relaxed) && !lane_busy(base)) {
        const Inspect next = std::exchange(g_plate, {});
        send_ask(base, next.actor, next.in);
    }
    if (g_ask_s && now_s() - g_ask_s > kAskSeconds) {
        NXLOG_W(kTag, "talk: the server answered an ask with neither a start nor an end for %.0f s: the player may ask again", kAskSeconds);
        notice::too_busy("no answer to an ask for a talk");
        g_ask_s = 0;
        if (!g_talk) own(false);
    }
    for (;;) {
        proto::Present p;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_in.empty()) break;
            p = std::move(g_in.front());
            g_in.pop_front();
        }
        if (step(c, base, p)) continue;
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_clear.empty()) g_in.push_front(std::move(p));
        break;
    }
    if (!g_talk) {
        if (g_hud_until) {
            const bool menu = screens::top(base, 0).cls != 0;
            const bool lost = !players::in_slot(base, 0);
            if (menu || lost || now_s() >= g_hud_until)
                release_hud_grace(c, base, stage_up, menu ? "a menu opened" : lost ? "the body went away" : "grace ended");
        }
        if (g_hud_left) free_hud(c, base);
        return;
    }
    if (hid::sampled_buttons()) g_pressed = true;
    hold(c, base, players::in_slot(base, 0));
    poll(c, base);
}

bool talking() { return g_talk || g_ask_s; }

bool pressed() { return std::exchange(g_pressed, false); }

std::vector<proto::Answer> take_answers() {
    std::lock_guard<std::mutex> lk(g_mu);
    std::vector<proto::Answer> v;
    v.swap(g_out);
    return v;
}

}  // namespace nxrt::games::pkp::world::terminal::talk

// The client lift's talk availability asks this first: while it is 1 a creature is "busy", for the prompt and for the press. Only for this
// player's own talk: while somebody else holds the server's line the press must get through to ask(), which tells the player.
extern "C" uint32_t pkp_client_talk_line_busy() {
    namespace t = nxrt::games::pkp::world::terminal::talk;
    return t::g_own.load(std::memory_order_relaxed) ? 1u : 0u;
}

// The client lift's notes on what it offers and what a press may start.
extern "C" void pkp_client_talk_offer_log(uint64_t resident, uint32_t slot, uint32_t offered, uint32_t prompt, uint32_t available) {
    using namespace nxrt::games::pkp;
    static uint64_t last_resident = 0;
    static uint32_t last[3] = {~0u, ~0u, ~0u};
    static uint32_t repeats = 0;
    const bool same = resident == last_resident && offered == last[0] && prompt == last[1] && available == last[2];
    if (same && ++repeats % 300u) return;
    if (!same) repeats = 0;
    last_resident = resident;
    last[0] = offered, last[1] = prompt, last[2] = available;
    const uint64_t at = resident + layout::kResidentCharaField;
    NXLOG_I(world::proto::kTag, "client talk-offer: resident=%u slot=%u offered=%u prompt=%u avail=%u%s",
            resident && guest::ok(at, 4) ? guest::rd<uint32_t>(at) : ~0u, slot, offered, prompt, available, same ? " (periodic)" : "");
}

extern "C" void pkp_client_talk_start_check_log(uint32_t actor, uint32_t allowed) {
    NXLOG_I(nxrt::games::pkp::world::proto::kTag, "client talk-press check: actor=0x%x allowed=%u", actor, allowed);
}
