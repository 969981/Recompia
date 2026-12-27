// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the operator's ability unlocks (pkp_world_abilities.h).
#include "world/server/pkp_world_abilities.h"

#include <atomic>
#include <cstdio>
#include <mutex>
#include <vector>

#include "core/pkp_game_version.h"
#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::server::abilities {
namespace {

using proto::kTag;
namespace L = layout;

// Every id a story quest or stage grants, including Dive (148), except 151, 152, 153,
// 157, 158. No story writer sets the rest (bag sizes 63..66, the upgrade chain 102..105, 107, 129, 149, 150), so "all" leaves them.
constexpr uint8_t kStoryIds[] = {
    3,   7,   10,  14,  15,  16,  17,  18,  22,  23,  24,  25,  26,  27,  28,  29,  30,  34,  35,  37,  38,  39,  40,  41,  43,  48,
    54,  55,  56,  57,  58,  59,  60,  61,  62,  67,  68,  69,  70,  71,  72,  73,  74,  75,  76,  77,  78,  79,  82,  84,  86,  87,
    88,  89,  90,  91,  92,  93,  95,  96,  97,  98,  99,  100, 101, 106, 108, 109, 115, 116, 117, 118, 120, 121, 122, 123, 124, 125,
    126, 127, 128, 130, 131, 132, 133, 134, 135, 136, 137, 138, 139, 140, 141, 142, 143, 144, 145, 146, 147, 148, 155};
// What the new quests of 3.0.0 grant. Its old quests grant what they did.
constexpr uint8_t kStoryIds300[] = {160, 163, 164, 165, 166, 167, 168, 169, 170, 171, 172, 174, 175, 176, 177, 178, 181, 182, 183};
constexpr unsigned kMaxId = 0xf9;
// The named moves (text bank 4943): 1 Leafage, 2 Rototiller, 3 Water Gun, 4 Rock Smash, 5 Cut, 6 Camouflage, 10 Surf, 11 Glide,
// 12 Rollout, 13 Magnet Rise. Of these, all but Surf and Glide are wheel moves, which fill the wheel's 8 slots. The second Rototiller row (7) and the
// moves the game teaches on first use (20..24, 32) are left to the game.
constexpr uint8_t kMoves[] = {1, 2, 3, 4, 5, 6, 10, 11, 12, 13};

uint64_t g_base = 0;
std::mutex g_mu;
std::vector<uint16_t> g_want;   // id | mode << 8 (mode 1 set, 2 clear, 3 learn a move), applied in order on the game thread
std::atomic<bool> g_show{false};

bool has(uint64_t root, unsigned id) { return (guest::rd<uint8_t>(root + L::kSaveAbilities + id / 8) >> (id & 7)) & 1; }
bool knows(uint64_t root, unsigned move) { return guest::rd<uint8_t>(root + L::kSkillHistory + L::kSkillHistoryStride * move) & 1; }

std::string bits_line(uint64_t root) {
    std::string on;
    unsigned n = 0;
    for (unsigned id = 1; id <= kMaxId; ++id) {
        if (!has(root, id)) continue;
        ++n;
        on += (on.empty() ? "" : " ") + std::to_string(id);
    }
    std::string moves, wheel;
    for (unsigned m = 1; m <= L::kMoveMaxId; ++m)
        if (knows(root, m)) moves += (moves.empty() ? "" : " ") + std::to_string(m);
    for (unsigned i = 0; i < L::kAbilityWheelSlots; ++i)
        wheel += (i ? " " : "") + std::to_string(guest::rd<uint8_t>(root + L::kSkillWheel + i));
    return "abilities: " + std::to_string(n) + " set: " + (on.empty() ? "(none)" : on) + "; moves learned: " +
           (moves.empty() ? "(none)" : moves) + "; wheel: " + wheel;
}

}  // namespace

void start(uint64_t base) {
    g_base = base;
    std::lock_guard<std::mutex> lk(g_mu);
    g_want.clear();
}

void stop() { g_base = 0; }

