// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: this player's own name and look (pkp_terminal_character.h).
#include "world/terminal/pkp_terminal_character.h"

#include <atomic>
#include <chrono>
#include <mutex>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_tables.h"
#include "nxrt/log.h"
#include "nxrt/text.h"
#include "world/client/pkp_world_own_player.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_title.h"

namespace nxrt::games::pkp::world::terminal::character {
namespace {

namespace L = layout;
using proto::kTag;
constexpr double kSteadySeconds = 1.0;   // a look counts once it stays this long: the editor may write its choices one by one
constexpr double kArrivedSeconds = 3.0;  // a new player looks around this long before the editor opens
constexpr double kNoEditorSeconds = 60.0;  // placed this long and still no editor: the story does not wait for it any longer

std::mutex g_mu;
std::vector<proto::Character> g_out;
std::atomic<uint32_t> g_own_look{0};      // where this player's look is in the save, 0 while unknown
std::atomic<bool> g_ask_look{false};
std::atomic<bool> g_new{false};           // from the join to the editor's end: the server's story leaves this player alone
// game thread
bool g_choosing = false;                 // the editor this module opened is still open
std::vector<uint8_t> g_seen, g_sent, g_pic_look;
uint32_t g_sent_pic = 0;                 // last portrait packed by the game and queued for the server
double g_seen_s = 0;
double g_placed_s = 0;                   // since when a new player stands in the world without the editor

double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

uint32_t pack_picture(::Ctx* c, uint64_t base, uint32_t row) {
    if constexpr (L::kMakeMemberPicture == 0) return 0;
    if (row != 0 || !tables::manager(base)) return 0;
    const uint64_t root = guest::deref(base + L::kSaveRoot);
    if (!root || !guest::ok(root + L::kLookRecords + L::kLookPayload, L::kLookBytes)) return 0;
    const uint32_t packed = static_cast<uint32_t>(guest::call(c, base + L::kMakeMemberPicture, 0));
    if (!packed) return 0;
    // A colour this player never chose is 0 in the look. The body then wears the default one, but the portrait would fall back to the default head.
    const uint64_t colors = root + L::kLookRecords + L::kLookPayload + L::kLookColors;   // hair, skin
    const bool hair = !guest::rd<uint8_t>(colors) && !(packed >> 8 & 0xff), skin = !guest::rd<uint8_t>(colors + 1) && !(packed & 0xff);
    const uint32_t shown = packed | (skin ? L::kPictureDefaultColor : 0) | (hair ? L::kPictureDefaultColor << 8 : 0);
    if (shown != packed)
        NXLOG_I(kTag, "terminal: the portrait has the default skin %d, hair colour %d (1 = never chosen): 0x%08x -> 0x%08x", skin, hair, packed, shown);
    return shown;
}

void queue(proto::Character m) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_out.push_back(std::move(m));
}

void not_new(const char* why) {
    if (g_new.exchange(false, std::memory_order_relaxed)) NXLOG_I(kTag, "terminal: the story counts this player from now on: %s", why);
}

// Whatever happens to the editor, a new player does not stay out of the story for good.
void check_new(bool up) {
    if (!g_new.load(std::memory_order_relaxed)) return;
    if (g_choosing) {
        if (!up) not_new("the area went away under the look editor");
        return;
    }
    if (!up || !client::own_player::placed()) g_placed_s = 0;
    else if (g_placed_s == 0) g_placed_s = now_s();
    else if (now_s() - g_placed_s >= kNoEditorSeconds) not_new("the look editor did not open in time");
}

// The look is chosen once the editor closes, also when the player keeps the one it has: the server never asks again.
// Without a look to send, the server has none chosen either and asks again at the next join.
void choose_look(::Ctx* c, uint64_t base, uint64_t own, uint32_t row, const std::vector<uint8_t>& look, const std::vector<uint8_t>& server,
                 bool arrived) {
    if (g_choosing) {
        if (!(guest::call(c, base + L::kLookEditorIdle, 0) & 1)) return;
        g_choosing = false;
        not_new("the look editor is closed");
        if (!players::dressed(look)) {
            const bool back = players::set_look(c, base, own, server);
            NXLOG_E(kTag, "terminal: the look editor closed without a look (%s): not sent, the server's look %s", text::hex_head(look, look.size()).c_str(),
                    back ? "is back" : "could not be put back");
            return;
        }
        g_sent = look;
        const uint32_t pic = pack_picture(c, base, row);
        if (pic) {
            g_sent_pic = pic;
            g_pic_look = look;
        }
        NXLOG_I(kTag, "terminal: the new player's look editor is closed: look %s, portrait 0x%08x", text::hex_head(look, look.size()).c_str(), pic);
        queue({{}, look, pic});
        return;
    }
    if (!arrived || !g_ask_look.exchange(false, std::memory_order_relaxed)) return;
    if (L::kLookEditorOpen == 0 || !title::can_answer()) {
        NXLOG_I(kTag, "terminal: nobody can choose a look here: the server's stays");
        not_new("nobody can choose a look here");
        return;
    }
    guest::call(c, base + L::kLookEditorOpen, 0);
    g_choosing = !(guest::call(c, base + L::kLookEditorIdle, 0) & 1);
    NXLOG_I(kTag, "terminal: a new player: the game's look editor %s", g_choosing ? "opens" : "did not start");
    if (g_choosing) g_new.store(true, std::memory_order_relaxed);   // also when it opened late
    else not_new("the look editor did not start");
}

void on_name(const std::string& name) { queue({name, {}}); }   // game thread

}  // namespace

