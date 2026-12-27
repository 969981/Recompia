// SPDX-License-Identifier: GPL-3.0-or-later
// World server: the session layer (modding-docs world-server/PLAN.md sections 3.5, 8). Listens on the world link, checks each hello
// (exact build, password, UUID), binds the player's UUID to a player slot and tracks joins, leaves and drops, each logged with its
// reason. Player slots are the PM slots, taken in the order 1, 2, 3, 0 (D3: up to 4): slots 1..3 get a body made for the player
// (pkp_world_bodies.h); slot 0 is the server's own body (G0.1-RUNTIME.md), which a 4th player takes as it is and leaves as an idle body.
// The PM slot is also the player's member index, so a client knows which of the server's players it is. A player whose connection drops
// (timeout, stall) keeps the slot for kHoldSeconds, so a rejoin with the same UUID gets it back; a clean quit frees it at once.
// Every join (and rejoin) is answered, after the welcome, with the join snapshot (pkp_world_snapshot.h) on the reliable channel; a server
// that cannot make one closes the connection (kByeNoSnapshot).
#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "nxrt/world_link.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_backups.h"
#include "world/server/pkp_world_snapshot.h"
#include "world/server/pkp_world_travel.h"
#include "world/shared/pkp_world_bag.h"

namespace nxrt::games::pkp::world::server {

inline constexpr int kPlayerSlots = 4;                                 // PM slots 0..3
inline constexpr int kMaxVisitors = 3;                                 // visitor seats 1..3; slot 0 reserved for native host
inline constexpr std::array<int, kPlayerSlots> kSeatOrder = {1, 2, 3, 0};   // slot 0 (the server's body) last
inline constexpr size_t kCellRowsPerMessage = 1024;                   // a CellDelta's u16 row count, and a reliable message's size
inline constexpr double kHoldSeconds = 30.0;                          // PLAN 8: a dropped player's slot waits this long for a rejoin
inline constexpr double kCarryAnswerSeconds = 10.0;                   // a client reads its old co-op save at once
inline constexpr double kAbsentSeconds = 3.0;                         // a placed player with no position this long is hidden (Slot::absent)

struct Config {
    uint16_t port = 0;
    int max_players = 3;        // [pkp] world_max_players
    std::string password;       // empty: none
    int autosave_minutes = 3;  // [pkp] world_autosave_minutes (0: off)
    int backup_every = 20;       // [pkp] world_backup_every (0: manual only)
    int backups_kept = 10;      // [pkp] world_backups_kept (>= 1)
    std::string relay_address;  // [pkp] world_relay (empty: direct UDP)
    std::string server_id;      // [pkp] world_server_id
    std::string v2_group;       // server.toml v2_group: the first online co-op's save this world was made from (empty: none)
    std::string owner;          // [pkp] world_import_uuid: who got the character in that save
};

class Server {
public:
    // Binds the port. False with *err (logged by the caller).
    bool start(const Config& cfg, uint64_t main_base, std::string* err);
    // Main thread, once a frame: handshakes, leaves, messages, held slots running out, the periodic status line. ticks: the game
    // frames counted so far (the sim tick).
    void frame(double now_s, uint64_t ticks);
    // Goodbye to every player (code, text) and the port closes.
    void stop(uint16_t code, const std::string& text);
    // P4: a console stop saves the world first (the changed cells live in the game's save): begin_stop asks the save, stop_ready is
    // true once it is written or failed, or kStopSaveSeconds passed (logged). The launcher's STOP_TIMEOUT (world_server.rs) depends on
    // this value and must stay slightly above it so a stop never kills the server mid-save.
    static constexpr double kStopSaveSeconds = 60.0;
    void begin_stop();
    bool stop_ready() const;

