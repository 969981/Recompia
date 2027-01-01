// SPDX-License-Identifier: GPL-3.0-or-later
// World server protocol (modding-docs world-server/PLAN.md sections 3.1, 6, 7): what the game layer sends over the world link
// (nxrt/world_link.h). The schema lives here once; one .cpp per concern: pkp_world_proto_kinds.cpp (the message kinds, the frame
// header), pkp_world_proto_handshake.cpp (hello, welcome, the build check, refusal codes).
//
// Builds must match exactly (no backwards compatibility while the world server is in development, PLAN 3.1): the hello carries the
// protocol version, the runtime's build id (nxrt/build_id.h), main's build id (the NSO module id) and the hook sites' hash, and the
// server refuses any difference with a code and a text saying which one. The protocol version is the hello's first field and the only
// layout that must stay put, so even a client of another protocol gets a readable refusal.
//
// Message frame (every reliable message and unreliable datagram after the handshake): kind u8, the kind's schema version u8, body.
// A kind whose version is not this build's is refused (logged), like an unknown kind. Little-endian; str = u16 length + UTF-8.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

#include "core/pkp_game_version.h"
#include "nxrt/world_link.h"

namespace nxrt::games::pkp::world::proto {

// 3: entities, other players, own position, world time (P2c); 4: resident records (P2d); 5: the player's look in the hello, Place, position
// flags (P3); 6: intents, cell deltas, ground items, the player's bag record (P4); 7: cell deltas as the game's own cell records, placed
// parts, refusals (P4b); 8: an add-part intent carries the part removes its placement ran first (P4c); 9: talks run by the server (talk
// intent, Present, Answer; P5a); 10: expanded texts with Message / Choices, the Ui present and its UiDone answer (P5b); 11: field deltas
// of the shared save regions, the player's own data, buy / claim / container intents (P6a); 12: the Outcome intent,
// the record version (P6c); 13: a Cue present can carry the lane's runner for the client to play the command (P6d); 14: the BreakPart
// and BreakDrop intents (P6e); 15: left for area travel, unused; 16: building kits (BuildKit intent, H6); 17: Travel, the area move with
// its vote (P7); 18: Dream Island trips (DreamEnter / DreamLeave on Travel, H8); 19: drift detection & resync (H13, kinds 27-28);
// 20: crafting results (H14, kind 29), photos (H15, kind 30), moments (H16, kind 31); 21: stage-scoped Photo::PlaceSlot (H19);
// 22: log gathering (kind 32, the console's gather-logs)
inline constexpr uint16_t kProtocolVersion = 96;   // 96: Snapshot Stage clear (IntentType::StageClear). 95: creature expression and effect on EntityState and Position; the place of a stamp. 93: a player's emote on Position, and Rotom's CD menu (IntentType::RotomCd). 92: what a creature does at its machine. 91: what a player holds in its hand, and faces. 90: each creature's whole list of talks it offers, not one of them.
                                                   // 89: a meal can ask the server to learn its move (story notice 101).
                                                   // 87: talk messages and choices can be written in each player's own language.
                                                   // 84: Hello includes shared mod versions and settings.
                                                   // 83: more scene commands and player poses are shown, handcar rides end, creature trace hints
                                                   // (Welcome::v2_group, Kind::CarryOver, Kind::CarryResult). 80 says with each creature's state which thought it shows in its bubble. 79 plays the introduction of the free-build town: the press that starts it (StoryNoticeKind::Scene) and the name the player types (kNamesTown). 78 takes things out of the PC's Get Items lists (IntentType::TakeOut), tells the server which creatures are in a photo with the player (PhotoType::WithCreature), and with each creature's state whom it does its photo pose with. 77 says with each creature's state which photo subject its pose makes. 76 shows the talking player the camera's move to a creature the script has just made (kMakesCreature), and
                                                   // tells the server which creature was photographed for the first time
                                                   // (PhotoType::TookSubject). 75 tells the server that a player kept a photo, for the shared
                                                   // challenges (PhotoType::Kept, KeptCreature). 74 carries the chosen photo row for contest
                                                   // judging (command 0xd1) and returns the "entered" mark in PresentType::End. 73 asks for a
                                                   // creature's swap of items with the ask for a talk. 72 says with a Position which liquid the
                                                   // player holds. 71 carries the game's own event about rugs, mats and posters and opens their
                                                   // pick-up. 70 says with each creature's state what it does and whether it follows. It also
                                                   // lets a player's game say that the text, list or screen of a talk is still up
                                                   // (AnswerType::StillUp). 69 opens a creature's storage on the talking player's screen. 68
                                                   // brings the scenes that follow from what a player did (StoryNotice Scene). 67 brings the
                                                   // story's lessons to the players' computers (Cue PcLesson, StoryNotice PcPage, kPosInPc). It
                                                   // also carries the daily finds and tells the server who took one (IntentType::DailyFind). 66
                                                   // sends what a player holds up or is disguised as (Camouflage) with Position and
                                                   // EntityState. It also tells every player who is connected (Kind::Roster). It also tells the
                                                   // server's story what a player did (IntentType::StoryNotice). 65 carries the game's own
                                                   // events about shaking grass and habitats, longer event messages and a player's discovery.
                                                   // It also asks a new player for a name and look once and stores them on the server
                                                   // (Kind::Character). 64 sends the place a creature points at with the script command that
                                                   // shows it, tells the server that a swing hit a fruit tree (IntentType::TreeHit) and carries
                                                   // the game's own record of the goods at a creature's stand. 63 says in the ask for a talk
                                                   // which item the player has in hand. 62 carries the state of the placed object in a cell
                                                   // row, names the player a ground item went to (EntityDespawn), answers a purchase or claim
                                                   // (Kind::IntentAnswer) and carries the PC lists' "looked at" marks (IntentType::Mark). It
                                                   // sends a purchase's scene to the buyer, stamps and exchanges the shared card
                                                   // (IntentType::Stamp) and sends the date with the time of day (WorldTime). 61 sends a talk
                                                   // the server runs to its player: Present and Answer carry a script command as a whole, and
                                                   // everyone hears whether a talk is running. It also carries the game's own event about who
                                                   // follows a player and opens the request to follow and to stop. 60 carries the game's own
                                                   // event about fallen fruit and hand-picked plants (Kind::GameEvent) and opens their pick-up.
                                                   // 59 opens the on/off message of doors, stoves, lamps and the like outside an ability swing.
                                                   // 58 opens the reservation, box, harvest and room messages and carries messages up to 16
                                                   // KiB. 57 sends the server's closed message types in the Welcome in place of the terrain
                                                   // switch. 56 shares friendship and the stamp card as world state and cuts PlayerData to the
                                                   // player's ability points. 55 adds the report-only state check (Kind::StateCheck,
                                                   // Kind::StateReport). 54 carries the request sequence a native reply answers (the message
                                                   // ledger). 53 sends native Strength placement and needs a server that answers it with the
                                                   // game's own failure (an older server sends no reply). The visitor bounds every Strength
                                                   // wait with a reply deadline and ends the session on expiry; a server drops a seat whose
                                                   // carry ended with native ownership in place (kByeCarryUnresolved). 52 carries an explicit
                                                   // contextual liquid origin on native ChangeBlock requests (observed and refused, never
                                                   // admitted). 51 supports native Strength pickup and cancellation. 50 requires matching
                                                   // native Strength refusal support. 49 binds native terrain requests to applied cell
                                                   // revisions. 48 retires resident hit and swing replay. 47: R0 restores native visitor
                                                   // block-break path (retires StrikeContact/StrikeResult and CellRow.rev from 46). 45:
                                                   // client-owned PP and ability-use credit (Kind::AbilityPP, Kind::AbilityCredit; retires
                                                   // SustainedCost/SustainedRecover). 44: D0 native-visitor tunnel (Kind::NativeTunnel + ground
                                                   // item serial in ItemLook). 43: the AddParts ability request (a visitor's native Leafage
                                                   // part request, committed by the host). 42: the ChangeBlockEdit ability request (a visitor's
                                                   // native nonzero block change, committed by the host).
inline constexpr const char* kTag = "world";   // log tag of the world server's game layer

// ---- message kinds (pkp_world_proto_kinds.cpp) ----
// live: handled in this build. The others are declared for the next phases (P2b snapshot, then deltas, entities, intents) so ids and
// channels are settled once; receiving one is logged and dropped until its phase lands.
enum class Kind : uint8_t {
    Snapshot = 1,       // server -> client, reliable: the join snapshot (the world's save files, zlib; later the entity table + own record)
    FieldDelta = 2,     // server -> client, reliable: runs of the shared save regions (save root offset, bytes; P6a)
    CellDelta = 3,      // server -> client, reliable: {stage, chip index, value} runs of map chips
    EntitySpawn = 4,    // server -> client, reliable: a replicated actor appears (net id, kind, fields)
    EntityDespawn = 5,  // server -> client, reliable
    EntityState = 6,    // server -> client, unreliable: transforms and animation at the sim tick
    Intent = 7,         // client -> server, reliable: what the player asked for (interact, place, buy, ...)
    Present = 8,        // server -> client, reliable: something to show (a message window, a choice, a fade)
    Answer = 9,         // client -> server, reliable: the player's answer to a Present (choice, close)
    Digest = 10,        // server -> client, reliable: per-domain hashes (stale picture check, PLAN 6.5)
    PlayerRecord = 11,  // server -> client, reliable: the player's own record (bag, money)
    Position = 12,      // client -> server, unreliable: own avatar position at 20/s (D1)
    WorldTime = 13,     // server -> client, reliable: daytime, day count, weather, date, sent when it changes (at most 1/s)
    Place = 14,         // server -> client, reliable: where the player stood when it last played here (its record), once after the snapshot
    Refusal = 15,       // server -> client, reliable: an intent of this player the server did not run, and why
    PlayerData = 16,    // server -> client, reliable: the player's own ability points, at the join and after an area move (all progress is shared: FieldDelta)
    Travel = 17,        // both ways, reliable: an area move, its vote and the clients' follow (P7)
    Photo = 30,        // both ways, reliable: photo history credit + island photo slot sync (H15)
    Moment = 31,        // server -> acting client, reliable: dex/recipe/habitat presentation moments (H16)
    Logs = 32,          // both ways, reliable: the server asks for a client's logs, the client answers with them zipped (gather-logs)
    RawInput = 33,      // client -> server, reliable: raw button press + look ray (strict A4, never results)
    Prompt = 34,        // server -> client, unreliable: authoritative server-resolved look target prompt
    Cue = 35,           // server -> client, reliable: ephemeral A1 visual/audio/camera/banner cue
    AbilityStream = 37, // server -> client, reliable: selection and request epoch
    NativeTunnel = 38,  // both ways, reliable: native Link Play WithResend message carried over the generic visitor tunnel
    AbilityPP = 39,     // client -> server, reliable: sequenced absolute primary PP balance (client-owned PP)
    AbilityCredit = 40, // client -> server, reliable: sequenced ability-use credit (move id) for server-owned count/events
    StateCheck = 41,    // server -> client, reliable: hashes of the shared state, for the client to compare with its running game
    StateReport = 42,   // client -> server, reliable: what differed; only ever logged
    GameEvent = 43,     // server -> client, reliable: one of the game's own host events, for the game's own reader
    IntentAnswer = 44,  // server -> client, reliable: how an intent ended whose screen waits for it, after everything it changed
    Character = 45,     // client -> server, reliable: the name or look this player chose on the game's own screens
    Roster = 46,        // server -> client, reliable: everyone who is connected, whenever that changes
    CarryOver = 47,     // client -> server, reliable: the answer to Welcome::v2_group, once per join: this player's old character
    CarryResult = 48,   // server -> client, reliable: what became of it
};
inline constexpr uint8_t kKindFirst = 1, kKindLast = 48;

struct KindInfo {
    Kind kind;
    const char* name;
    nxrt::world_link::Channel channel;
    uint8_t version;   // the body's schema version in this build
    bool live;         // handled in this build
};
// The kind's row, or null for an id this build does not know.
const KindInfo* kind_info(uint8_t id);

inline constexpr size_t kFrameHead = 2;
// A message: frame head + body.
std::vector<uint8_t> frame(Kind k, const uint8_t* body, size_t n);
// Splits a received message. False with *why for a short message, an unknown kind, another schema version or a kind on the wrong channel.
bool parse(const std::vector<uint8_t>& msg, nxrt::world_link::Channel ch, const KindInfo** kind, const uint8_t** body, size_t* n,
           std::string* why);

// ---- handshake (pkp_world_proto_handshake.cpp) ----
// Refusal and goodbye codes the game layer sends (the transport's own are below 0x100, nxrt/world_link.h).
enum Code : uint16_t {
    kRefuseProtocol = 0x100,   // another protocol version
    kRefuseRuntimeBuild,       // another runtime build (exe / runtime library)
    kRefuseMainBuild,          // another lifted main (game version)
    kRefuseSites,              // another set of hook sites
    kRefusePassword,           // wrong or missing password
    kRefuseFull,               // no free player slot
    kRefuseSameUuid,           // a player with this UUID is already connected
    kRefuseBadUuid,            // not 32 hex digits
    kRefuseBadHello,           // the hello does not parse
    kRefuseBadRecord,          // stored player record (e.g. bag) could not be read and is kept unchanged
    kRefuseMods,               // incompatible shared mod versions or settings
    kByeServerStopping = 0x180,
    kByeClientQuit,
    kByeSlotLost,              // the server no longer holds the player's slot
    kByeKicked,                // the server's operator removed the player (console kick)
    kByeNoSnapshot,            // the server could not make the join snapshot
    kByeBadSnapshot,           // the client could not use the snapshot
    kByeCarryUnresolved,       // a Strength carry ended while the server still held its native ownership; the seat is held
};
const char* code_name(uint16_t code);   // the transport's codes too

inline constexpr size_t kMaxSharedMods = 384;  // leave space for the rest of Hello and the refusal text
inline constexpr const char* kInvalidSharedMods = "?";  // never matches, even if both sides failed

struct Hello {
    uint16_t protocol = kProtocolVersion;
    std::string runtime_build;   // "src-" PKP_WORLD_SOURCE_HASH (game layer source hash: matches across Windows and Linux)
    std::string main_build;      // main's NSO build id, 64 hex digits
    std::string sites;           // PKP_SITES_HASH (runtime/games/pkp/CMakeLists.txt)
    std::string uuid;            // the player's UUID, 32 lowercase hex digits (the save's m_UserID)
    std::string name;            // shown in logs and the console
    std::string password;        // empty: none. Sent as given (v1 trusts the network, PLAN 3.5)
    std::vector<uint8_t> look;   // the player's look (layout::kLookBytes, m_CharacterCreate[0] of its own save), or empty
    std::string shared_mods;     // sorted id@version and shared numeric settings, empty for an unmodded session
    bool own_name = false;       // the name is one the player gave a character before, not the launcher profile's
};
inline constexpr uint8_t kWelcomeKnown = 1;   // server already had a record for this UUID before this join
inline constexpr uint8_t kWelcomeAskName = 2, kWelcomeAskLook = 4;   // this player never chose one here: the game's own screens ask, once
// With v2_group: this player has the coins and the bag of that save already, but the bag may be the outdated one in the save itself.
inline constexpr uint8_t kWelcomeOldBag = 8;

struct Welcome {
    uint8_t slot = 0;          // the PM slot = member index the server bound this player to (1..3 first; 0, the server's own body, for a 4th)
    uint8_t max_players = 0;
    uint8_t players = 0;       // connected, this one included
    uint32_t session = 0;      // random per server start (logs on both sides name the same run)
    uint16_t tick_hz = 0;      // the server's sim tick
    std::string name;          // authoritative display name for this player (from server record / hello)
    uint8_t flags = 0;         // bitmask of kWelcome*
    // What this server closed of the game's messages beyond the shared policy table (pkp_world_msg_policy.h): kinds still open.
    struct ClosedMessage {
        uint32_t type = 0;
        uint64_t kinds = 0;
    };
    std::vector<ClosedMessage> closed_messages;
    // The world was made from a save of the first online co-op with this ID, and this player can still take over their own character
    // from their own copy of it. Empty: nothing to take over.
    std::string v2_group;
};

std::vector<uint8_t> encode(const Hello& h);
bool decode(const std::vector<uint8_t>& b, Hello* h, std::string* why);   // false only for a hello that does not parse
std::vector<uint8_t> encode(const Welcome& w);
bool decode(const std::vector<uint8_t>& b, Welcome* w, std::string* why);
// This process's hello fields (builds; main's module at main_base). uuid, name and password are the caller's.
Hello local_hello(uint64_t main_base);
// The exact-build rule: 0 when `theirs` may join a server whose own hello is `ours`, else the refusal code with *text for the player.
uint16_t check_build(const Hello& theirs, const Hello& ours, std::string* text);
bool valid_uuid(const std::string& s);                  // 32 lowercase hex digits, not all zero
bool parse_uuid(const std::string& s, uint8_t out[16]); // decodes valid_uuid() into 16 bytes

// ---- the join snapshot (pkp_world_proto_snapshot.cpp) ----
// The world's save files as the server's own save wrote them (paths "/DIR/FILE" in the save, bytes = what was written, not the file's
// size: the game never truncates), each deflated (zlib) unless that does not make it smaller. Body: u32 id, u32 server tick (low 32 bits),
// u8 file count, then per file: str path, u8 method (0 stored, 1 zlib), u32 size, u32 stored size, the stored bytes.
struct SnapshotFile {
    std::string path;
    std::vector<uint8_t> bytes;
};
struct Snapshot {
    uint32_t id = 0;
    uint32_t tick = 0;
    std::vector<SnapshotFile> files;
};
struct SnapshotSizes {
    size_t raw = 0, packed = 0;   // file bytes, body bytes
    double ms = 0;                // time spent packing / unpacking
};
std::vector<uint8_t> encode(const Snapshot& s, SnapshotSizes* sz);
bool decode(const uint8_t* body, size_t n, Snapshot* s, SnapshotSizes* sz, std::string* why);

// ---- entities, players, time (pkp_world_proto_entities.cpp) ----
// An entity is named by (kind, key). Player: key = member index (0..3). Resident (every kind-2 actor: creature, NPC, wild): key = its
// CharacterStatus index (actor + 0x382c, < 0x41a), the same on server and client since both load the same world; the
// client makes each creature under the server's actor id (0x2xxx), which the game's own messages name it by.
// Item (P4): a ground item of the server's drop manager, key = its net slot (important list index, or 0x80 + normal list index); its spawn's
// look bytes are an ItemLook (pkp_world_proto_world.cpp); it has no state rows.
enum class EntityKind : uint8_t { Player = 1, Resident = 2, Item = 3 };
enum class Motion : uint8_t { Idle = 0, Walk = 1 };   // the server's own moved / still test (logs; the pose comes from Anim)
inline constexpr uint8_t kEntityVisible = 1, kEntityAirborne = 2;   // EntityRow::flags (airborne: players, from their Position)
inline constexpr uint8_t kEntityCarries = 4;   // the row ends with its Carried (set by the encoder)
inline constexpr uint8_t kEntityInWater = 8;   // Anim::water (set by the encoder)
inline constexpr uint8_t kEntityMotionHidden = 16, kEntityTalks = 32;   // creatures: a motion's own fade hides it; the running talk is with it
inline constexpr uint8_t kEntityHolds = 64;    // the row ends with its Held (set by the encoder)
// An actor's animation state as the game keeps it (world/shared/pkp_world_anim.h); 0 = unknown / none. form: a player's character number
// (+0x5a44: a transformation); motion: the index of the motion its movement component plays (walk, run, jump, glide, swim); action: its
// action id ([+0x18b8]+0x984). Before these, a transformation showed only on its own client and every remote body slid in an idle pose.
// What an actor holds up, or is disguised as (Camouflage), as the game's own online record carries it: a block, an object or an item (0:
// none), one more byte for an item, and five bytes of how it is shown.
struct Carried {
    uint16_t block = 0, part = 0, item = 0;
    uint8_t item_extra = 0;
    std::array<uint8_t, 5> view{};
    bool any() const { return block || part || item; }
    bool operator==(const Carried&) const = default;
};
// What a player holds in its hand (actor + kActorOffModelPostB): kind 0 block, 1 object/part, 2 item, 0xff none.
struct Held {
    uint8_t kind = 0xff;
    uint16_t slot = 0, id = 0;
    std::array<uint8_t, 3> extra{};   // for kind 1 (object/part): appearance bytes from *(comp + 0x4b8) + 0x5c..0x5e
    bool any() const { return kind <= 2 && id != 0; }
    bool operator==(const Held&) const = default;
};
struct Anim {
    uint16_t form = 0, motion = 0, action = 0;
    Carried carried;      // players and residents
    Held held;            // players: item/block/object held in hand
    uint8_t face = 0, face_holds = 0;   // the face its motion has; 0: its usual one
    uint8_t eye_mode = 0;               // eyelid controller: 0 normal blink, 1 forced open, 2 forced closed (human players)
    uint8_t expr_id = 0, expr_default = 0;   // creature facial expression (actor + 0x18/+0x19; protocol 95)
    uint8_t water = 0;    // players: 1, in water, as its own client's game has it (the air bubble)
    uint8_t effect = 0, effect_loop = 0, effect_seq = 0;   // the last effect of an emotion or a talk's tag, L::kActorEmoteEff
    bool operator==(const Anim&) const = default;
};
// What a creature is doing, as the game's record of it says: its activity (0: not in this world) and its mode (3: it follows a player).
struct Activity {
    uint8_t kind = 0, mode = 0;
    bool operator==(const Activity&) const = default;
};
// The talks a creature offers with a bubble over it, as the server's creature has them, in the game's order.
struct TalkOffer {
    uint16_t talk = 0;
    int8_t kind = 0;
    bool operator==(const TalkOffer&) const = default;
};
struct TalkOffers {
    static constexpr uint8_t kMax = 5;
    uint8_t n = 0;
    TalkOffer at[kMax];
    void add(TalkOffer o) { if (n < kMax) at[n++] = o; }
    bool has(uint16_t talk) const {
        for (uint8_t i = 0; i < n; ++i)
            if (at[i].talk == talk) return true;
        return false;
    }
    bool operator==(const TalkOffers&) const = default;
};
struct EntityRow {
    EntityKind kind = EntityKind::Resident;
    uint16_t key = 0;
    float pos[3] = {};
    float heading = 0;
    Motion motion = Motion::Idle;
    uint8_t flags = 0;
    Anim anim;
    Activity activity;    // creatures
    uint8_t photo_pose = 0;   // creatures: the photo subject its pose makes, 0 none
    uint16_t photo_partner = 0;   // with a pose: the actor id of whom it does it with, as the server's game has it
    uint8_t work_pose = 0;        // creatures: what it does at the machine it makes items with, 0 nothing
    TalkOffers offers;            // creatures
};
// EntityState (unreliable): u32 seq, u32 server tick, u8 part, u8 parts, u8 rows, rows of 36 bytes or more (u8 kind, u16 key, 3 x f32 pos,
// f32 heading, u8 motion, u8 flags, u16 form, u16 motion index, u16 action, 2 x u8 face, 2 x u8 activity, u8 photo pose, u16 photo partner, u8 work pose, u8 how many
// talks it offers and {u16 talk, u8 kind} of each, and 12 bytes Carried with kEntityCarries).
// One state is cut into parts that each fit one datagram; a client takes each part as it comes.
struct EntityState {
    uint32_t seq = 0, tick = 0;
    uint8_t part = 0, parts = 1;
    std::vector<EntityRow> rows;
};
inline constexpr size_t kRowsPerPart = 17;   // 11 + 17 * (35 + 15 + 12) + 4 players' 8 + 2 = 1099 B even if every actor offers 5 talks and carries something (1100 B cap)
// EntitySpawn (reliable): u8 kind, u16 key, u16 the server's actor id (logs), u8 look length + look bytes (players: the kLookBytes of
// the look record: sex, hair, hat, bag, upper, lower, shoes, then hair, skin, hat, bag, shoes colours; residents: the 0x32-byte record of
// world/shared/pkp_world_residents.h, which a client with no actor for it spawns from). At most 64 look bytes.
struct EntitySpawn {
    EntityKind kind = EntityKind::Resident;
    uint16_t key = 0, actor_id = 0;
    std::vector<uint8_t> look;
};
struct EntityDespawn {   // reliable: u8 kind, u16 key, u8 taker
    EntityKind kind = EntityKind::Resident;
    uint16_t key = 0;
    uint8_t taker = 0xff;   // items: the member it flew to, 0xff when nobody took it
};
struct WorldTime {       // reliable: f32 daytime (s since midnight), u32 days, u8 weather, the date: u16 year, u8 month, u8 day
    float daytime = 0;
    uint32_t days = 0;
    uint8_t weather = 0;
    uint16_t year = 0;
    uint8_t month = 0, day = 0;
};
// Position flags: kPosPlaced = the client has put its player where the Place said (or there was nothing to restore): before it, its
// positions are the boot's spawn point and the server keeps the record as it was; kPosAirborne = the player is in the air (G0.7);
// kPosIdle = the sender's game counts its player as standing idle: a creature that follows it looks for work only then.
inline constexpr uint8_t kPosPlaced = 1, kPosAirborne = 2, kPosHasRay = 4, kPosIdle = 8;
// kPosInPc = the sender has the computer's menu open.
inline constexpr uint8_t kPosInPc = 32;
inline constexpr uint8_t kPosCarries = 16;   // a Carried follows the anim (set by the encoder)
inline constexpr uint8_t kPosHolds = 64;     // a u16 follows them, hand_item (set by the encoder)
// kPosChoosing = the sender is new and has still to confirm its look: it stands in the world, but the story does not count it yet.
inline constexpr uint8_t kPosChoosing = 128;
struct Position {        // client -> server, unreliable: u32 seq, 3 x f32 pos, f32 heading, u8 flags, anim, u8 water, [optional Carried], [optional u16 hand_item], [optional cam_pos[3] + cam_dir[3]]
    uint32_t seq = 0;
    float pos[3] = {};
    float heading = 0;
    uint8_t flags = 0;
    Anim anim;            // the sender's own player
    uint8_t emote = 0;    // the player's active emote id (0 none)
    uint16_t hand_item = 0;   // the liquid it holds, 0: none
    float cam_pos[3] = {};
    float cam_dir[3] = {};
};
struct Place {           // server -> client, reliable: u8 has (0: no record, stay where the boot put you), 3 x f32 pos, f32 heading
    bool has = false;
    float pos[3] = {};
    float heading = 0;
};
std::vector<uint8_t> encode(const EntityState& s);
bool decode(const uint8_t* body, size_t n, EntityState* s, std::string* why);
std::vector<uint8_t> encode(const EntitySpawn& s);
bool decode(const uint8_t* body, size_t n, EntitySpawn* s, std::string* why);
std::vector<uint8_t> encode(const EntityDespawn& s);
bool decode(const uint8_t* body, size_t n, EntityDespawn* s, std::string* why);
std::vector<uint8_t> encode(const WorldTime& t);
bool decode(const uint8_t* body, size_t n, WorldTime* t, std::string* why);
std::vector<uint8_t> encode(const Position& p);
bool decode(const uint8_t* body, size_t n, Position* p, std::string* why);
std::vector<uint8_t> encode(const Place& p);
bool decode(const uint8_t* body, size_t n, Place* p, std::string* why);
const char* kind_name(EntityKind k);

// ---- world actions (P4, pkp_world_proto_world.cpp) ----
// Intent (client -> server, reliable): u32 seq, u8 type, then the type's fields. The client captures the player's action at the game's
// own cut point and applies nothing; the server runs the game's path for that player and sends the result as deltas.
enum class IntentType : uint8_t {
    Break = 1,      // the block break leaf 0x9c0810's arguments as the client's player called it: 8 registers + 7 stack words
    Place = 2,      // a block placed: the cell writer 0x137e20's arguments from the placement 0x593e9c, and the item word placed
    Pickup = 3,     // a ground item taken: the server's net slot and the item word the client saw there
    Drop = 4,       // the bag drop 0x2ebe0c: the selected bar slot, its item word and the count
    BagOrder = 5,   // the bag rearranged on the client (bag screen): the whole bag; the server takes it when it holds the same items
    AddPart = 6,    // a placed part (furniture, decoration): the part add 0x211de0's record (kPartRec bytes) and its descriptor
    PickUpPart = 7, // a placed part picked up (0x1a921c): its anchor cell and part id
    Talk = 8,       // (P5a) the A press started a talk (0x3180e0 from the press handler): the resident's chara and the client's actor id of it
    Buy = 9,        // (P6a) the shop's buy 0xe88868: menu = {screen player, entry, count, flag}
    Claim = 10,     // (P6a) the challenge claim 0x645c90: menu[0] = the challenge id
    Container = 11, // (P6a) the container screen's commit 0xff3be8: menu = {kind, type, id}; `bag` the new bag, `slots` the new container
    BreakPart = 13, // (P6e) a swing tool's hit on a placed part: the part break leaf 0x9c1590's arguments as the client's player called it
                    // (8 registers + 7 stack words, as Break) and `tool`, the kBreakPartTool bytes its x5 points at (has_tool false: x5
                    // was 0); the server runs the leaf (the part and, for a container, its contents)
    BreakDrop = 14, // (P6e) the swing tool's drop of what it broke (0x42cd5c: the block's or the part's item), sent right after its
                    // Break / BreakPart: regs[3], regs[5], regs[6] = w3, w5, w6, regs[4] = s0's bits, stack[0] = [sp]; `slot` the item
                    // slot x1 points at, `at` the position x2 points at; the server spawns it through the same function in the player's
                    // scope when that player's break before it removed something
    BuildKit = 15,  // (H6) building kit deposit / press / completion: cell[0..2] = 6-byte object key (x, y, z), menu[0] = BuildAction
                    // (1 Start, 2 Recall, 3 Complete, 4 Press), bag = post-deposit bag (Start only, empty otherwise)
    Follow = 16,    // Reserved. The custom toggle is refused.
    Craft = 17,     // native Craft (0xe3/0xee) execution intercept 0x74df80: menu = {recipe_id, count, consume, 0}
    Stamp = 18,     // the stamp card: menu = {StampAction, the stamps of places 0..3 as the player saw them, that of place 4, place (0..4) for Press}
    Mark = 19,      // a "looked at" mark of the PC's lists: menu = {where in the save, the value, the bits of it that count, 0}. No answer.
                    // The unlocked flag of a tip (value 1): this player's game unlocked it
    HabitatFound = 20,  // menu[0] habitat, menu[1] trace creature or zero, menu[2] creation (1) or discovery (0)
    TreeHit = 21,   // the player's swing hit a fruit tree: cell = the tree's key, block = the game's hit kind. No answer
    StoryNotice = 22,   // this player's game cut one of the game's notices to the story: menu = {StoryNoticeKind, its values}. No answer
    DailyFind = 23,     // this player took a daily find: menu = {its row, the item it saw in it, 0, 0}. The answer is the find's own event
    TakeOut = 24,       // a button of the PC's Get Items page: menu = {TakeOut | list << 8, index among the list's filled slots, the page's bag
                        // cell, the item word the player saw there (0: TakeOut::All)}. The answer's value: result | bag cell << 8 | pieces << 16
    RotomCd = 25,       // Rotom's CD menu (0x86): menu[0] = op (1 SetSlot, 2 PlayCd) | slot << 8 | actor_id << 16,
                        // menu[1] = 4-byte CD record (SetSlot) or cd_id | playing << 16 (PlayCd)
    StageClear = 26,    // Snapshot Stage "Remove all items from the stage": menu = {x, y, z, 0} of the stage's cell
};
// StoryNotice's menu[0], the game's own numbers, and what the other values are.
enum class StoryNoticeKind : uint32_t {
    Placed = 5,     // a thing was placed: its id, 0 for a block or 1 + the direction of an object, the cell (x | y << 12 | z << 20)
    Broken = 7,     // a hit broke an object: the move, the object. Never sent: the server breaks the object and posts it itself
    Got = 10,       // an item was got. Never sent: the server gives the item and posts it itself
    Used = 14,      // an object was used: its group, the object, the way (0: the notice without a way)
    AbilityHit = 19,   // an ability hit something: the ability's move, what (a creature: a flag of the game's, 0 or 1; else kHitObject or
                       // kHitBlock), and the creature's CharacterStatus index, the object or the block
    PcPage = 29,       // the entry a lesson left in the computer's menu was opened: 0 the challenges, 1 the shop
    Scene = 100,       // none of the game's notices: this player's game queued a scene (one of layout::kPlayerScenes) and the item its text
                       // names (0: none), the server plays it;
                       // or layout::kTownFirstStart, the first press of the town's computer
    Learned = 101,     // none of the game's notices: this player's meal teaches a move the world does not know yet: the move. The server learns it
};
inline constexpr uint32_t kHitObject = 2, kHitBlock = 3;
// Stamp's menu[0]. Only Press gets an answer the screen waits for; its value is the game's own reason when it was refused.
enum class StampAction : uint32_t {
    Press = 1,      // today's stamp
    Exchange = 2,   // the coins for the card, and a new card
    NewCard = 3,    // a new card, when the last one can neither be filled nor exchanged any more
};
// TakeOut's menu[0], the page's buttons.
enum class TakeOut : uint32_t { All, Stack, Piece, PieceHeld, Half };
// BuildKit's menu[0]: which building kit operation the player asked for.
enum class BuildAction : uint32_t {
    Start = 1,      // kit screen confirmed Start (materials taken from bag; server verifies subset & sets state 6)
    Recall = 2,     // state-9 kit press when worker is away (0x8739f8 -> state 0xa)
    Complete = 3,   // state-9 completion press on class 0x327d8d8 (0x85ec8c -> state 0xc)
    Press = 4,      // generic kit press at (x, y, z) (bot `kit` command: starts if 0/1, recalls/completes if 9)
};
inline constexpr size_t kPartRec = 0x14, kPartDesc = 0x4c;
inline constexpr size_t kRemoveStack = 0x98;   // the part remove 0x137620's stack arguments as the placement passes them ([sp] .. [sp+0x90])
inline constexpr size_t kMaxRemoves = 64;      // part removes one placement may run before its part add (one per footprint cell)
// A part remove the client's placement ran before its part add (the replaceable parts in the new part's footprint): the cell, the value
// arguments w4..w7 and the stack arguments, replayed by the server in the same order before the add.
struct PartRemove {
    int16_t cell[3] = {};
    uint64_t regs[4] = {};                 // x4..x7
    uint8_t stack[kRemoveStack] = {};
};
inline constexpr const char* kPlaceholderName = "Player";   // an account nobody named; never replaces a stored real name
inline constexpr size_t kBagSlots = 130;   // the one bag (save root + 0x13d5150, 16 bytes a slot)
struct BagSlot {
    uint32_t item = 0;   // item word (bits 0-12 item id, 13-20 variant, bit 31 kept)
    uint8_t count = 0;
    bool operator==(const BagSlot& o) const { return item == o.item && count == o.count; }
};
struct Intent {
    uint32_t seq = 0;
    IntentType type = IntentType::Break;
    uint64_t regs[8] = {};      // Break, BreakPart: x0..x7 (BreakDrop: see IntentType)
    uint64_t stack[7] = {};     // Break, BreakPart: the stack arguments ([sp], [sp+8], ...)
    bool has_tool = false;      // BreakPart
    uint8_t tool[0x18] = {};    // BreakPart: the leaf's x5 record (layout::kBreakPartTool bytes)
    uint8_t slot[0x10] = {};    // BreakDrop: the item slot {vtable, u32 item word, u8 count}
    float at[3] = {};           // BreakDrop: the position
    int16_t cell[3] = {};       // Place, PickUpPart, TreeHit: x, y, z
    uint16_t block = 0;         // Place: block id; PickUpPart: part id; TreeHit: hit kind
    uint8_t upper = 0;          // Place: upper bits (w5)
    uint8_t flag = 0;           // Place: w7
    uint8_t desc[0x18] = {};    // Place: the 0x16-byte record x6 points at (+0xc the player's actor id, +0x10 rotation)
    uint32_t item = 0;          // Place / Pickup / Drop: item word; Talk: of the item the player has selected
    uint16_t net = 0;           // Pickup: net slot
    uint8_t bar = 0, count = 0; // Drop: the bag slot under the client's cursor (save root + kSelectedSlot), count;
                                // Talk: the selected bag slot (item_out::kNoPlaceSent: none), 1 when its item is held out in the hand
    std::vector<BagSlot> bag;   // BagOrder: kBagSlots slots
    uint8_t part_rec[kPartRec] = {};     // AddPart: the record (+0 u16 part id, +2/+4/+6 x, y, z, +0xa direction, +0xe..+0x10 variant)
    bool has_desc = false;               // AddPart: false: the game's default descriptor
    uint8_t part_desc[kPartDesc] = {};   // AddPart
    std::vector<PartRemove> removes;     // AddPart: the part removes the placement ran first (at most kMaxRemoves)
    uint16_t chara = 0;                  // Talk, Follow: the resident's CharacterStatus index (the same on server and client)
    uint16_t actor = 0;                  // Talk, Follow: the client's own actor id of it (logs)
    uint8_t swap = 0;                    // Talk: 0 ordinary talk, 1..14 item swap at stand, kTalkWornTake take back worn items, kTalkCraftInspect Drifloon doll inspect
    uint16_t search = 0;                 // Talk: the creature this player searches for (Pokédex), 0: none
    uint32_t swap_items[4] = {};         // Talk with swap (1..14): wanted/count/given/count; with kTalkCraftInspect: [0] = doll/item param
    static constexpr uint8_t kTalkWornTake = 0xfe;
    static constexpr uint8_t kTalkCraftInspect = 0xff;
    static constexpr uint8_t kTalkPlateFood = 0xfd;   // swap: the talk about food on a plate, swap_items[0] = the food
    uint32_t menu[4] = {};               // Buy, Claim, Container: the call's value arguments (see IntentType)
    std::vector<BagSlot> slots;          // Container: the container's slots after the move (at most kMaxContainerSlots)
};
inline constexpr size_t kMaxContainerSlots = 4096;
// CellDelta (server -> client, reliable): u16 rows, each: u32 cell word (x & 0xfff | (y & 0xff) << 12 | z << 20), u32 revision, u8 flags, u8 length,
// the bytes the game's cell serializer 0x20df00 wrote for those flags (flags bit 0: the 0x1c-byte cell record with the anchored part).
// The client hands them to the game's cell apply 0x20eda0, as a Link Play member applies its host's cells.
struct CellRow {
    uint32_t word = 0;
    uint8_t flags = 0;
    std::vector<uint8_t> bytes;
    uint32_t revision = 0;    // Per cell within one stage. Zero is the original snapshot.
    std::vector<uint8_t> object;   // empty, or the object there: u16 its type, then its state as the game wrote it (at most 255 bytes)
    int x() const { return static_cast<int>(word & 0xfff); }
    int y() const { return static_cast<int>((word >> 12) & 0xff); }
    int z() const { return static_cast<int>(word >> 20); }
};
inline uint32_t cell_word(int x, int y, int z) {
    return (static_cast<uint32_t>(x) & 0xfff) | ((static_cast<uint32_t>(y) & 0xff) << 12) | (static_cast<uint32_t>(z) << 20);
}
struct CellDelta {
    std::vector<CellRow> rows;
};
// Refusal (server -> client, reliable): u32 the intent's seq, u8 its type, str why. The server also sends the player's record again,
// so the client's bag shows the server's.
struct Refusal {
    uint32_t seq = 0;
    IntentType type = IntentType::Break;
    std::string why;
};
// IntentAnswer (server -> client, reliable): u32 the intent's seq, u8 its type, u8 ok, u32 value (by type), str why. It leaves after the
// bag, the money and the shared records the intent changed, so a screen that waited for it draws from the new values.
struct IntentAnswer {
    uint32_t seq = 0;
    IntentType type = IntentType::Buy;
    bool ok = false;
    uint32_t value = 0;
    std::string why;
};
// PlayerRecord (server -> client, reliable): the player's own bag and money as the server keeps them (version 2: u32 record version,
// u32 money, u8 slots, per slot
// u32 item word + u8 count). The client writes them into its one bag.
struct PlayerRecord {
    uint32_t version = 0;   // (P6c) bumped by the server on every change of this player's record; an Outcome names the one it started from
    uint32_t money = 0;
    std::vector<BagSlot> bag;
};
// Item spawns carry native launch motion only on the live stream.
struct ItemLook {
    bool live = false;
    float fling[3] = {};
    uint32_t item = 0;
    uint8_t count = 0;
    float pos[3] = {};
    uint32_t serial = 0;
};
std::vector<uint8_t> encode(const Intent& i);
bool decode(const uint8_t* body, size_t n, Intent* i, std::string* why);
std::vector<uint8_t> encode(const CellDelta& d);
bool decode(const uint8_t* body, size_t n, CellDelta* d, std::string* why);
std::vector<uint8_t> encode(const PlayerRecord& r);
bool decode(const uint8_t* body, size_t n, PlayerRecord* r, std::string* why);
std::vector<uint8_t> encode(const Refusal& r);
bool decode(const uint8_t* body, size_t n, Refusal* r, std::string* why);
std::vector<uint8_t> encode(const IntentAnswer& a);
bool decode(const uint8_t* body, size_t n, IntentAnswer* a, std::string* why);
std::vector<uint8_t> encode_look(const ItemLook& l);
bool decode_look(const std::vector<uint8_t>& b, ItemLook* l);
const char* intent_name(IntentType t);

// ---- talks (P5a, pkp_world_proto_talk.cpp; modding-docs world-server/P5-NOTES.md) ----
// The server runs a talk's event script for the player who asked for it (the causer) and sends that player what the script asks its
// window for. The player's game shows it with its own window calls and answers each wait. Only the causer gets a talk's Presents; Line is
// for everyone.
enum class PresentType : uint8_t {
    Start = 1,     // a talk of `causer` with resident `chara` started on lane `lane`
    Message = 2,   // a message (seq): `mode` 0 a new window (0xaa1324), 1 the next text in the open one (0xaa1438), 2 a timed one (0xaa1600)
    Choices = 3,   // a choice list (seq): ids, kinds, the list's tail bytes; `value` = the 0xaa31c0 argument that followed it
    Close = 4,     // the window closed: `mode` 0 = 0xaa2604, 1 = 0xaa26dc
    // 5 and 7 are retired: never use them again
    End = 6,       // the talk is over (`why`); with talk 0 the answer to a refused ask
    Command = 8,   // a script command the causer's game runs with its own handler: `command` its id, `track`, `argc`, `args` and `image` (the
                   // runner) what the handler reads. Answered by CommandDone, unless kCommandNoWait is set (then seq is 0)
    Line = 9,      // to everyone: `value` 1 while a talk runs, 0 when the next one may start
};
inline constexpr uint8_t kCommandNoWait = 1;       // Present::flags: run the command and answer nothing
inline constexpr uint8_t kCommandAtOnce = 2;       // Present::flags, with kCommandNoWait: one call as it comes, not after the ones before it
// An End with talk 0 refuses a player's ask for a talk. Its value says why, as far as the player is told.
inline constexpr uint32_t kEndCreatureBusy = 0, kEndPlayerTalks = 1;   // kEndPlayerTalks: another player is talking
inline constexpr size_t kMessageBytes = 0x370;     // the message object 0x44f820 builds (0xad640 layout, MESSAGE-CHOICE-RE 3)
inline constexpr size_t kMessageArgsPtr = 0x10, kMessageArgs = 0x28, kMessageArgSize = 0x88, kMessageArgCount = 6;
inline constexpr size_t kTextRefBytes = kMessageArgs + kMessageArgCount * kMessageArgSize;   // 0x358: kind, id, args ptr/count/cap, 6 args
inline constexpr size_t kChoiceEntry = 0x358, kChoiceKind = 8, kChoiceId = 0x10, kChoiceMax = 6;
inline constexpr size_t kRunnerRegsImage = 2 + (0x2000 - 0x1438);   // u16 kRunnerEvent + runner[kRunnerRegsFrom..kRunnerSlot]
inline constexpr size_t kChoiceTailAt = 0x1430, kChoiceTail = 0x14, kChoiceListBytes = 0x1450;
// A choice list that marks the place of the lit answer. The list is the window's (Message, Choices); the command also goes to the player's
// game (kCommandNoWait), which marks the places with the game's own code while its list is open.
inline constexpr uint32_t kMarksChoice = 0xa4, kCameraTo = 0x0a;
// Commands for the player's eyes and ears: the server runs them for the script's timing, the player's game runs them too (kCommandAtOnce).
inline constexpr uint32_t kStartsMusic = 0x1f, kStopsMusic = 0x20, kPlaysSound = 0x2c, kStopsSound = 0x2e, kMixesSound = 0x36, kFadesOne = 0x7f;
inline constexpr uint32_t kSetsFace = 0x0f, kLooksAt = 0x14, kLookFlag = 0x16, kShowsEmote = 0x17, kClearsEmote = 0x18, kClearsFace = 0x3e;
inline constexpr uint32_t kPartEffect = 0x23, kShowsEffect = 0x54, kWorldEffect = 0xa2, kActorEffect = 0xc0;
inline constexpr uint32_t kHoldsItem = 0x12, kDropsHeld = 0x13;   // a thing in somebody's hand, and the hand empty again
inline constexpr uint32_t kSceneLightPreset = 0x84, kSceneLightPresetOff = 0x85, kSceneLight = 0xa1;
// Fades everybody whom the script does not use. Only the server's game knows who that is: behind its two own arguments the command carries the
// numbers of the creatures that are hidden now.
inline constexpr uint32_t kFadesOthers = 0xa6, kFadesOthersArgs = 2;
// A motion, the wait for one, a turn or a walk-to-place. Aimed at the talking player they run in that player's game, next to its other
// commands, and are answered.
inline constexpr uint32_t kPlayerPoses[] = {0x0b, 0x0c, 0x0e, 0x19, 0x1c, 0x5f};
inline constexpr size_t kRunnerImage = 0x2030;     // an event runner (layout::kRunnerSize): the script work area and its tracks
inline constexpr size_t kTrackBytes = 0xa0;        // one track inside the runner (runner + 0x38 + i * 0xa0)
inline constexpr size_t kCommandArgsMax = 64;      // arguments a Command present carries (8 bytes each: u32 tag, u32 value)
inline constexpr size_t kPatchMax = 256, kFieldMax = 16;   // runner patches and body fields one CommandDone carries
inline constexpr size_t kTextMax = 0xfff;          // one text's bytes (the game's expansion buffer is 0x1000)
// A text as the client's game will look it up (`raw`, the bank's text with its tags) and as the server's game expanded it for the
// causer (`expanded`: every tag resolved on the server, PLAN 3.4); the client shows `expanded` where its own expansion meets `raw`.
struct TextPair {
    std::string raw, expanded;
};
// The command that shows what a creature points at. The place is the creature's own and only the server's creature has it, so it comes as the
// command's argument list, which the game leaves empty: kPlaceArgs numbers, x, y and z.
inline constexpr uint32_t kPointsAt = 0x88, kPlaceArgs = 3;
// The command that asks how many times a creature swaps items (3.0.0 only). Every player's bag counts for it and only the server knows them
// all, so how many all players hold comes the same way: one number in the argument list, which the game leaves empty.
inline constexpr uint32_t kAsksSwaps = 0xdd, kSwapArgs = 1;
inline constexpr uint16_t kSearchKept = 0xffff;   // Present::search: the talk left the player's search as it was
// The command that makes a creature, a newcomer in shaking grass for one. The server runs it, but its step kMakesCreatureLooks only moves the
// camera to the new creature: that step alone also goes to the player's game (kCommandNoWait), which runs it once with the game's own code.
inline constexpr uint32_t kMakesCreature = 0x24, kMakesCreatureLooks = 2;
// The command that opens the storage a creature keeps for the players: the bag at the top, this container below. Its answer carries both as
// the player left them.
inline constexpr uint32_t kOpensStorage = 0x29, kOpensRotomCd = 0x86, kStoragePanel = 2, kStorageType = 4;
inline constexpr size_t kStoragePlacesMax = 60;
// The command that picks a photo from the player's local album for the photo contest (3.0.0 only). Its answer carries the picked photo's
// number and 0xf8-byte row (empty on cancel), for this command only.
inline constexpr uint32_t kPicksPhoto = 0xd1;
// The command that asks for the town's name. The name goes with its answer as `text`, empty when none was typed.
inline constexpr uint32_t kNamesTown = 0x76;
inline constexpr size_t kPhotoRowBytes = 0xf8;
inline constexpr uint16_t kPhotoMaxNumber = 0x144;
struct Present {
    uint32_t talk = 0;
    PresentType type = PresentType::Start;
    uint8_t flags = 0;
    uint8_t causer = 0;    // member index
    uint8_t lane = 0;
    uint16_t chara = 0;
    uint32_t seq = 0;
    uint8_t mode = 0;
    uint8_t lang = 0xff;                                    // Message / Choices: server's language index (0..8) for same-language check
    std::vector<uint8_t> msg;                               // Message: kMessageBytes, args ptr as offset, pointer args zeroed
    std::vector<std::string> msg_arg_strs;                  // Message: UTF-8 copies of kTextArgTypePtr args (indexed by arg slot)
    std::vector<uint32_t> choice_kinds;                     // Choices: per entry +kChoiceKind
    std::vector<uint16_t> choice_ids;                       // Choices: per entry +kChoiceId (a text id)
    std::vector<std::vector<uint8_t>> choice_refs;          // Choices: per entry kTextRefBytes (args ptr as offset, pointer args zeroed)
    std::vector<std::vector<std::string>> choice_arg_strs;  // Choices: per entry UTF-8 copies of kTextArgTypePtr args
    uint8_t choice_tail[kChoiceTail] = {};
    uint32_t value = 0;
    uint16_t search = kSearchKept;       // End: the creature the player searches for from now on, 0: none
    std::string why;
    std::vector<TextPair> texts;         // Message: its text; Choices: one per entry (fallback + same-language check)
    uint32_t command = 0;                // Command: its id
    uint32_t track = 0;                  // Command: the waiting track's offset in the runner
    uint32_t argc = 0;                   // Command: its argument count
    std::vector<uint8_t> args;           // Command: the argument list, 8 bytes each (u32 tag, u32 value; at most kCommandArgsMax)
    std::vector<uint8_t> image;          // Command: kRunnerImage bytes; Message / Choices: kRunnerRegsImage bytes
};
enum class AnswerType : uint8_t { Advance = 1, Choice = 2, Text = 3, CommandDone = 4,
                                  StillUp = 5 };   // no answer yet: what `seq` shows is up on the player's screen, sent every kStillUpSeconds
inline constexpr double kStillUpSeconds = 4.0;
struct RunnerPatch {   // bytes of the runner the command changed, outside its own track
    uint16_t at = 0;
    std::vector<uint8_t> bytes;
};
struct BodyField {     // a value the command left on the player's body: the offset, its size (1, 2 or 4) and the value
    uint32_t at = 0;
    uint8_t size = 0;
    uint32_t value = 0;
};
struct Answer {   // client -> server, reliable
    uint32_t talk = 0, seq = 0;
    AnswerType type = AnswerType::Advance;
    uint8_t index = 0;      // Choice: the picked index; CommandDone: what the handler returned last; StillUp: 1 when a button was pressed since the last one
    uint16_t text_id = 0;   // Choice: the picked entry's text id; CommandDone: the command's id
    std::string text;       // Text: a keyboard's text
    std::vector<RunnerPatch> patches;   // CommandDone
    std::vector<BodyField> fields;      // CommandDone
    uint8_t window_up = 0;              // CommandDone: the message window is still up in the player's game
    std::vector<BagSlot> bag, storage;  // CommandDone of kOpensStorage / kOpensRotomCd: after the screen; both empty when it did not run
    uint16_t photo_number = 0;          // CommandDone of kPicksPhoto: picked photo album number (0..kPhotoMaxNumber)
    std::vector<uint8_t> photo_row;     // CommandDone of kPicksPhoto: kPhotoRowBytes, or empty on cancel
};
std::vector<uint8_t> encode(const Present& p);
bool decode(const uint8_t* body, size_t n, Present* p, std::string* why);
std::vector<uint8_t> encode(const Answer& a);
bool decode(const uint8_t* body, size_t n, Answer* a, std::string* why);
const char* present_name(PresentType t);

// ---- the shared game data (P6a, pkp_world_proto_game.cpp; modding-docs world-server/P6-NOTES.md) ----
// FieldDelta (server -> client, reliable): runs of the save root (save root + `at`, `bytes`) that changed on the server in the regions
// the world shares (story, contents, shop, challenges, histories, placement records, containers; world/server/pkp_world_regions.h).
// Body: u32 seq, u8 flags, u16 runs, per run u32 at, u32 length, the bytes. kFieldCatchUp: a joining player's catch-up (everything that
// changed since its snapshot's save was asked), sent once before the live deltas reach it.
inline constexpr uint8_t kFieldCatchUp = 1;
struct FieldRun {
    uint32_t at = 0;
    std::vector<uint8_t> bytes;
};
struct FieldDelta {
    uint32_t seq = 0;
    uint8_t flags = 0;
    std::vector<FieldRun> runs;
};
// PlayerData (server -> client, reliable): what belongs to the character and not to the world. Body: u16 ability points (0 is a balance).
struct PlayerData {
    uint16_t pp = 0;
    std::vector<uint8_t> meal;   // at a join or travel only: the stored meal block, else empty
};
std::vector<uint8_t> encode(const FieldDelta& d);
bool decode(const uint8_t* body, size_t n, FieldDelta* d, std::string* why);
std::vector<uint8_t> encode(const PlayerData& p);
bool decode(const uint8_t* body, size_t n, PlayerData* p, std::string* why);

// ---- area travel (P7, pkp_world_proto_travel.cpp; modding-docs world-server/P7-NOTES.md) ----
// D2: the whole server is in one area. A move is asked (a client's map departure or gate, the server's own story, the console), every
// connected player votes (O1: all must agree; no answer within the Ask's `wait_s` counts as yes; one No cancels it and the Cancel names
// who), then the server makes the move on its own game and every client follows it with the new stage's save files.
enum class TravelType : uint8_t {
    Request = 1,   // client -> server: its player asked for a move (filer, stage / index, w2..w5, reason)
    Notice = 2,    // server -> client: move `id` was accepted and starts soon (stage; `requester` asked for it)
    Vote = 3,      // client -> server: the player's answer to Ask `id`
    Cancel = 4,    // server -> client: move `id` is off (`text` why: who said no, or the server's refusal)
    Begin = 5,     // server -> client: move `id` was agreed; the server's game is moving (stop positions, wait for Go)
    Go = 6,        // server -> client: the server is in the new area; `snapshot` its save files (a Snapshot body): file the same move
    Ready = 7,     // client -> server: the client is in the new area (its stage is up)
    Done = 8,      // server -> client: the move is over for this client (its stream starts again)
};
enum class TravelReason : uint8_t { Map = 1, Gate = 2, Story = 3, Console = 4, DreamEnter = 5, DreamLeave = 6 };
enum class TravelVote : uint8_t { None = 0, Yes = 1, No = 2 };
inline constexpr uint8_t kTravelByServer = 0xff;   // Travel::requester: the server itself (console, story)
// Body: u32 id, u8 type, u8 reason, u8 requester, u8 filer (1 by stage, 2 by index), u8 stage, u32 index, 4 x u32 w2..w5, u8 vote,
// u16 wait_s, str text, u32 dream_seed, u16 dream_theme, u8 dream_themed, u16 dream_param, f32 dream_scale, u8 dream_return_stage,
// u32 snapshot length + the bytes.
struct Travel {
    uint32_t id = 0;
    TravelType type = TravelType::Request;
    TravelReason reason = TravelReason::Map;
    uint8_t requester = kTravelByServer;   // member index
    uint8_t filer = 1;
    uint8_t stage = 0;
    uint32_t index = 0;
    uint32_t w[4] = {};
    TravelVote vote = TravelVote::None;
    uint16_t wait_s = 0;
    std::string text;
    // H8: Dream Island trip parameters (carried on DreamEnter / DreamLeave for logging and server-side generation).
    uint32_t dream_seed = 0;
    uint16_t dream_theme = 0;
    uint8_t dream_themed = 0;
    uint16_t dream_param = 0;
    float dream_scale = 1.0f;
    uint8_t dream_return_stage = 0;
    std::vector<uint8_t> snapshot;
};
std::vector<uint8_t> encode(const Travel& t);
bool decode(const uint8_t* body, size_t n, Travel* t, std::string* why);
const char* travel_name(TravelType t);
const char* reason_name(TravelReason r);

inline constexpr uint64_t kFnvOffset = 14695981039346656037ull;
inline constexpr uint64_t kFnvPrime = 1099511628211ull;
inline uint64_t fnv1a_step(uint64_t h, const void* data, size_t n) {
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= kFnvPrime;
    }
    return h;
}

