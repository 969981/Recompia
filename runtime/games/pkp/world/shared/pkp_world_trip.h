// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the game's own area move, as the server and the client both make it. A move is filed with one of the game's two
// filers on its trip record; the game then closes the menus, fades, unloads the area, loads the other one and fades in. Nothing here
// replaces any of that. install() holds back every move the game files by itself (each side learns of it through set_on_move, so that all
// players go together) and file() makes the agreed one. Game thread.
#pragma once
#include <cstdint>
#include <string>

struct Ctx;
namespace nxrt::games::pkp {
class HookSet;
}

namespace nxrt::games::pkp::world::trip {

inline constexpr uint8_t kMaxStage = 31;

enum class Filer : uint8_t { ByStage = 1, ByIndex = 2 };
// One move as a filer takes it. ByStage: stage, w[0..3] = the filer's four flags. ByIndex: a destination index, w[0] (stage = the index's).
struct Move {
    Filer filer = Filer::ByStage;
    uint8_t stage = 0;
    uint32_t index = 0;
    uint32_t w[4] = {};
};
std::string describe(const Move& m);
// The filer's flag for a trip to the offline Dream Island or back. That island and the free-build town share one stage number, and only this
// flag tells them apart. An area gate's filer always clears it.
inline bool dream_mark(const Move& m) { return m.filer == Filer::ByStage && (m.w[2] & 1) != 0; }

void install(HookSet& hooks, uint64_t base, const char* who, bool (*stage_ready)(uint64_t) = nullptr);
void finish_join();
void reset();

// The local player walked into an area gate or onto its road: the move to the gate's destination goes to set_on_move's function.
void gate_move(::Ctx* c, uint32_t index);
// The game wanted to start a move by itself and was held back: `gate` true for an area gate the local player walked into.
using OnMove = void (*)(const Move& m, bool gate);
void set_on_move(OnMove f);
// The game called kDreamIslandEnter / kDreamIslandLeave and was held back so everyone can travel together.
using OnDreamEnter = void (*)(uint32_t seed, uint16_t theme, uint8_t themed, uint16_t param, float scale);
using OnDreamLeave = void (*)();
void set_on_dream(OnDreamEnter enter, OnDreamLeave leave);
// While `may` answers false the game's leave sequence waits at its last step: the screen is black, the old area is still loaded.
void set_may_unload(bool (*may)());
// Game thread, once per area load: the save of the new area is in memory, its arrival (which reads the follower table) comes next.
void set_before_arrival(void (*f)());

// True when the game takes a move now: its record is idle and the last area load is over (a move filed earlier hangs the loader).
bool idle(uint64_t base, std::string* why = nullptr);
bool scene_running(uint64_t base);     // a talk or event holds the scene: a filed move would wait for its end
bool map_flag(::Ctx* c, uint64_t base, uint8_t stage);   // the flag the map's departure passes for this area
void set_visited(uint64_t base, uint8_t stage);          // the client's copy: the server has been there
// Files the move (idle() must hold). `m` gets what was really filed: a gate's
// area, and a plain arrival for a return home without a home.
bool file(::Ctx* c, uint64_t base, Move* m, std::string* why);
uint32_t area_loads();                 // area loads begun since the start

uint64_t game_state(uint64_t base);    // GM, or 0
int stage(uint64_t base);              // the stage the game is in (GM + kStateStage), -1 before GM exists
uint32_t phase(uint64_t base);         // the trip record's phase (0xffffffff idle), 0 before GM exists
uint32_t loader_state();               // the last stage loader state seen (0xffffffff before the first)
bool visited(uint8_t stage);           // whether `stage` has its visited bit set in the save (safe from main thread)
uint8_t first_gate_index(uint8_t stage);   // first native gate destination index targeting `stage` (0xff if none or not cached yet)
}  // namespace nxrt::games::pkp::world::trip
