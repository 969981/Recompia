// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the message window of a lane that runs a player's talk (pkp_world_talk_window.h).
#include "world/server/pkp_world_talk_window.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"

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

struct Lane {
    bool bound = false, up = false, showing = false, choosing = false, timed = false;
    int32_t picked = -1;
    uint32_t picked_index = 0, seq = 0;
    std::vector<uint16_t> ids;
    unsigned cancel = 0;
    std::array<uint64_t, kFns> calls{};
};

uint64_t g_base = 0;
std::array<Lane, kLanes> g_lanes{};
std::vector<Shown> g_shown;
uint32_t g_seq = 0;

// The message object as sent: its bytes, the args pointer made an offset into them (a client points it at its own copy).
std::vector<uint8_t> copy_message(uint64_t m, std::string* line) {
    std::vector<uint8_t> b(proto::kMessageBytes);
    std::memcpy(b.data(), reinterpret_cast<const void*>(m), b.size());
    const uint64_t args = guest::rd<uint64_t>(m + proto::kMessageArgsPtr);
    const uint64_t off = args >= m && args < m + proto::kMessageBytes ? args - m : 0;
    std::memcpy(b.data() + proto::kMessageArgsPtr, &off, sizeof off);
    const uint64_t n = guest::rd<uint64_t>(m + 0x18);
    char t[160];
    std::snprintf(t, sizeof t, "text kind 0x%x id 0x%x (%u), %llu args%s", guest::rd<uint32_t>(m), guest::rd<uint16_t>(m + 8), guest::rd<uint16_t>(m + 8),
                  static_cast<unsigned long long>(n), off ? "" : " (the args pointer is not inside the object: sent as 0)");
    *line = t;
    for (uint64_t i = 0; i < n && i < proto::kMessageArgCount && off; ++i) {
        std::snprintf(t, sizeof t, "%s arg %llu type %u", i ? "," : ":", static_cast<unsigned long long>(i),
                      guest::rd<uint32_t>(m + off + i * proto::kMessageArgSize));
        *line += t;
    }
    return b;
}

void show_message(unsigned lane, uint64_t m, uint8_t mode) {
    Lane& l = g_lanes[lane];
    Shown s;
    s.lane = lane;
    s.type = proto::PresentType::Message;
    s.seq = ++g_seq;
    s.mode = mode;
    std::string line;
    s.msg = copy_message(m, &line);
    l.up = l.showing = true;
    l.timed = mode == 2;
    l.picked = -1;
    l.seq = s.seq;
    NXLOG_I(kTag, "talk window: lane %u message %u (%s): %s; waits for the causer's advance", lane, s.seq,
            mode == 0 ? "new window" : mode == 1 ? "next text" : "timed window", line.c_str());
    g_shown.push_back(std::move(s));
}

void show_choices(unsigned lane, uint64_t list) {
    Lane& l = g_lanes[lane];
    Shown s;
    s.lane = lane;
    s.type = proto::PresentType::Choices;
    s.seq = ++g_seq;
    const uint32_t n = guest::rd<uint8_t>(list + proto::kChoiceTailAt);   // u8 (0x4506e0)
    std::string line;
    char t[48];
    for (uint32_t i = 0; i < n && i < proto::kChoiceMax; ++i) {
        s.kinds.push_back(guest::rd<uint32_t>(list + i * proto::kChoiceEntry + proto::kChoiceKind));
        s.ids.push_back(guest::rd<uint16_t>(list + i * proto::kChoiceEntry + proto::kChoiceId));
        std::snprintf(t, sizeof t, "%s0x%x (kind 0x%x)", i ? ", " : "", s.ids.back(), s.kinds.back());
        line += t;
    }
    std::memcpy(s.tail, reinterpret_cast<const void*>(list + proto::kChoiceTailAt), sizeof s.tail);
    l.ids = s.ids;
    l.cancel = guest::rd<uint32_t>(list + proto::kChoiceTailAt + 4);
    l.choosing = true;
    l.picked = -1;
    l.seq = s.seq;
    NXLOG_I(kTag, "talk window: lane %u choices %u: %u entries [%s], cancel index %u%s; waits for the causer's pick", lane, s.seq, n, line.c_str(),
            l.cancel, n > proto::kChoiceMax ? " (more than the list holds: cut)" : "");
    g_shown.push_back(std::move(s));
}

void close(unsigned lane, uint8_t mode) {
    Lane& l = g_lanes[lane];
    if (!l.up) return;
    l.up = l.showing = l.choosing = false;
    Shown s;
    s.lane = lane;
    s.type = proto::PresentType::Close;
    s.mode = mode;
    NXLOG_I(kTag, "talk window: lane %u window closed (%s)", lane, mode ? "close style" : "close");
    g_shown.push_back(std::move(s));
}