// ---- photos (H15 / H19, pkp_world_proto_photo.cpp) ----
// Kind::Photo (30, both ways, reliable): u8 type, u8 stage, u32 seq, u16 subject_or_slot, u32 image_len, image bytes.
inline constexpr uint32_t kPhotoSlotMaxBytes = 0x6400;   // 25600 B per island photo slot
enum class PhotoType : uint8_t {
    TookSubject = 1,   // client -> server: the player's game marked subject_or_slot (1..0x7f) as photographed: the first kept photo of it
    PlaceSlot = 2,     // client -> server -> peers in same stage: placed photo image in stage's island slot (0..39)
    Kept = 3,          // client -> server: the player's game counts a photo they kept; subject_or_slot = the mark it counts it with (0..255)
    KeptCreature = 4,  // client -> server: the same, its count for a photo of a creature (subject_or_slot 0)
    WithCreature = 5,  // client -> server: a photo shows the player and the creature with the actor id subject_or_slot
};
const char* photo_type_name(PhotoType t);
struct Photo {
    PhotoType type = PhotoType::TookSubject;
    uint8_t stage = 0;            // PlaceSlot: stage id whose R+0x1232b40 holds the slot (0 = TookSubject / unspecified)
    uint32_t seq = 0;
    uint16_t subject_or_slot = 0;
    std::vector<uint8_t> image;
};
std::vector<uint8_t> encode(const Photo& p);
bool decode(const uint8_t* body, size_t n, Photo* p, std::string* why);
// ---- presentation moments (H16, pkp_world_proto_moment.cpp) ----
// Kind::Moment (31, server -> acting client, or every client where it says so; reliable): u8 type, u32 seq, 5 x u32 args.
enum class MomentType : uint8_t {
    DexRegistered = 1,   // a = chara, b = the server's actor id, c = its slot arg -> client plays 0x3b9060(0, &its own actor id of chara a)
    RecipeLearned = 2,   // a = recipe_id, b..e = notice flags -> client plays 0x2f5480(0, a, b, c, d, e, 0)
    // 3 was the habitat scene. A visitor's own game shows it from the habitat's event.
    ItemScene = 4,       // a = event -> client queues the scene of the item it bought (layout::kItemScene) on its own lane
    Heart = 5,           // to everybody: creature a (actor id) shows the heart of a friendship that grew
    Looks = 6,           // to everybody: creature a (chara) now has on what the world's record says it wears
};
const char* moment_type_name(MomentType t);
struct Moment {
    MomentType type = MomentType::DexRegistered;
    uint32_t seq = 0;
    uint32_t a = 0, b = 0, c = 0, d = 0, e = 0;
};
std::vector<uint8_t> encode(const Moment& m);
bool decode(const uint8_t* body, size_t n, Moment* m, std::string* why);
// ---- log gathering (pkp_world_proto_logs.cpp) ----
// Kind::Logs (32, both ways, reliable): u8 type, u32 id, str prefix, str note, u32 zip length, zip bytes.
// Request (server -> client): `prefix` is the folder the client's files go under in the server's bundle (players/<slot>-<name>/).
// Bundle (client -> server): `zip` holds the client's log files, already under `prefix`; `note` says what was cut or could not be read.
inline constexpr uint32_t kLogsZipMax = 48u << 20;   // a Bundle's zip, below the link's kMaxMessage
enum class LogsType : uint8_t { Request = 1, Bundle = 2 };
struct Logs {
    LogsType type = LogsType::Request;
    uint32_t id = 0;   // the gather this message belongs to (the server's count of gather-logs runs)
    std::string prefix, note;
    std::vector<uint8_t> zip;
};
std::vector<uint8_t> encode(const Logs& l);
bool decode(const uint8_t* body, size_t n, Logs* l, std::string* why);

