// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: the game's own notice line (pkp_terminal_notice.h).
#include "world/terminal/pkp_terminal_notice.h"

#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"
#include "world/terminal/pkp_terminal_roster.h"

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
    std::string name = {};
    uint8_t sex = 0;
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

// Some languages name the requester. Both lines take the name and its language/sex word, only the visited one takes the area first.
bool post_travelling(::Ctx* c, const Line& l, uint16_t* id) {
    const uint8_t stage = l.stage;
    const uint64_t root = guest::deref(g_base + L::kSaveRoot), word = guest::deref(guest::deref(g_base + L::kNoticeTextWordGot));
    if (!guest::ok(root + L::kVisitedBits, 4) || !word) return false;
    const bool known = stage == L::kPaletteTown || ((guest::rd<uint8_t>(root + L::kVisitedBits + (stage >> 3)) >> (stage & 7)) & 1);
    *id = known ? L::kLineGoingTo : L::kLineGoingToUnknown;
    const uint64_t sp = guest::scratch(c, L::kNoticeTextSize + 0x20), text = sp + 0x10, args = text + L::kNoticeTextArgs;
    guest::wr<uint32_t>(text, L::kNoticeTextBankMenu);
    guest::wr<uint64_t>(text + L::kNoticeTextWord, (word & ~uint64_t{0xffff}) | *id);
    guest::wr<uint64_t>(text + L::kNoticeTextArgList, args);
    const uint64_t count = known ? 3 : 2;
    guest::wr<uint64_t>(text + L::kNoticeTextArgCount, count);
    guest::wr<uint64_t>(text + L::kNoticeTextArgRoom, L::kNoticeTextArgMost);
    static_assert(proto::kMaxRosterName + 1 <= L::kNoticeTextArgSize - 8);
    std::memset(reinterpret_cast<void*>(args), 0, L::kNoticeTextArgMost * L::kNoticeTextArgSize);
    for (uint64_t i = count; i < L::kNoticeTextArgMost; ++i)
        guest::wr<uint32_t>(args + i * L::kNoticeTextArgSize, L::kNoticeTextArgNone);
    if (known) {
        guest::wr<uint32_t>(args, L::kNoticeTextArgNumber);
        guest::wr<uint32_t>(args + 8, stage);
    }
    const uint64_t name = known ? args + L::kNoticeTextArgSize : args, meta = name + L::kNoticeTextArgSize;
    guest::wr<uint32_t>(name, L::kNoticeTextArgInline);
    std::memcpy(reinterpret_cast<void*>(name + 8), l.name.c_str(), l.name.size() + 1);
    uint32_t lang = 0;
    guest::read(guest::deref(g_base + L::kLanguage), lang);
    guest::wr<uint32_t>(meta, L::kNoticeTextArgNumber);
    guest::wr<uint32_t>(meta + 8, (lang & 0xffu) | (uint32_t{l.sex} << 8));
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
void others_busy(const char* why) { add({L::kLineOthersBusy, 0, kPressSeconds, why}); }
void travelling(uint8_t stage, uint8_t requester) {
    const bool server = requester == proto::kTravelByServer;
    Line l{0, stage, kShowSeconds, server ? "server trip" : "another player's trip"};
    // The seat may be reused before the HUD takes this line.
    const bool named = !server && roster::name_and_sex(requester, l.name, l.sex);
    if (!named) l.name = "...";
    NXLOG_I(kTag, "notice: area %u, requester %u, %s", stage, requester, named ? "roster name" : server ? "server" : "missing name");
    add(std::move(l));
}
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
    const bool shown = up && (!l.id ? post_travelling(c, l, &id)
                                    : (guest::call(c, g_base + L::kNoticeById, 0, id, 0, 0, 0, guest::scratch(c)) & 1) != 0);
    if (!shown && waited < l.show_s) return;
    if (shown) NXLOG_I(kTag, "notice: line 0x%x (area %u) taken by the game %.2f s after it was due: %s", id, l.stage, waited, l.why.c_str());
    else NXLOG_W(kTag, "notice: NOT shown, the game did not take the line within %.0f s (line 0x%x, area %s): %s", l.show_s, l.id, up ? "up" : "not up", l.why.c_str());
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_lines.empty() && g_lines.front().since_s == l.since_s) g_lines.pop_front();
}

}  // namespace nxrt::games::pkp::world::terminal::notice
