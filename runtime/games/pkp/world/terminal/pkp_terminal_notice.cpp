// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: the game's own notice line (pkp_terminal_notice.h).
#include "world/terminal/pkp_terminal_notice.h"

#include <deque>
#include <mutex>
#include <string>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::terminal::notice {
namespace {

namespace L = layout;
using proto::kTag;
constexpr size_t kMost = 4;

struct Line {
    uint16_t id = 0;     // one of the system lines; 0: where everyone is going
    uint8_t stage = 0;
    double show_s = kShowSeconds;
    std::string why;
    double since_s = 0;
};
uint64_t g_base = 0;
std::mutex g_mu;
std::deque<Line> g_lines;

void add(Line l) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_base) return;
    l.since_s = qpc::seconds();
    if (g_lines.size() >= kMost) g_lines.pop_front();
    g_lines.push_back(std::move(l));
}

// The text as the game's own callers build it: the bank, the text's id and one number (the area). The game puts in the area's name.
bool post_travelling(::Ctx* c, uint8_t stage, uint16_t* id) {
    const uint64_t root = guest::deref(g_base + L::kSaveRoot), word = guest::deref(guest::deref(g_base + L::kNoticeTextWordGot));
    if (!guest::ok(root + L::kVisitedBits, 4) || !word) return false;
    const bool known = stage == L::kPaletteTown || ((guest::rd<uint8_t>(root + L::kVisitedBits + (stage >> 3)) >> (stage & 7)) & 1);
    *id = known ? L::kLineGoingTo : L::kLineGoingToUnknown;
    const uint64_t sp = guest::scratch(c, L::kNoticeTextSize + 0x20), text = sp + 0x10, args = text + L::kNoticeTextArgs;
    guest::wr<uint32_t>(text, L::kNoticeTextBankMenu);
    guest::wr<uint64_t>(text + L::kNoticeTextWord, (word & ~uint64_t{0xffff}) | *id);
    guest::wr<uint64_t>(text + L::kNoticeTextArgList, args);
    guest::wr<uint64_t>(text + L::kNoticeTextArgCount, 1);
    guest::wr<uint64_t>(text + L::kNoticeTextArgRoom, L::kNoticeTextArgMost);
    for (uint64_t i = 0; i < L::kNoticeTextArgMost; ++i) {
        guest::wr<uint32_t>(args + i * L::kNoticeTextArgSize, i ? L::kNoticeTextArgNone : L::kNoticeTextArgNumber);
        guest::wr<uint32_t>(args + i * L::kNoticeTextArgSize + 8, i ? 0 : stage);
    }
    return guest::call(c, g_base + L::kNoticeLine, 0, text, 1, 0, 0, sp) & 1;
}

}  // namespace

void install(uint64_t base) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_base = L::kNoticeLine != 0 && L::kNoticeById != 0 ? base : 0;
    g_lines.clear();
}

void stop() {
    std::lock_guard<std::mutex> lk(g_mu);
    g_base = 0;
    g_lines.clear();
}

void refused(const char* why) { add({L::kLineNotNow, 0, kShowSeconds, why}); }
void too_busy(const char* why) { add({L::kLineTooBusy, 0, kPressSeconds, why}); }
void travelling(uint8_t stage, const char* why) { add({0, stage, kShowSeconds, why}); }
void line(uint16_t id, const char* why) { add({id, 0, id == L::kLineInUse ? kPressSeconds : kLineSeconds, why}); }

void clear() {
    std::lock_guard<std::mutex> lk(g_mu);
    g_lines.clear();
}

void game_frame(::Ctx* c, bool up) {
    Line l;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_base || g_lines.empty()) return;
        l = g_lines.front();
    }
    const double waited = qpc::seconds() - l.since_s;
    uint16_t id = l.id;
    const bool shown = up && (!l.id ? post_travelling(c, l.stage, &id)
                                    : (guest::call(c, g_base + L::kNoticeById, 0, id, 0, 0, 0, guest::scratch(c)) & 1) != 0);
    if (!shown && waited < l.show_s) return;
    if (shown) NXLOG_I(kTag, "notice: line 0x%x (area %u) taken by the game %.2f s after it was due: %s", id, l.stage, waited, l.why.c_str());
    else NXLOG_W(kTag, "notice: NOT shown, the game did not take the line within %.0f s (line 0x%x, area %s): %s", l.show_s, l.id, up ? "up" : "not up", l.why.c_str());
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_lines.empty() && g_lines.front().since_s == l.since_s) g_lines.pop_front();
}

}  // namespace nxrt::games::pkp::world::terminal::notice