// ---- byte codec used by the encoders (little-endian) ----
// ---- terminal client interaction & screen protocol (pkp_world_proto_terminal.cpp) ----
enum class RawButton : uint8_t {
    Secondary = 2,    // place / use held item
    Interact = 3,     // A press: pickup / talk / open container / gimmick
    DPadUp = 4,       // reserved, refused by the executor
    DPadDown = 5,     // drop held item
    OpenBag = 6,      // open terminal_ui Bag screen
    OpenCraft = 7,    // open terminal_ui Craft screen
    OpenShop = 8,     // open terminal_ui Shop screen
    OpenClaims = 9,   // open terminal_ui Challenges/Stamp screen
    HotbarSlot = 10,  // select hotbar slot (arg = 0..9)
    AbilityPrev = 11, // D-Pad Left: cycle to previous ability
    AbilityNext = 12, // D-Pad Right: cycle to next ability
    Inhale = 13,      // Reserved. Native held pickup uses the visitor tunnel.
};
// Only these wire values name a command. Anything else is refused at the codec, before a request can reach a visitor's state.
inline constexpr bool is_known(RawButton button) {
    return button >= RawButton::Secondary && button <= RawButton::Inhale;
}
inline constexpr bool is_selection(RawButton button) {
    return button == RawButton::AbilityNext || button == RawButton::AbilityPrev;
}
inline constexpr bool uses_ability_stream(RawButton button) {
    return is_selection(button);
}
struct AbilityStream {
    uint32_t session = 0, snapshot_id = 0;
    uint64_t epoch = 0;
};
struct RawInput {
    uint64_t epoch = 0;          // selection
    uint32_t seq = 0;
    RawButton button = RawButton::Interact;
    uint8_t bar_slot = 0;
    uint16_t arg = 0;
};