void begin(uint8_t flags) {
    const bool name = flags & proto::kWelcomeAskName;
    NXLOG_I(kTag, "terminal: this player %s in this world", name ? "still has to choose a name" : "has a name");
    title::ask_name(name ? &on_name : nullptr);
    g_ask_look.store(flags & proto::kWelcomeAskLook, std::memory_order_relaxed);
    g_new.store(flags & proto::kWelcomeAskLook, std::memory_order_relaxed);
}

bool choosing() { return g_new.load(std::memory_order_relaxed); }

// Without this the cancelled editor would pass for a chosen look.
void interrupted() {
    if (!g_choosing) return;
    g_choosing = false;
    g_ask_look.store(true, std::memory_order_relaxed);
    NXLOG_I(kTag, "terminal: the new player's look editor is cancelled for a trip: asked again after it");
}

bool may_write(uint64_t off) {
    const uint32_t own = g_own_look.load(std::memory_order_relaxed);
    if (own && off >= own && off < own + L::kLookRecordSize) return true;
    return off >= L::kMemberTable && off < L::kMemberTable + uint64_t{L::kMemberCount} * L::kMemberSize;   // its game writes its row again
}

void game_frame(::Ctx* c, uint64_t base, bool up) {
    check_new(up);
    const uint64_t own = up ? players::in_slot(base, 0) : 0;
    const std::vector<uint8_t> look = own ? players::look(base, own) : std::vector<uint8_t>{};
    const uint32_t row = look.empty() ? 0 : guest::rd<uint32_t>(own + L::kPlayerLook + L::kLookIndex);
    g_own_look.store(look.empty() ? 0 : static_cast<uint32_t>(L::kLookRecords + row * L::kLookRecordSize), std::memory_order_relaxed);
    const std::vector<uint8_t> server = client::own_player::server_look();
    if (look.empty() || server.empty()) {   // the avatar does not have the server's look yet: whatever it wears is not the player's choice
        g_seen.clear();
        return;
    }
    const double t = now_s();
    choose_look(c, base, own, row, look, server, client::own_player::placed() && look == g_seen && t - g_seen_s >= kArrivedSeconds);
    if (look != g_seen) {
        g_seen = look;
        g_seen_s = t;
        return;
    }
    if (look == server) {
        g_sent.clear();
        if (!g_choosing && (!g_sent_pic || look != g_pic_look)) {
            const uint32_t pic = pack_picture(c, base, row);
            if (pic) {
                g_pic_look = look;
                if (pic != g_sent_pic) {
                    g_sent_pic = pic;
                    NXLOG_I(kTag, "terminal: this player's portrait is 0x%08x", pic);
                    queue({{}, {}, pic});
                }
            }
        }
        return;
    }
    if (look == g_sent || t - g_seen_s < kSteadySeconds || !players::dressed(look)) return;
    g_sent = look;
    const uint32_t pic = pack_picture(c, base, row);
    if (pic) {
        g_sent_pic = pic;
        g_pic_look = look;
    }
    NXLOG_I(kTag, "terminal: this player changed its look %s -> %s, portrait 0x%08x", text::hex_head(server, server.size()).c_str(),
            text::hex_head(look, look.size()).c_str(), pic);
    queue({{}, look, pic});
}

std::vector<proto::Character> take() {
    std::lock_guard<std::mutex> lk(g_mu);
    return std::exchange(g_out, {});
}

void stop() {
    take();
    g_own_look.store(0, std::memory_order_relaxed);
    g_seen.clear();
    g_sent.clear();
    g_pic_look.clear();
    g_sent_pic = 0;
    g_ask_look.store(false, std::memory_order_relaxed);
    g_new.store(false, std::memory_order_relaxed);
    g_choosing = false;
    g_placed_s = 0;
}

}  // namespace nxrt::games::pkp::world::terminal::character
