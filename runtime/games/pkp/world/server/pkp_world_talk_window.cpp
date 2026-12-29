// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the message window of the talk the server runs (pkp_world_talk_window.h).
#include "world/server/pkp_world_talk_window.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_language.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/server/pkp_world_talk_text.h"
#include "world/shared/pkp_world_text_args.h"

namespace nxrt::games::pkp::world::server::talk_window {
namespace {

using proto::kTag;
namespace L = layout;

enum Fn : unsigned {
    CanOpen, Open, OpenTimed, CanNext, Next, Showing, Auto, Choices, ChoiceArg, Picked, PickedIndex,
    ChoiceDone, ChoiceClose, ChoiceDone2, ChoiceClose2, Up, UpClosable, Close, CloseStyle, kFns
};
constexpr const char* kFnNames[kFns] = {"can-open", "open", "open-timed", "can-next", "next", "showing", "auto", "choices", "choice-arg",
                                        "picked", "picked-index", "choice-done", "choice-close", "choice-done2", "choice-close2", "up",
                                        "up-closable", "close", "close-style"};
constexpr uint64_t kFnAddr[kFns] = {L::kWinCanOpen, L::kWinOpen, L::kWinOpenTimed, L::kWinCanNext, L::kWinNext, L::kWinShowing, L::kWinAuto,
                                    L::kWinChoices, L::kWinChoiceArg, L::kWinPicked, L::kWinPickedIndex, L::kWinChoiceDone,
                                    L::kWinChoiceClose, L::kWinChoiceDone2, L::kWinChoiceClose2, L::kWinUp, L::kWinUpClosable, L::kWinClose,
                                    L::kWinCloseStyle};

struct Window {
    uint32_t talk = 0;   // 0: no talk
    bool up = false, showing = false, choosing = false, timed = false;
    int32_t picked = -1;
    uint32_t picked_index = 0, seq = 0;
    std::vector<uint16_t> ids;
    unsigned cancel = 0;
    std::array<uint64_t, kFns> calls{};
};

uint64_t g_base = 0;
Window g_win;
bool g_live = false;
std::vector<proto::Present> g_shown;
uint32_t g_seq = 0;

std::string text_line(const proto::TextPair& t) {
    std::string s = t.expanded.size() > 160 ? t.expanded.substr(0, 160) + "..." : t.expanded;
    for (char& ch : s)
        if (ch == '\n' || ch == '\r') ch = '|';
    return s;
}

// The text at `ref` as the player will see it.
void add_text(::Ctx* c, uint64_t ref, std::vector<proto::TextPair>* out) {
    proto::TextPair t;
    std::string why;
    if (!talk_text::resolve(c, g_base, ref, &t, &why))
        NXLOG_W(kTag, "talk window: talk %u: text kind 0x%x id 0x%x not resolved (%s): the player's game expands it itself", g_win.talk,
                guest::rd<uint32_t>(ref), guest::rd<uint16_t>(ref + L::kTextRefTextId), why.c_str());
    else if (const unsigned left = talk_text::tags_left(t.expanded))
        NXLOG_W(kTag, "talk window: talk %u: text kind 0x%x id 0x%x still holds %u tags: \"%s\"", g_win.talk, guest::rd<uint32_t>(ref),
                guest::rd<uint16_t>(ref + L::kTextRefTextId), left, text_line(t).c_str());
    out->push_back(std::move(t));   // one per message or entry, empty when it failed, so the entries keep their places
}

// Copies a text ref (`bytes` = kMessageBytes or kTextRefBytes), turns its args pointer into an offset, extracts any
// kTextArgTypePtr strings into `out_arg_strs`, and zeroes every server pointer so no server address crosses the wire.
std::vector<uint8_t> pack_text_ref(uint64_t ref, size_t bytes, std::vector<std::string>* out_arg_strs, std::string* line) {
    std::vector<uint8_t> b(bytes);
    if (guest::ok(ref, bytes)) std::memcpy(b.data(), reinterpret_cast<const void*>(ref), bytes);
    const uint64_t args = guest::rd<uint64_t>(ref + proto::kMessageArgsPtr);
    const uint64_t off = args >= ref && args < ref + bytes ? args - ref : 0;
    std::memcpy(b.data() + proto::kMessageArgsPtr, &off, sizeof off);
    const uint64_t n = guest::rd<uint64_t>(ref + L::kTextRefArgsCount);
    if (line) {
        char t[160];
        std::snprintf(t, sizeof t, "text kind 0x%x id 0x%x (%u), %llu args%s", guest::rd<uint32_t>(ref),
                      guest::rd<uint16_t>(ref + L::kTextRefTextId), guest::rd<uint16_t>(ref + L::kTextRefTextId),
                      static_cast<unsigned long long>(n), off ? "" : " (the args pointer is not inside the object: sent as 0)");
        *line = t;
    }
    out_arg_strs->clear();
    if (off && n) {
        const uint64_t cap = std::min<uint64_t>(n, proto::kMessageArgCount);
        for (uint64_t i = 0; i < cap; ++i) {
            const size_t e_off = static_cast<size_t>(off + i * proto::kMessageArgSize);
            if (e_off + proto::kMessageArgSize > bytes) break;
            const uint32_t ty = guest::rd<uint32_t>(ref + e_off);
            if (line) {
                char t[48];
                std::snprintf(t, sizeof t, "%s arg %llu type %u", i ? "," : ":", static_cast<unsigned long long>(i), ty);
                *line += t;
            }
            if (ty == L::kTextArgTypePtr) {
                const uint64_t ptr = guest::rd<uint64_t>(ref + e_off + L::kTextArgPtrOff);
                if (out_arg_strs->size() <= i) out_arg_strs->resize(static_cast<size_t>(i) + 1);
                if (ptr) (*out_arg_strs)[static_cast<size_t>(i)] = text_args::read_str(ptr, proto::kTextMax);
                const uint64_t zero = 0;
                std::memcpy(b.data() + e_off + L::kTextArgPtrOff, &zero, sizeof zero);
            }
        }
    }
    return b;
}

// Snapshots the lane-0 event runner's script registers (u16 kRunnerEvent + [kRunnerRegsFrom..kRunnerSlot)) so a player's game can run
// kTextExpand itself. The pointers to the runner's lists, its object, kRunnerPointerWords and its two tables are zeroed: an address of the
// server means nothing there. The text code reads none of the tables, and the player's game keeps its own.
void pack_runner_regs(std::vector<uint8_t>* out) {
    out->clear();
    const uint64_t er = guest::deref(g_base + L::kEventRunners);
    if (!er || !guest::ok(er, L::kRunnerSize)) return;
    static_assert(proto::kRunnerRegsImage == 2 + L::kRunnerRegsBytes);
    out->resize(proto::kRunnerRegsImage);
    const uint16_t ev = guest::rd<uint16_t>(er + L::kRunnerEvent);
    std::memcpy(out->data(), &ev, sizeof ev);
    std::memcpy(out->data() + 2, reinterpret_cast<const void*>(er + L::kRunnerRegsFrom), L::kRunnerRegsBytes);
    auto zero_field = [&](uint64_t field_off, size_t sz) {
        if (field_off >= L::kRunnerRegsFrom && field_off + sz <= L::kRunnerSlot)
            std::memset(out->data() + 2 + (field_off - L::kRunnerRegsFrom), 0, sz);
    };
    zero_field(L::kRunnerActorArray, 8);
    zero_field(L::kRunnerPartArray, 8);
    zero_field(L::kRunnerObject, 8);
    for (const uint64_t at : L::kRunnerPointerWords) zero_field(at, 8);
    for (const L::RunnerTable& t : L::kRunnerTables) zero_field(t.at, t.bytes);
}

void show_message(::Ctx* c, uint64_t m, uint8_t mode) {
    Window& w = g_win;
    proto::Present p;
    p.type = proto::PresentType::Message;
    p.seq = next_seq();
    p.mode = mode;
    p.lang = static_cast<uint8_t>(language::index(g_base));
    std::string line;
    p.msg = pack_text_ref(m, proto::kMessageBytes, &p.msg_arg_strs, &line);
    pack_runner_regs(&p.image);
    add_text(c, m, &p.texts);
    w.up = w.showing = true;
    w.timed = mode == 2;
    w.picked = -1;
    w.seq = p.seq;
    NXLOG_I(kTag, "talks: talk %u message %u (%s): %s; %zu bytes of text, %u tags left; \"%s\"", w.talk, p.seq,
            mode == 0 ? "new window" : mode == 1 ? "next text" : "timed window", line.c_str(), p.texts[0].expanded.size(),
            talk_text::tags_left(p.texts[0].expanded), text_line(p.texts[0]).c_str());
    g_shown.push_back(std::move(p));
}

void show_choices(::Ctx* c, uint64_t list) {
    Window& w = g_win;
    proto::Present p;
    p.type = proto::PresentType::Choices;
    p.seq = next_seq();
    p.lang = static_cast<uint8_t>(language::index(g_base));
    const uint32_t n = guest::rd<uint8_t>(list + proto::kChoiceTailAt);
    std::string line;
    char t[48];
    for (uint32_t i = 0; i < n && i < proto::kChoiceMax; ++i) {
        const uint64_t e = list + i * proto::kChoiceEntry;
        p.choice_kinds.push_back(guest::rd<uint32_t>(e + proto::kChoiceKind));
        p.choice_ids.push_back(guest::rd<uint16_t>(e + proto::kChoiceId));
        std::vector<std::string> arg_strs;
        p.choice_refs.push_back(pack_text_ref(e + proto::kChoiceKind, proto::kTextRefBytes, &arg_strs, nullptr));
        p.choice_arg_strs.push_back(std::move(arg_strs));
        add_text(c, e + proto::kChoiceKind, &p.texts);   // the entry's text ref starts at its kind
        std::snprintf(t, sizeof t, "%s0x%x ", i ? ", " : "", p.choice_ids.back());
        line += t + ("\"" + text_line(p.texts.back()) + "\"");
    }
    std::memcpy(p.choice_tail, reinterpret_cast<const void*>(list + proto::kChoiceTailAt), sizeof p.choice_tail);
    pack_runner_regs(&p.image);
    w.ids = p.choice_ids;
    w.cancel = guest::rd<uint32_t>(list + proto::kChoiceTailAt + 4);
    w.choosing = true;
    w.picked = -1;
    w.seq = p.seq;
    NXLOG_I(kTag, "talks: talk %u choices %u: %u entries [%s], cancel index %u%s", w.talk, p.seq, n, line.c_str(), w.cancel,
            n > proto::kChoiceMax ? " (more than the list holds: cut)" : "");
    g_shown.push_back(std::move(p));
}

void close(uint8_t mode) {
    Window& w = g_win;
    if (!w.up) return;
    w.up = w.showing = w.choosing = false;
    NXLOG_I(kTag, "talks: talk %u window closed (%s)", w.talk, mode ? "close style" : "close");
    proto::Present p;
    p.type = proto::PresentType::Close;
    p.mode = mode;
    g_shown.push_back(std::move(p));
}

template <unsigned F>
int on_win(::Ctx* c, uint64_t, void*) {
    if (!g_live || (c->x[0] & 0xff) != 0) return 0;   // only the talk's own tick, only its lane's window
    Window& w = g_win;
    ++w.calls[F];
    uint64_t r = 0;
    switch (F) {
        case CanOpen: r = w.up ? 0 : 1; break;
        case Open:
        case OpenTimed:
        case Next:
            if (!guest::ok(c->x[1], proto::kMessageBytes)) {
                NXLOG_W(kTag, "talk window: talk %u %s with no message object (x1 0x%llx): nothing shown", w.talk, kFnNames[F],
                        static_cast<unsigned long long>(c->x[1]));
                break;
            }
            show_message(c, c->x[1], F == Open ? 0 : F == Next ? 1 : 2);
            r = F == Next ? 1 : w.seq;
            break;
        case CanNext: r = w.up ? 1 : 0; break;
        case Showing: r = w.showing ? 1 : 0; break;
        case Auto: r = 0; break;
        case Choices:
            if (!guest::ok(c->x[1], proto::kChoiceListBytes)) {
                NXLOG_W(kTag, "talk window: talk %u choices with no list (x1 0x%llx): refused", w.talk, static_cast<unsigned long long>(c->x[1]));
                break;
            }
            show_choices(c, c->x[1]);
            r = 1;
            break;
        case ChoiceArg:
            for (auto it = g_shown.rbegin(); it != g_shown.rend(); ++it)
                if (it->type == proto::PresentType::Choices) {
                    it->value = static_cast<uint32_t>(c->x[1]);
                    break;
                }
            break;
        case Picked: r = static_cast<uint32_t>(w.picked); break;
        case PickedIndex: r = w.picked_index; break;
        case ChoiceDone:
        case ChoiceDone2: r = 0; break;   // the pick already took the list down here
        case ChoiceClose:
        case ChoiceClose2: break;
        case Up:
        case UpClosable: r = w.up ? 1 : 0; break;
        case Close: close(0); break;
        case CloseStyle: close(1); break;
        default: break;
    }
    c->x[0] = r;
    return 1;
}

template <unsigned... F>
void add_all(HookSet& hooks, uint64_t base, std::integer_sequence<unsigned, F...>) {
    (hooks.add_entry(base + kFnAddr[F], &on_win<F>), ...);
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    stop();
    g_base = base;
    add_all(hooks, base, std::make_integer_sequence<unsigned, kFns>{});
}

void stop() {
    g_base = 0;
    g_live = false;
    g_win = {};
    g_shown.clear();
}

void begin(uint32_t talk) {
    g_win = {};
    g_win.talk = talk;
}

void end() {
    close(0);
    g_win = {};
    g_live = false;
}

void live(bool on) { g_live = on && g_win.talk != 0; }

uint32_t next_seq() { return ++g_seq; }

std::vector<proto::Present> take() {
    std::vector<proto::Present> v;
    v.swap(g_shown);
    return v;
}

bool waiting(Wait* w) {
    if (g_win.choosing && g_win.picked < 0) {
        *w = Wait{proto::PresentType::Choices, g_win.seq, g_win.ids.size(), g_win.cancel};
        return true;
    }
    if (g_win.showing || (g_win.timed && g_win.picked < 0)) {
        *w = Wait{proto::PresentType::Message, g_win.seq, 0, 0};
        return true;
    }
    return false;
}

void closed_by_player() {
    if (!g_win.up) return;
    g_win.up = g_win.showing = g_win.choosing = false;
    NXLOG_I(kTag, "talks: talk %u window closed (by a command on the player's screen)", g_win.talk);
}

void close_before_screen() { close(0); }

bool answer(const proto::Answer& a, std::string* why) {
    Wait w;
    if (!waiting(&w)) {
        *why = "the window waits for nothing";
        return false;
    }
    if (a.seq != w.seq) {
        *why = "the window waits on " + std::to_string(w.seq);
        return false;
    }
    if (w.type == proto::PresentType::Message) {
        if (a.type != proto::AnswerType::Advance) {
            *why = "a message waits for an advance";
            return false;
        }
        g_win.showing = false;
        if (g_win.timed) {
            g_win.picked = 0;
            g_win.picked_index = 0;
        }
        return true;
    }
    if (a.type != proto::AnswerType::Choice || a.index >= w.n) {
        *why = a.type != proto::AnswerType::Choice ? "a choice list waits for a pick" : "index " + std::to_string(a.index) + " of " + std::to_string(w.n);
        return false;
    }
    if (a.text_id != g_win.ids[a.index])
        NXLOG_I(kTag, "talk window: talk %u pick %u says text 0x%x, the list has 0x%x there (the server's list counts)", g_win.talk, a.index,
                a.text_id, g_win.ids[a.index]);
    g_win.picked = g_win.ids[a.index];
    g_win.picked_index = a.index;
    g_win.choosing = false;
    return true;
}

std::string census() {
    std::string s;
    char t[48];
    for (unsigned f = 0; f < kFns; ++f) {
        if (!g_win.calls[f]) continue;
        std::snprintf(t, sizeof t, "%s%s %llu", s.empty() ? "" : ", ", kFnNames[f], static_cast<unsigned long long>(g_win.calls[f]));
        s += t;
    }
    return s.empty() ? "no window calls" : s;
}

}  // namespace nxrt::games::pkp::world::server::talk_window