// The player's own meal strength as the game keeps it (layout::kSkillMeal): carried whole, never read by the server.
inline constexpr size_t kMealBytes = 0x3d0, kMealOn = 0x2dc, kMealOnBytes = 0x7a;   // kMealOn: the "enhanced" flags of both sets
inline unsigned meal_moves_on(const std::vector<uint8_t>& meal) {   // for the log lines
    unsigned on = 0;
    for (size_t i = kMealOn; meal.size() == kMealBytes && i < kMealOn + kMealOnBytes; ++i) on += meal[i] != 0;
    return on;
}

// Client -> server, reliable: sequenced absolute primary PP balance. Signed on the wire so negative values are explicitly refused.
struct AbilityPP {
    uint32_t seq = 0;
    int32_t pp = 0;
    std::vector<uint8_t> meal;   // the meal block if it changed (kMealBytes), else empty
};

// Client -> server, reliable: sequenced ability-use credit reported by the client's ability-use writer.
// The server alone writes the skill history count and raises contents, quest, and challenge events once per sequence.
struct AbilityCredit {
    uint32_t seq = 0;
    uint8_t move = 0;         // 1..60 native move id
    uint8_t write_count = 1;  // 1 if the native use-count increment applies, 0 if only the three event raisers run
};

enum class PromptTarget : uint8_t { None = 0, Block = 1, Part = 2, Resident = 3, Drop = 4, Container = 5, Gimmick = 6 };
struct Prompt {
    PromptTarget target = PromptTarget::None;
    uint8_t button = 0;
    uint16_t target_id = 0;
    int32_t cell[3] = {};
    std::string label;
};

