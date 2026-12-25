// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the players' own records, keyed by UUID (modding-docs world-server/PLAN.md 3.5, 8; P3-NOTES.md). P3 keeps what a
// rejoin needs: the name, the last position and heading the player sent while placed, and the look (the one its hello
// carried, else the look its body got from the game the first time). The records are the server's own file in the world folder,
// <[fs] save_dir>/world-server/players.txt (text, one line per UUID, format line first; P4 adds the bag and money), loaded at start and written whole (temp file +
// rename, nxrt/file_write.h): at most every kFlushSeconds while something changed, at once on a leave or drop, on a console save and at
// stop. The bags in it are those of the last world save, so after a crash bag and world are of one moment. A missing file is an empty store; a line that does not parse is logged and kept at the end of the file. Main thread only.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "world/shared/pkp_world_bag.h"

namespace nxrt::games::pkp::world::server::records {

inline constexpr double kFlushSeconds = 5.0;

inline constexpr const char* kCarriedByImport = "import";   // the import gave the owner the real bag already

struct Record {
    std::string uuid, name;
    bool has_pos = false;
    float pos[3] = {};
    float heading = 0;
    std::vector<uint8_t> look;   // empty or kLookBytes
    std::string look_kept;       // hex digits of a look this game version cannot read: `look` is empty, the file keeps them until a new look comes
    int64_t seen = 0;            // unix seconds of the last change
    // The player chose it (here on the game's own screens, or in a character made before): never asked again, never replaced by a hello.
    bool name_chosen = false, look_chosen = false;
    // P4: the player's own bag and money (empty until its first join gave it a starter bag)
    bool has_bag = false;
    bag::Contents bag;
    std::string money_kept, bag_kept;   // raw fields of a bag this game version cannot read: kept in the file unchanged
    // Whose bag of the first online co-op this player took over: the old player's ID, or kCarriedByImport. Empty: nobody's yet.
    std::string carried;
    // The bag, and what it took over, that belong to the world save on disk: the only ones the file ever holds (hold_bags, keep_bags).
    struct Saved {
        bag::Contents bag;
        std::string carried;
    };
    std::optional<Saved> held_bag, saved_bag;
};

void load();                              // at server start (logged: how many, from where)
const Record* find(const std::string& uuid);
std::string name_of(const std::string& uuid);   // any thread; empty when unknown
std::vector<const Record*> all();
// The player's record, made when new (with `name`); the name is kept up to date.
Record& touch(const std::string& uuid, const std::string& name);
void set_position(const std::string& uuid, const float pos[3], float heading);
// False, and nothing kept, when the bytes are no look (players::dressed).
bool set_look(const std::string& uuid, const std::vector<uint8_t>& look, const char* source);
void set_chosen(const std::string& uuid, bool name, bool look);   // adds to what the player chose already
// P7: every record's position forgotten (an area travel: they name spots of the area the world left); how many had one.
size_t clear_positions(const char* why);
// P4: the player's bag as the server's game left it after one of its intents (or its starter bag). Kept in memory until the next world
// save: a bag on disk newer than the world on disk would lose or double what moved between the two after a crash.
void set_bag(const std::string& uuid, const bag::Contents& b, const std::string& why);
void set_carried(const std::string& uuid, const std::string& carried);   // with the set_bag of the same change
// The game took its copy for a world save: every bag as it is now is that save's. The save is on disk: those bags go into the file (the
// caller flushes).
void hold_bags();
void keep_bags(uint32_t save);
bool has_unsaved_bags();
// Writes the file when something changed: force = now, else when kFlushSeconds passed since the last write. `why` is logged.
void flush(double now_s, bool force, const char* why);
// While held, flush writes nothing: a world whose character is not imported yet has no file, and that is how the next start knows.
void hold_file(bool held);
bool file_held();
std::string path();

}  // namespace nxrt::games::pkp::world::server::records