    // The console's answers (one line per player / one block).
    std::vector<std::string> list_lines() const;
    std::vector<std::string> status_lines() const;
    int players() const;
    // Console: removes the connected player whose name (case-insensitive) or UUID start is `who`; the answer line.
    std::string kick(const std::string& who);
    // Console `tpnpc` (rig aid): the resident goes in front of the player in `slot`, by the heading its positions carry; the answer line.
    std::string place_resident(unsigned chara, unsigned slot);
    // Console `tp` (rig aid, P6d): the player in `slot` gets a Place to that spot (its client warps its own avatar there, as at a
    // join); the answer line.
    std::string place_player(unsigned slot, const float pos[3], float heading);
    // Console `travel`: everyone goes to another area (pkp_world_server_travel.cpp); the answer line. The arrival comes later as a note.
    std::string travel(const trip::Move& m);
    // Console: the world is saved now (the game's autosave into the world folder); the answer line. The result comes later as a note.
    std::string save();
    // Console: saves the world and then copies the world folder into world-server/backups/<timestamp>/ (pkp_world_backups.h).
    std::string backup();
    // Console `gather-logs`: asks every connected player for its logs and zips them with the server's (pkp_world_logs.h); the answer
    // line. The zip's path comes later as a note.
    std::string gather_logs();
    // Lines for the console that came later (a save's result); emptied.
    std::vector<std::string> take_notes();
private:
    struct Slot {
        enum State : uint8_t { Free, Connected, Held } state = Free;
        std::string uuid, name, peer;
        nxrt::world_link::ConnId conn = 0;
        double since_s = 0;      // joined (Connected) or dropped (Held)
        uint32_t joins = 0;      // this UUID's joins into this slot since the server started
        bool awaiting = false;   // connected, the join snapshot not sent yet
        double asked_s = 0;      // when the snapshot was asked for this slot
        bool streaming = false;  // the snapshot is sent: entities, players and time go to this player
        uint32_t picture = 0;    // the 4-byte portrait this player's game packed from its look; 0: not known yet
        std::vector<uint8_t> roster_sent;   // the last player list it got; empty: none on this stream
        // the player's own position (D1): received, applied, the newest sequence, first / last arrival
        uint64_t pos_rx = 0, pos_rx_logged = 0, pos_stale = 0;
        uint32_t pos_seq = 0;
        struct AbilityStream {
            uint32_t snapshot_id = 0;
            uint64_t epoch = 0;
            uint32_t last_selection = 0;
            uint32_t tunnel_rx_seq = 0, tunnel_tx_seq = 0;
        } ability;
        uint32_t last_pp_seq = 0;
        uint32_t last_credit_seq = 0;
        uint32_t last_photo_seq = 0;
        uint64_t item_snapshot = 0;
        double pos_first_s = 0, pos_last_s = 0;
        float pos[3] = {};
        float heading = 0;       // the heading its positions carry (a remote body's own heading field is not kept up)
        uint8_t pos_flags = 0;
        // P3: the client says it is placed (the Place applied, or nothing to restore); before that its positions are the boot's spawn
        // point and neither drive its body nor change its record
        bool placed = false;
        uint64_t unplaced_rx = 0, jumps = 0;
        bool have_last = false;
        float last[3] = {};
        uint64_t state_tx = 0, reliable_tx = 0;   // entity datagrams and reliable entity / time messages sent
        uint64_t state_bytes = 0, rows_tx = 0;    // entity state bytes and rows sent (per second in the stream line)
        std::map<uint32_t, proto::EntityRow> sent;   // per (kind << 16 | key): the row this player last got (deltas)
        double full_s = 0;                           // the last full refresh (every row, for loss recovery)
        // no position for kAbsentSeconds: its body is hidden and its followers released until its next position
        bool absent = false;
        double absent_s = 0;
        bool draining = false;   // Held only until the player's talk has played to its end
        // an area move takes it along: from Begin until its first placed position in the new area. go_s: when the new area's save went to it
        bool travelling = false;
        bool indoors = false;         // its last position was in a room behind a building door
        double go_s = 0;
        // Its own character from the first online co-op: offered in the Welcome, then with the game thread (pkp_world_carry.h). Until the
        // end of it the name and look of the hello do not count as chosen: the old character's come first.
        struct Carry {
            enum State : uint8_t { None, Offered, Running } state = None;
            bool name = false, look = false;   // the hello's would count
            std::string old_name;
            std::vector<uint8_t> old_look;
        } carry;
    };
    void keep_saved_bags();      // a world save is on disk: its bags go into the records file
    struct Trip {
        enum State : uint8_t { None, Settling, Leaving, Moving, Saving, Following } state = None;
        uint32_t id = 0;
        trip::Move move;
        proto::TravelReason reason = proto::TravelReason::Map;
        uint8_t requester = proto::kTravelByServer;
        nxrt::world_link::ConnId requester_conn = 0;   // a late refusal belongs to this connection alone
        bool has_dream = false;
        dream::State dream;
        bool asked_again = false;   // the arrival's save, a second time
        bool told = false;          // somebody reads the notice: the move waits for it
        double since_s = 0, log_s = 0;
    } trip_;
    std::string travel_ask(const trip::Move& m, proto::TravelReason reason, uint8_t requester, const dream::State* dream = nullptr);
    std::string dream_ask(bool enter, dream::State ds, uint8_t requester);
    void island_home_frame();
    bool island_failed_ = false;   // the last arrival on a Dream Island had no place to land
    double island_home_since_s_ = 0, island_home_try_s_ = 0;
    void on_travel(Slot& s, const uint8_t* body, size_t n);
    void travel_cancel(Slot& s, const std::string& why);   // the answer to a trip that will not be made
    void travel_state(Trip::State to);
    bool travel_send(Slot& s, proto::TravelType type, const std::vector<uint8_t>* save = nullptr);
    void travel_drop(Slot& s, const std::string& why);
    void travel_refuse(const std::string& why);
    void travel_fail(const std::string& why);
    void travel_left();
    bool travel_holds_joins() const;   // no world save may start: the old area is being left
    bool travel_save(const snapshot::Result& r);
    void travel_arrived(Slot& s);
    void travel_frame();
    void on_snapshot();          // a finished world save: sent to every player awaiting one
    void send_roster();          // who is connected, to every streaming player that has not got it yet (pkp_world_server_roster.cpp)
    void stream();               // entities, players and time to every streaming player (entities::take)
    void renew_ability_stream(Slot& s, const char* why, bool put_down);
    void start_stream(Slot& s, uint32_t gen);  // the full picture to a player whose snapshot (of save ask `gen`) just went
    void on_position(Slot& s, const uint8_t* body, size_t n);
    void on_intent(Slot& s, const uint8_t* body, size_t n);           // P4: to the actions (pkp_world_actions.h); P5a talks to talks
    void on_character(Slot& s, const uint8_t* body, size_t n);        // the name or look it chose (pkp_world_server_character.cpp)
    void take_character(Slot& s, const std::string& name, const std::vector<uint8_t>& look, const char* how);   // it is this player's from now on
    bool offers_carry(const std::string& uuid) const;                 // the old co-op character can still come over (same file)
    void on_carry(Slot& s, const uint8_t* body, size_t n);
    void end_carry(Slot& s);
    void carry_frame();
    void on_answer(Slot& s, const uint8_t* body, size_t n);           // to the running talk (pkp_world_talks.h)
    void world_deltas();   // P4: cells, ground items and bags the actions changed; P6a: field deltas, player data (server_deltas.cpp)
    void game_deltas();    // P6a: the shared regions' field deltas and the players' own data (pkp_world_server_deltas.cpp)
    void send_record(Slot& s, const bag::Contents& b, uint32_t version, const char* why);
    void send_cells(Slot& s, const proto::CellDelta& d);   // cut into messages of kCellRowsPerMessage rows
    bool send_reliable(Slot& s, proto::Kind k, const std::vector<uint8_t>& body);
    void leave_stream(Slot& s, bool departed = true);
    void free_slot(Slot& s, const char* why);
    void hold_slot(Slot& s, const char* why);   // a seat whose connection is gone, its body and record kept for a rejoin
    // A leaving player's talk plays to its end first: the seat is held until then. False when no talk of theirs runs.
    bool drain_seat(Slot& s, const char* why);
    void send_talks();   // what the talks have for their player, and the line's state for everyone
    void save_for_stop();
    void on_request(const nxrt::world_link::Event& e);
    void on_disconnected(const nxrt::world_link::Event& e);
    void on_message(const nxrt::world_link::Event& e);
    void refuse(nxrt::world_link::ConnId conn, const std::string& peer, const std::string& who, uint16_t code, const std::string& text);
    Slot* slot_of(nxrt::world_link::ConnId conn);
    int pick_slot(const std::string& uuid) const;   // index into slots_, or -1
    void ensure_local_hello();