std::string command(const std::string& arg) {
    if (!g_base) return "abilities: the server's game is not up";
    char what[16] = {};
    unsigned id = 0;
    const int n = std::sscanf(arg.c_str(), "%15s %u", what, &id);
    const std::string w = n >= 1 ? what : "show";
    std::lock_guard<std::mutex> lk(g_mu);
    if (w == "all") {
        for (uint8_t i : kStoryIds)
            g_want.push_back(static_cast<uint16_t>(i | 0x100));
        if constexpr (kGameBuild == 300)
            for (uint8_t i : kStoryIds300) g_want.push_back(static_cast<uint16_t>(i | 0x100));
        for (uint8_t m : kMoves)
            g_want.push_back(static_cast<uint16_t>(m | 0x300));
        return "abilities: every story ability and every move is set on the next game frame with a stage up (save afterwards to keep it)";
    }
    if ((w == "set" || w == "clear") && n == 2 && id >= 1 && id <= kMaxId) {
        g_want.push_back(static_cast<uint16_t>(id | (w == "set" ? 0x100 : 0x200)));
        return "abilities: id " + std::to_string(id) + (w == "set" ? " is set" : " is cleared") + " on the next game frame with a stage up";
    }
    if (w == "learn" && n == 2 && id >= 1 && id <= L::kMoveMaxId) {
        g_want.push_back(static_cast<uint16_t>(id | 0x300));
        return "abilities: move " + std::to_string(id) + " is learned on the next game frame with a stage up";
    }
    if (w == "show") {
        g_show = true;
        return "abilities: the set ids are listed on the next game frame with a stage up (server log)";
    }
    return "abilities: give 'all', 'set <id>', 'clear <id>' (id 1..249), 'learn <move>' (1..60) or 'show'";
}

Learn learn(::Ctx* c, unsigned move, bool event) {
    const uint64_t root = g_base ? guest::deref(g_base + L::kSaveRoot) : 0;
    if (!root || !move || move > L::kMoveMaxId) return Learn::Failed;
    if (knows(root, move)) return Learn::Known;
    guest::call(c, g_base + L::kMoveLearn, root + L::kMoveLearnSelf, move, event ? 1 : 0, 0, 0, guest::scratch(c));
    return knows(root, move) ? Learn::Learned : Learn::Failed;
}

void game_frame(::Ctx* c, bool stage_up) {
    if (!g_base || !stage_up) return;
    std::vector<uint16_t> want;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        want.swap(g_want);
    }
    const bool show = g_show.exchange(false);
    if (want.empty() && !show) return;
    const uint64_t root = guest::deref(g_base + L::kSaveRoot);
    if (!root) {
        NXLOG_W(kTag, "abilities: no save root: %zu changes not made", want.size());
        return;
    }
    unsigned changed = 0, already = 0;
    for (uint16_t v : want) {
        const unsigned id = v & 0xff, mode = v >> 8;
        if (mode == 3) {
            switch (learn(c, id, false)) {   // quiet: no "learned a move" event for anyone
                case Learn::Known: ++already; break;
                case Learn::Learned:
                    ++changed;
                    NXLOG_I(kTag, "abilities: move %u learned by the console", id);
                    break;
                case Learn::Failed: NXLOG_W(kTag, "abilities: move %u: the game's move learn left it unlearned", id); break;
            }
            continue;
        }
        if (has(root, id) == (mode == 1)) {
            ++already;
            continue;
        }
        // The game's script command: u32 +4 id, u32 +8 mode. It reads nothing but x0, so the command sits in scratch above the
        // callee's stack.
        const uint64_t sp = guest::scratch(c);
        const uint64_t cmd = sp + 0x10;
        guest::wr<uint32_t>(cmd, 0);
        guest::wr<uint32_t>(cmd + 4, id);
        guest::wr<uint32_t>(cmd + 8, mode);
        guest::call(c, g_base + L::kAbilityScriptSet, cmd, 0, 0, 0, 0, sp);
        if (has(root, id) == (mode == 1)) {
            ++changed;
            NXLOG_I(kTag, "abilities: id %u %s by the console", id, mode == 1 ? "set" : "cleared");
        } else {
            NXLOG_W(kTag, "abilities: id %u: the game's setter left the bit %s", id, mode == 1 ? "clear" : "set");
        }
    }
    if (!want.empty())
        NXLOG_I(kTag, "abilities: console request done: %u changed, %u already so, of %zu", changed, already, want.size());
    NXLOG_I(kTag, "%s", bits_line(root).c_str());
}

}  // namespace nxrt::games::pkp::world::server::abilities