enum class CueKind : uint8_t { Effect = 1, Sound = 2, Animate = 3, Banner = 4, Camera = 5, Fade = 6, AbilitySync = 7,
    ItemGot = 8,             // the game's own pickup message: id the item, actor_id how many, at[0] 1 = the world's first, at[1] daily find row + 1 or zero
    Hint = 9, HintEnd = 10,     // the game's own hint: id the tip, actor_id for how long (0: until HintEnd)
    PcLesson = 11,              // the only entries the computer's menu has left: id kLesson bits, 0 = all are there
    StoryPush = 12 };           // the story pushes this player back: id the game's mode of it
inline constexpr uint8_t kLessonChallenges = 1, kLessonShop = 2;
struct Cue {
    uint64_t epoch = 0;       // AbilitySync
    uint32_t selection_seq = 0;
    CueKind kind = CueKind::Effect;
    uint16_t id = 0;
    uint16_t actor_id = 0;
    float at[3] = {};
    std::string text;
};

std::vector<uint8_t> encode(const AbilityStream& m);
bool decode(const uint8_t* body, size_t n, AbilityStream* m, std::string* why);
std::vector<uint8_t> encode(const RawInput& m);
bool decode(const uint8_t* body, size_t n, RawInput* m, std::string* why);
std::vector<uint8_t> encode(const AbilityPP& m);
bool decode(const uint8_t* body, size_t n, AbilityPP* m, std::string* why);
std::vector<uint8_t> encode(const AbilityCredit& m);
bool decode(const uint8_t* body, size_t n, AbilityCredit* m, std::string* why);
std::vector<uint8_t> encode(const Prompt& m);
bool decode(const uint8_t* body, size_t n, Prompt* m, std::string* why);
std::vector<uint8_t> encode(const Cue& m);
bool decode(const uint8_t* body, size_t n, Cue* m, std::string* why);
const char* raw_button_name(RawButton b);