    Config cfg_;
    int cap_ = 0;                   // players seated at most: min(max_players, kPlayerSlots)
    bool console_save_ = false;     // a console save is pending (its result becomes a note)
    bool stop_saving_ = false, stop_saved_ = false;   // begin_stop's save asked / done
    uint32_t bags_held_ = 0, bags_kept_ = 0;   // the world saves whose bags were taken, and written (snapshot::watch)
    double played_s_ = 0, held_s_ = 0, kept_s_ = 0;   // the last moment someone played; the moments of those two saves
    bool unsaved_play() const { return played_s_ > kept_s_; }   // quests, claims and friendship change without a cell or a bag
    double stop_asked_s_ = 0;
    bool stop_waits_ = false;   // begin_stop lets a running talk or scene end, and a trip that has left arrive, before it asks the save
    static constexpr double kStopTalkSeconds = 30.0;
    // cells the players changed since the last finished world save (the world folder holds the cells only from a save; the player
    // records are written as the players move). Logged where a restart would lose them.
    // The rows counted so far only grow; a finished save covers the rows counted when it was asked (its snapshot mark), never rows changed
    // after, so unsaved = counted - covered stays right when asks overlap.
    uint64_t cell_rows_unsaved_ = 0, cell_rows_counted_ = 0, cell_rows_covered_ = 0;
    double last_save_ok_s_ = 0;
    void log_unsaved_cells(const char* when);
    void ask_world_save(const std::string& why);       // snapshot::ask, stamped with the cell rows counted now
    // The world cannot be saved: a scene is stuck, two saves in a row failed, or one waits for kAlarmWaitSeconds (a scene that comes again and
    // again; a single save is given up only after about five minutes). Everyone is told at once and again every kAlarmAgainSeconds
    // until a save is written: the players by the game's own notice line, the console and the launcher by a line of the log.
    static constexpr double kAlarmAgainSeconds = 120.0;
    static constexpr double kAlarmWaitSeconds = 360.0;   // longer than a talk may keep a save waiting (pkp_world_talks.cpp)
    static constexpr int kAlarmFailures = 2;
    double save_wait_s_ = 0;   // since when saves were asked and none was written
    bool save_alarm_ = false;
    double save_alarm_s_ = 0;
    int saves_failed_ = 0;   // in a row
    void save_alarm_frame();
    void on_world_saved(uint64_t mark);   // a world save finished ok: the rows counted when it was asked are in it
    // The last player gone with unsaved cells: a world save through the same path as the timed autosave (snapshot::ask), once nothing
    // else is saving or travelling; given up after kEmptySaveWaitSeconds (the timed autosave remains).
    static constexpr double kEmptySaveWaitSeconds = 60.0;
    static constexpr double kDreamEmptyRetrySeconds = 5.0;
    bool save_when_empty_ = false, empty_save_inflight_ = false;
    double save_when_empty_s_ = 0;
    double dream_empty_try_s_ = 0;
    std::string save_when_empty_why_;
    void arm_empty_save(const char* why);   // a no-op while any player is Connected: called after the leaving seat stopped being one
    void empty_save_frame();
    Backups backups_;
    std::vector<std::string> notes_;
    uint64_t main_base_ = 0;
    bool have_local_ = false;
    proto::Hello local_;
    uint32_t session_ = 0;
    std::unique_ptr<nxrt::world_link::Endpoint> link_;
    std::array<Slot, kPlayerSlots> slots_{};
    double now_s_ = 0, started_s_ = 0;
    // the sim tick rate, measured once a second
    uint64_t rate_ticks_ = 0;
    double rate_s_ = 0, tick_hz_ = 0;
    uint64_t ticks_ = 0;
    double status_log_s_ = 0, stream_log_s_ = 0;
    uint64_t states_out_ = 0;   // entity states taken from the game thread
    // messages of kinds this build does not handle yet: one line a second with the count
    uint64_t unhandled_ = 0, unhandled_logged_ = 0;
    double unhandled_log_s_ = 0;
    std::string unhandled_last_;
};

}  // namespace nxrt::games::pkp::world::server
