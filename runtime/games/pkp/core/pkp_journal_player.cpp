// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: the journal's player watcher (pkp_journal_watch.h): the local player's move power-ups and the game's saves (j.player).
//
// Why: a co-op member ate a food item that powers up a move, closed the game, joined again and the power-up was gone (2026-12-03
// report). Where the game keeps it, whether a visitor's eat writes the own half or the "ForNotMyWorld" half, whether a join or a
// load clears it, and whether any save ran between the eat and the quit, are not read yet. This watcher writes what is needed to
// settle that from the next tester log; nothing here changes the game.
//
// The power-ups: layout kSaveSkills (save root R + 0x250c58), kSkillCount records of kSkillSize (CMNDAT m_PokemonSkill). Per record,
// own and other-world halves of: the PP word, the per-move "enhanced" and "super enhanced" bytes (0x3d moves) and the enhanced
// use counters and their maxima (0x7a entries). Polled at 1 Hz in game. A change writes one line per record that changed, listing
// every entry that moved (old -> new), capped at kMaxDiffs per field. A PP-only change (each move use spends PP) is counted, not
// written, and the count goes into the next line. A new save look (the save root moved, or the game left play mode and came back:
// a title, a load, a join) writes a baseline line instead: every power-up set in either half, so a rejoin shows what survived.
//
// The saves: the game's autosave machine (game state + kStateAutosave, the step word: 0 idle, 1 snapshot, 2..4 writing, 5
// finishing; pkp_coop_savenow.cpp has the full account). Every save it starts and ends is a line with the highest step it reached:
// a step past 1 wrote the player's file (CMNDAT on a visitor). The autosave runs every 600 s and leaving a session does not save,
// so a quit after an eat and before the next save loses the eat: these lines show whether one ran.
#include <cstring>
#include <string>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_journal.h"
#include "core/pkp_journal_watch.h"
#include "core/pkp_layout.h"
#include "nxrt/qpc.h"

