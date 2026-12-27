// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: client-owned ability points (PP) sync and ability-use credit reporting (pkp_terminal_pp.h).
#include "world/terminal/pkp_terminal_pp.h"

#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "world/client/pkp_world_own_player.h"
#include "world/shared/pkp_world_players.h"
#include "world/shared/pkp_world_trace.h"

namespace nxrt::games::pkp::world::terminal::pp {
namespace {

namespace L = layout;
static_assert(proto::kMealBytes == L::kSkillMealBytes && proto::kMealOn == L::kSkillOn - L::kSkillMeal);

struct State {
    std::mutex mu;
    uint64_t base = 0;
    bool seeded = false;
    uint16_t last_sent_pp = 0;
    std::vector<uint8_t> last_meal;   // empty: not read since the join or the travel
    uint32_t pp_seq = 0;
    uint32_t credit_seq = 0;
    std::vector<proto::AbilityPP> pp_out;
    std::vector<proto::AbilityCredit> credit_out;
};

State& st() {
    static State s;
    return s;
}

}  // namespace

void start(uint64_t base) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.base = base;
    s.seeded = false;
    s.last_meal.clear();
    s.last_sent_pp = 0;
    s.pp_seq = 0;
    s.credit_seq = 0;
    s.pp_out.clear();
    s.credit_out.clear();
}

void stop() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.base = 0;
    s.seeded = false;
    s.last_meal.clear();
    s.last_sent_pp = 0;
    s.pp_seq = 0;
    s.credit_seq = 0;
    s.pp_out.clear();
    s.credit_out.clear();
}

void on_travel() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    // Pause PP reporting until the new stage is up and the server's PlayerData re-applies stored PP.
    // Keep sequence numbers monotonic across travel within the same connection.
    s.seeded = false;
    s.last_meal.clear();
}

void on_server_pp_applied(uint16_t pp) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.seeded = true;
    s.last_sent_pp = pp;
}

void game_frame(bool stage_up) {
    State& s = st();
    uint64_t base = 0;
    bool seeded = false;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        base = s.base;
        seeded = s.seeded;
    }
    if (!base || !stage_up || !seeded || !client::own_player::placed()) return;
    const uint64_t own = players::in_slot(base, 0);
    if (!own) return;
    const auto live = players::primary_pp(nullptr, base, 0, own);
    if (!live) return;
    std::vector<uint8_t> meal(proto::kMealBytes);
    const uint64_t root = guest::deref(base + L::kSaveRoot);
    if (!root || !guest::read(root + L::kSaveSkills + L::kSkillMeal, meal.data(), meal.size())) meal.clear();

    uint16_t prev = 0;
    uint32_t seq = 0;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (!s.seeded) return;
        // The first read is the block as the join left it (the server's, if it had one): the baseline, not a change.
        const bool fed = !meal.empty() && !s.last_meal.empty() && meal != s.last_meal;
        if (!meal.empty()) s.last_meal = meal;
        if (*live == s.last_sent_pp && !fed) return;
        if (!fed) meal.clear();
        prev = s.last_sent_pp;
        s.last_sent_pp = *live;
        seq = ++s.pp_seq;
        s.pp_out.push_back(proto::AbilityPP{seq, static_cast<int32_t>(*live), std::move(meal)});
    }
    trace::activity(trace::client, "ability PP changed %u -> %u (seq=%u)", unsigned(prev), unsigned(*live), seq);
}

std::vector<proto::AbilityPP> take_pp() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    std::vector<proto::AbilityPP> out;
    out.swap(s.pp_out);
    return out;
}

std::vector<proto::AbilityCredit> take_credits() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    std::vector<proto::AbilityCredit> out;
    out.swap(s.credit_out);
    return out;
}

// Called from the client lift transform of kAbilityUseSave (client_ability_use_201.py) in place of
// the server-owned use-count increment and the three server-owned event raisers.
extern "C" void pkp_client_ability_credit(uint64_t component, uint32_t move, uint8_t write_count) {
    State& s = st();
    uint64_t base = 0;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        base = s.base;
    }
    if (!base || !move || move > L::kMaxNativeMove) return;
    const uint64_t own = players::in_slot(base, 0);
    if (!own || component != own + L::kPlayerAbilityComp) return;
    uint32_t seq = 0;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        if (!s.base) return;
        seq = ++s.credit_seq;
        s.credit_out.push_back(proto::AbilityCredit{seq, static_cast<uint8_t>(move), static_cast<uint8_t>(write_count ? 1 : 0)});
    }
    trace::activity(trace::client, "ability credit queued seq=%u move=%u count=%u", seq, move, unsigned(write_count != 0));
}

}  // namespace nxrt::games::pkp::world::terminal::pp
