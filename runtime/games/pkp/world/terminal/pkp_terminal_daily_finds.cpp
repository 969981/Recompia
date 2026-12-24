// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: the daily finds (pkp_terminal_daily_finds.h).
#include "world/terminal/pkp_terminal_daily_finds.h"

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_habitats.h"
#include "world/terminal/pkp_terminal_input.h"

extern "C" bool pkp_daily_find_lift();

namespace nxrt::games::pkp::world::terminal::daily_finds {
namespace {

namespace L = layout;
namespace hb = world::habitats;
using proto::kTag;

constexpr uint64_t kAnswerNs = 8'000'000'000ull;

// Game thread.
uint64_t g_base = 0, g_taken_at = 0;
uint32_t g_row = 0;

void taken(uint64_t find) {
    const uint32_t row = guest::rd<uint32_t>(find + L::kFindRow);
    const uint64_t save = g_base && row < L::kFindRows ? hb::find_save(g_base, row) : 0;
    if (!save) {
        NXLOG_W(kTag, "daily finds: this player took find %u, which this game does not know: not told", row);
        return;
    }
    proto::Intent in;
    in.type = proto::IntentType::DailyFind;
    in.menu[0] = row;
    in.menu[1] = guest::rd<uint16_t>(save + L::kFindSaveItem);
    input::queue_intent(in);
    g_row = row;
    g_taken_at = qpc::now_ns();
    NXLOG_I(kTag, "daily finds: this player took find %u (item %u): told to the server, which gives it", row, in.menu[1]);
}

}  // namespace

void start(uint64_t base) {
    g_base = base;
    g_taken_at = 0;
    NXLOG_I(kTag, "daily finds: what is in one is given by the server (taking changed %d)", int(pkp_daily_find_lift()));
}

void stop() { g_base = g_taken_at = 0; }

void game_frame() {
    if (!g_base || !g_taken_at) return;
    const uint64_t find = hb::find(g_base, g_row), waited = qpc::now_ns() - g_taken_at;
    if (find && guest::rd<uint32_t>(find + L::kFindState) == L::kFindWaits) {
        if (waited < kAnswerNs) return;
        guest::wr<uint32_t>(find + L::kFindState, L::kFindOver);   // the state the host's word would bring
        NXLOG_W(kTag, "daily finds: no word from the server about find %u after %llu ms: the player is let go", g_row,
                static_cast<unsigned long long>(waited / 1'000'000));
    } else {
        NXLOG_I(kTag, "daily finds: find %u is over after %llu ms", g_row, static_cast<unsigned long long>(waited / 1'000'000));
    }
    g_taken_at = 0;
}

bool may_write(uint64_t save_off) {
    if (!L::kFindSaveFirst) return false;
    const auto in = [&](uint64_t from, uint64_t rows) { return save_off >= from && save_off < from + rows * L::kFindSaveSize; };
    return in(L::kFindSaveFirst, L::kFindFirstOfSecond) || in(L::kFindSaveSecond, L::kFindRows - L::kFindFirstOfSecond);
}

}  // namespace nxrt::games::pkp::world::terminal::daily_finds

// The game's own function that gives what is in a find calls this instead on a client (client_daily_find_201.py).
extern "C" void pkp_client_find_taken(uint64_t find) { nxrt::games::pkp::world::terminal::daily_finds::taken(find); }