namespace nxrt::games::pkp::journal {

namespace {

constexpr double kPollEvery = 1.0;
constexpr size_t kMaxDiffs = 16;   // entries listed per field in one line; the rest are counted
constexpr size_t kBlock = layout::kSkillSize * layout::kSkillCount;

struct Field {
    const char* name;
    uint64_t at;
    uint32_t count;
    uint8_t width;   // bytes per entry: 1 or 2
};
constexpr uint32_t kCounters = layout::kSkillMoves * 2;
constexpr Field kFields[] = {
    {"enhanced", layout::kSkillOn, layout::kSkillMoves, 1},
    {"super", layout::kSkillSuper, layout::kSkillMoves, 1},
    {"uses", layout::kSkillUses, kCounters, 2},
    {"uses max", layout::kSkillUsesMax, kCounters, 1},
    {"other-world enhanced", layout::kSkillOnOther, layout::kSkillMoves, 1},
    {"other-world super", layout::kSkillSuperOther, layout::kSkillMoves, 1},
    {"other-world uses", layout::kSkillUsesOther, kCounters, 2},
    {"other-world uses max", layout::kSkillUsesMaxOther, kCounters, 1},
};
static_assert(layout::kSkillSuperOther + layout::kSkillMoves == layout::kSkillSize, "the last field ends the record");

struct State {
    bool have = false;        // snap holds the block of root
    bool in_game = false;     // play mode's at the last poll
    uint64_t root = 0;
    uint8_t snap[kBlock] = {};
    uint32_t pp_moves = 0;    // PP-only changes since the last line
    double next = 0;
    uint32_t save_step = 0;   // the autosave's step at the last frame, and the highest it reached in the save that runs
    uint32_t save_top = 0;
    double save_since = 0;
};
State& st() {
    static State s;
    return s;
}

uint64_t game_state() { return guest::deref(base() + layout::kGameState); }

std::string where() {
    const uint64_t gm = game_state();
    uint8_t bits = 0, stage = 0;
    if (gm) {
        guest::read(gm + layout::kStateSession, bits);
        guest::read(gm + layout::kStateStage, stage);
    }
    return fmt("session bits 0x%02x%s, stage %u", bits, bits & layout::kSessionVisitor ? " (visitor)" : "", stage);
}

uint32_t entry(const uint8_t* rec, const Field& f, uint32_t i) {
    const uint8_t* p = rec + f.at + i * f.width;
    if (f.width == 1) return *p;
    uint16_t v;
    std::memcpy(&v, p, 2);
    return v;
}

uint16_t pp(const uint8_t* rec, uint64_t at) {
    uint16_t v;
    std::memcpy(&v, rec + at, 2);
    return v;
}

// Every non-zero entry of the record, field by field ("enhanced 3=1 7=1; other-world uses 6=5").
std::string set_entries(const uint8_t* rec) {
    std::string s;
    for (const Field& f : kFields) {
        std::string part;
        size_t n = 0;
        for (uint32_t i = 0; i < f.count; ++i) {
            const uint32_t v = entry(rec, f, i);
            if (!v) continue;
            if (n++ < kMaxDiffs) part += fmt("%s%u=%u", part.empty() ? "" : " ", i, v);
        }
        if (!n) continue;
        if (n > kMaxDiffs) part += fmt(" +%zu more", n - kMaxDiffs);
        s += fmt("%s%s %s", s.empty() ? "" : "; ", f.name, part.c_str());
    }
    return s.empty() ? "none" : s;
}

// The entries that moved between a and b ("enhanced 3: 0->1; uses 6: 0->5").
std::string diff_entries(const uint8_t* a, const uint8_t* b) {
    std::string s;
    for (const Field& f : kFields) {
        std::string part;
        size_t n = 0;
        for (uint32_t i = 0; i < f.count; ++i) {
            const uint32_t was = entry(a, f, i), now = entry(b, f, i);
            if (was == now) continue;
            if (n++ < kMaxDiffs) part += fmt("%s%u: %u->%u", part.empty() ? "" : ", ", i, was, now);
        }
        if (!n) continue;
        if (n > kMaxDiffs) part += fmt(" +%zu more", n - kMaxDiffs);
        s += fmt("%s%s %s", s.empty() ? "" : "; ", f.name, part.c_str());
    }
    return s;
}

void baseline(State& s, const char* why) {
    for (uint32_t k = 0; k < layout::kSkillCount; ++k) {
        const uint8_t* rec = s.snap + k * layout::kSkillSize;
        Rec(Area::Player, "move power-ups baseline")
            .in("record %u (R+0x%llx), %s; %s", k, static_cast<unsigned long long>(layout::kSaveSkills + k * layout::kSkillSize), why,
                where().c_str())
            .out("pp %u, other-world pp %u; set: %s", pp(rec, layout::kSkillPP), pp(rec, layout::kSkillPPOther), set_entries(rec).c_str());
    }
}

void poll_skills(State& s, bool in_game) {
    const bool back = in_game && !s.in_game;
    s.in_game = in_game;
    if (!in_game) return;
    const double now = qpc::seconds();
    if (!back && now < s.next) return;
    s.next = now + kPollEvery;
    const uint64_t root = guest::deref(base() + layout::kSaveRoot);
    if (!root || !guest::ok(root + layout::kSaveSkills, kBlock)) return;
    uint8_t cur[kBlock];
    if (!guest::read(root + layout::kSaveSkills, cur, kBlock)) return;
    if (!s.have || root != s.root || back) {
        const char* why = !s.have ? "first look" : root != s.root ? "the save root moved (a load)" : "back in game (a title, load or join)";
        std::memcpy(s.snap, cur, kBlock);
        s.root = root;
        s.have = true;
        s.pp_moves = 0;
        baseline(s, why);
        return;
    }
    if (!std::memcmp(cur, s.snap, kBlock)) return;
    for (uint32_t k = 0; k < layout::kSkillCount; ++k) {
        const uint8_t* was = s.snap + k * layout::kSkillSize;
        const uint8_t* rec = cur + k * layout::kSkillSize;
        if (!std::memcmp(was, rec, layout::kSkillSize)) continue;
        const std::string d = diff_entries(was, rec);
        if (d.empty()) {   // only the PP words moved: a move was used
            ++s.pp_moves;
            continue;
        }
        Rec(Area::Player, "move power-ups")
            .in("record %u, %s", k, where().c_str())
            .out("%s; pp %u->%u, other-world pp %u->%u", d.c_str(), pp(was, layout::kSkillPP), pp(rec, layout::kSkillPP),
                 pp(was, layout::kSkillPPOther), pp(rec, layout::kSkillPPOther))
            .note("%u PP-only change(s) left out since the last line", s.pp_moves);
        s.pp_moves = 0;
    }
    std::memcpy(s.snap, cur, kBlock);
}

void poll_saves(State& s) {
    const uint64_t gm = game_state();
    if (!gm || !guest::ok(gm + layout::kStateAutosave, 4)) return;
    const uint32_t step = guest::rd<uint32_t>(gm + layout::kStateAutosave);
    if (step == s.save_step) return;
    const double now = qpc::seconds();
    if (s.save_step == 0) {   // a save starts
        s.save_top = step;
        s.save_since = now;
    } else if (step > s.save_top) {
        s.save_top = step;
    }
    s.save_step = step;
    if (step != 0) return;
    Rec(Area::Player, "game save")
        .in("autosave ran %.1f s, highest step %u; %s", now - s.save_since, s.save_top, where().c_str())
        .out("%s", s.save_top >= 2 ? "the player's file was written (step 2 or past)" : "stopped before writing (nothing to save, or refused)");
}

void poll(::Ctx*, bool in_game) {
    State& s = st();
    poll_saves(s);
    poll_skills(s, in_game);
}

void reset() { st() = State{}; }

}  // namespace

const Watcher kPlayerWatcher = {"player", nullptr, 0, &poll, &reset};

}  // namespace nxrt::games::pkp::journal