// ---- D0 native-visitor tunnel (pkp_world_proto_tunnel.cpp) ----
// Reliable, ordered per-stream envelope carrying serialized native WithResend messages between the native visitor and the
// dedicated native host. Session, snapshot_id, epoch and monotonic seq reject stale/duplicate traffic across joins and travel.
inline constexpr size_t kMaxNativeTunnelBytes = 16384;
struct NativeTunnel {
    uint32_t session = 0;
    uint32_t snapshot_id = 0;
    uint64_t epoch = 0;
    uint32_t seq = 0;
    uint32_t selection_seq = 0;  // ChangeBlock cast binding (zero for non-ability messages)
    uint32_t cast_serial = 0;    // Monotonic cast handle (zero for non-ability messages)
    uint32_t target_revision = 0;  // Last authoritative row actually applied to this terrain target
    uint32_t reply_to = 0;         // server to client: the seq of the request this message was sent for (protocol 54, logs only), else 0
    uint32_t type_hash = 0;
    uint8_t mode = 0;       // 0 broadcast, 1 to host, 2 to member
    uint8_t target = 0xff;  // member slot (0..3) or 0xff
    // (protocol 52): a ChangeBlock the native visitor built from a contextual liquid uptake or release, not a wheel cast. Serial and
    // hand are for the sender's log and for comparison only.
    uint8_t liquid_origin = 0;       // kLiquidNone, kLiquidUptake or kLiquidRelease
    uint32_t liquid_serial = 0;      // rises with every liquid writer call the sender admitted (zero without an origin)
    uint32_t liquid_hand_state = 0;  // the sender's own hand state when the message was built
    uint16_t liquid_hand_item = 0;   // the sender's own held item when the message was built
    std::vector<uint8_t> payload;
};
inline constexpr uint8_t kLiquidNone = 0, kLiquidUptake = 1, kLiquidRelease = 2;
std::vector<uint8_t> encode(const NativeTunnel& m);
bool decode(const uint8_t* body, size_t n, NativeTunnel* m, std::string* why);