template <unsigned F>
int on_win(::Ctx* c, uint64_t, void*) {
    if (!g_base) return 0;
    const unsigned lane = static_cast<unsigned>(c->x[0] & 0xff);
    if (lane >= kLanes || !g_lanes[lane].bound) return 0;
    Lane& l = g_lanes[lane];
    ++l.calls[F];
    uint64_t r = 0;
    switch (F) {
        case CanOpen: r = l.up ? 0 : 1; break;
        case Open:
        case OpenTimed:
        case Next:
            if (!guest::ok(c->x[1], proto::kMessageBytes)) {
                NXLOG_W(kTag, "talk window: lane %u %s with no message object (x1 0x%llx): nothing shown", lane, kFnNames[F],
                        static_cast<unsigned long long>(c->x[1]));
                break;
            }
            show_message(lane, c->x[1], F == Open ? 0 : F == Next ? 1 : 2);
            r = F == Next ? 1 : l.seq;
            break;
        case CanNext: r = l.up ? 1 : 0; break;
        case Showing: r = l.showing ? 1 : 0; break;
        case Auto: r = 0; break;
        case Choices:
            if (!guest::ok(c->x[1], proto::kChoiceListBytes)) {
                NXLOG_W(kTag, "talk window: lane %u choices with no list (x1 0x%llx): refused", lane, static_cast<unsigned long long>(c->x[1]));
                break;
            }
            show_choices(lane, c->x[1]);
            r = 1;
            break;
        case ChoiceArg:
            for (auto it = g_shown.rbegin(); it != g_shown.rend(); ++it)
                if (it->lane == lane) {
                    if (it->type == proto::PresentType::Choices) it->value = static_cast<uint32_t>(c->x[1]);
                    break;
                }
            break;
        case Picked: r = static_cast<uint32_t>(l.picked); break;
        case PickedIndex: r = l.picked_index; break;
        case ChoiceDone:
        case ChoiceDone2: r = 0; break;   // the pick already took the list down here
        case ChoiceClose:
        case ChoiceClose2: break;
        case Up:
        case UpClosable: r = l.up ? 1 : 0; break;
        case Close: close(lane, 0); break;
        case CloseStyle: close(lane, 1); break;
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
    g_base = base;
    add_all(hooks, base, std::make_integer_sequence<unsigned, kFns>{});
    NXLOG_I(kTag, "talk window: up (%u window functions answered for the lanes that run a player's talk; others run the game's window)", kFns);
}

void stop() {
    g_base = 0;
    g_lanes = {};
    g_shown.clear();
}

void bind(unsigned lane) {
    if (lane >= kLanes) return;
    g_lanes[lane] = Lane{};
    g_lanes[lane].bound = true;
}

void unbind(unsigned lane) {
    if (lane >= kLanes || !g_lanes[lane].bound) return;
    close(lane, 0);
    g_lanes[lane].bound = false;
}

bool bound(unsigned lane) { return lane < kLanes && g_lanes[lane].bound; }

std::vector<Shown> take() {
    std::vector<Shown> v;
    v.swap(g_shown);
    return v;
}

bool waiting(unsigned lane, Wait* w) {
    if (lane >= kLanes || !g_lanes[lane].bound) return false;
    const Lane& l = g_lanes[lane];
    if (l.choosing && l.picked < 0) {
        *w = Wait{proto::PresentType::Choices, l.seq, l.ids.size(), l.cancel};
        return true;
    }
    if (l.showing || (l.timed && l.picked < 0)) {
        *w = Wait{proto::PresentType::Message, l.seq, 0, 0};
        return true;
    }
    return false;
}

bool answer(unsigned lane, const proto::Answer& a, std::string* why) {
    Wait w;
    if (!waiting(lane, &w)) {
        *why = "the lane's window waits for nothing";
        return false;
    }
    if (a.seq != w.seq) {
        *why = "it answers " + std::to_string(a.seq) + ", the window waits on " + std::to_string(w.seq);
        return false;
    }
    Lane& l = g_lanes[lane];
    if (w.type == proto::PresentType::Message) {
        if (a.type != proto::AnswerType::Advance) {
            *why = "a message waits for an advance";
            return false;
        }
        l.showing = false;
        if (l.timed) {
            l.picked = 0;
            l.picked_index = 0;
        }
        return true;
    }
    if (a.type != proto::AnswerType::Choice || a.index >= w.n) {
        *why = a.type != proto::AnswerType::Choice ? "a choice list waits for a pick" : "index " + std::to_string(a.index) + " of " + std::to_string(w.n);
        return false;
    }
    if (a.text_id != l.ids[a.index])
        NXLOG_I(kTag, "talk window: lane %u pick %u says text 0x%x, the list has 0x%x there (the server's list wins)", lane, a.index, a.text_id,
                l.ids[a.index]);
    l.picked = l.ids[a.index];
    l.picked_index = a.index;
    l.choosing = false;
    return true;
}

std::string census(unsigned lane) {
    if (lane >= kLanes) return "no lane";
    std::string s;
    char t[48];
    for (unsigned f = 0; f < kFns; ++f) {
        if (!g_lanes[lane].calls[f]) continue;
        std::snprintf(t, sizeof t, "%s%s %llu", s.empty() ? "" : ", ", kFnNames[f], static_cast<unsigned long long>(g_lanes[lane].calls[f]));
        s += t;
    }
    return s.empty() ? "no window calls" : s;
}

}  // namespace nxrt::games::pkp::world::server::talk_window