// ---- the game's own host events (pkp_world_proto_event.cpp) ----
// The bytes the game's writer made for one row of a list. Only kinds with no other source are sent: fallen fruit and hand-picked plants,
// shaking grass and habitats.
inline constexpr size_t kMaxGameEventBytes = 1024;
struct GameEvent {
    uint8_t event = 0;   // the game's event number
    uint16_t row = 0;
    uint8_t parts = 0;   // the parts of the event that are in the bytes, as bits
    std::vector<uint8_t> data;
};
std::vector<uint8_t> encode(const GameEvent& m);
bool decode(const uint8_t* body, size_t n, GameEvent* m, std::string* why);

// ---- a player's own name and look (pkp_world_proto_character.cpp) ----
// Sent when the player confirmed one on the game's own name entry or look editor. The server's record of the player keeps it.
inline constexpr size_t kMaxNameBytes = 24;   // what the game's name entry returns at most, without its end mark
struct Character {
    std::string name;            // empty: unchanged
    std::vector<uint8_t> look;   // empty: unchanged; else the look bytes of Hello
    uint32_t picture = 0;        // 0: unchanged; else the 4-byte portrait packed by the game from this player's look
};
std::vector<uint8_t> encode(const Character& m);
bool decode(const uint8_t* body, size_t n, Character* m, std::string* why);

// ---- a player's own character from a save of the first online co-op (pkp_world_proto_character.cpp) ----
inline constexpr size_t kMaxV2Id = 64;   // the IDs of that co-op: letters, digits, - and _
bool valid_v2_id(const std::string& s);
struct CarryOver {
    enum Found : uint8_t { None, Unreadable, Yes } found = None;   // None and Unreadable have nothing else
    std::string member;              // which player of the save it is
    std::string name;                // empty: none
    std::vector<uint8_t> look;       // empty: none
    uint32_t money = 0;
    std::vector<BagSlot> bag;        // kBagSlots slots
};
struct CarryResult {
    enum Outcome : uint8_t { Done, NoRoom, Elsewhere, Failed } outcome = Failed;   // Elsewhere: another player here has this character
    std::string name;                // the player's name from now on
    uint8_t flags = 0;               // kWelcomeAsk*: what is still to be chosen
    uint32_t coins_over = 0;         // coins above what a player can hold
    uint8_t locked = 0;              // stacks in places of the bag that this world has not unlocked yet
};
std::vector<uint8_t> encode(const CarryOver& m);
bool decode(const uint8_t* body, size_t n, CarryOver* m, std::string* why);
std::vector<uint8_t> encode(const CarryResult& m);
bool decode(const uint8_t* body, size_t n, CarryResult* m, std::string* why);

// ---- who is connected (pkp_world_proto_roster.cpp): what the game's own records of the players in a session need for its player list ----
inline constexpr size_t kMaxRosterName = 24;   // the game's own limit, in bytes
struct Roster {
    struct Player {
        uint8_t member = 0;     // its native member index, including zero
        uint8_t uid[16] = {};
        uint8_t sex = 0;        // the first byte of its look; 0: not known yet
        uint32_t picture = 0;   // 0: not known yet; else the 4-byte portrait packed by that player's game
        std::string name;
    };
    std::vector<Player> players;
};
std::vector<uint8_t> encode(const Roster& m);
bool decode(const uint8_t* body, size_t n, Roster* m, std::string* why);

// ---- the report-only state check (pkp_world_proto_check.cpp) ----
// The server hashes small groups of the shared state in its running game (world/shared/pkp_world_state_units.h) and the client hashes the
// same groups in its own. The client answers with counts and, for a group that stayed different over several checks, its own bytes, which
// the server logs next to its own. Nothing is written, sent again or asked for because of it.
inline constexpr size_t kMaxCheckUnits = 8192, kMaxCheckBytes = 64 * 1024;
struct CheckUnit {
    uint8_t domain = 0;      // state_units::Domain
    uint32_t key = 0;
    uint16_t left_out = 0;   // blocks of a field group the server does not stream
    uint32_t hash = 0;
};
struct StateCheck {
    uint32_t id = 0;
    uint32_t field_seq = 0;  // the newest FieldDelta the hashes include
    uint8_t stage = 0;
    std::vector<CheckUnit> units;
};
struct CheckCount {          // groups of one domain in one check
    uint8_t domain = 0;
    uint16_t compared = 0, differing = 0;
    uint16_t superseded = 0; // not compared: a newer field delta was applied already
    uint16_t unreadable = 0; // not compared: not loaded on this client, or its bag screen is open
};
struct CheckDiff {
    uint8_t domain = 0;
    uint32_t key = 0;
    uint16_t left_out = 0;
    uint16_t checks = 0;     // checks in a row it differed in
    std::vector<uint8_t> bytes;   // the client's
};
struct StateReport {
    uint32_t id = 0;
    bool other_stage = false;   // the client was in another area: nothing compared
    std::vector<CheckCount> counts;
    std::vector<CheckDiff> diffs;
};
std::vector<uint8_t> encode(const StateCheck& c);
bool decode(const uint8_t* body, size_t n, StateCheck* c, std::string* why);
std::vector<uint8_t> encode(const StateReport& p);
bool decode(const uint8_t* body, size_t n, StateReport* p, std::string* why);

struct Writer {
    std::vector<uint8_t> b;
    Writer& u8(uint8_t v) { b.push_back(v); return *this; }
    Writer& u16(uint16_t v) { return u8(static_cast<uint8_t>(v)).u8(static_cast<uint8_t>(v >> 8)); }
    Writer& u32(uint32_t v) { return u16(static_cast<uint16_t>(v)).u16(static_cast<uint16_t>(v >> 16)); }
    Writer& f32(float f) { uint32_t v; std::memcpy(&v, &f, 4); return u32(v); }
    Writer& u64(uint64_t v) { return u32(static_cast<uint32_t>(v)).u32(static_cast<uint32_t>(v >> 32)); }
    Writer& bytes(const uint8_t* p, size_t k) { b.insert(b.end(), p, p + k); return *this; }
    Writer& str(const std::string& s) {
        const size_t n = s.size() < 0xffff ? s.size() : 0xffff;
        u16(static_cast<uint16_t>(n));
        b.insert(b.end(), s.begin(), s.begin() + static_cast<std::ptrdiff_t>(n));
        return *this;
    }
};
struct Reader {
    const uint8_t* p;
    size_t n, o = 0;
    bool ok = true;
    Reader(const uint8_t* p_, size_t n_) : p(p_), n(n_) {}
    bool need(size_t k) { if (o + k > n) ok = false; return ok; }
    uint8_t u8() { return need(1) ? p[o++] : 0; }
    uint16_t u16() { const uint16_t lo = u8(); return static_cast<uint16_t>(lo | (u8() << 8)); }
    uint32_t u32() { const uint32_t lo = u16(); return lo | (uint32_t{u16()} << 16); }
    float f32() { const uint32_t v = u32(); float f; std::memcpy(&f, &v, 4); return f; }
    uint64_t u64() { const uint64_t lo = u32(); return lo | (uint64_t{u32()} << 32); }
    void bytes(uint8_t* out, size_t k) {
        if (!need(k)) return;
        std::memcpy(out, p + o, k);
        o += k;
    }
    std::string str() {
        const size_t k = u16();
        if (!need(k)) return {};
        std::string s(reinterpret_cast<const char*>(p + o), k);
        o += k;
        return s;
    }
    bool done() const { return ok && o == n; }
};

}  // namespace nxrt::games::pkp::world::proto
