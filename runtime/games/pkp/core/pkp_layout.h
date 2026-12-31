// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer (main 2.0.1a): game globals, struct offsets and functions that more than one hook file uses. Main-image values are
// offsets from main's base; struct values are offsets into the object named in the group. A value one file alone uses stays in that file.
#pragma once
#include <cstddef>
#include <cstdint>
#include "core/pkp_game_version.h"

namespace nxrt::games::pkp::layout {

// ---- save files ----
// The low half of the version word (+ 4) in the save files this game writes: CMNDAT, and STGDAT of every area. It rises with the game
// version; a game reads older files and refuses newer ones.
constexpr uint32_t kSaveMagic = 0x31227687, kCommonSaveVersion = V300(0x258u, 0x17du), kAreaSaveVersion = V300(0x25du, 0x18bu);

// ---- globals in main (qword pointers) ----
constexpr uint64_t kPlayerManager = M(0x36e3e70);   // the player manager (26344 bytes, made in 0x71000ae380)
constexpr uint64_t kManagerPlayer = V300(0x38ull, 0x30ull);   // player manager: the local player's character (the second one follows)
constexpr uint64_t kManagerPlayers = 4;          // player manager + kManagerPlayer + 8 * i: the session's player characters
constexpr uint64_t kPlayerMemberIndex = V300(0x6868ull, 0x5a38ull);  // player character + : u8 its member index (its session slot)
constexpr uint64_t kSaveRoot = M(0x36e3e78);        // the save data (the save/options block)
constexpr uint64_t kSaveStory = V300(0x4aeba0u, 0x4a26a0u);         // save root: m_story, the story quest history (the story quest history)
constexpr uint8_t kQuestDone = 4;                // m_story: a quest's state byte once it is completed
constexpr uint64_t kQuestState = V300(0x6473f0, 0x5d85c0);           // (save root + kSaveStory, quest) -> its state byte
// save root: the areas' progress (coop-v2 ENVIRONMENT-RE 3, AREA-GATE-RE; m_lastGate and m_playSkitInGateNum are likely, from
// save_fields.tsv). The getter 0x58042c(stage) reads the mirror on a visitor (0x376c4) and the Cloud Island byte for its stage; the
// setter is 0x5804ec(stage, level). Gates: setter 0x5c059c(id) sets bit 0 of history+id, but writes nothing while a session is open
// (0x207b0); getter 0x5c0504(id) reads the visitor mirror on a visitor, else the history.
constexpr uint64_t kSaveAreaLevel = V300(0x75f34cu, 0x741494u);         // u8[32] m_developmentLevel by stage (this save's own)
constexpr uint64_t kSaveAreaLevelMax = V300(0x75f36cull, 0x7414b4ull);      // u8[32] m_maxDevelopmentLevel by stage
constexpr uint64_t kSaveAreaLevelMirror = V300(0x16f4cc4ull, 0x1718490ull);  // u8[32] the host's levels as a visitor sees them
constexpr uint64_t kSaveCloudLevel = V300(0x1003970ull, 0xfd84a7ull);        // u8 Cloud Island's level
constexpr uint8_t kCloudStage = 0x11;
constexpr size_t kAreaStages = 32;
constexpr uint64_t kLevelOf = M(0x5e75c0);             // (stage) -> u8 the Environment Level the game reads here
constexpr uint64_t kEnvLevelNotice = V300(0xbf740, 0); // (0, 0x30) top-right "environment level increased" notice (c_038.cpp:35453, c_034.cpp:11453)
constexpr uint32_t kEnvLevelNoticeId = 0x30;
// GM + this: the stage-change record (u32 phase, 0xffffffff idle; a filer files only from phase 5 up). Active while the phase is below 5.
constexpr uint64_t kStageRecord = V300(0x43c3e0ull, 0x3bb600ull);
constexpr uint32_t kStageRecordReady = 5;
// The PC's object (class vtable main + this): +0x4c a press waits to open, +0x4e its menu is open. Slot 48, 0x7d5b04(obj), is its cancel.
constexpr uint64_t kPcClass = M(0x33d85e8), kPcCancel = M(0x865610);
constexpr uint64_t kPcPending = 0x4c, kPcMenuOpen = 0x4e;
// How a story scene (command 0x4d) opens it: kPcSceneOpen(obj, held) opens the menu, or changes only the hold of one that is up. +0x4f held:
// the menu takes no buttons. Its PC is the area's first: *(kPlacedObjects) + kScenePcs (array, count at + kScenePcCount) [0] + kScenePcObject.
constexpr uint64_t kPcSceneOpen = V300(0x8655c0, 0x7d5ab4), kPcHeld = 0x4f;
// PC main menu entry enable check: (x0 menu, w1 entry 0..5) -> bit 0 enabled. Entry 2 is Link Play; returning 0 greys it out and routes
// clicks to the game's own refusal popup instead of opening the native Link Play screen.
constexpr uint64_t kPcEntryEnabled = V300(0xffb620, 0);
constexpr uint32_t kPcEntryLinkPlay = 2;
constexpr uint64_t kScenePcs = V300(0x4760, 0x4710), kScenePcCount = V300(0x4770, 0x4720), kScenePcObject = 0x28;
constexpr size_t kGateHistoryBytes = 32;
constexpr uint64_t kSaveLastGate = V300(0x1400f21ull, 0x13d3a59ull);         // u8 STGDAT m_lastGate (the current stage's)
constexpr uint64_t kSaveSkitInGate = V300(0x75f7b9ull, 0x7416d1ull);        // u8 m_playSkitInGateNum
constexpr uint64_t kSaveTrainerLevel = V300(0x4b0d04u, 0x4a4400u);      // u8 m_trainerLevel (the rank a gate asks for; own save, a co-op group record field)
constexpr uint64_t kSaveCleanCount = V300(0x4b0d05u, 0x4a4401u);        // u8 the sludge cleanings counted (1..99; unique request type 0x2c reads it)
constexpr uint64_t kSaveStoryFlags = V300(0x4aebccu, 0x4a26c8u);        // u8[4] m_storyCtrlFlag: flag n (1..20) is bit n & 7 of byte n >> 3
constexpr size_t kStoryFlagBytes = 4;
constexpr uint32_t kStoryFlagMax = 20;
// The home record per character index (0x20 bytes: +8 u8 its kind 1..3, +0xc u8 its stage); a visitor reads the copy of the host's.
constexpr uint64_t kSaveHome = 0x8b860, kSaveHomeMirror = V300(0x151e738ull, 0x154e468ull), kHomeSize = 0x20, kHomeKind = 8, kHomeStage = 0xc;
constexpr uint64_t kHomeMovedTo = 0x16;   // u8: 1 to 31, the area a creature was moved to; it goes before kHomeStage. 0: not moved, with a home or without
constexpr unsigned kHomeAreaMax = 31;     // the doll's scene compares kHomeMovedTo with kStateStage only when it is an area (0x49a514, 0x5c1360)
constexpr uint32_t kHomeCount = 0x41a;
// A creature's friend record, through its component (a resident's part + 0x2ca0; a talk target with none has the stand-in).
constexpr uint64_t kNoComponent = M(0x36ead48);     // main + : the stand-in component
constexpr uint64_t kHasParents = M(0x2ac364);       // (comp) -> bit 0: its record (as this process selects it) has a parents user id
constexpr uint64_t kCloudIsland = M(0x80a390);      // () -> bit 0: the stage is Cloud Island
// "Did this player befriend the creature" (world/shared/pkp_world_befriended.h):
// kOwnCreature(comp) -> bit 0: the record's parents id is the save's own user id; kKnowsCreature(comp, &16-byte id): the parents id or
// one of the record's ten more ids is that id. kFriendRecordOf(comp) -> the record this process selects. kNullUserId: 16 bytes, no user.
constexpr uint64_t kOwnCreature = V300(0x2ac158, 0x284ef4), kKnowsCreature = V300(0x2e3004, 0x332c80), kFriendRecordOf = V300(0x3f4468, 0x3b7708);
constexpr uint64_t kNullUserId = M(0x36e9a08);
// The same compare written inline, before its first instruction. The registers of the record's parents id (low, high) and of the
// player's id: the unique request's owner (0x613c9c), the request list (0x2ce3b4), the creature AI's notice radius (0x31e2a0) and
// greeting (0x31ee80) for one player, the ring list (0x4ea500), whether a creature may follow (twice).
// The last two compare the player who gave the materials for a creature's finished work, in the choice of its talk (0x4c5554, 0x4c8120).
struct ParentCompare {
    uint64_t at;
    uint8_t parent_lo, parent_hi, id_lo, id_hi;
    bool finished_work = false;
};
inline constexpr ParentCompare kParentCompares[] = {
    {V300(0x68ade8, 0x613d94), 13, 10, 11, 12}, {V300(0x2fa230, 0x2ce468), 11, 9, 8, 10}, {V300(0x34fc20, 0x31e7a0), 10, 11, 9, 8},
    {V300(0x34fe94, 0x31ea14), 10, 11, 8, 9},   {V300(0x350690, 0x31f210), 10, 11, 8, 9}, {V300(0x3506c0, 0x31f240), 10, 11, 8, 9},
    {V300(0x350780, 0x31f300), 10, 11, 8, 9},   {V300(0x54d110, 0x4ea630), 10, 11, 8, 9},  {V300(0x2f409c, 0x2c91d0), 10, 11, 8, 9},
    {V300(0x2f40ec, 0x2c9220), 10, 11, 8, 9},   {V300(0x526efc, 0x4c5fe4), 10, 11, 8, 9, true}, {V300(0x52986c, 0x4c8aac), 10, 11, 8, 9, true},
};
// Note that a befriended creature was looked at: the seen counter (save root + 0x7416d2) and record + kFriendFlag17a, with no visitor
// test: script callback slot 175.
constexpr uint64_t kSeenFromScript = V300(0x501188, 0x4ab268);
constexpr uint64_t kGameState = M(0x36e3c50);     // the game state (stage, session)
constexpr uint64_t kStateStage = V300(0x30ull, 0x18ull);           // game state: u8, the stage the player is in
constexpr uint64_t kFrameState = V300(0x84870ull, 0x84828ull);   // game state: u32, the game frame's state: 1..0x10 boot steps, 0x11 the simulation (P0-RE 889)
constexpr uint64_t kStateStageReady = 0x12;      // game state: u8, set once the stage is up; the cell writers ask the host only then
// game state: u32 whose world the stage was entered as, from the trip request: 0 the player's own, 1 another's, 2 a Cloud Island. Logged.
constexpr uint64_t kStateWorldKind = V300(0x40ull, 0x28ull);
constexpr uint64_t kStateSession = V300(0xb0ull, 0x90ull);       // game state: u8 Link Play session bits (kSession*); 0 offline
constexpr uint64_t kStateOwnBag = 0x11;          // game state: u8, bit 0 set: the bag selectors 0x2ecc04 / 0x2e70e0 take the offline bag
                                                 // even in a visit (coop-v2 P0-RE 0x2e70e0)
constexpr uint8_t kSessionOnline = 0x01, kSessionHost = 0x02, kSessionVisitor = 0x04;
constexpr uint64_t kInputMgr = M(0x36e3c58);        // the input manager
constexpr uint64_t kTables = M(0x36e3e38);          // the data-table manager (the sprite sheet lookups read it too)
constexpr uint64_t kUiMgr = M(0x3732808);           // the UI manager (UI resource manager: holds the loaded sprite sheets and the layout pools)
constexpr uint64_t kLanguage = M(0x3852570);        // -> u32 language 0..8
constexpr uint64_t kApplySystemLanguage = V300(0x126fbb4, 0x1129ad4);   // () -> applies system language to kLanguage and reloads text banks
constexpr uint64_t kSaveLanguage = V300(0x1401580, 0x13d40b0);          // save root +: u32 saved text language 0..8 (loaded onto kLanguage at boot)
constexpr uint64_t kWorld = M(0x3671fd8);         // the world ([GOT 0x3483b10] points here)
// world: -> the chunk map, u16[64*64], the chunk slot of each 32 x 32 column at (x >> 5) + (z >> 5) * 64 (256 or more: none), and
// -> the cells, kChunkBytes per slot, 3 bytes per cell at (y << 10) | ((z & 31) << 5) | (x & 31), block id = u16 & 0x7ff
constexpr uint64_t kWorldChunkMap = 0x6000030, kWorldCells = 0x6000018;
constexpr uint64_t kChunkBytes = 0x60000;
constexpr uint32_t kChunkSlots = 256, kChunkColumns = 64 * 64;
constexpr uint64_t kWorldRequests = V300(0x923db98ull, 0x9218378ull);   // world: Link Play's request queue, u16 q[0..4] (visitor: q[0] sent, q[1] answers taken,
                                                 // q[4] the strict kind in flight, 0xffff none)

// ---- KTGL layouts and their panes ----
// A layout's panes are a list: u16 count, the first node (node +8 the next one, +16 its pane), and the node that ends it (layout + 64).
constexpr size_t kLayPaneCount = 146, kLayFirstNode = 32, kLaySentinel = 64;
constexpr size_t kPaneName = 176, kPaneParent = 208, kPaneWorld = 224, kPaneNameLen = 272;
// kPaneWorld and kPaneLocal point to the pane's two 4x4 float matrices (X axis at [0], Y axis at [4], position at [12]); the update
// before the draw builds them from the animation every frame, world = local x the parent's world.
constexpr size_t kPaneLocal = 232;
constexpr size_t kPaneLayout = 216;   // the layout instance the pane belongs to (a key guide part is one instance per entry)
constexpr size_t kPaneSize = 240, kPaneAnchor = 268;   // u16 width, u16 height; u8 anchor (high nibble x: left / centre / right, low y)
// A picture pane's texture record: the four corner UVs of its sprite (8 floats: u, v of top left, top right, bottom left, bottom right),
// not animated. The record is the pane's own: setting a sprite (0xa7c05c) copies the sprite's UVs into it.
constexpr size_t kPaneTexture = 0x1b0, kTextureUv = 8;
// u8, the pane's kind: 2 a text box; 1 and 3 the kinds 0xa7bba0 sets a sprite on (the tab cells' icons are 1).
constexpr size_t kPaneKind = 0x112;
constexpr uint8_t kTextPane = 2;
// A text pane's text box settings (pane + 0x1c0, copied out by 0x1f77930 at each of its draws: 0x1f7b10c in the draw body 0x1f7b090):
// f32 font size x and y (+0x20, +0x24; 0.5625 on the key guide labels at 1280 x 720) and the character spacing (+0x34; -5 there). The
// glyphs are drawn at the font size whatever the pane's matrix scale (desk run).
constexpr size_t kTextFontW = 0x1e0, kTextFontH = 0x1e4, kTextSpacingField = 0x1f4;

// ---- the quad builder (0x7101f98aa4): one quad of a pane into the vertex buffer, in the pane's own units ----
// mid: just before the vertices are written: s0 and s1 are the quad's half width and half height, s2 and s3 its centre. Every frame,
// for every quad that is drawn. Where it returns to says which pane class builds; its callers' registers are saved on its stack.
constexpr uint64_t kQuadGeometry = M(0x20dee38);
constexpr size_t kQuadReturn = 8;                  // x29-relative: the return address
constexpr uint64_t kPictureQuadReturn = M(0x20bd58c);   // the return into a picture pane's build
constexpr size_t kQuadPictureDraw = 0x58;          // SP-relative: that build's draw object (its x21)
constexpr size_t kDrawPane = 8;                    // draw object: the pane
// The quad builder called from a window pane's build (nine-slice): the return address, and the SP-relative draw object of the part that
// is built (that build's x20; kDrawPane of it is the part). A window pane holds its nine parts itself, within kWindowPaneSize of it.
constexpr uint64_t kWindowQuadReturn = M(0x20c79cc);
constexpr size_t kQuadWindowDraw = 0x60, kWindowPaneSize = 0xcb0;
// Its nine parts (a 3 x 3 grid, column-major: left column first, top row first in each), kWindowPartStride apart from kWindowParts. The
// quad of each is about its own origin, the box's edge or centre of its column and row (pkp_prompt_scale.cpp; desk probe).
constexpr size_t kWindowParts = 0x260, kWindowPartStride = 0x120;

// ---- the pane draws: each KTGL pane class's draw (vtable slot +0x2b0) ORs 0x20 into the pane's flags at its start; mid hooks on that
// store see the pane in x<reg> before the draw reads its world matrix (ui/pkp_menu_draw.cpp) ----
struct DrawSite { uint64_t off; int reg; };
constexpr DrawSite kDrawSites[] = {
    {M(0x20a0f0c), 0}, {M(0x20a150c), 0}, {M(0x20a9334), 0}, {M(0x20aa548), 0}, {M(0x20b02c8), 0}, {M(0x20b0b64), 0},
    {M(0x20bc408), 0}, {M(0x20bc854), 0}, {M(0x20be2d0), 21}, {M(0x20be3c4), 0}, {M(0x20c0ccc), 0}, {M(0x20c60e8), 0},
};

// ---- the data-table manager: table i at +0x10 + its offset (pkp_tables.h looks a row up) ----
// u32: how many tables it holds (8-byte slots from +0x10; a table at off is there while this is above off / 8, pkp_tables.h).
constexpr uint64_t kTableCount = V300(0x2e50ull, 0x2b70ull);
constexpr uint64_t kItemTable = V300(0x6f8ull, 0x638ull);
constexpr uint64_t kItemNameId = 0x22;           // item record: u16 name id (1..kNameIdMax, for kNameOf)
constexpr uint16_t kNameIdMax = V300(uint16_t{3999}, uint16_t{3000});

// ---- the input manager ----
// Its vector at +0xcd8 (end at +0xce0) maps an action to its button (u32 per action, low byte: 0..3 the d-pad, 4 Y, 5 A, 6 X, 7 B, 8 (-),
// 9 (+), 0xa L, 0xb R, 0xc ZL, 0xd ZR, 0xe / 0xf the stick clicks; 0x7101126e18 reads it for the key guide icons).
constexpr uint64_t kActionButtons = V300(0xd38ull, 0xcd8ull);
// main+0x1126e18: u8 (mgr, u16 action, bool remap, bool): the button code of an action, with the game's own L/R swap applied.
constexpr uint64_t kActionButton = M(0x126cc78);

// ---- character (a player's) ----
constexpr uint64_t kTalkRecord = M(0x35facf0);   // main + : -> -> the talk-busy record (u8 +0x10 on, u16 +0x18 actor, u16 +0x1a talker)
constexpr uint64_t kPosition = V300(0x2200ull, 0x20c0ull);           // world position (vec4; 3 floats, Y up; vtable slot 2 0x71002e40d8 returns it)
constexpr uint64_t kHeading = V300(0x25acull, 0x2404ull);          // heading (radians, atan2(x, z)), a copy of the movement controller's (vtable slot 3 0x71002e4478)
// The local player's class (vtable main+0x322fda8) overrides both getters (0x71002e4084, 0x71002e4420): while its mode word at +0x5a34 is 0
// and the byte at +0x5a39 is 0 (vtable slots 504/512), the position and heading come from the save data instead (+0x7419f0, +0x741a10).
constexpr uint64_t kPlayerMode = V300(0x6864ull, 0x5a34ull), kPlayerModeByte = V300(0x6869ull, 0x5a39ull);
// u8: the player holds the item of bag place kSelectedSlot out in its hand. The game's talks read both (the offer to work with that item),
// and command 0xaa sets both. 0 on 3.0.0: not looked up there.
constexpr uint64_t kPlayerItemOut = V300(0x6927, 0x5af7);
// u16: the creature this player searches for (the Pokédex's "Would you like to search for ..."), 0: none. Setter 0x327784. The talk selector
// 0x4c3ec0 and the talk conditions 0x536850, 0x53693c and 0x536a4c read it, the search talks' callbacks 0x4fb3e8, 0x4fb5a0 and 0x50dea0 write it.
constexpr uint64_t kPlayerSearch = V300(0xb87a, 0);
// The local class's "who am I" virtuals (lifted bodies, #1267): kIsLocalPlayer vt+0x200 (0x2e3d9c) = 1 if u32 +kPlayerMode (the PM slot
// 0x28bcb4 stored) is 0, (u8 +kPlayerModeByte == 1) if it is 1, else 0: offline only PM slot 0's body is "this process's own player".
// kIsLocalPad vt+0x1f8 (0x2e3d5c)(actor, w1 pad) = (+kPlayerModeByte == pad) && vt+0x200: the position / heading getters ask it with
// pad 0 and read the save copy (root+0x7419f0 / +0x741a10) when it is 1. vt+0x210 0x667188 returns +kPlayerMode, vt+0x218 0x667194
// returns +kPlayerModeByte (the local pad index; the bag drop 0x2ebe0c picks the bag and the bar cursor R+0x13e0990 / +0x13e0992 by it).
constexpr uint64_t kIsLocalPlayer = M(0x3126e0), kIsLocalPad = M(0x3126a0);
// (&user id) -> member index: 0xff for the null id, this process's own index for the save root's own id (kOwnUserId), else by the member table.
constexpr uint64_t kMemberOfUserId = V300(0x2cab04, 0x2a18e4);
// Which store a creature's things are in (the pick 0x2876a4, online only): w20 = container type, w22 = the member who befriended the creature,
// w8 = 1 on Cloud Island for a creature with an owner. For kCreatureStores the host's creatures use the common store and another member's a
// store kept per seat; for kCreatureStoresCloud w8 decides the same.
constexpr uint64_t kCreatureStorePick = V300(0x2af0e4, 0x287940);
// 3.0.0 has one more type in each list; on 2.0.1a the last entry repeats the one before it.
inline constexpr uint8_t kCreatureStores[] = {5, 8, 0x18, V300(0x1f, 0x18)}, kCreatureStoresCloud[] = {7, 10, 0x19, V300(0x20, 0x19)};
constexpr uint64_t kMouseModeOn = V300(0xb911ull, 0xaa81ull);        // the game's Joy-Con 2 mouse mode is on (u8)
constexpr uint64_t kMouseHitValid = V300(0xb912ull, 0xaa82ull);      // the pointer's hit is valid (u8)
constexpr uint64_t kMouseSwingPos = V300(0xb8e0ull, 0xaa50ull), kMouseSwingValid = V300(0xb914ull, 0xaa84ull);   // the swing tools' position under the pointer (vec4), its flag
constexpr uint64_t kAction = V300(0x19d8ull, 0x18b8ull);             // the action component (pointer)
constexpr uint64_t kInputLock = V300(0xb83cull, 0xa9ecull);        // u8 flags; bit kInputLockBit set: the character takes no input (verified at runtime)
constexpr uint8_t kInputLockBit = 0x20;

// ---- action component ([character + kAction]) ----
// u16: the action running now. StartAction stores the started id at 0x710027e5d8 (its only non-zero writer); every end path writes 0.
constexpr uint64_t kActionElapsed = V300(0x980, 0x980);  // f32 native timeline cursor
constexpr uint64_t kActionId = 0x984;
constexpr uint64_t kActionStart = M(0x2a54f8);      // mid: StartAction, the action really starts (w28 = action id, x19 = action component)
constexpr uint64_t kActionOwner = 0x978;         // action component: the character
constexpr uint32_t kFirstAbility = 878, kLastAbility = 885;  // the abilities' actions (Leafage, Rototiller, Water Gun, swing tools)

// ---- actor animation state (world/shared/pkp_world_anim; modding-docs play-as/PLAY-AS-RE.md 1, 4, 5; lift 0x271360 / 0x71b590 / 0x277acc) ----
// A player's form = a character number (1 human, 70 Ditto, ...): u16 +kPlayerForm now, +kPlayerWantedForm asked for (verified runtime). The
// game's own change: kSetWantedForm(player, w1 form), then kFormRequestWrite(player + kFormRequest, w1 form, w2 1, w3 0, w4 0, w5
// kFormChangeMotion) (verified runtime).
constexpr uint64_t kPlayerForm = V300(0x6874ull, 0x5a44ull), kPlayerWantedForm = V300(0x6876ull, 0x5a46ull), kFormRequest = V300(0x3998ull, 0x3778ull);
constexpr uint64_t kSetWantedForm = M(0x6e33ac), kFormRequestWrite = M(0x320350);
constexpr uint16_t kFormChangeMotion = 0x3b2, kFormMax = 1000;
// What a player holds up or is disguised as (Camouflage): the part of the actor that draws it (stepped by
// kActorVisStep), and in it the three numbers, the kind they make (0 none, 1 block, 2 object, 3 item) and how it is shown.
constexpr uint64_t kPlayerCarried = V300(0x2300ull, 0x21c0ull);
constexpr uint64_t kCarriedKind = 0x1ac, kCarriedBlock = 0x1ae, kCarriedPart = 0x1b0, kCarriedItem = 0x1b2, kCarriedItemExtra = 0x1b4;
constexpr uint64_t kCarriedView = 0x1e1;   // u8 x 5
constexpr uint16_t kCarriedBlocks = 2048, kCarriedParts = 4096, kCarriedItems = V300(0x1770u, 0x11f8u);   // numbers 1 .. below each are valid
// What a player holds in its hand (actor + kActorOffModelPostB, stepped by kActorModelPostB): 14 attachment slots of kHeldSlotSize from
// + kHeldSlots (+0 u64 obj, +8 u16 attach slot, +10 u8 kind 0 block / 1 part / 2 item / 0xff none, +12 u32 id); u8 + kHeldReady is 1 once
// the model accepts attachments. The native online receiver (0x29953c) applies them with these five functions.
constexpr uint64_t kHeldSlots = 0x10, kHeldSlotSize = 0x50, kHeldSlotId = 0x08, kHeldSlotKind = 0x0a, kHeldSlotItem = 0x0c;
constexpr uint32_t kHeldSlotCount = 14;
constexpr uint64_t kHeldPartObj = 0x4b8, kHeldPartExtra = 0x5c, kHeldItemObj = 0x4c0, kHeldReady = 0x5ba;
constexpr uint64_t kHeldShowBlock = V300(0x2cf6f0ull, 0ull), kHeldShowPart = V300(0x2cfb30ull, 0ull);
constexpr uint64_t kHeldShowItem = V300(0x2ce938ull, 0ull), kHeldClear = V300(0x2cefb0ull, 0ull);
constexpr uint64_t kHeldItemClear = V300(0x43b1c0ull, 0ull);
// What the player's own hand-item slot holds (3.0.0: read by f_710042ad08 on the server to arm a Search follower's Dowsing[idx]+8 flag):
// +0x1614 u16 item id (e.g. 3100 = Dowsing Machine, 1898), +0x1618 u8 state (<= 2), +0x161e u8 flags (bit 3 = active).
constexpr uint64_t kPlayerHeldItemId = V300(0x1614ull, 0ull);
constexpr uint64_t kPlayerHeldState = V300(0x1618ull, 0ull);
constexpr uint64_t kPlayerHeldFlags = V300(0x161eull, 0ull);
constexpr bool dowses(uint32_t item) { return item == 1898 || item == 3100; }   // the two items that test asks for
// An actor's face: actor + kActorFace, u8 which (0 none), + kFaceHolds u8. The game sets it when it starts a motion by its record, and the online
// record carries it next to the motion, because kPlayMotionById does not set it. kFaceSet(actor, face, holds).
constexpr uint64_t kActorFace = V300(0x1b58, 0), kFaceHolds = 0x14, kFaceSet = V300(0x2991b4, 0);
// An actor's eyelid / blink controller: +kActorBlinkTimer f32 (< 0 when locked open/closed), +kActorEyeClosure f32 (0 open, pi/2 closed).
// kActorEyeSet(actor + kActorOffAnimPlay, actor, mode): 0 normal blink (re-opens eyes), 1 forced open, 2 forced closed (sleeping).
constexpr uint64_t kActorBlinkTimer = V300(0x1a3cull, 0ull), kActorEyeClosure = V300(0x1f80ull, 0ull);
constexpr uint64_t kActorEyeSet = V300(0x2897b4ull, 0ull);
// The effect (particles and their sound) an emotion or a talk's tag gives an actor: actor + kActorEmoteEff, u8 each. The game counts the
// last one up with every new effect, and the online record carries all three. kEmoteEffPlay(model, effect 1..100, loop byte is 0).
constexpr uint64_t kActorEmoteEff = V300(0x618ull, 0ull), kEmoteEffLoop = 0x73, kEmoteEffId = 0x74, kEmoteEffSeq = 0x75;
constexpr uint64_t kModelHolderGetObj = V300(0x720370ull, 0ull), kEmoteEffStop = V300(0x996758ull, 0ull), kEmoteEffPlay = V300(0x9a64ecull, 0ull);
// Creature authoritative facial expression byte (replicated in native f_7100297aa0 dirty bit 8, applied by kActorPreStepB -> f_710079ff60).
constexpr uint64_t kActorExprId = V300(0x18ull, 0ull), kActorExprDefault = V300(0x19ull, 0ull);
// Voice-tag (<$voicel>) eyelid-close pending byte (actor + 0x20 + 39) and opener (f_710028bea0 L_710028bf34).
constexpr uint64_t kActorVoiceEyePending = V300(0x47ull, 0ull);
constexpr uint64_t kGotSoundMgr = V300(0x35faf70ull, 0ull), kVoiceIsPlaying = V300(0x0fee40ull, 0ull), kFacialVoiceEyeOpen = V300(0x7a01f0ull, 0ull);
// The part of a player that runs the air bubble around its head under water: u8 +kWaterIn, the player is in water (its own game works it
// out each frame), u8 +kWaterBubble, the bubble's state (0 none, 1 appearing, 2 there, 3 popping). kPlayerBubbleStep(part, s0 = dt) is the
// state's per-frame step; it reads +kWaterIn.
constexpr uint64_t kPlayerWater = V300(0x55f0ull, 0ull), kWaterBubble = 0x62, kWaterIn = 0x66;
constexpr uint64_t kPlayerBubbleStep = V300(0x4622b0ull, 0ull);
// Another player's form: the game's own online record only sets the wanted form and "change at once" through two
// player virtuals; the player's per-frame step then asks for the form (kFormRequestWrite), rebuilds the body (kFormRebuild(player)) and, once
// the model is there, ends the request and fades the body in (kFormSettle(player, requested form)) (verified static).
constexpr uint64_t kPlayerVtWantedForm = V300(0x378, 0x360), kPlayerVtSetWantedForm = V300(0x380, 0x368), kPlayerVtFormAtOnce = V300(0x388, 0x370), kPlayerVtSetFormAtOnce = V300(0x390, 0x378);
constexpr uint64_t kFormRebuild = V300(0x320f20, 0x2f2058), kFormSettle = V300(0x321a40, 0x2f2b20);
constexpr uint64_t kFormRequestWaits = 0x16;   // u8 in the request block: a request is not done yet
constexpr uint64_t kFormRequestForm = 0x10, kFormRequestMotion = 0x12;   // u16 in the request block (player + kFormRequest)
constexpr uint64_t kPlayerCharaRef = V300(0x19d0, 0x18b0);                             // -> the character the body plays; 0 while there is none
constexpr uint64_t kPlayerFormMotion = V300(0x2624ull, 0x2474ull);                           // u16: the change's motion, copied here after the rebuild
constexpr uint16_t kRemoteFormMotion = 0x36b;                            // what that step asks with for another player
constexpr uint64_t kActorCharaNumber = 0x1d0;   // actor vt+: () -> u16 character number (a player's: its form)
constexpr uint64_t kActorStartAction = V300(0x350ull, 0x338ull);   // actor vt+: StartAction(actor, id, params, 0, 1, 0, 0, 0)
// kMovementIndex(actor) -> u16 its movement component index (0xffff: none). *(main + kMovementManager) + kMovementComponents + idx * 8 = the
// component (idx < kMovementCount); component + kMoveMotion -> the motion it plays (first u32: its index in the set) (verified runtime).
constexpr uint64_t kMovementIndex = M(0x25c00c), kMovementManager = M(0x36ee2a8), kMovementComponents = 0x58;
constexpr uint32_t kMovementCount = V300(143u, 75u);
constexpr uint64_t kMoveMotion = 0x228, kMoveMotionSet = 0x260;
// The game's remote-pose apply (Link Play's record apply 0x271360 calls it): kPlayMotionById(x0 &u16 actor id, w1 form, w2 motion index,
// w3 -1, w4 flag, s0): refused unless the actor's character number is w1 and it has a movement component (verified static).
constexpr uint64_t kPlayMotionById = M(0x79fd80);
// kStartBaseLocomotion(actor): StartAction of 100 (ground) or 101 / 103 by movement-component flags: what the creature AI's behaviours call
// (cut with the AI tick on a logic-off client) (verified static).
constexpr uint64_t kStartBaseLocomotion = M(0x29e40c);
constexpr uint16_t kActionGround = 100, kActionBase101 = 101, kActionBase103 = 103, kActionTurn = 884;
// Motion packs: *(main + kMotionPackMgr) + kMotionPacks; + kPackOfChara + number * 2 = u16 pack id (0 none); kPackRequest(packs, id),
// kPackRelease(packs, id, flush), kPackLoaded(packs, id) bit 0 (verified runtime). A form whose pack is not loaded draws as nothing.
constexpr uint64_t kMotionPackMgr = M(0x36e3c78), kMotionPacks = V300(0x8e040ull, 0x8c830ull), kPackOfChara = V300(0x6458ull, 0x4e08ull);
constexpr uint64_t kPackRequest = M(0x98d4a0), kPackRelease = M(0x98d820), kPackLoaded = M(0x98c530);

// ---- save data ----
constexpr uint64_t kSavePosition = V300(0x75fb10ull, 0x7419f0ull);     // the local player's position while kPlayerMode and kPlayerModeByte are 0
constexpr uint64_t kSaveHeading = V300(0x75fb30ull, 0x741a10ull);      // the local player's heading while kPlayerMode and kPlayerModeByte are 0
constexpr uint64_t kSavePlayTime = V300(0x4b1d38ull, 0x4a5418ull);   // double: the save's play time in seconds (0x71011358e0 reads it for "PlayHour")
// save root: the scripted time skip. State u8, 1 and 2 = running: the clock tick multiplies the frame time by the f32 rate before it
// adds it to the time of day and to kSavePlayTime (3.0.0 0x710020e2b8, 2.0.1a 0x71001f79b8).
constexpr uint64_t kSaveFastForward = V300(0x4b0d08u, 0x4a4404u), kSaveFastForwardRate = kSaveFastForward + 8;
// The items (pkp_items.h has a slot's fields and how they were measured).
constexpr uint64_t kSaveCommon = V300(0x1401df0ull, 0x13d4920ull);    // the common block
constexpr uint64_t kBagOffline = 0x830;          // common block: the bag's slots while offline (m_useItemInventoryOffline)
constexpr uint32_t kBagSlots = 120;
constexpr uint64_t kBagCapacity = M(0x317ac8);  // () -> u8: how many of them the bag upgrades have unlocked (20 to 120)
constexpr uint64_t kBagOnline = 0x10;           // common block: the bag's slots in a Link Play visit and on Cloud Island (R+0x13d4930)
constexpr uint32_t kBagWholeSlots = 130;        // a whole bag: the 120 slots, then inventory kind 4's 10 (bag + 0x780); 0x820 bytes, as
                                                // the game copies one (its per-user table, the host's visitor mirror)
constexpr uint64_t kCommonFlags = 0xc074;       // common block: u8; bit 1 set while a second local player (GameShare) has the online bag
constexpr uint8_t kCommonFlagShare = 2;
// The host's working copy of each visitor's bag (save root +, kMemberCount whole bags by member table index; its getter 0x5bc840 has
// none for the index at kOwnMirrorIndex): the host's request checks read and change it.
constexpr uint64_t kBagMirror = V300(0x16f1c58ull, 0x17154a8ull);
constexpr uint64_t kOwnMirrorIndex = V300(0xb6638ull, 0xb3380ull);   // u8 of **(main + kOwnMemberIndexRef): the member index 0x5bc840 has no mirror for
constexpr uint64_t kMirrorOf = M(0x626200);      // (member index) -> that member's mirror; 0 for the own index, >= 4 or offline
constexpr uint64_t kShopEntryItem = M(0xb794bc); // (&{u16 shop entry, u8 flag}, out slot): the entry's item into slot +8 (id only) / +0xc
constexpr uint64_t kStageContainerStore = V300(0x1417e78u, 0x13ea9a8u); // save root: stage item slots (pkp_items.h)
constexpr uint64_t kCabinetRecords = V300(0xa310e8ull, 0xa0ee28ull);   // save root: stage cabinet records (m_gimmickSaveData)
constexpr uint32_t kCabinetRecordCount = V300(0x6b0, 0x610);
constexpr uint64_t kCabinetRecordSize = 0x10;
constexpr uint64_t kCabinetCellX = 8, kCabinetCellY = 0xa, kCabinetCellZ = 0xc;  // u16 each
constexpr uint64_t kCabinetFlags = 0xe, kCabinetType = 0xf;  // u8 each
constexpr uint8_t kCabinetOccupied = 1;
constexpr uint64_t kCabinetCounts = M(0x2953240), kCabinetBases = M(0x2953288);  // main: u16 per container type
constexpr uint64_t kContainerSlotCounts = M(0x29531b0), kContainerSlotBases = M(0x29531f8);  // main: u16 per container type

// ---- items in main ----
constexpr uint64_t kItemSlotVtable = M(0x33961f8);  // the vtable every item slot holds
constexpr uint64_t kItemTempFlag = M(0x38439d8);  // u8 per player: the bag / container screen works on a temp copy (an item is held)
constexpr uint64_t kHeldItem = M(0x380bd10);      // per player (stride 0x18): the item held in the bag / container screen: +8 packed u32, +0xc u8
                                                 // count at pick-up, +0x10 / +0x16 u16 slot / u8 panel kind it goes back to, +0x12 / +0x17 the
                                                 // last cell it came from, +0x14 u16 count held
constexpr uint64_t kHeldItemSize = 0x18;
constexpr uint64_t kStagedBag = M(0x380bd40);     // per player (stride 0x838): the bag's temp copy while an item is held {data, len, cap, slots}
constexpr uint64_t kStagedBagSize = 0x838;
constexpr uint64_t kBagScreenVtable = M(0x34b2138); // the vtable pointer the bag / container screen object (UI class 0x8d) holds
constexpr uint64_t kItemBarRefresh = M(0xb72344); // (local player slot, 0, 0): the HUD's item bar reads the bag again
constexpr uint64_t kResourceWaitEnd = M(0x4bb18c);// (): clears the two wait bytes of the object at main+0x35650f8 that a request kind 0xb
                                                 // reply releases on either answer

// ---- movement component ----
constexpr uint64_t kController = V300(0xbd0ull, 0xbc0ull);          // the movement controller (embedded)

// ---- the autosave (ui/pkp_save_now.cpp): the game's own Save and Quit saves through it ----
constexpr uint64_t kStateAutosaveObj = V300(0x43a370ull, 0x3b9590ull);  // game state + this: the autosave machine
constexpr uint64_t kAutosaveNow = M(0x4a5624);     // (autosave, now, backup): asks it to save; does nothing unless it is on and idle
constexpr uint64_t kStateAutosave = V300(0x43c3c0ull, 0x3bb5e0ull);     // game state: u32, the autosave's step: 0 idle, 1 snapshot, 2 writing, 3..5 finishing
constexpr uint64_t kStateAutosaveFlags = V300(0x43c3c8ull, 0x3bb5e8ull);   // game state: u32, bit 0 the autosave is on, bit 2 a save was asked for now
constexpr uint64_t kWorldDirty = M(0x36daf04);     // main + : u8, "the world changed since the last save"; the autosave's step 1 stops
                                                  // without writing while it is 0 (0x5adc94); saves clear it (pkp_coop_savenow.cpp)
constexpr uint64_t kSaveManager = M(0x36e3f18);    // main + : the save manager (its job queue; the autosave's step 2 waits on it)
// The autosave's start gate kAutosaveGate() (no arguments; bit 0 = may start, coop/SAVE-BAG-RE.md; lift f_71005ae060). In order it
// refuses when: with a save manager, the object *(main + kSaveSystem)'s vt+0x30 says not ready or the manager's u32
// + kSaveManagerState is not 1 (0x5ae080..0x5ae0b8); a local player's byte + kPlayerSaveBlock is 13 (0x5ae2a8, players of *(main + 0x3561928) +0x30 / +0x38); the scene
// object *(GM + kStateSceneObj) has u32 + kSceneState in 12..21 or a pointer at + kSceneHold (an event or menu holds the scene,
// 0x5ae2f8); GM + kStateSaveReady is 0 (set by the stage ready 0xb56e0); then 0xb345c() and the tail 0xbba74.
constexpr uint64_t kAutosaveGate = M(0x616a00), kPlayerSaveBlock = V300(0x1ff2ull, 0x1ec2ull), kStateSaveReady = 0x12, kStateSceneObj = V300(0xe0ull, 0xc0ull);
constexpr uint64_t kSceneState = 0x10820, kSceneHold = 0x10f48, kSaveSystem = M(0x3852ce0), kSaveManagerState = 0x28;
// Also in the gate: kWorldBusy() true refuses (0x5ae228; GM+0xd0 obj +0x6ea), the island phase u32 *(*(main + kIslandRoot)) +
// kIslandPhase in 3..14 refuses (0x5ae334), then kMaskBit30() and kMaskBit28() must be true (coop-story/MASK-RE.md rows 28 / 30).
// Before those, per local player i: u32 *(main + kLocalPlayerStates) + kLocalPlayerState + 4i must be non-zero and not 4 or 0xc, and
// none of the player's event queue records (kEventQueue below) may hold a scene (u16 + kQueueRecScene in 1..2999; 0x5ae104..).
// *(main + kLocalPlayerStates) is the mode stack (ctor 0x42ff7c, made at every stage load by 0xae10c): per slot a 0xa0 record (u32
// count +0, entries +4.., default + kModeStackDefault); push 0x4308f8, pop 0x430c80; its tick 0x4307c0 writes the first entry (or the
// default when empty) into the mode word + kLocalPlayerState + 4 * slot. Made fresh, that word is 0 until the tick runs.
constexpr uint64_t kLocalPlayerStates = M(0x36e7fe8), kLocalPlayerState = V300(0x160ull, 0x140ull), kModeStackDefault = V300(0xa0ull, 0x90ull);
// ms + kModeStackClosing + slot u8: the active mode is closing. Mode ids run below kModeCount (the word is -1 in normal play); kModeRest is
// the player on a rest object (opened by 0x74fb80 kind 6 from 0x7c1838). Script commands kRestCommandA / B (0x438414, 0x43c530) put the
// player there through 0x45596c -> 0x78f4a0.
constexpr uint64_t kModeStackClosing = V300(0x168, 0x148);
constexpr uint32_t kModeCount = V300(0x27, 0x23), kModeRest = 15, kModePcMenu = 11, kRestCommandA = 0x21, kRestCommandB = 0x3c;
// Also per local player (kLocalPlayerCount(): 1, or 2 with a second player on this machine; the players of *(main + kPlayerManager) +
// kLocalPlayerPtr + 8i): what the player is busy with (*(player + kPlayerBusyWith) + kBusyKind u16; counts while bit 1 of + kBusyBits and bit 7
// of player + kActorOffEdgeFlags are set) refuses when kKindHoldsSave(kind) is true and the flag kBusySaveFlag is not set (kFlagTest).
constexpr uint64_t kLocalPlayerCount = M(0x11a78), kLocalPlayerPtr = V300(0x38ull, 0x30ull), kKindHoldsSave = V300(0x7a2870, 0x71e050), kBusySaveFlag = 0x94;
constexpr uint64_t kPlayerBusyWith = V300(0x19d0, 0x18b0), kBusyKind = 0x18, kBusyBits = 0x22;
constexpr uint64_t kWorldBusy = M(0x127630), kIslandRoot = M(0x35fa5d0), kIslandPhase = V300(0x342fc4ull, 0x327d44ull), kMaskBit30 = M(0xbccdc), kMaskBit28 = M(0xc5cec);
constexpr uint64_t kSaveIdle = V300(0x25d7b8, 0x2412b0);   // (manager) -> bit 0: no save is asked for and the file worker is done with the last one
constexpr uint64_t kSaveMgrJob = 0xb8, kSaveJobResult = 0x608;   // manager + : the last job; job + : u32 its result, 0 written
                                                  // (the autosave's step 2 / 3, 0x5add04 / 0x5add68: null job or 0 = written)
constexpr uint64_t kStateEvent = V300(0xf0ull, 0xd0ull), kEventBusy = 0x6ea;   // game state: the event bus, its busy byte

// ---- the event queue Q = *(main + kEventQueue) (coop-v2 QUEUE-ENQUEUE-RE.md, HELD-EVENTS-RE.md) and runners R = *(main + kEventRunners) ----
// Per player slot (0, 1) at Q + slot * kQueueSlot: kQueueRecords records of kQueueRecSize (free when u16 id - 1 >= 0x18ff and u32 kind > 0xd0),
// then kQueueRecords nodes of kQueueNodeSize at +kQueueNodes (+8 its record, +0x10 u32 child count, +0x128 u8 started; free when record and
// started are both 0), +kQueueChain the node new offers join as children, +kQueuePending u32 count and u64 nodes[0x30] the roots the
// dispatcher 0x479380 walks. Runner = R + slot * kRunnerSize: u32 +8 the state it runs, +0xc the state asked for (both >= kRunnerIdleFrom idle), u16 +0x10 its event.
constexpr uint64_t kEventQueue = M(0x36e8000), kQueueSlot = 0x20fa0, kQueueRecSize = 0x708, kQueueNodes = 0x1c200, kQueueNodeSize = 0x130;
constexpr uint64_t kQueueChain = 0x20e00, kQueuePending = 0x20e08, kQueuePendingList = 0x20e10;
constexpr uint64_t kQueueRecRequiredMode = V300(1772, 1772);
// kNoMode: the event starts in normal play. A scene gets another one by its row in the scene table (0x2e6ce0): the PC's menu, a rest.
constexpr uint32_t kNoMode = 0xffffffffu;
constexpr uint64_t kWaterControllerActor = V300(8, 8), kWaterControllerState = V300(16, 16);
constexpr uint64_t kQueueRecId = 0, kQueueRecKind = 0x664, kQueueRecFlags = 0x704;
constexpr uint64_t kQueueRecActor = V300(0x660, 0);   // record: u16 the creature the event is about; the game's "none" (kSceneActorPtr): no creature
// 3.0.0: a tutorial that a press queues by itself: kind kTipEventKind, no event id, the tip's id at +kQueueRecTip.
constexpr uint32_t kTipEventKind = 5, kDollTip = 0xdd;   // kDollTip: what a doll is for. Shown at the Inspect press while its seen bit is clear
constexpr uint64_t kQueueRecTip = V300(0x1d0, 0);
constexpr uint64_t kQueueNodeRec = 8, kQueueNodeChildren = 0x10, kQueueNodeStarted = 0x128;
constexpr uint32_t kQueueRecords = 0x40, kQueuePendingMax = 0x30;
constexpr uint64_t kEventRunners = M(0x36e7ff8), kRunnerSize = V300(0x2030ull, 0x2010ull), kRunnerNow = 8, kRunnerNext = 0xc, kRunnerEvent = 0x10;
constexpr uint64_t kRunnerWaitTimer = V300(0x2004ull, 0ull);   // f32 seconds waited in State 3 (f_71004ce520, timeout 5.0f / 10.0f)
constexpr uint32_t kRunnerWaitActors = 3;
// Runner + kRunnerScene u32: the scene its event plays (kNoScene: none; the journal's runner lines). A queue record's u16 + kQueueRecScene
// is the same scene id; the autosave gate 0x5ae060 refuses while any record of a local player has one in 1..2999 (0x5ae104..0x5ae1b4).
constexpr uint64_t kRunnerScene = 0x1468, kQueueRecScene = 0x30;
constexpr uint32_t kRunnerIdleFrom = V300(10u, 9u), kNoScene = 0x80000000u, kSceneIdMax = 2999;   // runner states >= kRunnerIdleFrom are idle
// The vote prompt of the game's polls (coop-v2 wave-1127 SHOP-POLL-DOWSING-RE.md): 0xa891f8 queues this event on a participant that is
// not the requester, with flag bit 15 (the ready test waits while 0xa89480 says the screen is busy).
constexpr uint16_t kVotePromptEvent = 4220;

// ---- the main loop ----
// mid: the frame step (0xbfc404) where its frame multiplier is joined (s0 the multiplier, s8 the frame time): the game thread, once a
// frame. The feature registry's game-frame tick (pkp_game.cpp) and the frame-rate hook (pkp_frame_rate.cpp) sit here, in that order.
constexpr uint64_t kFrameStep = M(0xcf0a7c);
// mid: the game's own 60 Hz frame wait ("Sync"), x22 = the frame period in ticks (frequency / 60).
constexpr uint64_t kSyncPeriod = M(0x958bdc);
// entry: the main loop's frame boundary that pumps window events and samples input for play mode.
constexpr uint64_t kFrameUpdate = M(0x2123084);

// ---- game functions ----
constexpr uint64_t kIsOnlineLoad = 0x10;         // kIsOnline + : its load of the session bits, ldrb w8, [x8, #kStateSession]
constexpr uint64_t kIsOnline = M(0x20f10);        // () -> bit 0: a Link Play session is open, host and visitor alike
constexpr uint64_t kMaxStack = M(0x2d1e0c);       // () -> the max stack (u16), one value for every item
constexpr uint64_t kNameOf = M(0xb14f9c);         // (name id, form) -> UTF-8 name in the game's language
constexpr uint64_t kLayoutOf = M(0x9d5abc);       // (source) -> layout
constexpr uint64_t kChildOf = M(0xb51f6c);        // (children (screen + 0x48), element id, u16* class) -> child widget
constexpr uint64_t kTextString = M(0x10349c0);     // (widget, text slot, text id, const char*): a text id with a string argument
constexpr uint32_t kStringText = 0xa8;           // text id "<string;0(lstr1)>"
// The role getters as co-op's role answers name them (pkp_coop_role.cpp).
constexpr uint64_t kIsVisitor = M(0x39f44);       // () -> GM+0x90 bit 2: a Link Play visitor (0 with no game state)
constexpr uint64_t kIsHost = M(0xaca5c);          // () -> GM+0x90 bit 1: the Link Play host (0 with no game state)
// The key guide widget's functions, offsets and tables are in pkp_key_guide.cpp, its one user.

// ---- story and characters (read by co-op and its test probe) ----
constexpr uint64_t kQuestWords = V300(0x4afc06ull, 0x4a3702ull);   // save root: u16 per quest id 1..800 (index id - 1), low byte the state,
                                                 // 0x100 the flag (a flag set on quest 2 in state 3 turned 0x4a3704 0x3 -> 0x103 -> 0x4)
constexpr uint32_t kQuestWordCount = V300(1200u, 1000u);
// Ids 801..1000 (the DLC quests) are not in that run: the state reader 0x5d85c0 and setter 0x5d865c send them through 0x11e884
// (id - 0x20, low byte: id - 800) to m_story + 0x1860 + (id - 800) * 2, save root 0x4a3f00 + (id - 800) * 2.
constexpr uint32_t kQuestBaseCount = 800, kQuestDlcLast = 1000;
constexpr uint64_t kQuestDlcWords = V300(0x4b0406ull, 0x4a3f02ull);    // save root: u16 per quest id 801..1000 (index id - 801)
constexpr uint64_t kQuestDlcEnd = kQuestDlcWords + (kQuestDlcLast - kQuestBaseCount) * 2;
// 3.0.0's ids 1001..1200 have a run of their own (index id - 1001); on 2.0.1a this is the end of the run before it.
constexpr uint64_t kQuestNewWords = V300(0x4b0606ull, 0x4a4092ull);
constexpr uint64_t kQuestWordsEnd = kQuestNewWords + (kQuestWordCount - kQuestDlcLast) * 2;
// Where the save keeps a quest's state word (ids 1..kQuestWordCount).
constexpr uint64_t quest_word(uint32_t id) {
    if (id <= kQuestBaseCount) return kQuestWords + (id - 1) * 2;
    return id <= kQuestDlcLast ? kQuestDlcWords + (id - kQuestBaseCount - 1) * 2 : kQuestNewWords + (id - kQuestDlcLast - 1) * 2;
}
constexpr uint64_t kSaveAbilities = V300(0x4aebacu, 0x4a26a8u);    // save root: the ability bits, id 1..0xf9 at byte id >> 3, bit id & 7
constexpr size_t kAbilityBytes = 0x20;
// The game's script command that sets or clears one ability bit: x0 = cmd, u32 cmd+4 id (1..0xf9), u32 cmd+8 mode (1 set, 2 clear);
// it also runs the id's side effects (149/150) and play report.
constexpr uint64_t kAbilityScriptSet = V300(0x13e62c, 0x12c35c);
// The game's move learn (the moves on the wheel are learned moves, not ability bits): (x0 save root + kMoveLearnSelf, w1 move id
// 1..0x3c, w2 notice bit 0). Sets the learned bit (kSkillHistory), and for a wheel move (move table row +0x2c bit 7) puts it in the
// first empty wheel slot and selects it.
constexpr uint64_t kMoveLearn = M(0x3f9cb0), kMoveLearnSelf = 0x108;
constexpr unsigned kMoveMaxId = 0x3c;
// m_story[b] (CMNDAT): story line b 1..0xfe at save root + kSaveStoryLines + b * kStoryLineSize; its data is +8 u16 m_StoryId (the
// line id, the low byte read), +0xa s16 m_StoryCounter (its step, >= 0 valid), +0xc u16 m_StoryConditionFlags; +0..+7 are not data.
constexpr uint64_t kSaveStoryLines = V300(0x4b0d30ull, 0x4a4410ull);
constexpr uint64_t kStoryLineSize = 0x10, kStoryLineData = 8, kStoryLineDataEnd = 0xe;
constexpr uint32_t kStoryLineMax = 0xfe;
constexpr size_t kStoryLinesBytes = 0x100 * kStoryLineSize;
constexpr uint64_t kSaveUniqueRequests = V300(0x7188b1u, 0x6fabd9u);   // save root + id * 4: the record of unique request id 1..200 (+0 its state)
constexpr uint32_t kUniqueRequestCount = 200;
constexpr uint64_t kSaveRecipes = V300(0x6ed4ccu, 0x6cfdecu);      // save root + id * kRecipeSize: m_recipeHistory, the record of recipe id 1..0x5db
constexpr uint64_t kRecipeSize = 6;              // record: +2 u16 the learn order, +4 u8 flags (kRecipeKnown: learned)
constexpr uint64_t kRecipeFlags = 4;
constexpr uint8_t kRecipeKnown = 0x02;
constexpr uint32_t kRecipeMax = 0x5db;          // the learn 0x2e7240 takes id < 0x5dc; its callers test id - 1 <= 0x5da
// ---- m_itemHistory: save root + item id, one byte per item (0..0x11f7; modding-docs coop-v2/HAIRSTYLES-RE.md) ----
// Bit 0 obtained (0x2e51d8 on a pickup, 0x2f6700 / 0x2f5f20 for a learned hairstyle / look); bit 1 the first obtain's mark and bit 6
// (0x2e51d8), bit 4 tested with bit 0 (`& 0x11`) by the known tests 0x2f6580 / 0x2f5da0. A learned hairstyle is bit 0 of its hidden
// hair item (item kind 20, items kHairItemFirst..+kHairItemCount-1), a learned look (outfit) of its look item (kind 19).
constexpr uint64_t kSaveItemHistory = V300(0x6f3859ull, 0x6d6179ull);
constexpr uint32_t kHairItemFirst = 2460, kHairItemCount = V300(17u, 13u);
constexpr uint32_t kLookItemFirst = 2400, kLookItemCount = V300(30u, 25u);
// ---- area gates (modding-docs coop-v2/AREA-GATE-RE.md) ----
// Save root + id: m_gateHistory, bit 0 per gate id 0..kGateCount-1 (opened; the door's second press enters). Setter 0x5c059c refuses
// whenever a Link Play session is open; getter 0x5c0504 reads kSaveGateMirror + id on a visitor (0x376c4), which no game code fills.
constexpr uint64_t kSaveGateHistory = V300(0x758e82ull, 0x73b1aaull);
constexpr uint64_t kSaveGateMirror = V300(0x16f4ca4ull, 0x1718470ull);
constexpr uint32_t kGateCount = 0x20;
constexpr uint64_t kGateOpened = M(0x629e90);   // that setter: (w0 gate id)
// ---- the player's move power-ups (m_PokemonSkill, CMNDAT; the journal's player watcher) ----
// kSkillCount records of kSkillSize from save root + kSaveSkills. The first record's fields are the generated field table's
// (pkp_coop_schema.inc, offsets back to back); the record stride is the save file's (field_paths.tsv: 4 x 0x3d4), likely in memory
// too. Each field has a "ForNotMyWorld" twin, the value the game keeps while the player is in another player's world. Which one a
// food item writes, and which one a Link Play visitor reads, is not read yet.
constexpr uint64_t kSaveSkills = V300(0x25d158ull, 0x250c58ull);
constexpr uint64_t kSkillSize = 0x3d4;
constexpr uint32_t kSkillCount = 4;
constexpr uint32_t kSkillMoves = 0x3d;           // entries per array, likely one per move (0xf4 / 0x7a / 0x3d bytes = 61 x 4 / 2 / 1)
constexpr uint64_t kSkillPP = 0x0, kSkillPPOther = 0x2;                  // u16 m_PowerPointValue (+ForNotMyWorld)
constexpr uint64_t kSkillUses = 0x4, kSkillUsesOther = 0xf8;             // 0xf4 bytes m_EnhancedNum (u32 per move, likely)
constexpr uint64_t kSkillUsesMax = 0x1ec, kSkillUsesMaxOther = 0x266;    // 0x7a bytes m_EnhancedNumMax_v2 (u16 per move, likely)
constexpr uint64_t kSkillOn = 0x2e0, kSkillOnOther = 0x31d;              // u8[0x3d] m_IsEnhanced
constexpr uint64_t kSkillSuper = 0x35a, kSkillSuperOther = 0x397;        // u8[0x3d] m_isSuperEnhanced
// What a meal writes: every field from kSkillUses to the record's end, both of the game's sets. Carried as one block over a rejoin.
constexpr uint64_t kSkillMeal = kSkillUses, kSkillMealBytes = kSkillSize - kSkillMeal;
// ---- Life Coins and challenges (town goals; modding-docs coop-v2/MONEY-RE.md) ----
constexpr uint64_t kSaveMoney = V300(0x75f794u, 0x7416acu);        // save root: u32 Life Coins (CMNDAT; getter 0x645ee8, setter 0x645ebc caps it)
constexpr uint32_t kMoneyMax = 999999;
constexpr uint64_t kChallengeManager = M(0x36e8070);   // *(main + this): CM, the challenge manager (a visitor's mirror: CM + id * 0x12)
constexpr uint64_t kSaveChallenges = V300(0x718d86ull, 0x6fb0aeull);   // save root + id * kChallengeSize: u8 the state of challenge id 1..kChallengeMax,
                                                 // the player's own (m_challengeStateHistory, CMNDAT; stage 0x11 has its own set)
constexpr uint64_t kChallengeSize = 0xd8;
constexpr uint32_t kChallengeMax = 0x4b0;
constexpr uint64_t kChallengeDate = V300(0xc, 0xc);   // before the state: when it was claimed, u16 year, month, day
// How far today's challenges are: kDailyCount entries of kDailySize from save root + kDailyProgress, each u16 the count, u16 the challenge.
constexpr uint32_t kDailyProgress = V300(0x75ab6e, 0x73ce2a), kDailySize = 6, kDailyCount = 6;
constexpr uint8_t kChallengeClaimed = 4;         // 1..2 open, 3 done (to claim), 4 claimed: the coins were paid
constexpr uint8_t kStageCloudIsland = 0x11;      // kStateStage: Cloud Island (0x77ecb0), whose challenges are its own
// CM + id * kChallengeMirrorSize is a visitor's mirror of challenge id
constexpr uint8_t kChallengeDone = 3;
constexpr uint64_t kChallengeMirrorSize = 0x12;
constexpr uint64_t kMirrorState = 0xc;           // u8 this player's view (the PC's list 0x645f20 offers a claim at 3)
constexpr uint64_t kMirrorHostState = 0xd;       // u8 the host's own state, as its goal update 0x6355c0 last sent it (@0x635964)
// CM + kChallengeAreas + area * kChallengeAreaSize, area 0..31: the per-area entry the refresh 0x62f62c clears (0x140 bytes) and
// 0x62f7e0 then fills, on the host only (it returns at once on a visitor). +0 / +4 s16 pairs (first, count) into the area's challenge
// lists, +8 u8 the area is open (the host's current area, or its visited bit; all of 1..31 on Cloud Island), which the area gate
// 0x630fb0 reads for area 1..kChallengeAreaMax on the host (shop and challenge UI). modding-docs coop-v2/SHOP-CATALOG-RE.md
constexpr uint64_t kChallengeAreas = V300(0x17e42ull, 0x17dd6ull), kChallengeAreaSize = 10, kChallengeAreaOpen = 8;
constexpr uint32_t kChallengeAreaMax = 31;
constexpr uint64_t kChallengeList = V300(0x18184ull, 0x18114ull);     // CM +: u16 ids of the listed challenges (the PC's; the kind 7 raise needs the id here)
// The game's own counts of a photo the player kept, one step for every listed challenge that asks for photos, on 3.0.0. (*(main +
// kChallengeManager), u8 the photo screen's mark): any photo; (the same manager): one of a creature. Both do nothing while kMaskBit18() is false.
// kPhotoRequest(*(main + kRequestManager) + kGeneralManager, &u16 a creature's actor id): the photo screen gives it every creature in a photo
// the player is in too. One whose taken ordinary request is of type kGeneralTypePhoto gets a step of progress.
constexpr uint64_t kPhotoChallenge = V300(0x286420, 0), kPhotoCreatureChallenge = V300(0x2866e0, 0), kMaskBit18 = V300(0xc5ba4, 0);
constexpr uint64_t kPhotoRequest = V300(0x6a50b8, 0), kGeneralManager = 0x32d8;
constexpr uint8_t kGeneralTypePhoto = 0xc;
constexpr uint64_t kChallengeListCount = V300(0x18670ull, 0x18600ull);   // CM +: s16 how many
constexpr int16_t kChallengeListMax = 0x276;
constexpr uint64_t kCharaStatusRoot = M(0x35fa568); // **(main + this): the stage data holding the CharacterStatus records
constexpr uint64_t kCharaStatus = V300(0x855ce0ull, 0x835af0ull);      // + chara * kCharaStatusStride: m_position (vec4, w 1.0) at +0x10, m_id (u16, data id) at +0x24
constexpr uint64_t kCharaStatusStride = 0x30;
constexpr uint32_t kCharaCount = 1050;           // chara 0..1049 (the save's character arrays)
// AIState (STGDAT), one record per chara (< kCharaCount): **(main + kCharaStatusRoot) + kAiState + chara * kAiStateSize. The NPC
// command sink 0x29205c writes +0x40 the order kind and +0x78 its priority (a lower one is refused), 0x336214 the order's fields
// +0x50..+0x74; this process's memory only, no message. The AI state tick 0x31bc10 (-> 0x31d05c, likely the one that carries the
// order out) reads it and returns at once on a visitor (0x376c4) and, online, for an actor that is not IsMine (vt+0x478).
// modding-docs coop-v2/ESCORT-WALK-RE.md
constexpr uint64_t kAiState = V300(0x7d28d8ull, 0x7b26e8ull), kAiStateSize = 0x1e0, kAiStateOrder = 0x40, kAiStatePriority = 0x78;
// u8 +0xb of the same record, from the save root (STGDAT m_saveStage): the roster flag 0x2c0998, "the chara is in this world"; the
// population candidates need it before m_Home (modding-docs coop/HOME-RE.md 19, 51; meaning likely)
constexpr uint64_t kAiStateRoster = 0xb;

// ---- m_CraftRefine: a character's item-making job, per chara (< kCharaCount), kCraftWorkSize bytes (VISITOR-SERVICES-RE) ----
// Save root +: the own records (a host, offline), or a visitor's copy of the host's. Every reader selects on the visitor bit (and on
// Cloud Island, a third set at +0xab3db8). A job is recipe 1..kRecipeMax.
constexpr uint64_t kCraftWorkOwn = 0x62820, kCraftWorkHostCopy = V300(0x14f56f8ull, 0x1525428ull), kCraftWorkSize = 0x40;
constexpr uint64_t kCraftWorkTimer = 0x18;       // f32, seconds left (only the host ticks it, 0x3b38f0)
constexpr uint64_t kCraftWorkRecipe = 0x1c;      // u16
constexpr uint64_t kCraftWorkCount = 0x1e;       // u8, items asked for
constexpr uint64_t kCraftWorkMade = 0x1f;        // u8, made so far
constexpr uint64_t kCraftWorkTaken = 0x20;       // u8, taken so far
constexpr uint64_t kCraftWorkDummyEnd = 0x21;    // u8, dummy end approach
constexpr uint64_t kCraftWorkEnd = 0x22;         // u8, finished
constexpr uint64_t kCraftWorkUser = 0x23;        // 16 bytes, the user id the job is for
// ---- user ids (save root +): this process's own, and the session's member table (kMemberCount entries) ----
constexpr uint64_t kOwnUserId = V300(0x1400f59ull, 0x13d3a89ull), kMemberTable = V300(0x1492d18ull, 0x14c2a48ull), kMemberSize = 0xb8, kMemberUserId = 0x11;
constexpr uint32_t kMemberCount = 4;
// This player's index in the member table: u8 at kOwnMemberIndex of **(main + kOwnMemberIndexRef) (0x2cfc88 / 0x31d3a0 use the own id
// when it equals the player's index).
constexpr uint64_t kOwnMemberIndexRef = M(0x35fb838), kOwnMemberIndex = V300(0xb6639ull, 0xb3381ull);
constexpr size_t kUserIdSize = 16;

// ---- the story records (pkp_coop_records.cpp; modding-docs coop-v2/role-census/followup/STORY-RECORDS.md) ----
// Save root +: m_effectCommandSaveData (STGDAT, m_saveStage R+0x7419b0 + 0x2311f0 = R+0x972ba0, serializer 0x5f82ec): its fields
// m_flags +0x8 .. m_sRealTimer +0x1c4..+0x1eb; +0x0..+0x7 is the field object's vtable pointer, not data.
constexpr uint64_t kSaveEffectRecord = V300(0x994e60ull, 0x972ba0ull);    // W, the object (its getters and setters take W)
constexpr uint64_t kSaveEffectCommands = V300(0x994e68ull, 0x972ba8ull);  // W + 8: the record's data
constexpr size_t kEffectCommandsBytes = 0x1e4;
static_assert(kSaveEffectCommands == kSaveEffectRecord + 8);
// Bits 0..7 of the record's data are set and cleared by quests as they start and end. Bit 4: creature kStoryHatCreature wears what the story
// put on it; the game draws it from this bit alone. The number is the creature's (its row in the creature tables, which the looks part holds),
// four above its data number 0x2c. Tips and timers follow in the record: they are each game's own.
constexpr uint32_t kStoryFlags = V300(0x994e68, 0), kStoryFlagsEnd = V300(0x994e69, 0), kStoryHatCreature = 0x30;
constexpr uint8_t kStoryHatBit = 0x10;
// In (x0 &actor id, w1 slot) -> the accessory the story puts on, right before its test of the session byte's visitor bit (w8). A visitor gets
// none in the game: its save is not the world's. Here these flags are the world's (kSharedRegions).
constexpr uint64_t kStoryHatVisitorCheck = V300(0x127524, 0);
// W + this: u16 the waiting tip's id (0 none). Contents action 0x836 (0x12b94c; id [cmd+4] 1..500, mode [cmd+8] 1..2, anything else
// returns with nothing done): mode 1 closes the stored tip, shows the new one with no time (0xa8cc30(0, id, 0, 1)) and stores it
// (0x5fa240); mode 2 closes the stored tip and clears it (tail call 0x5fa260(W)); getter 0x5fa258. pkp_coop_tutorials.cpp owns it in
// a session; story record 1 leaves it out of the copy.
constexpr uint64_t kEffectTipId = 0x18e;
// W + these split the record for kSharedRegions. All of it is the world's and written by the server's story alone, except the waiting tip
// (each game's own), and two things the server counts down for itself and a visitor's game never reads: the story's wild creatures
// (kEffectWildPop..kEffectMovable, ten rows of 16 bytes with a float timer) and the story's timers (kEffectTimers).
// kEffectMovable: the object the story lets players move with Strength although it is not one of the heavy ones: u16 its part (0 none),
// then two u8 rules for turning it and putting it down. The game asks when an object is grabbed and again when it is put down.
constexpr uint64_t kEffectWildPop = 0xb4, kEffectMovable = 0x154, kEffectTipEnd = kEffectTipId + 2, kEffectTimers = 0x1c4;
// CMNDAT m_story (R+0x4a26a0) +0x12c m_charaTownFlag and +0xc40 m_targetStageForEnableMoveStage (u8 per chara index, raw 0x400 each),
// +0x2c m_storyStageUniqueFlag (8 bytes per stage 0..31); the hint-group flags (128 group bits).
constexpr uint64_t kSaveTownFlags = V300(0x4aecd0ull, 0x4a27ccull), kSaveTownTargets = V300(0x4af7e4ull, 0x4a32e0ull);
constexpr size_t kTownRecordBytes = 0x400;
constexpr uint64_t kSaveStageFlags = V300(0x4aebd0ull, 0x4a26ccull);
constexpr size_t kStageFlagsBytes = 0x100;
// m_story +0x52c m_storyStageState (8 bytes per stage 0..31). Bit 0 of byte stage * 8: the stage's story building stands in state 1,
// set (state 1) or cleared (state 2) with the building's own state vt+0x2b0 by contents action 0x122a (0x12e1d0) and event command
// 0x9f (0x44a724), read live by 0x114c1c from the PC object (0x7d4174, 0x7d4bfc). Quest effect 0x22 (0x122a8c, stage 2 only) sets
// bit 1 of byte 0x10. No other writer in the lift; the co-op group record carries these bits (field 11).
constexpr uint64_t kSaveStoryStageState = V300(0x4af0d0ull, 0x4a2bccull);
constexpr size_t kStoryStageStateBytes = 0x100, kStoryStageStride = 8, kStoryStageEffectByte = 0x10;
constexpr uint8_t kStoryStageBuilt = 0x01, kStoryStageEffect22 = 0x02;
// m_stageHistoryVer2 (0x34 bytes per stage 0..31), its byte +1: bit 2 "a home is registered in this stage" (getter 0xabe940, stages
// 1..31; set for the current stage only by the registered point gimmick 0x7df8b0 / 0x7e02e8, never on a visitor), bit 4 "visited"
// (pkp_coop_unlocks.cpp). Bit 2 is read only by the map / Return Home page (0xfbbb6c, 0xfc6c38, 0xfc7170, 0xfc74e0); the co-op
// group record carries it (field 12, the home areas).
constexpr uint64_t kSaveStageHistory = V300(0x6f53cdull, 0x6d7775ull);
constexpr size_t kStageHistoryStride = 0x34, kStageHistoryStages = 32;
constexpr uint8_t kStageHistoryHome = 0x04;
// m_storyQuestUIState (u8 per mission row 1..200, written by 0x1188c0), the co-op group record's (pkp_coop_group.cpp).
constexpr uint64_t kSaveMissionUi = V300(0x4b0a04ull, 0x4a4100ull);
constexpr size_t kMissionUiBytes = 0x100;
// The co-op history census's watched rows (pkp_coop_census.cpp; modding-docs coop-v2/HISTORY-CENSUS-RE.md): m_cropHistory (only
// writer 0x1f21b8), m_honeyItemHistory {u16 species, u16 option[4]} (a visitor's mirror R+0x17184b2, likely; zeroed by 0x9a8fc8 ->
// 0x5bf3cc) and the once-only m_RelicCompleteEventWatchedFlag (no writer found).
constexpr uint64_t kSaveCropHistory = V300(0x6f4fccull, 0x6d7374ull);
constexpr size_t kCropHistoryBytes = 0x400;
constexpr uint64_t kSaveHoneyGift = V300(0x758ea2ull, 0x73b1caull), kSaveHoneyGiftMirror = V300(0x16f4ce6ull, 0x17184b2ull);
constexpr size_t kHoneyGiftBytes = 0xa;
constexpr uint64_t kSaveRelicWatched = V300(0x75f7c6ull, 0x7416deull);
constexpr uint64_t kSaveHintGroups = V300(0x75f7a4ull, 0x7416bcull);
constexpr size_t kHintGroupsBytes = 0x10;
// ---- co-op friendship (pkp_coop_friendship.cpp): a creature's 0x180-byte record, per chara (< kFriendCount), save root + ----
// The own records (a host, offline), a visitor's copy of the host's, Cloud Island's own set; every reader selects on the visitor bit
// and on Cloud Island (0x3b7708, 0x3b7e48). The once-gates: a gain's caller skips it while its byte is set and sets it after.
constexpr uint64_t kFriendOwn = 0x120, kFriendHostCopy = V300(0x1492ff8ull, 0x14c2d28ull), kFriendCloud = V300(0xa70628ull, 0xa516b8ull), kFriendSize = 0x180;
constexpr uint32_t kFriendCount = 0x41a;
constexpr uint64_t kFriendParents = 8;       // 16 bytes, the user id of who befriended it (layout::kNullUserId: nobody)
constexpr uint64_t kFriendPoints = 0x2c;     // u16, the friendship points (0x31fb00 reads, 0x3bb660 writes)
constexpr uint64_t kFriendMeter = 0x2e;      // u16, filled at a friendship level-up (0x3bc034), emptied by the reward list
constexpr uint64_t kFriendGift = 0x175;      // u8 once-gate of a gift's friendship (0x46e308; m_bDailyPresent)
constexpr uint64_t kFriendEatGate = 0x176;   // u8 once-gate of the eat step's meter add (0x333be0 reads it, sets it after the add;
                                             // m_bDailyAddThankPointByPresent): the eat's reaction 0x333fa0 runs either way
constexpr uint64_t kFriendDaily = 0x177;     // u8 once-gate of the talk / play friendship (0x4aae54 slot 174 and five more callers)
constexpr uint64_t kFriendAcquainted = 0x178;   // u8 "ours" with no parents (0x28538c reads; 0x296770 on Cloud Island, 0x3b83c4 set)
constexpr uint64_t kFriendFlag17a = 0x17a;   // u8 set by script callback slot 175 (0x4ab268)
constexpr uint64_t kFriendOnce17d = 0x17d;   // u8 once-gate of 0x3a83a0's friendship (0x3a8954 reads, 0x3a8d44 sets)
// ---- gimmick ownership (pkp_coop_owner.cpp; modding-docs coop-v2/role-census/build/owner.md) ----
constexpr uint64_t kOwnIndexOf = M(0x27a9a8);          // () -> u8 this process's member index (NM+0xb3381), the owner byte's value
constexpr uint64_t kGimmickOwnerApply = M(0x59d700);   // (&kind, x, y, z, &idx, take, quiet, slot): an ownership take or release
constexpr uint64_t kGimmickOwnerMsg = M(0x7d79e8);     // (msg): builds a SyncGimmickOwnership message
constexpr uint64_t kSendToHostForced = M(0x33c25c);    // (msg): sends a message to the host, past the NM+0xb3348 send gate
constexpr uint64_t kSendGate = M(0x27ede4);           // () -> u8 NM+0xb3348, the gate 0x2cb584 drops a message at
// ---- a building's completion (pkp_coop_builddone.cpp; modding-docs coop-v2/sync-overhaul/RE-Q3-Q4-Q6-scenes.md Q3) ----
constexpr uint64_t kBuildDoneNotice = M(0x148988);   // (SC, s8 type >= 1): contents notice kind 23 "building completed" on list kBuildListDone
constexpr uint64_t kBuildTypeSlot = V300(0x5c0ull, 0x5a8ull);          // building vt+: (obj) -> s8 its building type (id 1..0x7f)
constexpr uint64_t kBuildState = V300(0x55ull, 0x51ull), kBuildSlot = V300(0x5dull, 0x59ull);   // building +: s8 its build state (0xc done), u8 its build record (0xff none)
constexpr uint64_t kBuildStep = V300(0x5bull, 0x57ull);   // building +: u8 its scaffold step, advanced only past the tick 0x86adb0's gates (BUILD-KIT-TIMER-RE.md)
// The stage data's 16 build records, **(main + kCharaStatusRoot) + kBuildRecords + i * kBuildRecordSize: +0 the object's 6-byte key
// (0x7716c0 takes a pointer to it), +6 bit 0 active, +0x18 s8 the state SetBuildState mirrors (0x129b40, BUILDING-RE 2).
constexpr uint64_t kBuildRecords = V300(0xa54370ull, 0xa316b0ull), kBuildRecordSize = 0x30, kBuildRecordActive = 6, kBuildRecordState = 0x18;
constexpr uint32_t kBuildRecordCount = 16;
constexpr uint64_t kPlacedObjectByKey = M(0x7fbce0);   // (&6-byte key) -> the house or bed there; 0 for every other object, which kPlacedObjectAt finds
// Building vt+0x6b8, the completer (obj): state 9 -> 0xc. Host arm: SetBuildState(obj, 0xc, 0xff, 0), kBuildDoneNotice, +0x61 = 1;
// visitor arm: 0xb here, 0xc sent. Does not check +0x51 == 9 (its caller does); reads no cutscene or runner state.
constexpr uint64_t kBuildConfirm = M(0x91dda8);
// Building vt+0x4b8 (obj), one slot, two bodies (lift c_049; caller not settled statically: no 1-argument vt+0x4b8 call found).
// kBuildComplete, class 0x327d8d8: type vt+0x5a8 < 1 returns; row +0x40 == 7 calls vt+0x6c0; then the same two arms as kBuildConfirm
// (host: SetBuildState(obj, 0xc, 0xff, 0), kBuildDoneNotice, +0x61 = 1; visitor: +0x51 = 0xb, tail vt+0x4f8(obj, 0xc)). No state test.
// 0x8739f8, classes 0x327cf68 / 0x327e248: if vt+0x890(obj), host SetBuildState(obj, 0xa, 0xff, 0), visitor vt+0x4f8(obj, 0xa).
constexpr uint64_t kBuildComplete = M(0x918c48);
constexpr uint64_t kBuildVtComplete = V300(0x4d0ull, 0x4b8ull);        // building vt+: the slot both bodies above fill
constexpr uint64_t kQuestStage = M(0x12a768);        // (quest id) -> u8 the quest's stage (its row +0xad)
// ---- the contents scheduler SC = *(*(main + kGameState) + kContentsScheduler) (RE-Q5-Q11-Q14-scheduler.md 14.1) ----
constexpr uint64_t kContentsScheduler = V300(0xf8ull, 0xd8ull);
constexpr uint64_t kContentsSchedulerTick = M(0xbea00);   // (sched, 0, dt)
constexpr uint64_t kGmStoryGateOff = V300(0xf0ull, 0xd0ull), kGmStoryPumpOff = V300(0x43a108ull, 0x3b9328ull);
constexpr uint64_t kStoryPumpTick = M(0xc4660);           // (gm + kGmStoryPumpOff, dt)
constexpr uint64_t kContentsLists = V300(0x79338ull, 0x786b8ull), kContentsListSize = 0x4208;   // SC +: the trigger lists; 0..2 the polled ones
// 3.0.0 has a new list 28, for its new notice kind 0x1b: the lists from old 28 on and the kinds from old 0x1b on are one higher there.
constexpr uint32_t kContentsListsCount = V300(40, 39);
constexpr uint64_t kContentsPolled = kContentsLists;   // SC +: the first polled records' list (trigger mask 0, script ids < 6000)
constexpr uint64_t kBuildListDone = kContentsLists + 24 * kContentsListSize;   // = 0xdb778: list 24, the one 0x136308 posts kind 23 on
// The lists the member's notices evaluate (a notice evaluates its own list only, 14.3.1), with the condition leaf each one's
// records test (RE-Q5-Q11-Q14-scheduler.md, the leaves): talked to 0x1355ec, the three "event ended" notifiers, "object used" 0x135cf4 / 0x135d80.
constexpr uint64_t kContentsTalkedList = kContentsLists + 4 * kContentsListSize;    // = 0x88ed8
constexpr uint64_t kContentsEndedList = kContentsLists + 5 * kContentsListSize;     // = 0x8d0e0
constexpr uint64_t kContentsUsedModeList = kContentsLists + 14 * kContentsListSize; // = 0xb2328
constexpr uint64_t kContentsUsedList = kContentsLists + 15 * kContentsListSize;     // = 0xb6530
// Leaves: [kind, negate, args...]: 0x3f2 u16 +8 the data id; 0x3fc u16 +8 the scene; 0x406 u16 +8 the id; 0x51e u16 +8 the object,
// u16 +12 the use; 0x514 the same and u32 +16 the mode (1: any).
constexpr uint32_t kCondTalked = 0x3f2, kCondSceneEnded = 0x3fc, kCondIdEnded = 0x406, kCondUsed = 0x51e, kCondUsedMode = 0x514;
static_assert(kContentsTalkedList == V300(0x89b58ull, 0x88ed8ull) && kContentsEndedList == V300(0x8dd60ull, 0x8d0e0ull) &&
              kContentsUsedModeList == V300(0xb2fa8ull, 0xb2328ull) && kContentsUsedList == V300(0xb71b0ull, 0xb6530ull), "the notices' lists");
// A trigger list: +0x10 its first node, u32 +0x24 its record count; a node: +0 the record, +0x10 the next node; a record: u32 +0
// its content entry index, u32 +4 its record id; entry i < 0x2d at SC + 0x180 + i * 0x25c8: u16 +4 its content id, u32 +8 its
// status (alive below 3).
constexpr uint64_t kContentsListFirst = 0x10, kContentsListCount = 0x24, kContentsNodeNext = 0x10;
constexpr uint64_t kContentsRecEntry = 0, kContentsRecId = 4;
constexpr uint64_t kContentsEntries = 0x180, kContentsEntrySize = 0x25c8, kContentsEntryId = 4, kContentsEntryStatus = 8;
constexpr uint32_t kContentsEntryCount = 0x2d, kContentsEntryAlive = 3;
// A record's state (RE-Q5-Q11-Q14-scheduler.md 14.1): u8 +0xc (bits 0..1: disabled), u32 +0x10 its mode (1: edge), u16 +0x2c (bit 0
// an edge record is done, bit 1 queued to run), u64 +0x38 its condition words ([kind, negate, args...]; 0x1869e AND / 0x1869f OR
// nodes have u32 +0xc their body's size in words, children from +0x10).
constexpr uint64_t kContentsRecOff = 0xc, kContentsRecMode = 0x10, kContentsRecState = 0x2c, kContentsRecCond = 0x38;
constexpr uint32_t kContentsCondAnd = 0x1869e, kContentsCondOr = 0x1869f;
// The active entries the tick 0xb50a0 walks: u32 SC + 0 their count, then u64 pointers at SC + 8 + i * 8 (its free pass reads
// entry 0's at SC + 0x170); an entry whose status is below kContentsEntryLoaded is still loading (the tick returns there).
constexpr uint64_t kContentsActive = 0, kContentsActiveList = 8, kContentsActiveFirst = 0x170;
constexpr uint32_t kContentsEntryLoaded = 2;
// The gate 0x1353a0 and the tick open with (RE-Q5-Q11-Q14-scheduler.md 5.1): GM + kStateStoryOn bit 0 set, kContentsHold() bit 0
// clear, kContentsPlayerHold(GM) bit 0 clear. Closed, the notifier returns 0 and queues nothing (the notice is lost).
constexpr uint64_t kStateStoryOn = V300(0xacull, 0x8cull);
constexpr uint64_t kContentsHold = M(0x59cf20), kContentsPlayerHold = M(0xbec6c);
// kContentsPlayerHold(GM): GM + kStateStoryPlayer is set and the player in PM slot 0 answers yes to vt + kActorBusy (u8 actor + kActorBusyByte,
// on a process that is no visitor). The same question stands in the contents tick, the quest tick, the listing of an area's quests and the
// notifier: the instruction after each (w0 bit 0 the answer). Yes: that function does nothing at all.
constexpr uint64_t kStateStoryPlayer = V300(0xb8ull, 0x98ull), kActorBusy = 0x148, kActorBusyByte = V300(0x22f4, 0x21b4);
constexpr uint64_t kStoryBusyTick = V300(0xbea7c, 0xb511c), kStoryBusyQuests = V300(0xc46cc, 0xba6cc), kStoryBusyList = V300(0x129158, 0x1196b8),
                   kStoryBusyNotice = V300(0x147abc, 0x13543c);
// Inside kQuestsWait, after it asked what PM slot 0's player is doing (kActorAction, w0): some actions hold the met quests back.
constexpr uint64_t kQuestsWaitAction = V300(0x1281b4, 0x118718);
// The quests the quest tick asks about, at GM + kGmStoryPumpOff +: u32 how many, then from + 4 their ids: u16 each (to start, to end), or
// the first u16 of 8 bytes (timed). At most kQuestListMost. The tick marks each whose
// condition holds as met (kQuestMet(story, id) -> bit 0) and asks a met one no more; then, unless kQuestsWait(0) says so (bit 0: PM slot
// 0's player, by kActorAction, or lane 0's event is busy), it moves the met ones on. kQuestCondition(id, 0, 1 to start | 0 to end, out)
// writes 16 bytes, u8 +0 the condition's type; a type whose row in kQuestTypes has bit 0 of its first byte is never asked in the tick,
// only when something tells of it.
constexpr uint64_t kQuestsToStart = 0, kQuestsTimed = 0x60, kQuestsToEnd = 0x1b8, kQuestsWait = V300(0x128188, 0x1186ec);
constexpr uint64_t kQuestMet = V300(0x6475ac, 0x5d86e4), kQuestCondition = V300(0x12df7c, 0x11e1bc), kActorAction = V300(0x29e308, 0x2779c8);
// How far from the story's place the player may go in this area while it teaches them: *(GM + kGmStoryGateOff) + kStoryLeash, u8 + kLeashOn
// 1 while a quest sets such a limit (0 none). Each story frame the game asks it for PM slot 0's player; outside, that player gets a talk
// ("you've wandered too far") and is taken back.
constexpr uint64_t kStoryLeash = V300(0x6f0, 0x6f0), kLeashRow = 0x8, kLeashOn = 0x12;
constexpr uint64_t kStoryPlayAreaRow = V300(0x121c60, 0), kStoryPlayAreaOn = V300(0x121de0, 0);
// The rest of kQuestsWait: lane 0's event kLaneEvent(0) -> u16, and two u8 at *(GM + kGmStoryGateOff) +.
constexpr uint64_t kLaneEvent = V300(0x2bdb70, 0x2946d0), kQuestsWaitMarks = 0x6eb;
constexpr uint64_t kQuestTypes = V300(0x1d9, 0x1a2) * 8;   // the table's offset in the manager (kTables)
constexpr uint32_t kQuestListMost = 40;
// The writers of a quest's record: kQuestStateSet(story, id, state 1..4), kQuestMetSet(story, id, 1 met | 0). The quest tick's steps, with
// its lists (GM + kGmStoryPumpOff) in x0: kQuestStart(lists, id) state 2 and into the timed list; kQuestOpen(lists, id) what its opening
// does, state 3 and into the list to end. Neither looks whether the quest is in a list already.
constexpr uint64_t kQuestStateSet = V300(0x6474e0, 0x5d865c), kQuestMetSet = V300(0x647680, 0x5d8774);
constexpr uint64_t kQuestStart = V300(0x12b990, 0x11bc60), kQuestOpen = V300(0x12ba6c, 0x11bd3c);
// "An ability hit a creature": kAbilityHitNotice(scheduler, u8 move, bit 0 a flag, &u16 the creature's actor id). Posts nothing while the
// u32 at scheduler + kAbilityHitPause is set. The hit function kAbilityActorHit posts it when the target's kActorTakesHit says yes and its
// kActorCreature is not null; the id is that one's kPlayerActorId. An attacker's kActorOfAttacker is the actor behind it.
constexpr uint64_t kAbilityHitNotice = V300(0x148558, 0x135ed8), kAbilityHitPause = V300(0x11f9ac, 0x11ab1c);
constexpr uint64_t kActorTakesHit = V300(0x4a0ull, 0x478ull), kActorCreature = V300(0x420ull, 0x408ull), kActorOfAttacker = 0x40;
// The same for a placed object and for a block: (scheduler, u8 move, u16 its id). At scheduler + they leave the move, the creature (0 for these
// two), the object (0 for a block; cleared after each post) and the block (stays from an earlier post).
constexpr uint64_t kAbilityHitObjectNotice = V300(0x148668, 0x135fe8), kAbilityHitBlockNotice = V300(0x1486ec, 0x13606c);
constexpr uint64_t kAbilityHitMove = V300(0x11f99c, 0x11ab0c), kAbilityHitCreature = V300(0x11f97a, 0x11aaea), kAbilityHitObject = V300(0x11f976, 0x11aae6),
                   kAbilityHitBlock = V300(0x11f974, 0x11aae4);
// "An object was broken": kBrokenNotice(scheduler, u8 move, u16 the object).
constexpr uint64_t kBrokenNotice = V300(0x148770, 0x1360f0);
// "A find was dug out of a dig spot": kDugFindNotice(scheduler). The game posts it offline only.
constexpr uint64_t kDugFindNotice = V300(0x1487f4, 0);
constexpr uint8_t kLastMove = 0x3b, kNoStoryHit = 0x1b;   // w4's last value; the kind of hit (w6) that posts nothing
// The contents notifier (scheduler, list, p3, p4), the single entry every notice post reaches (about 40 posting wrappers, 0x135680..0x1366e0
// and the cell, drop and object posters): its queue insert runs the matcher 0x133020, which stores a record's queued bit in the save.
// The notice kind is the u32 at scheduler + kContentsNoticeKind. Mapped for 2.0.1a only.
constexpr uint64_t kContentsNotifier = M(0x147a20), kContentsNoticeKind = V300(0x11f970, 0x11aae0);
// The records a notice started and that have not run yet: kStoryQueueCount places of kStoryQueueStride bytes, u64 + 0 the record or 0.
constexpr uint64_t kStoryQueue = V300(0x11e478, 0x1195f0), kStoryQueueStride = 0x18;
constexpr size_t kStoryQueueCount = 100;
// "Placed": kBlockPlacedNotice(scheduler, u16 block, s16 x, y, z), for an object kPlacedNotice below. What the first posts, at scheduler +:
// u16 the block, then three s16 the cell.
constexpr uint64_t kBlockPlacedNotice = V300(0x147f5c, 0x1358dc);
constexpr uint64_t kPlacedNoticeBlock = V300(0x11f974, 0x11aae4), kPlacedNoticeCell = V300(0x11f98c, 0x11aafc);
// "Item got": kGotNotice(scheduler, u16 item).
constexpr uint64_t kGotNotice = V300(0x1481fc, 0x135b7c);
// "Object used": kUsedNotice(scheduler, u16 group, u16 object) on kContentsUsedList, kUsedModeNotice(the same, u32 mode 1..3) on
// kContentsUsedModeList. What they post, at scheduler +: u16 the object, u16 the group, u32 the mode.
constexpr uint64_t kUsedNotice = V300(0x148400, 0x135d80), kUsedModeNotice = V300(0x148374, 0x135cf4);
constexpr uint64_t kUsedNoticeObject = V300(0x11f964, 0x11aad4), kUsedNoticeGroup = V300(0x11f966, 0x11aad6), kUsedNoticeMode = V300(0x11f968, 0x11aad8);
// The PC's lessons of the story. u8 *(main + kUiOwner) + kPcLocks: with bit kPcLockChallenges the menu has the challenges left only, with
// bit kPcLockShop the shop only, and it does not close. kPcLockSet / kPcLockClear(menu, bit). Opening the page that is left posts
// kPcPageNotice(scheduler, u8 page: 0 the challenges, 1 the shop; at scheduler + kPcPageNoticePage) on kContentsPcPageList, which the
// page asks for with every frame until the lock is off.
constexpr uint64_t kPcLocks = V300(0x1291, 0x1289), kPcLockSet = V300(0xffa024, 0xefe124), kPcLockClear = V300(0xffd8f0, 0xf01770);
constexpr uint32_t kPcLockChallenges = 2, kPcLockShop = 3;
// The PC top menu's opening-popup dispatcher (env-level banner, daily stamp rally, ...): in solo it checks the local
// event runner and holds popups while an event runs unless bit 1 of kPcLocks (cmd 0x57) is set.
constexpr uint64_t kPcPopups = M(0xffcd30);
constexpr uint64_t kPcPopupData = 0xc8, kPcPopupCount = 0xd0;
constexpr uint32_t kPcPopupStampA = 2, kPcPopupStampB = 3;
constexpr uint64_t kPcPageNotice = V300(0x148c3c, 0x1364f4), kPcPageNoticePage = V300(0x11f96e, 0x11aade);
constexpr uint64_t kContentsPcPageList = kContentsLists + V300(30, 29) * kContentsListSize;
static_assert(kContentsPcPageList == V300(0xf5028, 0xf01a0), "the list of the PC's pages");
// 3.0.0: first read of non-null condition words, then the common return after inversion (recomp/games/pkp/server_why_300.py).
constexpr uint64_t kWhyBegin = V300(0x13691c, 0), kWhyRaw = V300(0x1369b0, 0), kWhyAnswer = V300(0x1369c4, 0);
constexpr uint64_t kQuestTables[] = {0xef8, 0xee8, 0xef0, 0xf18, 0xf00, 0xed0, 0xed8};
constexpr uint64_t kQuestContentId = 88, kWhyTalk = 0x11f930, kWhyScene = 0x11f982, kWhyEvent = 0x11f984;
// Whether a record's condition holds now: kContentsConditionTrue(_, entry, words, &u32 the answer, &two u32 it counts in, 0).
constexpr uint64_t kContentsConditionTrue = V300(0x1368fc, 0x12483c);
// The instruction after the story's condition "the player has the PC's menu open" (0x992) asked for the mode: w0 bit 0 the answer.
constexpr uint64_t kStoryInPcMenu = V300(0x137f84, 0x125e6c);
// ---- the pool of every loaded content's records, and the content files (RE-Q17-Q22.md Q17; self-checked by pkp_coop_reconcile.cpp) ----
// SC + kContentsPoolCount u32 the pool's records (< kContentsPoolMax), record i at SC + kContentsPool + i * kContentsPoolRecSize; the pool
// is never compacted, a spent record stays in it. A record: u32 +0 its entry index, +4 its id, +0x10 its mode, u64 +0x40 its action
// list (in the content file), +0x48 its progress (the save's record: u8 +0xc the state, 2 = a mode-0 record that ran its last action).
// Each active entry holds its records: u32 entry + kContentsEntryRecCount their count, u64 pointers from entry + kContentsEntryRecs.
// A content's file: SC + kContentsFiles + content * 8 -> a descriptor (u8 +kContentsFileLoaded set), u64 +kContentsFilePtr the file:
// u32 [0] the record count, [1 + i] the byte offset of header i; a header's words: [0] id, [3] mode, [9] the action list's offset,
// [10] its action count (actions.md section 0).
constexpr uint64_t kContentsPoolCount = V300(0x6d7b0ull, 0x6cb30ull), kContentsPool = V300(0x6d7b8ull, 0x6cb38ull), kContentsPoolRecSize = 0x50;
constexpr uint32_t kContentsPoolMax = 600;
constexpr uint64_t kContentsRecActions = 0x40, kContentsRecProgress = 0x48, kContentsProgId = 8, kContentsProgState = 0xc;
constexpr uint8_t kContentsProgSpent = 2;
// Progress u8 +0xe flags: bit 0 an edge record is done; bit 1 the record was queued to run, set only by the queue paths 0x133020 (the
// poller's fill) and 0x132a40 (the resume) beside the record's queued bit and progress state 1, and read by the condition 0x1266a0
// (leaf kCondRecordRan, "record N ran"). A record's +0x2c bit 0 (kContentsRecState) is its edge done bit.
constexpr uint64_t kContentsProgFlags = 0xe;
constexpr uint8_t kContentsProgRanBit = 0x2;
constexpr uint16_t kContentsRecDoneBit = 0x1;
constexpr uint64_t kContentsRecRuns = 0x22;   // u16: the record's finished runs since its content's load
constexpr uint64_t kContentsEntryRecCount = 0x12e8, kContentsEntryRecs = 0x12f0;
constexpr uint64_t kContentsFiles = 0x6a5a8, kContentsFileLoaded = 0x28, kContentsFilePtr = 0x30;
constexpr uint32_t kContentsFileMax = (kContentsPoolCount - kContentsFiles) / 8;   // the table ends at the pool's count
// The notices a record waits on again: "scene ended" 0x1356b8(SC, scene) on kContentsEndedList, "building completed" kBuildDoneNotice
// on kBuildListDone; the first live creature of a data id 0x28cc60(player manager, id); a walk to a block point 0x11a544.
constexpr uint64_t kSceneEndedNotice = M(0x147d38), kFirstResidentOf = M(0x2b5840), kWalkToPoint = M(0x129fe4);
constexpr uint32_t kCondRecordRan = 0x1, kCondBuildDone = 0x5eb, kCondCharInBox = 0xd52;
constexpr uint32_t kActPlayScene = 0x7d0, kActWalk = 0xdc3;
// The story's two actions that give items to the player in PM slot 0 (x0 the action): one item (u16 +4, u8 +8 how many) and what a reward
// lot rolls (u16 +4). What does not fit falls at that player's feet. Only the second shows the pickup message, as in solo.
constexpr uint32_t kActGiveItem = 0xbea, kActGiveLot = 0xf46;
constexpr uint64_t kStoryGiveItem = M(0x13ea14), kStoryGiveLot = V300(0x1404e4, 0x12ded0);
// The story's hints. kActHint: u32 +4 the tip, u32 +8 1 = show it, 2 = take it away, u32 +12 for how long. kActTutorial queues a tutorial
// (u32 +4 the tip) as a scene. The third, the guide that stays, keeps its tip in the save (kEffectTipId).
constexpr uint32_t kActTutorial = 0x834, kActHint = 0x835;
constexpr uint64_t kStoryHint = V300(0x13dbd4, 0x12b904);
// The story moves the player in PM slot 0: kStoryToPoint(w0 place of the area, w1, w2 degrees) -> bit 0 the place exists, warped there at
// once; kStoryPush(x0 the action: u32 +0 kActPush, u32 +4 mode, 1 = now) pushes back from where the player faces.
// Immediately before the local body warp: x1 destination vector, s0 heading in radians (recomp/games/pkp/server_story_warp_300.py).
constexpr uint64_t kStoryCellWarp = V300(0x13d39c, 0), kStoryPointWarp = V300(0x13d514, 0);
constexpr uint32_t kActCellWarp = 1190, kActPointWarp = 1195;
constexpr uint32_t kActPush = 0xe74;
constexpr uint64_t kStoryToPoint = V300(0x13d3c8, 0x12b108), kStoryPush = V300(0x1401cc, 0x12dbb8);
// Script command 0xa5 (in-stage warp of player, talking NPC, and followers): **(main + kTalkWarpState) holds the resolved target
// position (float[3] at +0x1c0) and yaw in radians (float at +0x1d0).
constexpr uint32_t kTalkWarpCommand = 0xa5;
constexpr uint64_t kTalkWarpState = V300(0x35fab50, 0), kTalkWarpPos = 0x1c0, kTalkWarpYaw = 0x1d0;
// The story's conditions about the player in PM slot 0 (pkp_world_story_players.cpp). kPlayerCell(x0 &cell, three u16) -> bit 0; the
// instruction after its call in the story's area condition and in the quests' one; kPlayerNearCreature(w0 data id, s0 radius) -> bit 0;
// two whole conditions (x0 the condition, x8 &u32 the answer); a record's run (x0 the run slot, + 0 its record).
// The story's test whether its player looks at a target, and the place in it behind the two camera vectors (server_story_camera_300.py).
// 3.0.0: the creature requests ask whether the player is near (server_request_near_300.py). Each answers in w0 bit 0:
// (w0 creature, w1 part, w2 distance) near a creature, kind 66; (x0 &creature id, w1 creature, w2, w3 distances) with a creature at another,
// kind 68; (x1 the request's entry) near enough for the scene a fulfilled request starts by itself.
constexpr uint64_t kRequestNearCreature = V300(0x68f6c0, 0), kRequestNearBoth = V300(0x68f9c0, 0), kRequestNearScene = V300(0x68c214, 0);
constexpr uint64_t kStoryCamera = V300(0x13c7d4, 0), kStoryCameraVectors = V300(0x13c870, 0);
// The points the story's records name (test bridge): the groups at *(GM + kStoryPointGroups), then kStoryPoint(group row + kStoryPointGroupRow,
// w1 point, x2 &x, x3 &y, x4 &z, x5 &u8) -> bit 0 it exists; x, y, z are cells. s16 kStoryPointGroupStage below 0: no such group.
constexpr uint64_t kStoryPoint = V300(0x17c514, 0), kStoryPointGroups = 0xe0, kStoryPointGroupSize = 0x20, kStoryPointGroupRow = 8, kStoryPointGroupStage = 0x18;
constexpr uint64_t kPlayerCell = V300(0x1277c4, 0x117838), kStoryAreaCell = V300(0x13c018, 0x129d54), kQuestAreaCell = V300(0x12cb2c, 0x11cdec);
constexpr uint64_t kPlayerNearCreature = V300(0x11ed94, 0x1106f0), kStoryMood = V300(0x13a264, 0), kStoryInYard = V300(0x13a334, 0x1280b4), kStoryThingNear = V300(0x13ad6c, 0x128aa4), kStoryRecordRun = V300(0x143860, 0x131200);
// Legendary encounter trigger (0x7e2408(this, paused, cell_ptr) -> queues event 3946): bit 2 at +0x4da marks it fired once.
constexpr uint64_t kLegendEncounter = V300(0x7e2408, 0), kLegendFiredOff = 0x4da;
// kResidentThankReady(friend part) -> bit 0: it wants to bring its thank-you gift; u32 +kResidentThankWho, whose part it is. Any thread.
constexpr uint64_t kResidentThankReady = V300(0x3eb348, 0), kResidentThankWho = 12;
constexpr uint8_t kLegendFiredBit = 0x4;
constexpr uint32_t kCondPlayerInArea = 0xbb8, kCondPlayerNear = 0xc80;
constexpr uint32_t kCondRecordDone = 1;         // [1, negate, record id]: that record of the same content is done
constexpr uint32_t kCondDugFind = 0x5aa;        // "something was dug up out of a dig spot"
// Two more whole conditions: the creature with data id u32 +8, or one with the specialty u32 +8, follows the player of this process. Both
// read the party list kPartyOwnList.
constexpr uint64_t kStoryFollowed = V300(0x139620, 0x1273a0), kStoryFollowedBySkill = V300(0x139700, 0x127480);
constexpr uint32_t kCondFollowed = 0x87a, kCondFollowedBySkill = 0x87c;
// And one about the look of the player in PM slot 0, u32 +8: 1 a disguise (kPlayerCarried), 2 the form of Rollout, 3 that of Surf.
constexpr uint64_t kStoryLook = V300(0x139ba8, 0x127928);
constexpr uint32_t kCondLook = 0x96a;
// And one about what that player holds (kPlayerHandState, kPlayerHandItem): a liquid of kind u8 +8, any when that is no kind.
constexpr uint64_t kStoryHand = V300(0x1398e0, 0x127660);
constexpr uint32_t kCondHand = 0x88e;
// Guide-tip conditions: holding any liquid (inline check in the condition switch) and creatures near the player.
constexpr uint64_t kStoryHolding = V300(0x1375a4, 0), kStoryCreatureNear = V300(0x139440, 0);
constexpr uint32_t kCondHolding = 0x889;
// The run slot: u32 the actions it ran (the record's progress keeps the number in the save), u32 how many there are, u64 -> the next one.
// The run returns 1; with actions left it is called again with the next tick, and the records behind it wait. A record whose progress
// state is 1 runs on from its number after a load. kStoryNextAction(x1 action) -> the action after it.
constexpr uint64_t kStoryRunAt = 8, kStoryRunCount = 0xc, kStoryRunAction = 0x10, kStoryNextAction = V300(0x142fd0, 0x1309a4);
// ---- a content's own saved state (pkp_contents_state.h) ----
// Each content entry keeps a 0x540-byte block in the save, found from the entry's u32 +0 (its save slot): slots 0..4 at
// R + kContentSaveCommon + slot * kContentSaveBlock (CMNDAT), 5..44 at R + kContentSaveStage + (slot - 5) * kContentSaveBlock
// (STGDAT), 45 and up at R + kContentSaveCommon. Inside: +0x330 s32 counters[32], +0x3b0 flag bits[32] (bit f & 7 of byte f >> 3),
// +0x3fc timers[16] x 0x14 (+0 float seconds, +4 u32 running). Six actions write it, and nothing else: each handler is
// (words, entry index), checks the entry (alive, status <= 2) and its argument range, then stores; no call but 0x12be94's setter
// 0x12bf24, no role test (REA / capstone of 0x12be94, 0x12bfb8, 0x12c074, 0x12c12c, 0x12c1e4, 0x12c2a4 and their cases in 0x12f690):
//   [0x1, flag 0..31, 1 set | 2 clear]   0x12be94   flag      [0xa, timer 0..15]   0x12bfb8   timer running = 1
//   [0x14, counter 0..31, n]             0x12c1e4   counter += n   [0xb, timer]   0x12c074   timer running = 0
//   [0x15, counter 0..31, n]             0x12c2a4   counter = n    [0xc, timer]   0x12c12c   timer seconds = 0
// Leaf [0xa, negate, flag, 1 set | 2 clear]: 0x1267b4 reads the bit through 0x126868(entry, flag).
constexpr uint32_t kActContentFlag = 0x1, kActContentTimerOn = 0xa, kActContentTimerOff = 0xb, kActContentTimerZero = 0xc;
constexpr uint32_t kActContentAdd = 0x14, kActContentSet = 0x15;
constexpr uint64_t kContentFlagAction = M(0x13e164), kContentTimerOnAction = M(0x13e288), kContentTimerOffAction = M(0x13e344);
constexpr uint64_t kContentTimerZeroAction = M(0x13e3fc), kContentAddAction = M(0x13e4b4), kContentSetAction = M(0x13e574);
constexpr uint32_t kCondContentFlag = 0xa, kContentFlagCount = 32, kContentCounterCount = 32, kContentTimerCount = 16;
constexpr uint32_t kContentFlagSet = 1, kContentFlagClear = 2;
constexpr uint64_t kContentSaveCommon = V300(0x6b1e10u, 0x6a54f0u), kContentSaveStage = V300(0x987c60u, 0x9659a0u), kContentSaveBlock = 0x540;
constexpr uint64_t kContentCounters = 0x330, kContentFlags = 0x3b0, kContentTimers = 0x3fc, kContentTimerSize = 0x14;
constexpr uint64_t kContentTimerRunning = 4;
constexpr uint32_t kContentSaveStageSlot = 5, kContentSaveSlotEnd = 45;
// ---- a content's "play scene" command 2000 (pkp_coop_contents.cpp) ----
// kPlayScene(cmd) queues the scene, u16 at cmd + kPlaySceneCmdScene (valid 1..kPlaySceneMax), with 0x2e6ce0. Its only caller is
// the content interpreter's case 0x12fa1c, so a call that returns to kPlaySceneFromRecord is a record's run.
constexpr uint64_t kPlayScene = M(0x13d808), kPlaySceneCmdScene = 4, kPlaySceneFromRecord = M(0x142020);
constexpr uint32_t kPlaySceneMax = 2999;   // scene ids 1..2999 (0x3ad540's bound 0xbb7 too)
// ---- an event chain that ends faded out (pkp_coop_fadeout.cpp; RE in its header) ----
// The fades: kFadeIn(s0 seconds, w0 layer, w1, w2, w3) as the runner's cleanup calls it (1.0, slot, 0, 0, 0); kFadeIsOut(layer) is
// true while that layer's fade stands out (black); kFadeBusy(layer) while a fade runs. The cleanup's tail gates (0x480124..0x4801dc):
// runner +kRunnerFlags bit 1 clear, byte FM + kFieldFadeHold == 0 (FM = *(main + kFieldMgr)), no stage-change request,
// kMinigameHalves(X) >= 2 and X + kMinigameMode >= 2 (X = *(main + kMinigame)), slot == 0xbde18() (always 0).
constexpr uint64_t kFadeIn = M(0xb84034), kFadeIsOut = M(0xb847c8), kFadeBusy = M(0xb8454c);
constexpr uint64_t kRunnerFlags = V300(0x201cull, 0x2006ull), kRunnerSlot = 0x2000;   // runner (kEventRunners above) +: u16 flags, u8 slot
constexpr uint64_t kFieldMgr = M(0x36e3e48), kFieldFadeHold = V300(0x343199ull, 0x327f19ull);
constexpr uint64_t kMinigame = M(0x36e3c28), kMinigameHalves = M(0xe2118), kMinigameMode = 0x510;
// ---- rooms: a house / the Center entered through its door (#1220; RE in pkp_coop_fadeout.h) ----
// The room manager *(main + kRoomMgr) holds one room sequence per local player p at + kRoomSeq + p * kRoomSeqSize (p 0 or 1). Sequence
// +: u32 state (0..9 entering 0x95a608, 10..19 leaving 0x95b258, kRoomSeqIdle and up (-1) idle), u32 the host's answer (-1 asked,
// 1 granted, set by 0x95d120 from AccessRoom_Response), u32 room key (the door's), f32 the game's own timer of states 2..6.
constexpr uint64_t kRoomMgr = M(0x36fb930), kRoomSeq = 0x4810, kRoomSeqSize = 0x80;
constexpr uint64_t kRoomSeqState = 0x60, kRoomSeqAnswer = 0x64, kRoomSeqKey = 0x44, kRoomSeqTimer = 0x6c;
constexpr uint32_t kRoomSeqIdle = 0x14;
constexpr uint64_t kRoomSeqSign = 0x70;   // u8: the wait took long, so the loading sign is up; step 6 then waits until it can be taken away
// Step 6 of an entry waits for a new scan of what stands around the player: kRoomScanStep(scan, w1 0, w2 0) does one step, scan =
// *(main + kFieldMgr) + kRoomScan + p * kRoomScanSize, u32 + kRoomScanState 0..3, 3 for one frame only, then from 0 again (about 28 steps).
// In play only the world step calls it. It writes its own scan and nothing else (0xa57d20 and all it calls read, verified static).
constexpr uint64_t kRoomScanStep = V300(0xa57d20, 0), kRoomScan = V300(0x341710, 0), kRoomScanSize = 0x8c, kRoomScanState = 0x10;
constexpr uint32_t kRoomScanDone = 3;
// State 4 of room enter (0xa249c8 in 3.0.0 / 0x95a608 in 2.0.1a; #1297) waits on chunk ready in **(main + kGotChunkMesh) and four
// load-gate bytes in *(main + kMotionPackMgr) (bytes 0..2 outside 1..32, byte 3 > 4).
constexpr uint64_t kChunkTableOff = 0x6000030, kChunkReadyOff = 0x600d070, kChunkSlotStride = 0xc040;
constexpr uint64_t kRoomWaitByte0 = 0x769, kRoomWaitByte1 = 0x76a, kRoomWaitByte2 = 0x76b, kRoomWaitByte3 = 0x76c;
// The rooms behind building doors are built outside every area's ground: a player with x and z at or past these stands in one.
constexpr float kRoomBandX = 76800.0f, kRoomBandZ = 89600.0f;
// The room entry 0x7b25a0(mgr, w1 player, x2 record: +8 u32 room id, +0xc u32, +0x10 u8 kind, +0x12 u8), the room exit
// 0x7b3ca0(mgr, w1 player, w2 room index + 1, ...); the host's AccessRoom_Request handler 0x54dde4(msg: +0x34 u8 member,
// +0x38 u32 room, +0x40 u8 kind 0 enter / 1 leave / 2) and a member's AccessRoom_Response apply 0x54e0ac(msg: +0x34 u32 room,
// +0x38 u8 result, +0x39 u8, +0x3a u8 granted); the answer setter 0x95d120(seq, w1, w2).
constexpr uint64_t kRoomEnter = M(0x83fa80), kRoomLeave = M(0x841180), kRoomAskHost = M(0x5b2844), kRoomAnswer = M(0x5b2b0c), kRoomAnswerSet = M(0xa274e0);
// Steps 10..19 of a sequence leave a room. The answer setter takes any answer while a sequence is not idle, whichever request it is for.
constexpr uint32_t kRoomSeqLeaving = 10;
// Sequence + kRoomSeqRoom: u32 room number - 1. Only the answer writes it for an entry the host was asked about (0 until then); an entry the
// game began alone has it from the start.
constexpr uint64_t kRoomSeqRoom = 0x4c;
// How many are in each room, on the host: room manager + kRoomCounts + (room - 1) * kRoomCountSize: u8 how many, then one u8 per member that
// is 1 while that member counts. Rooms 1..kRoomCountRooms. The enter handler adds one, the leave handler takes one without a check.
constexpr uint64_t kRoomCounts = V300(0x4910, 0), kRoomCountSize = 5;
constexpr uint32_t kRoomCountRooms = 50;
// Per-player synced room state on the player character object (+kPlayerRoomState): u8 room id at +kPlayerRoomId (0 outside, 1..50 inside).
// The player's room sequence updates it via kPlayerRoomSet(state, room); follower AI reads it to follow the leader through doors.
constexpr uint64_t kPlayerRoomState = V300(0x5540, 0), kPlayerRoomId = 0x20, kPlayerRoomSet = V300(0x4600bc, 0);
// What else the cleanup releases for its slot (RE: CAMERA-HOLD-RE). The slot hold table T = *(main + kSlotHolds), row = T + slot * kSlotHoldRow:
// kSlotHoldCount entries of {u8 flag at row + kSlotHoldFlag + 8 i, u32 kind at row + kSlotHoldKind + 8 i}, u8 row + kSlotHoldTop the entry
// 0x10a2c4 picked as the top one. A script command sets one (0x43b0e0 -> 0xc8b68, kind 6); kSlotHoldRelease(slot, s0 -1.0) clears the
// entries of kind kSlotHoldScript and re-picks the top (the cleanup 0x480100 and the script's release command are its only callers).
// Also in the cleanup: character +kCharState bit kCharEventBit cleared (0x47f3b0), the object at runner +kRunnerObject let go (0x47fa28).
constexpr uint64_t kSlotHolds = M(0x36e3e28), kSlotHoldRow = 0x40, kSlotHoldFlag = 0x18, kSlotHoldKind = 0x1c, kSlotHoldTop = 0x48;
constexpr uint64_t kSlotHoldRelease = M(0xd47a8);
constexpr uint32_t kSlotHoldScript = 6, kSlotHoldCount = 6;
// What scripts let a player hear and see, and what the same cleanups put back (3.0.0 only). kMusicStop(*(main + kMusicMgr), slot, w2 1).
// Runner + kRunnerSounds: kRunnerSoundCount looped sounds of {u16 id, u16 handle}, kRunnerNoSound when free, a handle runs up to
// kSoundHandleMax (kGlowKill(&handle, s0 -1.0) stops it). The slot hold of kind kSlotHoldScript is a sound mix by name.
constexpr uint64_t kMusicMgr = V300(0x36e3e58, 0), kMusicStop = V300(0x10b550, 0), kRunnerSounds = V300(0x1ff0, 0);
// A track's first bytes: kTrackEffectCount visual effects of {u16 handle, u16 id}, kTrackNoEffect when free. kEffectEnd(&entry, 1) ends one.
// kBodyFades: bits of what hides a body; a script's fade sets kFadeBit, its other kind kFadeSoftBit (kinds of the game's fade calls).
constexpr uint64_t kEffectEnd = V300(0xaee10, 0), kBodyFades = V300(0x25c4, 0);
constexpr uint64_t kSceneLightMgr = V300(0x36e3ec0, 0);   // main +: what a script's light command writes to without looking whether it is there
constexpr uint32_t kTrackEffectCount = 8, kTrackNoEffect = 0xffff, kEffectHandleMax = 0x7ff, kFadeBit = 4, kFadeSoftBit = 0x11;
// The choice list that marks a place (script command 0xa4, 0x497418): per answer a kind (kRunnerPlaceKinds, 4 x i32: 1 and 2 a building, 3 an
// object) and its number. While the list is open, the handler puts the lit answer's kind and number at kRunnerPlace (i8, + 4 the i32),
// remembers the answer at kRunnerPlaceLit, moves the event camera there and has a marker effect (0x307) stand on it. The camera reads
// kRunnerPlace from the runner of its slot in every frame (0x4bd724), also after the command. kTrackBox: the track's u8 slot of the box
// round the place, 0..3, kTrackNoBox when none. kTrackTimer: how long the command has waited.
constexpr uint64_t kRunnerPlaceKinds = V300(0x158c, 0), kRunnerPlace = V300(0x159c, 0), kRunnerPlaceLit = V300(0x15ac, 0);
constexpr uint32_t kRunnerPlaceBytes = 8, kTrackBox = 0x99, kTrackNoBox = 0xff, kTrackTimer = 0x90;
constexpr uint32_t kTrackWorldEffectAt = 0x20, kTrackWorldEffectStride = 6, kTrackWorldEffectCount = 3;
constexpr uint32_t kTrackWorldSoundAt = 0x32, kTrackWorldSoundNo = 0x401;
constexpr uint32_t kRunnerSoundCount = 3, kRunnerNoSound = 0x04010000, kSoundHandleMax = 0x3ff;
constexpr uint64_t kCharState = V300(0x25ceull, 0x2426ull), kRunnerObject = 0x1f50, kInputLockBytes = V300(0xb83aull, 0xa9eaull);   // kInputLockBytes: 3 bytes, lock bit id i = bit i
constexpr uint8_t kCharEventBit = 0x08;
constexpr uint64_t kTimeZonePhase = V300(0x4b0d06ull, 0x4a4402ull);   // save root +: m_eTimeZoneDirectionPhase (1: the clock tick 0x1f9e68 still fades in)
// ---- id bounds, one definition each (census A-251; pkp_coop_schema.h checks the ones the generated field table counts) ----
constexpr uint32_t kCreatureMax = 0x3ff;   // creature data ids 1..0x3ff
constexpr uint32_t kDexMax = 999, kHabitatMax = 500, kTipMax = 0x1f3;   // dex no. 1..999, habitat 1..500, tip / tutorial id 1..0x1f3
// ---- the session's doors and the start (pkp_coop_doors.cpp, pkp_coop_title.cpp) ----
// The PC's Link Play screen: u32 +kLinkMenuState its state; kLinkMenuEnter(screen, state) enters one (it calls the entry 0xf282a8).
constexpr uint64_t kLinkMenuEnter = M(0x1023a4c), kLinkMenuState = 0xa4;
// The pause menu (UI class 0xba): u32 +kPauseMenuState its state, u8 +kPauseMenuMember the member a choice names (0xff: none);
// kPauseMenuEnter(menu, state, 1) enters one (it calls the entry 0xfb9ea0).
constexpr uint64_t kPauseMenuEnter = M(0x10d13f8), kPauseMenuState = 0xa4, kPauseMenuMember = 0x108;
// That entry (x0 the menu, the new state already stored), and the states of a confirmed way out: Save & Quit waiting for its save, a
// host's Save & Quit, and Go Back Home (or, with a member, sending that member home).
constexpr uint64_t kPauseMenuEntry = V300(0x10d2340, 0xfb9ea0);
constexpr uint32_t kPauseSaveQuit = 3, kPauseHostQuit = 0xf, kPauseGoHome = 0x10;
// The UI objects: *(main+kUiOwner) +kUiList the list (8-byte entries), +kUiCount their number; the title is entry kTitleClass. The
// title object: u32 +kTitleState, u32 +kTitleResult (-1 until answered; 1 continue), u8 +kTitleInput (input on).
constexpr uint64_t kUiOwner = M(0x36e3ca8), kUiList = 0x18, kUiCount = 0x20, kTitleClass = 0x65;
constexpr uint64_t kTitleState = 0xa4, kTitleResult = 0xa8, kTitleInput = 0xb8;
// What the title does with its key guide when it leaves state 1: kKeyGuideHide(*(*(main + kKeyGuideMgr)), player, 0).
constexpr uint64_t kKeyGuideMgr = V300(0x35fa898, 0x3483fb8), kKeyGuideHide = V300(0xf4be84, 0xe577e4);
constexpr uint64_t kTitleNameMissing = M(0x10848b0); // () -> bit 0: the player's name needs the name entry before the save continues
// Save root + kSaveFlags (the CMNDAT header copy): bit kSaveUncleanExit = the last save was written online ("did not disconnect").
constexpr uint64_t kSaveFlags = 0xa0;
constexpr uint8_t kSaveUncleanExit = 0x2;
constexpr uint8_t kSaveFlagStory = 0x1;   // bit 0: story-line step action 9 sets it (L); a co-op group record field
// ---- the open screens (ui/pkp_screens.cpp) ----
// A player's open-screen stack: [[main+kUiOwner] + kUiStacks + 8 * player] -> {screen** data, u64 count}, the last entry on top (0
// entries in the world: the world HUD is not on it; the title screen, class kClassTitle, is on it before the save loads). A screen or
// widget object: +kUiId -> {u16 class, u32 instance}, +kUiChildren its children (kChildOf), +kUiSelectors -> {.., +kSelList selector**
// data, +kSelListCount u64 count}. A selector: +kSelModel -> {entries, +8 i32 entry count}, +kSelColumns i32, +kSelIndex i32 the
// selected index (row * columns + column).
constexpr uint64_t kUiStacks = 0x10f8, kUiModalCount = V300(0x1248, 0x1240), kUiId = 0x38, kUiChildren = 0x48, kUiSelectors = 0x80, kSelList = 0x8, kSelListCount = 0x10;
constexpr uint64_t kSelModel = 0x8, kSelModelCount = 0x8, kSelColumns = 0x78, kSelIndex = 0x98;
// UI classes of the screens the touch code tells apart (the id record's u16 class).
constexpr uint16_t kClassBag = 0x8d, kClassMainMenu = 0xba, kClassTalk = 0xa9, kClassRequests = 0xcb, kClassDlc = 0x16d, kClassTips = 0xdd;
constexpr uint16_t kClassTitle = 0x65, kClassDex = 0xc3;
constexpr uint16_t kClassPcTop = 0x10a;   // the PC's top page (its entry buttons)
constexpr uint16_t kClassStandTrade = 0x132;  // trading at a creature's stand: its lineup, with the plain Bag over it while the payment is picked
constexpr uint16_t kClassFuel = V300(0x4c, 0);   // generator / machine fuel screen (f_7100b78924); opens plain Bag over itself via child widget class kFuelPanelClass
constexpr uint16_t kFuelPanelClass = V300(0x37, 0);
constexpr uint64_t kFuelPanelType = V300(0x109, 0), kFuelPanelId = V300(0x110, 0);   // u8 container_type, u16 container_id written by f_7100f52ca0
constexpr uint16_t kClassRotomCd = V300(0x138, 0);   // Rotom CD menu (0x86, f_7100b7989c); moves CDs between the online bag and Rotom's type-4 creature storage
constexpr uint64_t kRotomCdActorId = V300(0xa4, 0);  // u16 Rotom's actor id on screen 0x138 (written by f_7100b7989c, read by f_710103d618/f_710103e3c4)
constexpr uint16_t kClassPhoto = 0xa2;         // photo mode: its own stack screen, no selector (a probe run)
// ---- direct selection (ui/pkp_select.cpp) ----
// A selector (above): +kSelCallback the changed callback fn(owner, arg) -> bool (true: play the move sound), +kSelOwner / +kSelArg its
// arguments, u16 +kSelSound the move sound id, u8 +kSelNoInput nonzero while it takes no input. kSelSet(selector, index, as a move)
// stores index and previous and scrolls to it (an index outside the model is not stored); it does not call the callback.
constexpr uint64_t kSelCallback = 0x18, kSelOwner = 0x20, kSelArg = 0x28, kSelSound = 0x70, kSelNoInput = 0xa5;
constexpr uint64_t kSelSet = M(0xf8efe0);
constexpr uint64_t kPlaySound = M(0x957ac);        // (player index, sound id), as the selector's input step plays the move sound
// The bag screen: i32 +kBagState (1 browsing, 3 an item carried, 5 the page slide, 6 a dialog); u8 +kBagContainer the open
// container's panel kind, 0 the bag alone (a storage box opens the same screen with its panel; ui/pkp_box_tabs.cpp reads it so).
constexpr uint64_t kBagState = 0x160, kBagContainer = 0x168;
constexpr uint64_t kBagDropDirectFlag = V300(0x146, 0x146);   // u8 on Bag 0x8d screen; nonzero disables visitor direct drop in 0xff2940
constexpr int32_t kBagBrowsing = 1, kBagCarrying = 3, kBagPageSlide = 5;   // kBagState values
// i32 +kBagGridFirst / +kBagGridLast and +kBagHandyFirst / +kBagHandyLast: selector 0's first and last index of the bag grid (the
// shown page's slots: up to 30, fewer on a smaller bag or a short last page) and of the handy bag row (0..29 and 30..39 offline with
// no container and a 40-slot bag). With no handy bag the build (main+0xfeea6c) stores -1 into both handy fields. Selector 1 is the
// bag's L / R page selector, its index the page shown.
constexpr uint64_t kBagGridFirst = 0x180, kBagGridLast = 0x184, kBagHandyFirst = 0x188, kBagHandyLast = 0x18c;
constexpr int kBagPageSlots = 30, kHandySlots = 10;   // the grid's slots per page; the handy bag row's slots (the bag and the HUD pouch)
// The main menu screen: i32 +kMenuInput 1 while it takes input; a node graph, 0x28 bytes a node {u32 id, node* up, down, left,
// right}: +kMenuNodes -> the nodes, u64 +kMenuNodeCount, +kMenuCurrent / +kMenuPrevious the node pair its d-pad handlers write.
// kMenuMoved(screen, direction) redraws cursor, highlight and title for the current node (direction matters on a page change only).
constexpr uint64_t kMenuInput = 0xa4, kMenuNodes = 0xd8, kMenuNodeCount = 0xe0, kMenuCurrent = 0xf0, kMenuPrevious = 0xf8;
constexpr uint64_t kMenuNodeSize = 0x28, kMenuMoved = M(0x10e06a8);
// The talk window screen (choice boxes): kTalkChoices(screen) -> its choice list widget (child 0x4eb, class 0x27), selector 0 the
// choices, i32 +kWidgetShown its state (kWidgetShowing, kWidgetStateShown while shown; the prompt list's states below). Its layout has
// kChoiceParts parts (kLayChoices), one window per count 2..6 (6 the most a box holds): parts 0..4 are the bottom five rows,
// bottom-aligned (count c shows parts 5 - c..4), part 5 is drawn one row above part 0 and only a 6-row box shows it (a phone log
// 2026-12-01: part 5 at y 254..362 over part 0 at 345, a 91 px pitch). Proven for counts 2, 4, 5 and 6, inferred for 3.
constexpr uint64_t kTalkChoices = M(0x10f8b54), kWidgetShown = 0x90;
constexpr int32_t kWidgetShowing = 1, kWidgetStateShown = 2;
constexpr int kChoiceParts = 6;
// The Pokedex / Habitat Dex screen (kClassDex): selector 0 the category tabs (three). Its Pokedex list is the
// child kDexList of class kClassDexList: the screen's tab change (main+0xf99920) and its other list code ask
// kChildOf(screen + 0x48, 0x560) and check the class 0xbd (static RE; 0x55f is a second 0xbd child the screen refreshes with it, the
// Habitat Dex lists are 0x561 / 0x565, class 0xb9). The list's selector 0 is the grid cursor (8 columns, set up by the list's init
// main+0xf964c0); its changed callback main+0xf9669c redraws the cells (main+0xf973a0): cell k (0..55, element 0x335 + k, the pane
// numbered k) shows entry (first row + shift) * columns + k, i32 +kSelFirstRow the first row shown, the shift (rows) by the selector's
// i32 scroll state +kSelScroll: i32 kDexRowShift[state] for states below 12 but 3, -3 for 3 and 12, else 0 (states seen at rest: 9
// after the open, run 2026-11-30).
constexpr uint32_t kDexList = 0x560;
constexpr uint16_t kClassDexList = 0xbd;
constexpr uint64_t kSelScroll = 0x90, kSelFirstRow = 0xa0, kDexRowShift = M(0x29879b4);
// i32 +kSelRows: a list selector's visible rows (Pokedex 4, Habitat Dex 3, Tips 6, Settings 3; probe run 2026-11-30).
constexpr uint64_t kSelRows = 0x7c;
// The other child lists the touch map reads (kChildOf(screen + kUiChildren, id) and its class; probe run 2026-11-30, each one's
// selector 0 the cursor and its d-pad moving it): the Habitat Dex grid (on kClassDex, 4 columns, 3 rows; 0x564 is a second 0xb9 that
// takes no input), a Pokedex entry page's tabs (three: R moved it), the Tips topic list (on kClassTips, 6
// rows), the Settings rows (on kClassSettings, 3 rows and a fourth half under the description strip).
constexpr uint32_t kHabitatList = 0x565, kDexPage = 0x561, kTipsList = 0x2cd, kSettingsList = 0x159;
constexpr uint16_t kClassHabitatList = 0xb9, kClassDexPage = 0xc4, kClassTipsList = 0xdb, kClassSettingsList = 0x5c;
constexpr uint16_t kClassSettings = 0x62;      // Settings opened from the main menu (0x61 is the title's, not mapped)
// The Habitat Dex details page (a habitat card opened, on kClassDex): child kHabitatDetails, class kClassHabitatDetails, selector 0 the
// habitat's Pokemon (count up to 6, 2 columns, 3 rows; the Habitat grid 0x565 reads not shown meanwhile). Each is a round button
// part kLayRoundButton (kHeadRoundButton, numbered 1 when selected, else 0; 216 px) in two columns, x 142 (left) and 1474 (right),
// rows from y 204 at a 218 px pitch; index = row * 2 + column (a phone probe 2026-12-01, and a phone run's taps on them).
constexpr uint32_t kHabitatDetails = 0x566, kLayRoundButton = 749005939u;
constexpr uint16_t kClassHabitatDetails = 0xc6;
constexpr float kRoundTop = 204.f, kRoundPitch = 218.f;
// Daily challenges (kClassChallenges, pushed by the PC's top-left button): the cards are child kChallengeCards, class
// kClassChallengeList (static RE 2026-11-30: the screen's code at main+0xf021ac.. asks kChildOf(screen + 0x48, 0x332) and checks 0x115).
constexpr uint16_t kClassChallenges = 0x110, kClassChallengeList = 0x115;
constexpr uint32_t kChallengeCards = 0x332;
// The PC's Shop (pushed by its top-right button; the same screen layout as kClassChallenges): its item cards are child kShopList, class
// kClassShopList (a phone probe 2026-12-01, kChildOf ids 0..0x7ff at a finger landing: selector 0 the cursor, count 177, 5 columns, 2
// rows reported and a third in view, first row and scroll state as the Pokedex list's).
constexpr uint16_t kClassShop = 0x111, kClassShopList = 0x10b;
constexpr uint32_t kShopList = 0x32e;
// The PC's item list (bottom row, middle button): its three rows are child
// kPcItemsList, class kClassPcItemsList, selector 0 (count 3, 1 column; a phone probe 2026-12-01). Each row is a kNameButton [item] of
// layout kLayPcItemsRow, 884 x 190 at x 128 (one column: a row's own x is its column), y kPcItemsTop + kPcItemsPitch * row.
constexpr uint16_t kClassPcItems = 0x12d, kClassPcItemsList = 0x149;
constexpr uint32_t kPcItemsList = 0x2e4, kLayPcItemsRow = 3777591150u;
constexpr float kPcItemsTop = 207.f, kPcItemsPitch = 210.f;
// The L / R header (layout kLayHeader, the Pokedex's, Settings', Tips'): its tab icons at the top are parts numbered by tab, their
// names' stem (the name without its number) hashed FNV-1a 32 to kHeaderTabStem (pane dump of the Pokedex, run 2026-11-30: three
// parts 200 x 90 at a 96 px pitch, centres x 864 / 960 / 1056, part n = the Pokedex's selector 0 index n).
constexpr uint32_t kLayHeader = 1538580510u, kHeaderTabStem = 1461005959u;
// The player's selected slot (the world HUD's handy bag cursor): u16 at save root + kSelectedSlot (player 1), kHandySlot0 + n the
// handy bag row's slot n. kSetSlot(player character, slot) stores it; the HUD follows after kItemBarRefresh(player index, 1, 1).
constexpr uint64_t kSelectedSlot = V300(0x140de60ull, 0x13e0990ull), kSetSlot = M(0x317340);
constexpr uint32_t kHandySlot0 = 0x78;
// kSlotOfItem(player, &item slot {vtable, u32 word, u8 count}, 1, 1) -> u16 the bag or handy slot that holds the item, for kSetSlot; 0xffff
// none (the game goes on with that slot when a placed stack runs out). kBagUse(player, &item slot, that slot, 1): that many leave the bag,
// as after the player's placing. kPlayerPutOk: u8, the held part may go where the game shows it (read while placing).
constexpr uint64_t kSlotOfItem = V300(0x317118ull, 0ull), kBagUse = V300(0x316eacull, 0ull);
constexpr uint64_t kPlayerPutOk = V300(0x3895ull, 0ull);
// kPlayerThingOk: u8, the same for a whole thing (a table, a cone); kPlayerPutOk stays 0 for those.
constexpr uint64_t kPlayerThingOk = V300(0x349bull, 0ull);
// ---- from a finger to a target (ui/pkp_touch_map.cpp) ----
// Layout ids (stable across runs and devices) of the entry panes the touch map reads, with the entry pane names it numbers.
constexpr uint32_t kLayBagGrid = 4084873301u;    // item slots (kStemItemSlot) numbered NN = 30 * page + slot
constexpr uint32_t kLayBoxGrid = 2781949366u;    // the same slots 0..19 (2 rows of 10): an open storage box's own grid, above the bag
// A standard storage box's slots: selector 0 indexes 0..19, so the bag grid starts at 20 (+kBagGridFirst; a probe run 2026-11-27 and the
// a phone run 2026-11-30: count 60, bag slot k = 20 + k). A big box (three pages of 20) is the same: its selector 0 holds the shown
// page's 20 slots (a phone probe 2026-12-01).
constexpr int kBoxPageSlots = 20;
constexpr uint32_t kLayDexList = 3762217574u;    // the Pokedex list (class 0xbd): its cells are cursor-flagged panes numbered k (kDexList)
// The child lists' cells, fixed in place while the content scrolls through them, numbered k in reading order like the Pokedex's (probe
// run 2026-11-30): the Habitat Dex cells kStemHabitatCard (0..11, 344 x 240 at a 322 x 240 pitch, the card's own part
// marks the selected one), the Tips topics kStemTip (0..5, 732 x 120).
constexpr uint32_t kLayHabitatList = 2589110226u, kLayTipsList = 3635617455u;
// The challenge cards: one instance of the card part per card shown, no number (a phone run 2026-12-01, 80 challenges,
// 3 columns, 2 rows in view and a third under the prompts): kHeadChallengeCard [item] the card, 608 x 344, at
// x kChallengeLeft + kChallengeColPitch * column, y kChallengeTop + kChallengePitch * row at rest.
constexpr uint32_t kLayChallengeCard = 1054866666u;
constexpr float kChallengeLeft = 48.f, kChallengeTop = 210.f, kChallengeColPitch = 608.f, kChallengePitch = 368.f;
// The Shop's cards: one instance of layout kLayShopCard per card shown, no number: kNameShopCard [item], 312 x 308, at x
// kShopLeft + kShopColPitch * column, y kShopTop + kShopPitch * row at rest (a phone probe 2026-12-01: 196 / 804 x 183 at first row 0,
// 196 x 182 / 500 at first row 4).
constexpr uint32_t kLayShopCard = 859201789u;
constexpr float kShopLeft = 196.f, kShopTop = 182.f, kShopColPitch = 304.f, kShopPitch = 318.f;
// Panels drawn inside the PC's screen (static reading): the environment level details' comfort lines (0x11a, drawn only while the
// details are open; the level badge of the details' own layout 2759345121 is drawn on the top page too; five lines 1386 x 128 at
// x 267 from y 378, d-pad down / up scrolls them a line, a phone run 2026-12-01) and the checkbox popup 0x109. The PC's popup 0x100's
// layout is not known: 3540116391, taken for it from the static reading, is the event badge on the Shop button (a phone probe
// 2026-12-01), drawn on the PC's own page, so it is no panel.
constexpr uint32_t kLayComfortLine = 1579343493u, kLayPcCheckbox = 3535661297u;
constexpr float kComfortPitch = 128.f;   // a comfort line's height (static reading 1386 x 128): one step of the details' scroll
// A push button part kHeadInputButton: a PC page's button (1363..1875 x 823..951, its
// screen 0x127 has no selector; A confirms it; a phone probe 2026-12-01).
constexpr uint32_t kLayInputButton = 2103664201u;
// The Shop item detail's (screen 0x10f) one button, buy: part layout kLayShopBuyButton (class 0x10e), kHeadBuyButton
// 774..1146 x 743..863 with a Confirm (A) prompt (a phone probe 2026-12-01).
constexpr uint32_t kLayShopBuyButton = 90529354u;
// Settings rows: one instance of the row part per row shown, no number: kNameSettingsRow the row (1424 x 180), rows at y kSettingsTop +
// kSettingsPitch * slot at rest; a 2 to 4 value row has a strip of layout kLaySettingsValues inside it: kStemSettingsValue value k
// left to right, kNameValueCursor on the current value (probe run 2026-11-30).
constexpr uint32_t kLaySettingsRow = 2408049848u, kLaySettingsValues = 628456233u;
constexpr float kSettingsTop = 172.f, kSettingsPitch = 190.f;
constexpr float kSettingsLeft = 248.f, kSettingsRight = 1672.f;   // the rows' x range (kNameSettingsRow 248..1672, same probe)
// A Pokedex entry page's tab strip: kStemDexPageTab k (60 x 60 at a 92 px pitch) over tab k's icon (probe run 2026-11-30).
constexpr uint32_t kLayDexPageTabs = 2602808363u;
constexpr uint32_t kLayHandyRow = 2043459221u;   // the same slots 0..9: the bag's handy bag row and the world HUD's quick pouch
constexpr uint32_t kLayMainMenu = 2816112205u;   // kStemMainMenuNode N, N = the node
constexpr uint32_t kLayChoices = 936515796u;     // kStemChoicePart N, six parts (kChoiceParts): index as touch_map's choice_index
constexpr uint32_t kLayRequests = 1923091978u;   // kStemRequestCard N, N = selector 0's index
constexpr uint32_t kLayDlc = 2862752903u;        // kStemDlcTile N (selector 0), kStemDlcButton M (selector 1 = M + 1)
// The PC (kClassPcTop): its buttons are parts of layout kLayPcTopRow (the top row, two: selector 1's
// columns) and kLayPcBottomRow (the bottom row, three: selector 2's), one kNamePcTopRow / kNamePcBottomRow [item] per
// instance; selector 0 is the row (a probe run 2026-11-27).
constexpr uint32_t kLayPcTopRow = 993504250u, kLayPcBottomRow = 1550248833u;
// The bag's carried stack (an item picked up with Swap): its own layout, kNameFrame its root, a tile,
// kNameDragIcon, kNameDragCount the count; drawn above the right of the cursor's slot (a phone run 2026-11-30).
constexpr uint32_t kLayDragItem = 3437266175u;
// Photo mode's round buttons: kNameButton [item] instances, five: Y (frame), X (selfie), A (the shutter), left to right, each with a glyph
// pane, and two small ones beside Y and X with none. The glyph panes all have one name (kHeadKeyGlyphWide; the game sets each
// one's sprite), so the button is the instance's place (a phone run 2026-11-30); the drawn disc is kNamePhotoDisc (Y, X) or kNamePhotoShutterDisc (A).
// The zoom bar's ZL / ZR glyphs are panes of another layout, named alike.
constexpr uint32_t kLayPhotoButtons = 1366979507u;
// The key guide action of the world's put-away prompt (B), shown while an item is in hand.
constexpr uint16_t kActionPutAway = 26;
// The bag's drop prompt (+): drops the selected stack at the player's feet, no picker or confirm (a desktop test 2026-12-01). The storage
// box's prompt sets have none (a phone shot). The touch modes give it no grown or finger margin; mode 2 presses it only
// after a hold (ui/pkp_menu_touch.cpp).
constexpr uint16_t kActionDrop = 136;
// A key guide row holds an input action and a label id (key_guide::record reads them). Game 3.0.0 moved both fields and widened the
// label to 16 bits; the rows 2.0.1a has kept their labels and actions. A row asks for a hold when its label is one of
// kGuideHoldLabels: Y's pull and retrieve (20, 30), the bag's sort (120), D-up's part ways (123), A's visualize (177), ZL's focus
// (234). The action alone cannot tell them: the sort shares X's a130 with the swap, pull a153 with pick up.
// The offsets of the action and the label in the row's record, and whether the label is a u16 (else a byte):
constexpr uint32_t kGuideAction = V300(2u, 0u), kGuideLabel = V300(0u, 4u);   // the action's and the label's offset in the record
constexpr bool kGuideLabelWide = V300(true, false);                           // the label is a u16 (else a byte)
constexpr uint16_t kGuideHoldLabels[] = {20, 30, 120, 123, 177, 234};
// Key guide labels by meaning (static reading of the label table LD 4655; several labels share a word), for mode 2's prompt icons
// (ui/pkp_touch_feedback.cpp): close, back or quit; confirm; info or details; favourite; sort; settings.
constexpr uint16_t kGuideCloseLabels[] = {2, 3, 5, 58, 59, 67, 178};
constexpr uint16_t kGuideConfirmLabels[] = {4, 6, 63, 93, 205, 227};
constexpr uint16_t kGuideInfoLabels[] = {64, 76, 82, 111, 167, 212, 237};
constexpr uint16_t kGuideFavoriteLabel = 75, kGuideSortLabel = 89, kGuideSettingsLabel = 216;
// The world's interaction cross (the A / Y / X bubble beside a resident, Leave at the house exit; key guide cross 0x83): layout 291948134,
// kNameFrame its body (the large key and the three faint ones), kHeadCrossBackdrop + <set> its backdrop under the key and
// the text. Only the shown set's panes are drawn (a probe run). Also found by the pane scan beside the house exit
// bubble (x panes while it showed: the one layout id present only then).
constexpr uint32_t kLayBubbleCross = 291948134u;
constexpr uint32_t kLayMoveHud = 1387503661u;    // the world HUD's move wheel, bottom right: kNameMoveCentre = its centre (ZR, use the move)
// Pane names the touch map matches, hashed FNV-1a 32 (ui/pkp_menu_picture.h): kName* the whole name, kStem* the name without its
// trailing number (the number is the part's), kHead* its first `len` bytes (pane dumps and probe runs 2026-11-27 .. 2026-12-01).
struct NameHead { uint32_t hash; size_t len; };
constexpr uint32_t kNameFrame = 32807288u;           // a part's frame (its root): as wide as the longest text the part may hold
constexpr uint32_t kNameButton = 155426747u;         // a part's button pane (a PC item list row; the photo buttons' instances)
constexpr uint32_t kNameMoveCentre = 3510864501u;    // the move wheel's centre (kLayMoveHud)
constexpr uint32_t kNamePcTopRow = 2569326287u, kNamePcBottomRow = 2384772478u;   // the PC's buttons, per row part
constexpr uint32_t kNameShopCard = 859770681u;       // a Shop card (kLayShopCard)
constexpr uint32_t kNameSettingsRow = 4286629693u;   // a Settings row's frame (kLaySettingsRow)
constexpr uint32_t kNameValueCursor = 2748116859u;   // the marker on a Settings value strip's current value (kLaySettingsValues)
constexpr uint32_t kNameGaugeBar = 2718253064u, kNameGaugeKnob = 1981676328u;   // a Settings slider's bar and knob
constexpr uint32_t kNameDexPageL = 3235539828u, kNameDexPageR = 2614182138u;   // a Pokedex entry page's own L / R
constexpr uint32_t kNameHeaderL = 2914723992u, kNameHeaderR = 3149610658u;     // the L / R header's page buttons
constexpr uint32_t kNameKeyGuidePill0 = 2964010325u; // a key guide part's pill, instance 0 (a prompt's backdrop, never an entry)
constexpr uint32_t kNameDragIcon = 831974634u, kNameDragCount = 887662785u;   // the carried stack's icon and count text (kLayDragItem)
constexpr uint32_t kNamePhotoDisc = 3386197382u, kNamePhotoShutterDisc = 364106635u;   // a photo button's drawn disc (Y, X; the shutter A)
constexpr uint32_t kStemItemSlot = 923379525u;       // an item slot: bag grid, storage box grid, handy bag row, HUD pouch
constexpr uint32_t kStemMainMenuNode = 2111442524u;  // a main menu icon (kLayMainMenu), N = the node
constexpr uint32_t kStemChoicePart = 1626259655u;    // a choice part (kLayChoices), N = 0..5 (kChoiceParts)
constexpr uint32_t kStemRequestCard = 544788199u;    // a Requests card (kLayRequests), N = selector 0's index
constexpr uint32_t kStemDlcTile = 245124790u, kStemDlcButton = 4196290977u;   // DLC: a tile (selector 0 N), a button (selector 1 N + 1)
constexpr uint32_t kStemHabitatCard = 1847529947u, kStemTip = 37125696u;      // a Habitat Dex cell, a Tips topic (numbered k)
constexpr uint32_t kStemDexPageTab = 479005959u;     // a Pokedex entry page's tab hit area (kLayDexPageTabs), k = the tab
constexpr uint32_t kStemSettingsValue = 188509788u;  // a Settings value strip's value k, left to right (kLaySettingsValues)
constexpr NameHead kHeadGroup = {3241650433u, 5};          // a grouping pane (no drawn entry of its own)
constexpr NameHead kHeadRoundButton = {1620731481u, 15};   // a habitat's round Pokemon button (kLayRoundButton)
constexpr NameHead kHeadChallengeCard = {155605183u, 19};  // a challenge card (kLayChallengeCard)
constexpr NameHead kHeadBagPage = {524510031u, 18};        // the bag's own L / R page buttons (left half L, right half R)
constexpr NameHead kHeadBoxPage = {3569542384u, 27}, kHeadBoxPageInner = {2954084914u, 24};   // a big box's own L / R (kLayBoxGrid)
constexpr NameHead kHeadKeyGuidePill = {2350543010u, 21};  // a key guide part's pill, drawn kPillMargin inside its pane
constexpr NameHead kHeadKeyGlyph = {3013365931u, 9}, kHeadKeyGlyphWide = {2280016886u, 11};   // a button glyph (two part families)
constexpr NameHead kHeadKey = {3561374648u, 8};            // any key pane of a key guide part
constexpr NameHead kHeadCrossBackdrop = {1755638872u, 32}; // the interaction cross's backdrop under the key and the text (+ its set)
constexpr NameHead kHeadInputButton = {2406722854u, 15};   // a push button part's button (kLayInputButton)
constexpr NameHead kHeadBuyButton = {2896524413u, 14};     // the Shop item detail's button (kLayShopBuyButton)
constexpr NameHead kHeadChoiceWindow = {893618954u, 16};   // a choice box's window, one per count 2..6 (kLayChoices)
constexpr NameHead kHeadTalkArrow = {2442164028u, 14};     // the talk window's advance arrow
constexpr NameHead kHeadWindow = {2638302034u, 4};        // a window sprite pane (a key guide pill, a backdrop)
constexpr NameHead kHeadGroupAny = {4147353540u, 4};      // a grouping pane, by its name's first four bytes
// The move wheel screen (L held, screen class 0xd8; found by x panes with the wheel open): 8 slots (its [item] panes)
// on a ring centred near canvas 960, 504, clockwise from the top; a learned move's slot holds an icon instance (kLaySkillIcon), an empty one does not.
constexpr uint32_t kLayMoveWheel = 3265178779u;
constexpr uint32_t kClsWheel = 0xd8;           // the wheel screens' class (move wheel, emote wheel; screens::Top::cls)
// Screens with no adapter where a tap beside the screen must never press B, whatever prompts they draw (touch map's unmapped outside,
// classes from the static reading): the minigames 0x99, text input 0x4c / 0x37, the passcode keypad 0x165 /
// 0x167 / 0x168 and character creation 0x13b / 0x140. The title is a kind of its own (screens::Kind::Title).
constexpr uint32_t kClsNoOutside[] = {0x99, 0x4c, 0x37, 0x165, 0x167, 0x168, 0x13b, 0x140};
// The amount picker (how many to craft, take, put in: screen class 0x2d, static reading): d-pad up / down step its number (+ / -).
constexpr uint32_t kClsAmountPicker = 0x2d;
// The bag's inline handy bag display toggle (hide it / always show it, the right stick's click, action a247; it opens a
// Yes / No talk): layout 4181028139 (sub 6), its pill (layout::kNameKeyGuidePill0) at 1346,667..1618,739 (desk pane dump). The
// bag fills it outside the key guide hook, so no prompt record knows its button.
constexpr uint32_t kLayHandyToggle = 4181028139u;
// The key guide part (one instance per entry of a key guide widget, ui/pkp_key_guide.h): its frame (kNameFrame), its pill
// (kHeadKeyGuidePill, instance 0 kNameKeyGuidePill0), the glyph (kHeadKeyGlyph) and two label text panes. Two-button prompts (a bag
// prompt while a stack is carried, a handy row prompt on ZL + Y) are another layout with the same pill name, drawn in the row with no
// fill reported by the key guide hook (a phone run).
constexpr uint16_t kActionChangeMoves = 246;   // L (the wheel key, action 246)
// The part layout of a move's icon (x panes): one instance in the world HUD's move wheel at its centre button (the current move) and one in every
// learned slot of the move wheel screen (an empty slot has none). Its picture pane (kind 1 or 3 at kPaneKind) carries the sprite's UV record (kPaneTexture):
// the HUD's equals that of the slot showing the same move.
constexpr uint32_t kLaySkillIcon = 4022056759u;
// ---- the world's prompt list held shown (ui/pkp_touch_guide.cpp) ----
// The bottom-left prompt list (Bag, Menu, ...) is the UI object of class kClassPromptList in the kUiOwner list: entry -> holder ->
// {widget** data, u64 count}, data[player]; vtable main+kPromptListVtable. i32 +kWidgetShown its state: 1 showing (in-animation),
// 2 shown, 3 hiding (out-animation), 4 hidden (main+0xeaeea0), 0 before its first show. Its frame update (main+0xf62efc) hides it
// while kHudAllows(player) is false or the player's state lacks the "guide may show" bit (walking, acting), and while its timer f32
// +kPromptListTimer (seconds, reloaded from data, about 4.2, while that holds) runs down after; then it calls kWidgetShow(widget)
// (it asks the widget's vtable slot 0x30 first; plays the in-animation +0x20, or with none jumps to 2). kWidgetPlayer(widget +
// kWidgetPlayerArg) -> the player index the update passes to kHudAllows (true while class 0x8c's widget is up and active).
constexpr uint16_t kClassPromptList = 0x73;
constexpr uint64_t kPromptListVtable = M(0x34ae910), kPromptListTimer = 0xa4;
// u8 widget + kPromptListCamera: set while the right stick click changes the camera distance here (its chooser main+0xf6290c lists
// the camera distance prompt and hides the run prompt while it is set; the feeder, vtable slot 5 main+0xf62e0c, writes it from the
// player's zone test main+0x4af08)
constexpr uint64_t kPromptListCamera = 0xa8;
// The feeder's source: the local player's class (vtable main+kPlayerVtable) slot kPlayerInZone (main+0x2df72c): bool (player) "stands
// inside a zone" ([[main+0x3561710] + 0x98], main+0x4af08 with its position). The flag itself goes stale while mode 2 holds the list
// hidden (phone run: 0 in the house and outdoors; the feeder runs only while the widget is active)
constexpr uint64_t kPlayerVtable = M(0x3399e18), kPlayerInZone = V300(0x240ull, 0x238ull);
constexpr uint64_t kWidgetShow = M(0xf69a68), kHudAllows = M(0xb9cc88), kWidgetPlayer = M(0xb52398), kWidgetPlayerArg = 0x30;
// kWidgetHide(widget, 0): no-op in states 0 / 4, else plays the out-animation (+0x28, state 3).
constexpr uint64_t kWidgetHide = M(0xf691c0);
// The handy bag row's key guide ids (rows of the key guide table) that mode 2 drops (ui/pkp_touch_guide.cpp): found by a log of
// the row widget's entries (key_guide::Entries) and each id's table row: idle {250 (action 141, ZL, label 47), 175 (action 246, L,
// label 163)} drawn as the take-out and the move change prompts; a berry in hand {0 (the item verb), 128 (action 26, the
// put-away prompt), 121 (action 141, label 142, the put-in-bag prompt), 175}.
// Id 0 is the in-hand item's verb (its use prompt), whose text the game sets by another path than the key guide fill.
constexpr uint16_t kGuideChangeMoves = 175, kGuideTakeOut = 250, kGuideItemVerb = 0;
// The put-away prompt of that row, and a place verb of the interaction cross (action 6, A).
constexpr uint16_t kGuidePutAway = 128, kGuidePlace = 170;
// "Switch" (its own action is not the bar's), and the action of the right stick pressed.
constexpr uint16_t kGuideSwitch = 23, kActionRightStick = 247;
// Of the world's prompt list: "Run" (action 55, B held) and "(Hold) Focus" (action 141, ZL, as the take-out's). Action 54 is the left stick pressed: while
// walking it runs, too, and goes on until the stick is let go.
constexpr uint16_t kGuideRun = 7, kGuideFocus = 15, kActionRunStick = 54;

// ---- gimmick ownership, the tester log (pkp_coop_owner.cpp) ----
constexpr uint64_t kPlacedObjects = M(0x36e3c30);      // [main+]: the placed-object manager (its map at +0x46d0)
constexpr uint64_t kPlacedObjectAt = M(0x7daea0);    // (manager, x, y, z) -> the placed object at the cell, 0 when none
// ---- the story's materials drop (pkp_coop_deposit.cpp, pkp_coop_records.cpp; modding-docs coop-v2/role-census/build/
// materials-deposit.md): class 0x326dc98, placed kind 0x1d9, container type 0x11 (one record, slots 1295..1297 of the common store) ----
constexpr uint64_t kDropClass = M(0x33daa28);        // main +: the class's vtable
constexpr uint16_t kDropKind = 0x1d9;
constexpr uint8_t kDropType = 0x11;                 // its container type (gimmick +0x4b)
constexpr uint64_t kDropStage = 0x4a, kDropScreen = 0x4c, kDropTimer = 0x50;   // gimmick +: u8 stage, u8 screen up, f32 open timer
constexpr uint64_t kDropUse = M(0x877464);             // (g, player selector): the class's use after the press's free check
constexpr uint64_t kDropBlock = M(0x877be0);           // (g, open): the block's open state, as the use and the close set it
constexpr uint64_t kDropClose = V300(0x876460, 0x7e67c0);  // (g): the class's close, once its screen is over. Up to kDropConfirmed, where w0 bit 0 says
constexpr uint64_t kDropConfirmed = V300(0x8765dc, 0x7e693c);   // whether the player confirmed, it only puts the object back; after it come step and scenes
constexpr uint64_t kGimmickKey = 0x18, kGimmickHolder = 0x20;   // gimmick +: u16 x, y, z; u8 the member that has it, 0xff nobody
constexpr uint64_t kPlayerEvent = M(0x7d7820);         // (event, on, ptr, selector, 0): the use's and the close's event 0xf
constexpr uint64_t kDropEventPtr = M(0x35fa540);       // GOT: the pointer the close passes to kPlayerEvent as x2
constexpr uint64_t kSceneQueue = M(0x3156c0);          // (selector, scene, &u16, -1, 0, 0, 0, 0; stack u8 +0, u16 +8, u8 +0x10)
// The introduction of the free-build town (stage kPaletteTown), two events without a scene: the first start of its computer, where the
// player names the town, and the Professor's talk once the computer is closed. The second one's callback gives the Professor a home and sets
// kTownStarted, without which the town has no limited-time events. The game leaves both out in a session (0x864c2c, 0x863fc4).
constexpr uint64_t kEventQueueAdd = V300(0x25c620, 0);              // (selector, event, &u16, callback's number, 0, 0, 0, 0) -> 1 taken
constexpr uint32_t kTownFirstStart = 0xec5, kTownFirstStartCallback = 0x95, kTownWelcome = 0xbc5, kTownWelcomeCallback = 0x99;
constexpr uint64_t kTownFlags = V300(0x6ed4b8u, 0x6cfdd8u);           // save root +: u32
constexpr uint32_t kTownStarted = 0x2000;
// Scenes the game queues at the place where a player acted, not from the story. The game plays some only once: `once` is the mark it sets then,
// in the u32 at save root + `marks`.
struct PlayerScene {
    uint32_t scene;
    uint32_t marks = 0, once = 0;
};
constexpr uint32_t kReaderScene = 1932;
inline constexpr PlayerScene kPlayerScenes[] = {
    {49},           // inspecting a creature trace before the Habitat Dex is unlocked
    {75},           // the call after the first area gate opens
    {2687}, {2688},   // a gate turns the player away
    {1931}, {kReaderScene},   // the card reader refuses, or accepts: that scene's script operates the two objects the reader is for
    // The first time a player gets a certain item (kBagGiveFunnel).
    {2685, kTownFlags, 1u << 14}, {2686, kTownFlags, 1u << 21}, {2689, kTownFlags, 1u << 31},
    {56, kTownFlags + 4, 1u << 1}, {1371, kTownFlags + 4, 1u << 3}, {2294, kTownFlags + 4, 1u << 21}, {2415, kTownFlags + 4, 1u << 23},
};
constexpr const PlayerScene* player_scene(uint32_t scene) {
    for (const PlayerScene& s : kPlayerScenes)
        if (s.scene == scene) return &s;
    return nullptr;
}
// The names of the areas: save root + kAreaNames + stage * kAreaNameStride: char[kAreaNameBytes], then at + kAreaNameLanguage u32 the language it
// was typed in (0..8; others: no name is shown). In a session the free-build town's is read from NM + kNetTownName instead, laid out the same.
constexpr uint64_t kAreaNames = V300(0x6f53d0, 0), kAreaNameStride = 0x34, kAreaNameBytes = 0x29, kAreaNameLanguage = 0x2c;
constexpr uint64_t kNetTownName = V300(0xb663c, 0);
// The game's keyboard: (mode, char* text, size, options) -> bit 0: typed. It waits for the answer. Options: char* header, char* guide,
// u16 fewest and most characters.
constexpr uint64_t kAskText = M(0x1277be0), kAskTextGuide = 0x10, kAskTextMin = 0x18, kAskTextMax = 0x1a, kAskTextOptions = 0x20;
constexpr uint64_t kSceneActorPtr = M(0x35f98a0);      // GOT: the u16 the close passes by address as x2 of kSceneQueue
constexpr uint64_t kStoreSlice = M(0x61a9c4);          // (holder, type, id, temp, &first, &count) -> the store the slice is in
constexpr uint64_t kStoreHolder = V300(0x1401df0ull, 0x13d4920ull);        // save root +: the item holder (common store at +0x1050)
constexpr uint64_t kFlagTest = M(0x34484);             // (flag) -> bit 0: the save's flag is set
constexpr uint64_t kDropTest = M(0x622594), kDropTestArg = V300(0x16f5430ull, 0x1718bb0ull);   // (save root + arg) -> bit 0: stage 8's condition (category 0x13)
constexpr uint64_t kSaveDrop = V300(0x758f30ull, 0x73b258ull);          // save root +: m_rocketHouse (2 x 16 B): +0 u32 x | y << 16, +4 u16 z,
constexpr uint64_t kSaveCampaignHistory = V300(0x6ec2c0ull, 0x6cec38ull); // save root +: m_eventCampaignHistory, 15 slots x 6 B (slot 0 unused, areas 1..14):
constexpr size_t kCampaignHistoryBytes = 0x5a;      //   byte 0 bit 0 / bit 3 read by the campaign creatures' talk test 0x29d910 / 0x284660
constexpr size_t kDropRecordBytes = 0x20;           //   +8 u32 electricity (category 1), +0xc u16 the rocket's phase
constexpr uint64_t kDropRecordStage = 0xc;
// The drop's screen, one object of the UI: *(*(main + kUiOwner) + kDropPanel), + kDropPanelState u32 (0 closed, 1 the player chooses, 2 to 4 the
// screens over it, kDropPanelDone over), + kDropPanelType u8 and + kDropPanelId u16 the container, + kDropPanelConfirmed u8 the player confirmed.
constexpr uint64_t kDropPanel = V300(0x11e0, 0x11d8), kDropPanelState = 8, kDropPanelType = 0xd, kDropPanelId = 0xe, kDropPanelConfirmed = 0x5a;
constexpr uint32_t kDropPanelDone = 5;
constexpr uint64_t kContainerIdAt = V300(0x7db0c0, 0x753420);   // (type, x, y, z, &u16 row, &u16 id) -> bit 0: a container of the type stands there
constexpr uint64_t kDropStagesTable = V300(0xb10ull, 0xa20ull);        // data-table manager +0x10 +: #1108, the stages (16 B rows)
constexpr uint64_t kDropItemsTable = V300(0x438ull, 0x3d0ull);         // data-table manager +0x10 +: #514, u16 item and u8 category per row (101 rows)
constexpr uint64_t kPlayedScenes = V300(0x4af1f0ull, 0x4a2cecull);        // save root +: m_playedContentsSkitFlag, scene s at bit s & 7 of byte s / 8
// ---- co-op, a creature's talk record (pkp_coop_talkrec.cpp): 0x38 bytes per chara (< kFriendCount), save root + ----
constexpr uint64_t kTalkRecOwn = 0x93ba0, kTalkRecHostCopy = V300(0x1526a78ull, 0x15567a8ull), kTalkRecCloud = V300(0xb040a8ull, 0xae5138ull), kTalkRecSize = 0x38;
constexpr uint64_t kTalkRecArmed = 0x10;   // u8, set by script callback slot 195 (0x4ae68c), read by conditions 29 / 31 of main+0x34c3060
// talk record + : m_TalkComponentSaveParam (+8 f32 walk-up timer, +0xc u16, +0xe / +0xf / +0x10 / +0x11 u8, +0x12 pad); the story
// skit fields follow from +0x14 (serializer 0x5eb6c0)
constexpr uint64_t kTalkRecParams = 0x8, kTalkRecParamBytes = 0xc;
constexpr uint32_t kTalkRecEnd = kTalkRecOwn + kFriendCount * kTalkRecSize;
// The professor's story talk lies on its own (save root +): f32 timer, u8 timer on, u16 scene, u16 content. A visitor's game reads it here too.
constexpr uint32_t kProfessorTalk = V300(0x97deb4, 0x95bbf4), kProfessorTalkEnd = V300(0x97debe, 0x95bbfe);
// ---- co-op stage mode (pkp_coop_stage.cpp): the save and area-load points of Cloud Island's record set (m_saveStage, STGDAT) ----
// The pre-save fixups (R): called by the autosave snapshot 0x5ae428 (game thread) and by the serialize 0x5aa0e0 for every save type
// but 5 (TaskMgr thread), before either copies the save data.
constexpr uint64_t kPreSave = M(0x612ee4);
// The save request (MGR, req*, mode, flag), game thread: the type-5 CMNDAT saves (menu save, save_now, the pause menu's Save and
// Quit), which 0x5aa0e0 later serializes from live data without the pre-save fixups.
constexpr uint64_t kSaveRequest = M(0x25d82c);
constexpr uint32_t kSaveModeAlbum = 1;   // its mode that writes only the photo album (G00/SCSHDAT.BIN), from live data
constexpr uint64_t kSaveReqHome = 0xa4;   // save root + : u8 that the game's own requests carry at req + 5
// A stage data load posted (job, &GM+0x18, mode, slot), from the loader 0x241b20 (0x241cf0 / 0x241e14) and the boot load 0x2458c0:
// mode 0 with the entry kind (x1 + kLoadEntryKind, GM+0x24) 1 reads a visited area's STGDAT, which replaces all of m_saveStage, the
// Cloud set included. u8 [x1] is the load's stage.
constexpr uint64_t kLoadJob = M(0x610d48);
constexpr uint64_t kLoadEntryKind = 0xc;
// The post-STGDAT-load fix-up (R), called from stage start 0xb2920 (at 0xb29d4) only when GM+0x24 == 1, before the actors spawn.
constexpr uint64_t kLoadFixup = M(0x6182c0);
constexpr uint64_t kArrivalEvent = M(0x25f6bc);   // the stage loader's arrival step: w1 = event 0x1084 / 0x1085 before the start 0x2400e0 (#1200)
// ---- the area entry and the trip window (pkp_coop_entry.cpp; modding-docs coop-v2/sync-overhaul RE-Q1-Q2-stage-entry.md) ----
// The trip act step (record): files every trip of a record (only caller 0xbb22c); u32 record + kTripActKind is the record's kind
// (0 offline move, 1 host move, 2 member move, 5 planned trip, ...). It sets GM+0x50 = 1, so the loader reads CMNDAT again.
constexpr uint64_t kTripAct = M(0xc7320);
constexpr uint64_t kTripActKind = 4;
// The stage play start (GM), loader state 0x13 (0x241f00, its one caller): game thread, once per stage entry on every process, after
// the loads and the join sync and before the first contents notice and tick.
constexpr uint64_t kPlayStart = M(0xbdb40);
// Loader state 0xc's step (GM; its one caller 0x2421c8): game thread, after the CMNDAT read and the join sync, before the stage
// start 0xb2920 (GmSetupSub, state 0xd); no character or world yet.
constexpr uint64_t kStageData = M(0xbc0b4);
// Game state: u32, the entry's load kind (copied from the trip's +0x54 at 0x241968): 1 the own stage file, 2 a visitor (no STGDAT).
constexpr uint64_t kStateLoadKind = V300(0x3cull, 0x24ull);
// ---- a player's leave and drop, a lost session (pkp_coop_drop.cpp; modding-docs coop-session/LEAVE-DOORS-RE.md, DISCONNECT-RE.md) ----
// The trip filers (main offsets of their entries): 0xbd45c(record, reason, member, flag) files a leave or a send-home, 0xbdc68(record)
// the host's Close the Connection; both file only while the record's u32 phase (game state + kTripRecord) is >= kTripRecordReady.
constexpr uint64_t kFileTrip = M(0xc799c), kCloseTrip = M(0xc81cc);
constexpr uint64_t kTripRecord = V300(0x43c3e0ull, 0x3bb600ull);
constexpr uint32_t kTripRecordReady = 5;
constexpr uint32_t kTripRecordLeft = 4;   // the record's phase once the move is certain: the leave sequence has been started
// Only 3.0.0: the spot the game remembers for an arrival, in the game state. Set by the stage loader before the player is placed; while
// kStateArrivalSet is 1 the once-a-second pass over the creatures measures from kStateArrivalSpot (4 x f32), not from the own player.
// The player's warp and the end of an event clear it.
constexpr uint64_t kStateArrivalSet = V300(0x18ull, 0ull), kStateArrivalSpot = V300(0x20, 0);
// Return addresses into the filers' callers: the pause menu's 0xbd45c call (state 0x10: reason 0 the host disbands, 4 a teammate
// leaves; doors refuse reason 2) and the kick handler 0x5483a0's (RequestRejectMember: reason 1, kind 8 home).
constexpr uint64_t kPauseFileReturn = M(0x10d2be0), kKickFileReturn = M(0x5accbc);
constexpr uint32_t kTripDisband = 0, kTripLeave = 4;
// kStateAutosaveFlags: a save was asked for now (the autosave starts it at its next step).
constexpr uint32_t kAutosaveAskedNow = 0x4;
// The network manager NM = *(main + kNetManager); NM + kNetQualityTimer: f32 seconds a member's ping has been over 1499 (0x53ca60;
// at 20 s it self-disconnects, reason 0).
constexpr uint64_t kNetManager = M(0x36e3f68), kNetQualityTimer = V300(0xb662cull, 0xb3374ull);
// NM + kNetPending: u64 the reliable-send queue's count (0x53be50 self-disconnects at more than 511). The self-disconnect's own fields
// (0x5373b8 arms them): NM + kNetCutState u32 (0 armed, 1 leaving, 2 left, -1 idle) and kNetCutReason u32 (0..9); kNetStartFsm u32 the
// online start-up step (the arm needs >= 6); kNetOwnIndex u8 this player's member index (pkp_coop_cutoff.cpp).
constexpr uint64_t kNetPending = 0x28, kNetCutState = V300(0xb6618ull, 0xb3360ull), kNetCutReason = V300(0xb661cull, 0xb3364ull), kNetStartFsm = V300(0xb6604ull, 0xb334cull), kNetOwnIndex = V300(0xb6639ull, 0xb3381ull);
// NM + kNetHostIndex: u8 the session host's member index, 0..3 (> 3: no host; modding-docs coop/online/SESSION-RE.md 1).
constexpr uint64_t kNetHostIndex = V300(0xb6638ull, 0xb3380ull);
// The same step's results: the level (u32; 0 good, 1 and 2 "unstable", 3 the warning before the game's self-disconnect), the signal bars (f32), the worst
// member's loss (10000 minus its received / sent ratio in 1/10000, i32) and ping (ms, i32).
constexpr uint64_t kNetQualityLevel = V300(0xb6624ull, 0xb336cull), kNetQualityBars = V300(0xb6628ull, 0xb3370ull), kNetQualityLoss = V300(0xb6630ull, 0xb3378ull), kNetQualityPing = V300(0xb6634ull, 0xb337cull);
// Error 3103: KTGL_ONLINE_E_SESSIONP2P_NETWORK_LOST, the result 0x547278 shows when the session's network is gone.
constexpr uint32_t kErrorSessionLost = 0x80401103;

// The party manager PG = *(main + kPartyManager): the creatures following the players. Its lists start at PG + kPartyLists, each
// kPartyListSize bytes (+0 the u16 actor ids, +8 u64 their count): lists 0..kPartySlotLists-1 the creatures each session player
// invited, by the player's session slot (on every process); list kPartyStoryList the story's followers of this process's own
// player (never sent); list kPartyOwnList every follower of this process's own player (0x373f58 returns it).
constexpr uint64_t kPartyManager = M(0x36e88f8), kPartyLists = 8, kPartyListSize = 0x28;
constexpr uint64_t kPartySlotLists = 4, kPartyStoryList = 9, kPartyOwnList = 10;
// By member: what the host keeps, and what a visitor was last told. kPartyOfflineList: the own player's while no session runs.
// kActorIdNone: u16, what an empty entry and "no leader" hold (filled at run time).
constexpr uint32_t kPartyHostLists = 0, kPartyToldLists = 4, kPartyOfflineList = 8;
constexpr uint64_t kActorIdNone = V300(0x3653fa8, 0x34d1c68);
constexpr uint32_t kPartyMax = 5;   // creatures one player can lead; the length of a list
// The visitor's request, a "RequestPartyNPC": the leader's and the creature's actor id (u16), join or stop (u8), every follower stops (u8).
constexpr uint32_t kPartyRequest = 0x0fa91e5cu;
constexpr uint64_t kPartyReqLeader = 0x34, kPartyReqCreature = 0x36, kPartyReqJoin = 0x38, kPartyReqAll = 0x3a;
// A hit or a splash on a creature or a player, sent by the game that owns the attacker to the one that owns the target ("DamageToCharacter").
constexpr uint32_t kCharacterHit = 0x0b6954d9u;
constexpr uint64_t kHitAttacker = 0x38, kHitTarget = 0x3a;   // u16 actor ids
// The follow rows: one per character in the player's own save (save root + kFollowRows, index = the character's save index, the
// u32 at its party block +0xc; an index of kFollowRowCount or more reads row 0), byte kFollowRowStory the story's mark of a
// follower. A visiting game reads the host's rows in its mirror (kFollowRowsVisiting), Cloud Island its own copy.
constexpr uint64_t kFollowRows = 0x23c3d0, kFollowRowsVisiting = V300(0x16cf2a8ull, 0x16fefd8ull), kFollowRowSize = 0x10, kFollowRowStory = 0xa;
constexpr uint32_t kFollowRowCount = 0x41a;

// ---- world server mode (runtime/games/pkp/world; modding-docs world-server/gate0 G0.1, G0.5, G0.6) ----
// The player manager's player objects: PM + kManagerPool + slot * kPlayerObjectSize (spawned in place); PM + kManagerIdCount i32 the
// players' id count; PM + kManagerKind2 + 8 * i (i < kManagerKind2Count): the kind-2 actors (residents), non-empty once a stage is up.
constexpr uint64_t kManagerPool = 0x10, kPlayerObjectSize = V300(0xb9a0ull, 0xab10ull), kManagerIdCount = V300(0x4d4ull, 0x2acull);
constexpr uint64_t kManagerKind2 = V300(0x58ull, 0x50ull), kManagerKind2Count = V300(128ull, 64ull);
// The kind-2 numbers (slots) no creature has: u32 count, then a queue of u8 slots. The game's spawn takes the first, its delete appends.
constexpr uint64_t kFreeSlotCount = V300(0x69b8, 0x6608), kFreeSlots = V300(0x69bc, 0x660c);
constexpr uint64_t kPlayerActorId = V300(0x2a10ull, 0x27feull);       // player character + : u16 its actor id, 0x1000 | (member index + 1)
// (PM, pm slot, member index, place, local) -> the player made in that slot. A player made in slot 1..3 once the stage is up gets the
// init mode 0x91 (u16 kPlayerInitMode) and is never drawn until it is written 0; local 0 loads no look (kLookLoad / kLookApply do).
constexpr uint64_t kSpawnPlayer = M(0x2b1460);
constexpr uint64_t kDeletePlayer = M(0x2b3680);    // (PM, pm slot): the slot's player is removed at once
constexpr uint64_t kPlayerInitMode = V300(0x2624ull, 0x2474ull);
// The creatures' path searches run on a thread of their own from the end of one stage step to the start of the next, and ask every player's
// body (0x2a85e0 reads the PM slots). *(main + kPathSearches): their owner, + kPathSearchesLeft u16 how many are not done yet.
// kPathSearchStop(owner) stops them, waits until the thread is idle and empties the list; the stage step begins with it (0x1279440) and
// starts the thread again at its end, so the game deletes its players while nothing searches.
constexpr uint64_t kPathSearches = V300(0x36e3c68, 0), kPathSearchesLeft = V300(0x4ca, 0), kPathSearchStop = V300(0x79818, 0);
// Actor draw/visibility fields (render handle, occlusion-dither fade, and model/draw/transform gate bytes; verified runtime):
constexpr uint64_t kActorModelFlag = V300(0x198full, 0x186full), kActorXformFlag = V300(0x22ecull, 0x21acull), kActorRenderHandle = V300(0x2514ull, 0x23d4ull);
constexpr uint64_t kActorDrawAlpha = V300(0x2520ull, 0x23e0ull), kActorDrawFlag = V300(0x25dbull, 0x2431ull);
constexpr uint64_t kPlayerLook = V300(0x39c8ull, 0x37a8ull);         // player character + : the appearance component A
constexpr size_t kLookGenerateBytes = V300(size_t{0x1f0}, size_t{0});   // A through the last colour state used by the random generator
constexpr uint64_t kLookLoad = M(0x304c6c);          // (A, generate): 1 makes a random look
constexpr uint64_t kLookApply = M(0x304fa0);       // (A): builds the model from the look
constexpr uint64_t kPlayerVfLocal = V300(0x208ull, 0x200ull);       // player vtable + : () -> bit 0, the player is this process's own (input bound)
// (player, &pos vec4, 0, 1, 1, 1, 0, 0, [sp] u8 0): the warp (eight registers and one stack byte)
constexpr uint64_t kWarpPlayer = M(0x29bf80);
// A client's "logic off" switches (G0.5-RUNTIME): the resident's own update (x0 = actor, vtable kResidentVtable), the population
// driver and the character manager frame: an entry hook returning 1 skips each. Save root + kClockState u8 = kClockFastForward: the
// clock tick adds no time and skips its 10 s resync, the rollover and the zone update (m_daytime at save root + kDaytime holds).
constexpr uint64_t kResidentVtable = M(0x3399840), kPopulationDriver = M(0xc4940), kCharacterManagerFrame = M(0x2f5660);
// A creature's own update. On 3.0.0 it is three functions, run for all creatures one after the other by three jobs of the body manager:
// together they are the whole old one, so a hook that holds it holds all three. (creature, dt), the middle one (creature).
constexpr uint64_t kResidentUpdate = M(0x2bdc38), kResidentUpdateMid = V300(0x2c5d60, 0), kResidentUpdateEnd = V300(0x2be324, 0);
// 3.0.0: the jobs' own calls of the three.
constexpr uint64_t kResidentUpdateCalls[] = {V300(0x2bdbc8, 0), V300(0x2bdbe8, 0), V300(0x2bdc18, 0)};
constexpr uint64_t kClockState = V300(0x4b0d08u, 0x4a4404u), kDaytime = V300(0x1400b04ull, 0x13d363cull);
constexpr uint8_t kClockFastForward = 3;
// The creature AI state tick (vt 0x32500a8 slot 5, AI thread): carries out AIState orders and starts the behaviours' actions and
// bubbles; it returns at once on a visitor (0x376c4), so an entry hook returning 1 is the visitor's own path (P2D-NOTES section 2).
constexpr uint64_t kCreatureAiTick = M(0x34cb80);
constexpr uint64_t kTitleResultGetter = M(0xb6b53c);   // () -> the title's result; its only caller is the save load sequence's state 7
// Entities (world-server P2c, R5-ENTITIES.md, G0.4 / G0.5-RUNTIME): a resident (kind-2 actor) + kResidentChara u32 = its CharacterStatus
// index (< kCharaCount; the record at save root + kCharaStatus + index * kCharaStatusStride: +0x10 position, +0x20 heading).
// Actor vtable + kActorSetPosition: (actor, &pos vec4, 1) and + kActorSetHeading: (actor, s0 heading) (residents 0x29e100 / 0x29e230,
// players 0x2e4314 for the heading). A player's position: kPlayerSetPosition (player, &pos vec4, 1) (undone the next frame on a player
// with input; remote bodies keep it, G0.6). Actor + kPosition / kHeading hold both kinds' drawn transform.
constexpr uint64_t kResidentChara = V300(0x3a9cull, 0x382cull);
constexpr uint64_t kActorSetPosition = 0x130, kActorSetHeading = 0x150, kPlayerSetPosition = M(0x29cee4);
// The game's own resident spawn and removal (R5-ENTITIES 2, RESIDENTS-RE 5; world-server P2D-NOTES). CM = **(main + kCharaManagerRoot)
// + kCharaManagerOffset (the character manager, as the spawn primitive 0x1c9dfc and quest effect 0x0f pass it).
// kSpawnResident(CM, chara - kSpawnCharaBias, 0, 1, kSpawnNoAction, 0, 0) -> the actor or 0: its id is the CharacterStatus /
// AIState index minus 4 (it reads row id + 4: 0x2c2fbc adds 4 before both lookups; verified runtime P2d: the bare index made none).
// Refuses on a visitor, when AIState + kAiStateKind of the row is 0, or when an actor of that chara is alive; places it at its
// CharacterStatus position (warp 0x275760). The fifth is the action it starts with: 0 none, as the area load passes; 0x387 (903) is its
// coming into the world, which only the creature's own logic ends: on a client it would last for ever, and nobody can talk to it meanwhile.
// kRemoveResident(CM, actor, forget, at once): the actor removed (it is gone the next frame).
// forget 1: the creature leaves for good and all its saved records are reset, friendship included. 0: they stay, as when the game takes
// a creature out for a while. at once 1: one that lives in a house is not sent home first.
// On a host, or without a session, forget 0 still ends the creature's building work (its kCreatureBuild row and a mark in its home). On a
// visitor the body goes and friendship, home and building work are not touched.
constexpr uint64_t kCharaManagerRoot = M(0x35fa538), kCharaManagerOffset = 0x10;
constexpr uint64_t kSpawnResident = M(0x2ed340), kRemoveResident = M(0x2b58a8);
constexpr uint32_t kSpawnNoAction = 0, kSpawnCharaBias = 4, kRemoveKeepsRecords = 0, kRemoveForgets = 1, kRemoveAtOnce = 1;
// Back to the title (world-server re/R10-BOOT.md 5.1; verified runtime P2d run l1): the pause menu's Save and Quit tail with no save.
// GM + kQuitRequest = {u32 2, u16 0, u8 0, pad, u64 kQuitNoSave (kind -1: no save), u16 0xffff}, then kSceneSubmit(TM, kSceneLeave) on
// the game thread, TM = *(main + kTripManager). The leave sequence unloads the stage and, the trip request being empty, submits scene
// kind 1 (save load + title): the title shows ~2.5 s later and CMNDAT is read again from the save volume.
constexpr uint64_t kQuitRequest = V300(0x98ull, 0x78ull), kQuitNoSave = 0x1ffffffffull, kTripManager = M(0x36e3de0), kSceneSubmit = M(0x1281800);
constexpr uint32_t kSceneLeave = 4;
constexpr uint64_t kAiStateKind = 0x8;
// Story-only creatures: data ids without a name that one quest's script places and removes again (kRemoveResident, forget 1) before the scene
// that completes the quest. No other script or quest places them.
struct StoryActor {
    uint16_t data, quest;
};
constexpr StoryActor kStoryActors[] = {{346, 545}, {348, 545}, {351, 494}};
// The environment (G0.5-RUNTIME): *(main + kEnvironment); + kEnvClock the clock C, + kEnvWeather the weather W. After a daytime write
// (clock held at kClockFastForward) kZoneUpdate(C) moves the time zone (the scene's light) at once. Save root + kElapsedDays u32 the day
// count, + kWeatherId u8 the weather shown; kSetWeather(W, id, lock 1, s0 0, s1 -1) changes it (drawn at once).
constexpr uint64_t kEnvironment = M(0x36e3c38), kEnvClock = 0x58, kEnvWeather = 0x10, kZoneUpdate = M(0x2101a8), kSetWeather = M(0x20ef60);
constexpr uint64_t kElapsedDays = V300(0x1400b00ull, 0x13d3638ull), kWeatherId = V300(0x1400f1eull, 0x13d3a56ull);
// The rain's work on the ground (which patches get wet), from save root + kRainWork: + kRainWorkState u8 (0 none, 2 it rains), +
// kRainWorkLeft f32 the seconds to the next patch.
constexpr uint32_t kRainWork = V300(0xa638c8, 0xa447e8), kRainWorkState = 8, kRainWorkLeft = 0xc;
// The world's date: u16 year, u8 month, u8 day (every screen that shows or compares "today" reads it here). kGrowthDays u16: counts the
// 05:00 day changes. The four places the game moves the day from: the clock's tick, its look at the real clock (at play start, every ten
// seconds, after a pause; it does nothing for a visitor), the stamp card's check at play start, and the marks of campaigns already begun.
constexpr uint64_t kWorldDate = V300(0x1400b08, 0x13d3640), kGrowthDays = V300(0xa620a2, 0xa42fc2);
constexpr uint64_t kClockTick = V300(0x20e2b8, 0x1f79b8), kClockRealTime = V300(0x20fa80, 0x1f9140);
// The clock C's own marks: + kClockLookAsked u8: the tick takes over the time that passed, all of it at once and without the "time passes" scene
// (that scene and the return from sleep end here too). + kClockDailyDue u8: the daily change runs at the next tick. The game follows the real
// clock only with kUnlockRealTime (kUnlocked(id, 0xff) -> bit 0) and not in the island phases kClockOffPhaseFirst..Last.
constexpr uint64_t kClockLookAsked = V300(179, 0), kClockDailyDue = V300(177, 0);
constexpr uint64_t kUnlocked = M(0x122910);
constexpr uint32_t kUnlockRealTime = 0x12, kClockOffPhaseFirst = 3, kClockOffPhaseLast = 14;
constexpr uint64_t kStampCardAtStart = V300(0x6c8f0c, 0x64ebec), kCampaignsBegun = V300(0x554f00, 0x4f1360);
// The four live look records (split/IDENTITY-GUEST-RE 2): save root + kLookRecords + i * kLookRecordSize, payload (kLookBytes: sex, hair,
// hat, bag, upper, lower, shoes, then on 3.0.0 also face, forehead, neck, hip and the stains of hat, bag, face, forehead, neck, hip, and
// at kLookColors hair / skin / hat / bag / shoes colour) at + kLookPayload. Appearance component A (player + kPlayerLook)
// + kLookIndex u32: the record it reads; kLookLoad(A, 0) loads that record into A, kLookLoad(A, 1) makes a random look and writes it there.
constexpr uint64_t kLookRecords = V300(0x25d0d0ull, 0x250bf0ull), kLookRecordSize = V300(0x20ull, 0x18ull), kLookPayload = 0x08, kLookIndex = 0x0c;
// 3.0.0 put kLookNewParts new part and colour bytes between the shoes and the old colours, which stay last.
constexpr size_t kLookBytes = V300(size_t{22}, size_t{12});
constexpr size_t kLookBaseParts = 7, kLookColours = 5, kLookNewParts = kLookBytes - kLookBaseParts - kLookColours;
constexpr size_t kLookColors = V300(size_t{17}, size_t{7});
constexpr size_t kLookStyles = 1, kLookStyleCount = V300(10, 6);   // in the payload: hair .., numbered from 1; all 0 = no look was ever made
constexpr size_t kLookHat = 2, kLookFace = 7;                      // in the payload; the face only on 3.0.0
constexpr size_t kLookBytes201 = 12, kLookColors201 = 7;           // a look that 2.0.1a wrote
constexpr uint64_t kLookWorn = V300(0x28, 0x1e);                   // A + : the styles its model wears now; the look editor reads these
// The look editor as the mirrors and the game's opening use it: Open starts it on the next frame, Idle's bit 0 is set once it is closed.
constexpr uint64_t kLookEditorOpen = V300(0xb69eb0, 0xa86f30), kLookEditorIdle = V300(0xb69ef0, 0xa86f70);
// (): the editor closes without a change and its figure goes; a mirror calls it when it is taken away while in use.
constexpr uint64_t kLookEditorCancel = V300(0xb69ed0, 0xa86f50);
// A player's body (G0.7-RUNTIME): *(player + kPlayerBody); body + kBodyStep vec4 the per-frame displacement the movement controller
// made (kSetMovementStep(player, &vec4) writes it, the call the movement update 0x714628 makes at 0x714aac), body + kBodyFlags u16
// (0x2 on the ground, bit kBodyAirborne set in the air).
constexpr uint64_t kPlayerBody = V300(0x19c8ull, 0x18a8ull), kBodyStep = 0x30, kBodyFlags = 0xb8, kSetMovementStep = M(0x29e20c);
// Where the game's own mover for a player from another console wants the body: the place and heading that player's game last told. The
// actor's motion step runs it for every player who is not this game's own, and moves or warps the body there. The game fills it from its
// network; a player's actor holds it at kToldPlace: its actor id u16, the place vec3 now and next, the heading f32 now and next.
constexpr uint64_t kToldPlace = V300(0x440, 0x320), kToldId = 0x8, kToldNow = 0x190, kToldNext = 0x19c, kToldHeadingNow = 0x1b4, kToldHeadingNext = 0x1b8;
// body + kBodySettled vec3: the middle of the body where its last collision sweep ended; the drawn skeleton stands there. A position
// written by kPlayerSetPosition / kActorSetPosition is swept to from here, so a jump can end at a wall far away; kWarpPlayer resets it.
constexpr uint64_t kBodySettled = 0x60;
constexpr uint16_t kBodyAirborne = 0x8;
// The stage save's member UUID table (world-server re/R9-SLOTS.md S11, m_accessFlowerHoney): save root + kSlotUuids + slot *
// kSlotUuidStride, 16 bytes (the setter 0x5d6304 writes there). The byte before each is how many honey flowers were taken in this area
// today: a player's game looks its own id up here and lets fewer flowers appear the higher the count. A new day clears the table.
constexpr uint64_t kSlotUuids = V300(0x13fefbfull, 0x13d32ffull), kSlotUuidStride = 0x11;
constexpr uint32_t kFlowerHoney = V300(0x13fefbe, 0x13d32fe), kFlowerHoneyEnd = kFlowerHoney + 4 * 0x11;
// World server P4 (modding-docs world-server/P4-NOTES.md). The cell replication leaf (G0.4): kCellApply(world, &{stream, 0}, &cell word,
// &flags u8 1, &out u8) over a stream on a kCellRecordSize-byte record (+8 u16 block id, +0xc u8 upper bits, +0x18 u16 0xff), made with
// kStreamInit(stream), kStreamSet(stream, rec, 0, size) and closed with kStreamEnd + kStreamFree. It compares with the live cell and
// writes only a difference (through the cell writer).
constexpr uint64_t kCellApply = M(0x226ae0), kStreamInit = M(0x18d0218), kStreamSet = M(0x18d0280), kStreamEnd = M(0x18d02a4), kStreamFree = M(0x18d0250);
constexpr uint64_t kCellRecordSize = 0x1c;
// When kCellApply cannot place a record's part now it sets *out and leaves the rest of the record undone; the game's own receiver then
// does not count the cell as taken. kPartFits(world, &{u16 part, x, y, z, .., +kPartFitsFacing u8}, &look, 0) is the question it asks
// first (a look of kPartFitsLook bytes, of which only the flags at kPartFitsFlags are read; it writes nothing): 0 fits, 1 above the top
// of the world, 2 too many parts in the world, 9 something stands in the way, 0xb a cell not loaded or nothing to stand on.
// Its x3, where it is not 0, is an out s16[6]: the cells the part fills turned that way, first corner and past the last.
constexpr uint64_t kPartFits = V300(0x21b6dc, 0x2041bc), kPartFitsFacing = 0xa, kPartFitsLook = 0x44, kPartFitsFlags = 0x42;
constexpr uint16_t kPartFitsFromRecord = 0x44;   // the flags kCellApply asks with
constexpr uint64_t kCellRecordFacing = 0x10;     // in kCellApply's record
constexpr uint16_t kBlockOfPart = 0x7ff;         // the block id of every cell a placed part fills
// The block break leaf (value arguments only: w0, x w1, y w2, z w3, x4, w5..w7 bytes, seven stack words; it calls 0xbb640, 0x135a84 and
// the break core 0x17f818). Callers: the tool code 0x427ae0, 0x42b188, 0x42f77c.
constexpr uint64_t kBreakLeaf = M(0xa99c70);
// The placed-part break leaf (P6e, P6-NOTES 22): the swing tools' hit on a placed part (callers 0x42c8a0 at 0x42cc08, 0x42f77c). Value
// arguments as kBreakLeaf (w0 lane, w1 x, w2 y u8, w3 z, x4 unused, w6, w7, seven stack words; stack +0x28 bit 0 set: returns at once)
// plus x5, a pointer: the tool caller's x6 record (the swing's tool record; a stack struct of the tool hit, +4 u32 read with mask 0xfff,
// may be 0). The leaf puts x5 in its break descriptor (+8); the break core 0x17f818(x, y, z, &desc) reads [x5 + 4] and hands x5 to
// kPartRemove. It calls the broken notice 0x135b00(contents scheduler, ...) first. The part's own item is not spawned here: the tool
// hit spawns it right after through kBreakDrop (a container's contents are dropped by the remove itself).
constexpr uint64_t kBreakPartLeaf = M(0xa9a9f0);
constexpr size_t kBreakPartTool = 0x18;   // bytes of the x5 record a client sends (only +4 is known to be read)
// The swing tool's drop of what it broke (only caller 0x42c3dc in the tool hit 0x42b188, right after kBreakLeaf or kBreakPartLeaf: the
// block's item, the part's item; neither leaf spawns it): x0 the drop manager (GM + kDropManager), x1 &item slot {kItemSlotVtable, u32
// word, u8 count}, x2 &position (3 floats), w3, w5, w6, s0, [sp] u8; x4 and x7 are 0. It fills a spawn descriptor and calls 0x9c1df8
// (-> 0x9c25bc -> 0x9ce940 -> kDropSpawn).
constexpr uint64_t kBreakDrop = M(0x47851c);
// The block placement (x1 item stack, item word at +8; x2 cell s16[3]; returns 0 placed, 4 not) and the cell writer it calls
// (world, x, y, z, block id, upper, &record 0x16 bytes, flag) for the placed block; the writer's return address lies inside
// [kPlaceBlock, kPlaceBlockEnd).
constexpr uint64_t kPlaceBlock = M(0x5fb190), kPlaceBlockEnd = M(0x5fc0c0), kCellWriter = M(0x14a5a0);
// kPlaceForbidden(&s16[6] the cells, first corner and past the last, x1 out u8 why, 0, w3 part id or 0, 0xff, 2, w6 facing, 0) -> 0 allowed: the
// places the game keeps free (kPlaceBlock asks it with its x4). Reads only.
constexpr uint64_t kPlaceForbidden = V300(0x82fe00ull, 0ull);
// kPlaceAllowed(&ptr[kPlaceAllowedRoom] out, room, &ptr[] out, room, &u32 out count, w5 the kind of surface (0x40 acts on the player), x6 player, w7 item id;
// stack: &s16[3] cell, u8 facing, -, &s16[6] out area, &u32 out error, &u8 out why, u8 1 as the game's put asks it, u16 0, u8 0) -> 0 it may be placed.
constexpr uint64_t kPlaceAllowed = V300(0x5f20e4ull, 0ull), kPlaceAllowedRoom = 0x80;
// The same for an object: (world, x1 out cell, x2 out u8, x3 out u16, x4 item stack, x5 cell, w6 facing, x7 the cells as below, [sp] out record,
// [sp+8] out u8, [sp+0x10] player, u8 [sp+0x18], u8 [sp+0x20], u16 [sp+0x28]) -> 0 placed.
constexpr uint64_t kPlacePart = V300(0x5fc0c0ull, 0ull);
constexpr uint64_t kPlaceRecordBytes = V300(0x18, 0x16);
// The bag drop (player, w1 count) -> w0 1 dropped: takes the bag slot under the player's pad cursor (kBarSlotOf(save root + kSaveCommon,
// pad = player + kPlayerModeByte): u16 cursor at save root + kSelectedSlot for pad 0) from the bag, spawns it on the ground (kDropSpawn
// with w4 1) and removes it from the bag.
constexpr uint64_t kBagDrop = M(0x31ab6c);
constexpr uint64_t kBarSlotOf = M(0x31b04c);        // (save root + kSaveCommon, bar slot) -> the bag slot it shows (the drop's own lookup)
// The save root is one allocation of this size. Its system part ends where the common part starts (kSaveCommon).
constexpr uint64_t kSaveRootSize = V300(0x170a3c0, 0x171b4e0), kSaveSystemPart = V300(0x1400f30, 0x13d3a60);
constexpr uint64_t kSystemOptions = kOwnUserId + 0x10;   // the system part after the player's name and user id: options, buttons
// save root + : the player's photo album (G00/SCSHDAT.BIN), from here to the end of the save root. In no shared region: each player has their own.
constexpr uint64_t kPhotoAlbum = kDropTestArg;
// Its first kPhotoAlbumKept bytes list the photos the player kept (a size table and rows, twice). The three photos being looked at follow.
constexpr uint64_t kPhotoAlbumKept = V300(0x14c20, 0);
// The album-only save (kSaveModeAlbum) packs the common part into a buffer too, though it writes the album alone. That packing changes two
// places of the save, as at every save: it renews a copy, in an older layout, of the 15 records of m_sSessionVisitDailyHistory (0x67c4e0),
// and it clears the first 8 bytes of the second rocket house, which the game never uses (0x6365e0).
constexpr uint32_t kSavePackVisits = V300(0x6dbbd0, 0), kSavePackVisitsSize = 15 * 0x6c;
constexpr uint32_t kSavePackRocket = V300(0x758f40, 0), kSavePackRocketSize = 8;
// Functions that write the save by themselves; the client's write guard leaves them out (world/terminal/pkp_terminal_wall.cpp).
constexpr uint64_t kArrivalFlagsA = M(0x551940);   // item, creature entry and tutorial flags
constexpr uint64_t kArrivalFlagsB = M(0x551ea0);   // event and area flags
constexpr uint64_t kPartyRestore = M(0x6d29a0);   // the followers, on arrival
constexpr uint64_t kSaveLeafA = M(0x3509c0);
constexpr uint64_t kSaveLeafB = M(0x429d88);
constexpr uint64_t kSaveLeafC = M(0x356444);
constexpr uint64_t kSaveLeafD = M(0x2e29a4);
constexpr uint64_t kSaveLeafE = M(0x2d02c0);
constexpr uint64_t kEnvSaveLeaf = M(0x54e3a0);
constexpr uint64_t kStageSaveLeafB = M(0x681fb8);
// The camera's view: *(*(main + kRenderViewMgr) + kRenderViewBase) + kViewEye / kViewLookAt, float3 each.
constexpr uint64_t kRenderViewMgr = M(0x36e3c98), kRenderViewBase = 0x49b0, kViewEye = 0x10, kViewLookAt = 0x20;
// The photo capture manager inside *(kRenderViewMgr) + kCaptureMgr: u8 busy (a request sets it, the capture clears it), u32 the number the
// photo is kept under, u32 the request's kind (0 and 1: the photo camera; 2: the creature book; 3: a security camera). On 3.0.0 the shutter's
// photo is kept under kCaptureShutterNumber until the player leaves it; 2.0.1a has no fixed number (0). Request: 3.0.0 0x1243600, 2.0.1a 0x10feb60.
constexpr uint64_t kCaptureMgr = V300(0x143860, 0x140840), kCaptureBusy = V300(0x5, 0x3);
constexpr uint64_t kCaptureNumber = V300(0x1478, 0xde0), kCaptureKind = V300(0x147c, 0xde4);
constexpr uint32_t kCaptureShutterNumber = V300(0x142, 0);
// 3.0.0 photo contest album list inside *(kRenderViewMgr) + kPhotoListOff: u32 count at +kPhotoListCount, u32 photo numbers from
// +kPhotoListEntries. kPhotoIndexToNum(list, idx) -> number (0..0x144), kPhotoIndexToRow(list, idx) -> 0xf8-byte row in save.
// kPhotoSetEntered(_, number, bool) sets/clears bit 1 of row + kPhotoEnteredOff ("entered"). Command 0xd1 writes picked index to runner + kRunnerPhotoPick.
constexpr uint64_t kPhotoListOff = V300(0x143860, 0), kPhotoListCount = V300(0xef0, 0), kPhotoListEntries = V300(0xef4, 0);
constexpr uint64_t kPhotoIndexToNum = V300(0x1245fa0, 0), kPhotoIndexToRow = V300(0x1244490, 0), kPhotoSetEntered = V300(0xa8b9a8, 0);
constexpr uint64_t kRunnerPhotoPick = V300(0x18e4, 0), kPhotoEnteredOff = V300(0x7c, 0);
constexpr uint8_t kPhotoEnteredBit = 2;
constexpr uint64_t kDigSpotReward = M(0xa4af20);    // run by the cell writer for a natural cell (relic / dig spot, drop, found bit)
// The dig-spot manager RM = *(main + kDigSpotRoot) + kDigSpotManager (modding-docs coop/GLOW-RE.md). Both lists play sound 0x1b1 at the
// block: kGlowKill(0, &handle) ends one, kGlowNone is "none". The light on the block is drawn apart from it, by whether the entry is valid.
//   list 1, buried items / relics: kRelicCount entries of kRelicSize at RM: + kRelicCell s16[3], + kRelicGlow u16 handle, + kRelicValid
//           u8 (+0x21, +0x25 cleared with it), + kRelicRare u8 (a relic, which hits do not break), + kRelicStarted u8 (hit once; the host's
//           per-frame step then removes the block). Entry i is the save's m_relicSaveData entry i (save root + kRelicSave: u64 bitset, then
//           entry i's cell s16[3] at + i * 8 + kRelicSaveCell; kRelicSaveEnd ends it, 424 B).
//   list 2, story dig spots (id 1..kSpotCount): RM + kSpots + (id - 1) * kSpotSize: + kSpotGlow handle, + kSpotStage u8, + kSpotKey u16
//           data row, + kSpotValid u8. kSpotCell(RM, id) -> x | y << 16 | z << 32 (s16 each). Found bits at save root + kSpotFound (bit id).
// The per-frame 0x97dfc0 skips a found id without touching its live entry, and list 1 is never rebuilt from the save while entries exist:
// only 0x980ca0 (cut on a world client) ends either.
// Of list 1 the host raises kGameEventBuried for an entry that appears, is dug up or changes; the visitor's reader sets the entry and starts or ends
// its glow (list, row, stream pair, parts as with the other events). It writes no save. List 2 has no event.
constexpr uint8_t kGameEventBuried = 0x05;
constexpr uint64_t kBuriedWrite = V300(0xa48608, 0x97e3c8), kBuriedRead = V300(0xa48840, 0x97e600);
constexpr uint64_t kDigSpotRoot = M(0x36e3e48), kDigSpotManager = V300(0x30e360ull, 0x2f30e0ull);
constexpr uint64_t kRelicSize = 0x28, kRelicCell = 0x12, kRelicGlow = 0x18, kRelicValid = 0x20, kRelicRare = 0x22, kRelicStarted = 0x23;
constexpr uint32_t kRelicCount = 0x34;
constexpr uint64_t kRelicSave = V300(0xa70470ull, 0xa51500ull), kRelicSaveCell = 0xa, kRelicSaveEnd = V300(0xa70618u, 0xa516a8u);
// kBuriedDayStep(RM): the host's step at a new day, only with the unlock kUnlockBuried. While the save has a find it makes list 1 again from the
// save and raises kGameEventBuried for every entry, else it starts a fresh set. kBuriedRelicSet(save root + kRelicSave, entry, bit): a relic.
constexpr uint64_t kBuriedDayStep = V300(0xa47e60, 0), kBuriedRelicSet = V300(0x681e8c, 0);
constexpr uint32_t kUnlockBuried = 0xf;
constexpr uint64_t kSpots = 0x820, kSpotSize = 10, kSpotGlow = 2, kSpotStage = 4, kSpotKey = 6, kSpotValid = 8;
constexpr uint32_t kSpotCount = 19;
constexpr uint64_t kSpotFound = V300(0x75f7b4ull, 0x7416ccull), kSpotCell = M(0xa169fc), kGlowKill = M(0x95c18);
constexpr uint64_t kSpotBuild = V300(0xa48200, 0);   // (RM): places every story spot of this area not yet dug up whose quest is closed
constexpr uint16_t kGlowNone = 0x401;
// The drop manager: *(GM + kDropManager). Runtime entries of kDropEntrySize: the important list at + kDropImportant (kDropImportantCount),
// the normal list at + kDropNormal (kDropNormalCount); entry +0 -> its save element (+kDropElemItem u32 item word, +kDropElemCount u8,
// +kDropElemPos vec4). Net slot = important index, or kDropImportantCount + normal index.
constexpr uint64_t kDropManager = V300(0xd8ull, 0xb8ull), kDropImportant = 0x10, kDropNormal = 0x6810, kDropEntrySize = 0xd0;
constexpr uint32_t kDropImportantCount = 0x80, kDropNormalCount = 0x200;
constexpr uint64_t kDropElemItem = 0x10, kDropElemCount = 0x14, kDropElemPos = 0x20;
// kDropSpawn(mgr, &item slot {vtable, u32 word, u8 count}, &pos vec4, &fling vec3, w4 player drop, x5 optional, w6, w7, [sp] u8) ->
// runtime entry (0 when none); x2 and x3 are both read (a null x2 faults at 0x74f7c8);
// kDropPickup(mgr, entry, player, w3 auto, w4 forced); kDropRemove(entry, quiet).
constexpr uint64_t kDropSpawn = M(0x7d7440), kDropPickup = M(0xaac460), kDropRemove = M(0xaa9f40);
constexpr uint64_t kDropEntryFling = V300(0xb4ull, 0xb4ull);
// The item slot kDropSpawn takes in x1 ({vtable, u32 item word, u8 count}), read by the part break trace only: its size, item word and count.
constexpr uint64_t kDropSlotSize = 13, kDropSlotItem = V300(8, 8), kDropSlotCount = V300(12, 12);
constexpr uint64_t kDropInit = V300(0xaa9a4c, 0x9cb190);  // x0 runtime entry, whose first word points to the save element
// World server P4b (P4-NOTES.md P4b). Every cell writer (the cell writer, the part add / remove, the placed objects) marks the cell
// through 0x3f4344 -> kCellMark(world, &u32 cell word, w2 kind < 6, w3, w4, x5); the mark does its work only on a Link Play host, its
// entry runs on every process. kCellSerialize(world, &{0, stream}, &cell word, &flags u8) writes what kCellApply reads (flags bit 0: the
// kCellRecordSize-byte record: block, upper bits, and the part anchored at the cell with its direction, variant and state; bit 1: the
// anchored part's id + its on bit; bit 2: the part's variant bytes or the block) to a writer stream {vtable, buffer +8, capacity +0x10,
// position +0x18}: kWriterInit(stream), kWriterSet(stream, buffer, 0, capacity), kWriterUsed(stream) -> bytes written.
constexpr uint64_t kCellMark = M(0x224f80), kCellSerialize = M(0x225c40);
// A mark of kind kCellMarkObject says that the placed object at the cell changed its own state (a lamp, a machine, a building kit). In
// the game's cell message that state follows the cell's record: kObjectAt(&u16[3] cell) -> the object or 0; its vtable +: type
// (obj) -> u16, the two writers (obj, &{0, writer}, &flags u8) and the two readers (obj, &{reader, 0}, &flags u8), flags bit = the kind.
constexpr uint64_t kObjectAt = V300(0x80c200, 0x780a00);
constexpr uint64_t kObjectVtType = 0x50, kObjectVtWrite = V300(0x450, 0x438), kObjectVtWrite2 = V300(0x458, 0x440), kObjectVtRead = V300(0x460, 0x448), kObjectVtRead2 = V300(0x468, 0x450);
constexpr uint32_t kCellMarkOwner = 3, kCellMarkObject = 4, kCellMarkObjectExtra = 5;
constexpr uint64_t kWriterInit = M(0x18d0398), kWriterSet = M(0x18d0400), kWriterUsed = M(0x18d04b8);
constexpr uint64_t kWriterBytes = 0x40;   // a stream object, with room
// Items: record + kItemKindByte u8 (1 a block, 2 a placed part, 7 food, ...), + kItemBlockId u16 the block a kind-1 item places.
constexpr uint64_t kItemKindByte = V300(0x2eull, 0x3aull), kItemBlockId = 0xc;
constexpr uint8_t kItemKindBlock = 1, kItemKindPart = 2;
// The natural-block table (byte per block id, [GOT kNaturalTable]): nonzero = a natural block (the placement may store a variant of the
// item's block, 0x14a0c0).
constexpr uint64_t kNaturalTableGot = M(0x35fa640);
// Placed parts. The pool: *(world + kPartPool); its capacity u32 at pool + kPartPoolCap; handle -> record index u32 at pool + handle * 4 +
// kPartPoolIndex. Records: *GOT(kPartRecordsGot) + index * 0x10: +4 u32 part id (bits 0..11) | x & 31 << 13 | y << 18 | z & 31 << 25 |
// dir << 30; +8 u32 (>> 4: handle). The handle at a cell: u16 [*GOT(kPartHandlesGot) + (local + chunk * 0x20000) * 2] | (byte 2 of
// [*(world + chunk * kPartLayerStride + kPartLayer) + local * 3] & 0xf) << 16, local = y << 10 | (z & 31) << 5 | x & 31; valid when
// handle - 1 < 0xc7fff and handle < capacity. kPartAnchor(record, &u16[3]) -> the part's anchor cell.
constexpr uint64_t kPartPool = 0x6c050b0, kPartPoolCap = 0x640020, kPartPoolIndex = 0x18;
constexpr uint64_t kPartRecordsGot = M(0x35fa528), kPartHandlesGot = M(0x35fa520), kPartLayer = 0x6001038, kPartLayerStride = 0xc040;
constexpr uint64_t kPartAnchor = M(0x8a7c4);
constexpr uint64_t kPartActivateLocal = V300(0x193738, 0x17f3d8), kPartActivate = V300(0x193774, 0x17f414);
constexpr uint64_t kPartActivationWord = 8;  // bit 31 of the live part state
constexpr uint64_t kPartSetActive = V300(0x1936f8, 0);   // (record, w1 on, w2 0) -> bit 31 set, and told to the session as the game does
// kPlacePoint(w0 place of the area, w1 number of one of its points, &u16[3] cell, &u8 facing) -> bit 0 the point exists.
constexpr uint64_t kPlacePoint = V300(0x11f220, 0);
// The card reader: it takes a full collection once (bit 31 of its record), and its scene opens the door and switches the machine behind it
// on. The machine is switched off again by its own talk. All three stand in kReaderPlace; the door and the machine at a point of it.
constexpr uint8_t kReaderStage = 4;
constexpr uint32_t kReaderPlace = 0x28c, kReaderDoorPoint = 3, kReaderMachinePoint = 7;
// The part ids a placed record holds. The game's table gives each the kind it is of (0xc89, 0xc88, 0xc87), which no record holds.
constexpr uint16_t kReaderPart = 0x966, kReaderDoorPart = 0x965, kReaderMachinePart = 0x964;
// The press on the machine while it is on queues this event (kEventQueueAdd). Its callback gives the player an item, its last command switches
// the machine off.
constexpr uint16_t kMachineTalk = V300(0x106du, 0u), kMachineTalkCallback = 0xc2;
// kPartAdd(world, &rec, x2 out u8*, x3 desc (null: the default), w4, x5, x6, x7 out pos u16*, [sp] u8) -> 1 placed. rec (kPartRecBytes):
// +0 u16 part id, +2/+4/+6 u16 x, y, z, +0xa u8 direction, +0xe..+0x10 the variant bytes, +0x11 flags. The player's placement
// kPartPlace (0x594da0) calls it at kPartAddFromPlace (its return address) and the part remove kPartRemove (the replaceable parts in the
// footprint) at kPartRemoveFromPlace. kPartItem(part id) -> the item id the part is picked up as.
constexpr uint64_t kPartAdd = M(0x229b20), kPartRemove = M(0x149d80), kPartItem = M(0x11958);
constexpr uint64_t kPartAddFromPlace = M(0x5fdbd0), kPartRemoveFromPlace = M(0x5fdb88);
// After a part is placed, the player's placement tells the contents scheduler (*(*(main + kGameState) + kContentsScheduler)):
// kPlacedNotice(scheduler, part id, x, y, z, dir) (quests that wait for a placed object; pkp_coop_placement.cpp).
constexpr uint64_t kPlacedNotice = M(0x147fec);
constexpr uint64_t kPartRecBytes = 0x14, kPartDescBytes = 0x4c;
// kPartPickUp(pool record, w1 lane: 0 the player in PM slot 0, else slot 1): the item goes into the bag and the part is removed (offline).
// kPartAutoPickUp(pool record, w1 lane): inhale/walk-over auto pickup (checks part_row + 14 bit 12).
constexpr uint64_t kPartPickUp = M(0x1bd808), kPartAutoPickUp = M(0x1bd194);
// The player's placement (x0 player, ...): calls kPlaceBlock and kPartPlace (0x593a38 / 0x593a94); logged on a client.
constexpr uint64_t kPlayerPlace = M(0x5fa400);
// The player's ability (u8 player + kPlayerAbility: 2 Rototiller, 3 Water Gun, 4 Rock Smash, 5 Cut); the d-pad cycles it.
constexpr uint64_t kPlayerAbility = V300(0x3c6aull, 0x396aull);
// The move of the player's last cast (u8, 0 before the first). kAbilityUse writes it once the action starts; a hit on a creature reads it.
constexpr uint64_t kPlayerAbilityUsed = V300(0x3c6b, 0x396b);
// World server P4c (P4-NOTES.md P4c). The player input component's update kInputUpdate(component) (virtual; component + 8 = the
// player): 13 hold timers f32 at component + kInputTimers (+4 per action: 3 use item, 11 the bag on X), the per-action pad bytes at
// component + kInputHeld + pad action id (the ids: u16[] at *GOT kInputActionIds).
constexpr uint64_t kInputUpdate = M(0x342520), kInputTimers = 0x634, kInputHeld = 0x230, kInputActionIds = M(0x35fbc20);
// The action mapping lane (u8) is relative to the whole input component and distinct from the listener pad kInputPad.
constexpr uint64_t kInputLocal = V300(0x670ull, 0x668ull);
// The component is pad 0's sub-object A of the pad router below (component = router + kRouterA, verified runtime): its listener
// node at component + kInputNode, with component + kInputBound u64 the node's owner (the component while bound) and + kInputPad u8
// its pad; its deinit 0x3127ac (vtable + 0x18) clears both (0, 0xff) and takes the node out of the pad listener list.
constexpr uint64_t kInputBound = 0x18, kInputPad = 0x20, kInputNode = 0x10;
constexpr unsigned kInputActions = V300(15, 13);
static_assert(kInputTimers + kInputActions * sizeof(float) <= kInputLocal);
// The pad listener list: *( *(main + kPadListenersRoot) + kPadListenerList ); kPadListenerAdd(list, node) appends a node unless it
// is in already (array at list + 0x18, u64 count at + 0x20, capacity + 0x28); 0x104eb40(list, node) removes one. A node: + 8 its
// owner, + 0x10 u8 its pad (0xff: none); the input manager hands the pad state to the owner.
constexpr uint64_t kPadListenersRoot = M(0x36e3ca8), kPadListenerList = V300(0x1200ull, 0x11f8ull), kPadListenerAdd = M(0x1171da0);
constexpr uint64_t kListCount = 0x20;
// The local pad router: *( GM + kPadRouter ), GM = **GOT kGameManagerGot. One block per local pad (stride kPadRouterStride): + 0x460
// the player input component above (vtable: + 0x10 init, + 0x18 deinit; + 8 = router + 0x468 the pad's player), its node + 0x470;
// + 0x1280 + 0x40 * pad a second sub-object with its node at + 0x1290 (pad byte + 0x12a0, + 0x12b8 a second pad byte). Its stage
// setup 0x2ffe04(router, player) inits both for pad 0 and adds both nodes to the list (pad 0). Removing pad 0's player
// (0x298240(router, player), from kDeletePlayer) deinits them and takes both nodes out of the list; the spawn's 0x2d8508(router,
// pad, player) sets + 0x468 again but adds the nodes only for pad 1, so a pad-0 player made again gets no buttons (the stick moves it
// on another path) until they are bound again (P4-NOTES.md P4c).
constexpr uint64_t kGameManagerGot = M(0x35fa560), kPadRouter = V300(0xc0ull, 0xa0ull), kPadRouterStride = V300(0x740ull, 0x710ull);
constexpr uint64_t kRouterA = V300(0x860ull, 0x460ull), kRouterAPlayer = V300(0x868ull, 0x468ull), kRouterANode = V300(0x870ull, 0x470ull), kRouterAPad2 = V300(0xed0ull, 0xac8ull);
constexpr uint64_t kRouterB = V300(0x16e0ull, 0x1280ull), kRouterBNode = V300(0x16f0ull, 0x1290ull), kRouterBPad2 = V300(0x1718ull, 0x12b8ull);
constexpr uint64_t kVfInit = 0x10;
// The component's pad callback 0x667680 (vtable + 0x68; x1 = the pad state) writes the held (+0x230), trigger (+0x30) and release
// (+0x430) bytes per pad action; it does nothing while GM + kPadGateFlags has bit kPadGateBit set (GM = *(main + kPadGateRoot), the
// game manager; set while loading, clear in play).
constexpr uint64_t kPadGateRoot = M(0x36e3c50), kPadGateFlags = 0x10;
constexpr uint8_t kPadGateBit = 0x10;

// World server P5a: talks (modding-docs world-server/P5-NOTES.md, gate0/EVENT-LANES-*.md). The A press handler 0x31347c calls the talk
// start kTalkStart(ctx, lane, &u16 target actor id, 1) (return address kTalkStartFromPress; ctx = *(*(main + kTalkCtxGot))) and, when it
// returns 1, the contents notice kTalkedNotice(*(GM + kGameContents), &u16 target id) (GM = **GOT kGameManagerGot). The talk start runs the
// talk selector 0x4c3ec8 on the lane's player (PM + 0x30 for lane 0, PM + 0x38 otherwise) and queues the talk's record on the lane
// (kEventQueue lane, kQueuePending + 1); a busy lane drops it (EVENT-LANES-RUNTIME 4).
// 3.0.0 only: the press at the stand of a creature that swaps items. kSwapStart(w0 lane, &u16 actor id, w2 the swap's number 1..14, w3 the
// item wanted, w4 how many for one swap, w5 the item given, w6 how many) queues the swap's event on the lane. Its only caller is the press.
constexpr uint64_t kSwapStart = V300(0x4b17e0, 0);
// 3.0.0: Inspect on a Drifloon doll (trip to Dream Island). kCraftInspectStart(w0 lane, w1 item/doll id,
// &u16 actor id) queues event 0xf78 on the lane. Its only caller is the doll Inspect press (0x8a2ba0).
constexpr uint64_t kCraftInspectStart = V300(0x4b3340, 0);
constexpr uint16_t kDrifloonChara = 0x7f;   // data id 0x7b + kSpawnCharaBias, the creature the doll calls
// 3.0.0: secondary creature interaction to take back worn accessories. kWornTakeStart(w0 lane, &u16 actor id)
// queues kWornTakeEvent (0x1575) directly via kEventQueueEnqueue, bypassing kTalkStart.
constexpr uint64_t kWornTakeStart = V300(0x348b00, 0);
constexpr uint16_t kWornTakeEvent = V300(0x1575u, 0u);
// 3.0.0: a creature notices food on a plate. The plate's own step finds its player near and calls kPlateFoodStart(w0 lane, w1 the item),
// which picks the creature and queues one of kPlateFoodEvents, the item at record +kQueueRecItem. Its end fulfils the creature's request.
constexpr uint64_t kPlateFoodStart = V300(0x4b2e80, 0), kQueueRecItem = V300(0x1fc, 0);
constexpr uint16_t kPlateFoodEvents[] = {0xf77, 0x9c1, 0x9bd};
constexpr uint64_t kTalkStart = M(0x348880), kTalkStartFromPress = M(0x344060), kTalkCtxGot = M(0x35fb140);
constexpr uint64_t kTalkedNotice = M(0x147c6c), kGameContents = V300(0xf8ull, 0xd8ull);
// The press handler kPressHandler(component, player) (static, 0x31347c): it returns 0 at once while the player moves (player +
// kPressMover -> +0x40/+0x48 speed^2 >= 0.01), the camera manager's +0xccc + slot byte is set, player + kPressBusy u8 is set or player +
// kPressState u32 is 1 or 3. Then a talk needs component + kPressTalk u8 (a talk target picked) and not +0x33 / +0x32 / +0x4cf, the
// target id at component + kPressTarget (u16, kind bits >> 12 in 1..4); the resident's part (actor vt+0x410) then passes 0x29d910,
// 0x2f190c(player), 0x317f18, its +0x249c not 1..5 and 0x317fc0(ER, &id) false, or the press gets notice 0xf1 instead of the talk start.
// Component + kPressPickup / kPressCarry (+0x36 / +0xc9) route to pickups first.
constexpr uint64_t kPressHandler = M(0x3432a8), kPressMover = V300(0x19c8ull, 0x18a8ull), kPressBusy = V300(0x67e0ull, 0x5a10ull), kPressState = V300(0x57c8ull, 0x53a8ull);
constexpr uint64_t kPressTalk = 0x436, kPressTarget = V300(0x674ull, 0x66cull), kPressPickup = 0x36, kPressCarry = 0xc9, kPressCameraBusy = V300(0xd0cull, 0xcccull);
// comp + kPressPopSlot: the population target slot of the press handler's newcomer branch (0x314284: 0x1cc5d8 check, then 0x1ca554
// plays event 3708, the appear; verified static).
constexpr uint64_t kPressPopSlot = V300(0x67cull, 0x674ull);
// comp + kPressObject u32: the placed object the press would use (box, seat, workbench, PC); + kPressDropKind u8 / + kPressDrop u32: the
// ground item. All of them 0 or none without one, made again every frame (2.0.1a, verified static 0x3128a0 / 0x31347c).
constexpr uint64_t kPressObject = V300(0x678, 0x670), kPressDropKind = V300(0x694, 0x68c), kPressDrop = V300(0x698, 0x690);
// The lanes: two (runner kEventRunners + lane * kRunnerSize, queue lane kEventQueue + lane * kQueueSlot). kRunnerTick(runner) is one
// runner's state machine (the game's per-frame tick 0x475e40 runs it on lane 0 only offline); kQueueDispatch(Q, lane) starts the lane's
// next ready record. Runner + kRunnerSlot u8 = its lane, + kRunnerSkip u16 bit 0 = the skip bit every 0x4520c4 caller reads (the command
// finishes at once).
constexpr uint64_t kScriptArchiveTick = V300(0x4ab720, 0x45cbc0), kScriptArchive = M(0x36e7ff0);
constexpr uint64_t kFrameArchive = V300(0x5be0, 0x5b60), kArchivePendingCount = V300(0x32050, 0x32050);
constexpr uint64_t kFrameModeFlags = V300(16, 16), kFrameStageActive = V300(18, 18);
constexpr uint64_t kRunnerTick = M(0x4c8058), kQueueDispatch = M(0x4cb5c0), kRunnerSkip = V300(0x2018ull, 0x2002ull);
// In the same u16: the event began with its player free (the loader 0x47ce00 sets it when player + kPlayerBusyOwn is 0), so a text may
// bring the creature's list of topics (0x431200 tests it together with the talk record's own flag).
constexpr uint16_t kRunnerTopics = 0x80;
// kQueueStep(Q): the game's whole queue step, once a frame. It runs kQueueDispatch for each lane, and then takes back input lock 0x14 from
// the player if somebody asked for a look: the end of leaving a room does (0x47aaf8, called at 0x95b7ac and by the cancel 0x95d280), so
// that the player cannot walk off before a waiting event starts. Only a new body drops that lock otherwise (2.0.1a, verified static).
constexpr uint64_t kQueueStep = V300(0x4cb440, 0x4791c0);
// kQueueAskLook(Q, player): that request itself, lock 0x14 and the mark kQueueStep answers. An arrival event (0x243230, 0x244020) takes the
// lock without the mark, because the end of the event gives it back (0x47a580): who drops such an event asks for a look instead.
constexpr uint64_t kQueueAskLook = V300(0x4cccf8, 0x47aaf8);
// Native pending event cleanup. Dispose a root with its records and children, then remove its index from the pending list.
constexpr uint64_t kQueueDisposeRoot = V300(0x4cc9e0, 0), kQueueRemovePending = V300(0x4ccbc0, 0);
constexpr unsigned kTalkLanes = 2;
// The script dispatcher kScriptDispatch(track, &command {u32 id, args}) (track + kTrackRunner = its runner); before commands in its
// close sets (ids <= 0x29 in kCloseMaskLow, 0x79 + i for bit i of kCloseMaskHigh; on 3.0.0 also 0xd1, 0xd2, 0xda, 0xe1) it closes the lane's open message window.
constexpr uint64_t kScriptDispatch = M(0x49def0), kTrackRunner = 0x38, kTrackStep = 0x6c;
constexpr uint64_t kCloseMaskLow = 0x2600c000021ull, kCloseMaskHigh = 0x321;
// The message body kMessageBody(track, ...) (a step machine at track + kTrackStep, 0..6) asks the lane's window (w0 = runner + kRunnerSlot)
// through these, and only these, window calls (verified static, 0x44f820..0x450ebc):
//   kWinCanOpen(slot) -> bit 0: no window up, open a new one: kWinOpen(slot, &msg) -> handle (stored at runner + 0x1fec), or the timed
//   one kWinOpenTimed(s0 15.0, slot, &msg, 1, 1); else kWinCanNext(slot, &msg) -> bit 0: kWinNext(slot, &msg) puts the text in the open one.
//   kWinShowing(slot) -> nonzero while the text is up (step 3 waits; kWinAuto(slot) -> bit 0 lets it pass anyway).
//   kWinChoices(slot, &list) opens the choice list (kChoiceListBytes, proto kChoice*), then kWinChoiceArg(slot, w1).
//   kWinPicked(slot) -> the picked entry's text id, < 0 while none; kWinPickedIndex(slot) -> its index (step 5).
//   kWinChoiceDone(slot) -> kWinChoiceClose(slot); kWinChoiceDone2(slot) -> kWinChoiceClose2(slot) (after a pick).
//   kWinUp(slot) -> bit 0: a window is up; kWinUpClosable(slot); kWinClose(slot) and kWinCloseStyle(slot) close it.
constexpr uint64_t kMessageBody = M(0x49e060), kMessageBodyEnd = M(0x49f7fc);
// Step 1 (before the window is asked) holds the message (returns 1, step stays 1) while either holds (static, 0x44f820 case 1):
//   the lane's camera entry (kLaneStates is the camera manager) + slot * kLaneStateStride has +kLaneStateMode == 1 (the event
//   camera) and +kLaneStateBusy != 0 (its move is under way; only slot 0's camera is ticked offline, so slot 1's never finishes:
//   verified runtime, P5 run 6, lane 1 held 660+ dispatches with mode 1 busy 1)
//   (unless the command's flag argument skips that test), or runner + kRunnerHoldMotion is 1..2000 and kBodyMotion(the lane's body,
//   PM+0x30 / +0x38) returns it (the message waits for the body to leave that motion); a fade test holds it 180 frames at most.
constexpr uint64_t kLaneStates = M(0x36e3e90), kLaneStateStride = 0x150, kLaneStateMode = 0x4a0, kLaneStateBusy = 0x5d1;
constexpr uint64_t kRunnerHoldMotion = V300(0x160cull, 0x15f4ull), kBodyMotion = M(0x2a4820);
constexpr uint64_t kWinCanOpen = M(0xb87cc4), kWinOpen = M(0xb8619c), kWinOpenTimed = M(0xb86460), kWinCanNext = M(0xb87bec), kWinNext = M(0xb862b0);
constexpr uint64_t kWinShowing = M(0xb86ccc), kWinAuto = M(0xc9810), kWinChoices = M(0xb86388), kWinChoiceArg = M(0xb88020);
constexpr uint64_t kWinPicked = M(0xb871dc), kWinPickedIndex = M(0xb8702c), kWinChoiceDone = M(0xb87da0), kWinChoiceClose = M(0xb87890);
constexpr uint64_t kWinChoiceDone2 = M(0xb880f8), kWinChoiceClose2 = M(0xb87f4c);
constexpr uint64_t kWinUp = M(0xb87a3c), kWinUpClosable = M(0xb872b4), kWinClose = M(0xb87464), kWinCloseStyle = M(0xb8753c);
// (list): clears a choice list (kChoiceListBytes) as 0x44f820 step 4 does first. Step 4 then writes per entry i (text id valid,
// 1..0xf9f) u32 0x1c at + i * 0x358 + 8 and u16 id at + 0x10, every id at + kChoiceIds + 4 * i, then the tail: u8 count + 0x1430,
// u32 + 0x1434 (cancel index), + 0x1438, + 0x143c (0x480046 when the cancel index < 6), u8 + 0x1442 (cancel index < 6).
constexpr uint64_t kChoiceListInit = M(0x27e3c0), kChoiceIds = 0x1418;
constexpr float kWinTimedSeconds = 15.0f;
// Every window gets a new number: i32 kWinNumbers[slot] is the last one opened, one higher each time. kWinCloseNumber(slot, number) closes that
// window and no other, also one that is not closable for kWinClose. Whoever opened it sees by the number that it is gone.
constexpr uint64_t kWinNumbers = V300(0x3643df0, 0), kWinCloseNumber = V300(0xb87614, 0);
// Behind those calls (2.0.1a, static; the client's log reads them, nothing writes them). The talk screen is the UI object of
// class kTalkClass in the kUiOwner list: entry -> holder -> its array, whose first is slot 0's.
// kTalkWindowOf(screen) -> its message window or 0. Window +: the pane, u32 state (1..2 up), u8 opened (bit 3), i32 ended (what
// kWinShowing returns, -1 until the text is read), u16 the writer state it last saw, u32 flags (bit 9 waits for a sound).
// vtable kTalkWindowTextId(window, 0) -> the text's id in the pane; kTextWriterOf(pane, id) -> its writer.
// Writer +: u16 state (3 types, 4 waits for a key, 10 done; a new window sets it to 3, a next text only from 9 or 10), u64 read
// offset, u64 letters shown, f32 speed, budget, three waits and a delay in seconds, u8 held by an actor (bit 0), fast, skip and key
// marks. kTextFrameTime: the f32 it counts with.
constexpr uint64_t kTalkClass = 0xa9, kTalkWindowOf = V300(0x10f8aa0, 0xfdf460);
constexpr uint64_t kTalkWindowPane = 0x68, kTalkWindowState = 0x90, kTalkWindowOpened = 0xa0, kTalkWindowEnded = 0xa4;
constexpr uint64_t kTalkWindowSaw = 0xa8, kTalkWindowFlags = 0xac, kTalkWindowBytes = 0xd8, kTalkWindowTextId = 0x80;
constexpr uint64_t kTextWriterOf = V300(0xb655b0, 0xa82630), kTextFrameTime = V300(0x3640440, 0x34c03f0), kTextWriterBytes = 0x1f18, kTextWriterState = 0x288;
constexpr uint64_t kTextWriterSpeed = 0x200, kTextWriterBudget = 0x208, kTextWriterWaits = 0x20c, kTextWriterDelay = 0x21c, kTextWriterRead = 0x228;
constexpr uint64_t kTextWriterShown = 0x230, kTextWriterHeld = 0x1f0d, kTextWriterFast = 0x1f0e, kTextWriterSkip = 0x1f0f, kTextWriterKey = 0x1f10;
constexpr uint16_t kTextWriterWaitsForKey = 4, kTextWriterDone = 10;
// Resolves an inline dialogue tag actor slot (0 player, 1..8 speaker/NPC, 101 +0x1b08) on window lane w0 into u16 *x8.
constexpr uint64_t kTalkTagActor = V300(0x4bb3f0, 0);

// World server P5b (modding-docs world-server/P5-NOTES.md P5b). Text: kTextLookup(&text ref) -> the bank's UTF-8 text with its tags
// (0x248338, by text kind); kTextExpand(x0 unused, w1 slot 0..1, in, size <= 0x1000, out, args, w6 n <= 6, w7 0) resolves every tag
// for that window slot (it stores the slot in a global byte the resolvers read) into `out` (in == out allowed; the caller 0xa80a40
// renders a pane's text this way). Args: n x 0x18 bytes {u64 kTextArgVtable, u32 type (1 number, 5 string), u64 value}, built by
// 0xa80a40 from a text ref's 0x88-byte args (type 0..5 a number at +8, 6 a char pointer at +8, 7 an inline string at +8).
constexpr uint64_t kTextLookup = M(0x265018), kTextExpand = M(0xf8cda0), kTextArgVtable = M(0x34b35f8);
constexpr uint64_t kTextExpandCache = V300(0x38439f0, 0x36bbff0);   // char[2][kTextBuf]: last raw input per window slot (kTextExpand cache key)
constexpr uint64_t kTextArgSize = 0x18, kTextBuf = 0x1000;
// Event runner layout for a Ui wait: the tracks at runner + kRunnerTracks + i * proto::kTrackBytes (track + kTrackRunner = the runner),
// the generic handler step at track + kTrackHandlerStep (0x42's step 0..3; the message body's own step is kTrackStep).
constexpr uint64_t kRunnerTracks = 0x38, kTrackHandlerStep = 0x68;
// A track's script (#1266, lifted 0x4520c4, the skip / timeout test of 66 handlers): u64 track + kTrackScript -> script object (+
// kScriptCommandArray u64 -> commands of kScriptCommandSize bytes {u32 id, u64 args, u32 count}, + kScriptCommandCount u32), u32 track +
// kTrackCommandIndex the command it runs. Both live in the process that started the talk: a copied runner image carries the server's.
constexpr uint64_t kTrackScript = 0x48, kTrackCommandIndex = 0x50, kTrackWaitTimer = 0x58;   // f32 frames waited in cmd 0x3 step 1 (f_710049e060, visitor timeout 180.0f)
constexpr uint64_t kScriptCommandArray = 0x18, kScriptCommandCount = 0x20, kScriptCommandSize = 0x18;
// The creature status panel (UI class 0xcf; #1265): kStatusPanelOpen(&u16 actor id) shows it (command 0x3a with an int arg1 != 0),
// kStatusPanelClose() hides it (0x3a otherwise, and the talk end 0x3daea0 on the process that ran the talk).
constexpr uint64_t kStatusPanelOpen = M(0xb786f0), kStatusPanelClose = M(0xb78794);
// Talk-replay census (R15-TALK-REPLAY-CENSUS.md): server heap pointers in the runner image (must be zeroed on the client),
// actor resolve/find for cue null-checks, and closers for commands that leave UI/camera/fade active or are aborted mid-wait.
constexpr uint64_t kRunnerActorArray = 0x1a88, kRunnerActorCount = 0x1a90;
// The array always points at its own runner + kRunnerActorStore (set once by the runner's constructor 0x4cd440): 8 u16 actor ids. The word
// after the count (+0x1a98) is the room, always 8, not a length: a reader (0x4bb3f0) that finds room takes entry 0 even with a count of 0.
constexpr uint64_t kRunnerActorStore = 0x1aa0;
// The same pattern for the list of who takes part (6 u16 actor ids): the constructor points it at its own runner + kRunnerPartStore.
constexpr uint64_t kRunnerPartArray = 0x1ae0, kRunnerPartStore = 0x1af8;
constexpr uint32_t kRunnerPartSlots = 6;   // a creature the script brings in (commands 0x4c, 0x94) is put in here too
// Other 8-byte words of the runner that can hold addresses of its process (the constructor sets each to 0). The text code reads none.
constexpr uint64_t kRunnerPointerWords[] = {0x1ad8, 0x1b28, 0x1cb0, 0x1fa8};
// The runner's two hash tables {offset, bytes}, header and storage: their links and buckets are addresses inside their own runner, which the
// constructor sets. The text code reads neither.
struct RunnerTable { uint64_t at, bytes; };
constexpr RunnerTable kRunnerTables[] = {{0x1b30, 0x130}, {0x1cb8, 0x268}};
constexpr uint64_t kRunnerNewActor = 0x1514;   // u32: the actor id of the creature command proto::kMakesCreature made
constexpr uint64_t kActorResolve = M(0x4a0460), kActorFind = M(0x2a8384);
// The highest actor code a camera cue's arg resolves to an actor (R15: codes 1024..1057 go 0x456814 -> kActorFind); the cue check
// tests 1..kCueActorCodeMax, other values name no actor and need no check.
constexpr int32_t kCueActorCodeMax = 1057;
constexpr uint64_t kEventCamRestore = M(0x4a2a58);       // (u8 slot, bool instant): restores Event Camera mode 2 (runner cleanup 0x47f260)
constexpr uint64_t kMaterialsDropClose = M(0xb788a8);    // (): closes uiMgr+4568 widget left open by command 0x8a (arg0 >= 1)
constexpr uint64_t kTipPopupClose = M(0xb6dd14);         // (u8 slot): closes tutorial popup 0xde (0x05)
constexpr uint64_t kInfoCardClose = M(0xb6a874);         // (): closes info card 0xc3 (0x25, 0x39, 0xca)
constexpr uint64_t kPreviewModelMgr = M(0x36e3da0), kPreviewModelUnload = M(0x2152bc);   // (mgr): unloads 3D preview (0x25, 0xca)
constexpr uint64_t kBagUiClose = M(0xb7e0d8);            // (u8 slot, 0, 0): closes bag/storage UI 0x8d (0x29, 0x42)
constexpr uint64_t kShopUiClose = M(0xb7928c);           // (): closes shop UI 0x132 (0x2b)
constexpr uint64_t kRotomCdClose = V300(0xb79918, 0);    // (u8 mode): closes Rotom CD menu UI 0x138 (0x86)
// *(main + kUiOwner) + kUiInputOff u8: while one of the bits 0 to 3 is set, no screen of any player gets a button, and the button guide is
// hidden. Command 0x57 and the page of a PC lesson set bit 0 when they are done, for the message that follows: the game's message command
// opens its window and then calls kUiInputFree(bit) for the bits 0, 1 and 2.
constexpr uint64_t kUiInputOff = V300(0x1290, 0x1288), kUiInputFree = V300(0xb69e40, 0xa86ec0);
constexpr uint8_t kUiInputOffBits = 0xf;
constexpr uint32_t kUiInputMessageBits = 3;
constexpr uint64_t kGateUiClose = M(0xb80254);         // (u8 slot): closes gate destination UI 0x61 (0x9b)
// Command 0x42 (0x43ce14, "show an item": step 0 closes the message window, 1 opens the bag picker 0xa99e98(slot, params), 2 waits on
// 0xa9a37c(slot, 8)); on a pick it stores the picked bag slot (R + 0x13e0990 / 0x13e0992 by the bag, -1 when > 130) as u16 at the
// lane's player body + kShowItemSlot, which the talk's reaction reads.
constexpr uint64_t kShowItemSlot = V300(0xb7baull, 0xa98aull);
constexpr uint32_t kNoItemSlot = 0xffff;   // nothing picked
// What a Ui command leaves on the causer's own body that the server's script reads after it (a client reports these in its UiDone).
struct UiBodyField {
    uint32_t command;
    uint32_t at;
    uint8_t size;
};
inline constexpr UiBodyField kUiBodyFields[] = {{0x42, static_cast<uint32_t>(kShowItemSlot), 2}};
// The commands that ask how many of one item the player hands over (window 0xae, 0xa934f4): where in the runner they put the number
// (u32). Every reader takes less than 1 as "none"; the script takes the items in a later step.
struct UiCountField {
    uint32_t command;
    uint32_t at;
};
inline constexpr UiCountField kUiCountFields[] = {{0x43, V300(0x1670ull, 0x1658ull)}, {0x71, V300(0x1690ull, 0x1678ull)}, {0xcf, V300(0x1630, 0x1618)},
                                                   {0xdd, 0x15e0}};   // 0xdd: 3.0.0 only
// The player's lock bytes (player + kPlayerLocks, 3 bytes): the field's action handlers 0x31703c run only while all are 0 (P4-NOTES P4c).
constexpr uint64_t kPlayerLocks = V300(0xb83aull, 0xa9eaull);
constexpr unsigned kPlayerLockBytes = 3;
// The event-script handler table (0x34c1230, 209 entries, extract/script_commands.tsv; 229 on 3.0.0, the old 209 at their old numbers): what a client calls for a Ui wait.
constexpr uint64_t kScriptHandlers = M(0x3641330);
constexpr unsigned kScriptCommands = V300(0xe5u, 0xd1u);
// The lane-image swap (gate0/EVENT-LANES-RUNTIME.md 5): what a lane-1 talk owns besides runner 1 and queue lane 1.
constexpr uint64_t kLaneImageByte = V300(0x4061ull, 0x4021ull);                     // ER + 0x4021
constexpr uint64_t kEventModeWord = M(0x36e7fe8), kEventModeLane1 = V300(0x164, 0x144);   // *(main + 0x35650e8) + 0x144

// World server P6a (modding-docs world-server/P6-NOTES.md; re/R7-UI.md, R9-SLOTS.md). The menu operations a client sends as intents:
// kShopBuy(w0 screen player, w1 entry 1..0x7ff, w2 count, w3 flag) -> bit 0 bought (stock 0xe88568, price 0xe88424, money on CM,
// purchase record 0x5bdc5c, then the give 0xe889f8: bag add, recipe); its UI caller 0xf154a0 sets screen + 201 bit 0 on a buy.
// kChallengeClaim(x0 CM, w1 id 1..kChallengeMax): state 3 -> 4 (0x63732c, kind 7 raised) and the coins (0x637480) when not a visitor.
// kBagCommit / kContainerCommit(w0 player, w1 kind, x2 &{data, length} of 16-byte slots (+8 item word, +0xc count), w3 type, w4 id) -> 1:
// the screen's temp copy written over the live slots (kind 0 or 4: the 130 bag slots of the player; another kind: the slice
// kSliceOf(w0 type, w1 id, &first, &count) of kStoreOf(w0 player, w1 kind, w2 type, w3 id, w4 0)). Only the container screen's staged
// path (an item held with X, commit 0xff3be8) goes through them; its A "Add" / "Take" moves write the live slots directly (P6-NOTES 18),
// so a client watches the open screen's slots (kContainerScreenFrame, x0 = the screen: kind u8 +0x168, type u8 +0x148, id u16 +0x154).
constexpr uint64_t kShopBuy = M(0xf7e0e8), kChallengeClaim = M(0x6bfeb0);
constexpr uint64_t kBagCommit = M(0xf651e0), kContainerCommit = M(0xf653e0), kStoreOf = M(0xf625cc), kSliceOf = M(0x31d290);
constexpr uint64_t kContainerScreenFrame = M(0x11081f8), kContainerScreenType = 0x148, kContainerScreenId = 0x154, kContainerScreenKind = 0x168;
// The screen's u32 state at + kContainerScreenState (kContainerBrowsing: no item held); kContainerScreenCanAct(screen) bit 0: the container
// is still there; kContainerScreenRefresh(screen): both panels re-read the live slots (ui/pkp_sort uses the same three).
constexpr uint64_t kContainerScreenState = 0x160, kContainerScreenCanAct = M(0x11085a0), kContainerScreenRefresh = M(0x110a668);
constexpr uint32_t kContainerBrowsing = 1;
constexpr uint32_t kCommitKindBag = 0, kCommitKindBag2 = 4, kCommitKindNone = 9;
// The funnel every item that enters a player's bag goes through: kBagGiveFunnel(x0 player, x1 stack (+8 u16 item & 0x1fff, +0xc count),
// ...) (co-op's give log, pkp_coop_gives.cpp). P6a's craft probe logs its callers on a client (the craft commit is not found, R7 O1).
constexpr uint64_t kBagGiveFunnel = M(0x3132e0);
// The save regions the world shares (world/server/pkp_world_regions.h): save root + [from, to), ascending. All progress is in them
//. Left out on purpose: the bags (0x13d5150 + 130 x 16, per player), the money (kSaveMoney, per player),
// the identity (0x13d3a89), the clock (0x4a4404, the world time message), m_systemSave, the character status (0x7419d0 on: positions; but kCreatureBuild)
// and the map data (cells: the cell deltas). Also the u32 at 0x741490 (just before m_developmentLevel): a client writes its own value
// there again after every put-back and digest replace (rig3 run 4: drift put it back every 4 scans, the shared-regions digest never
// matched); its writer is not mapped, so it stays each process's own.
struct SharedRegion {
    uint32_t from, to;
    const char* name;
    bool keep = false;   // progress only, no counters: a block that keeps changing is still sent
};
// The stage's building record of each creature: which kit called it over, where it has a job. In the game's own online play the host sends it
// with the creature; a visitor's kit screen counts from it.
constexpr uint32_t kCreatureBuild = V300(0x75fb58, 0x741a38), kCreatureBuildSize = 0x48, kCreatureBuildCalled = 0x18;   // u8: a kit called it over
// The stage's habitat records: save root + kHabitatRecords + number * kHabitatRecordSize, number 1..kHabitatRows (0 is empty).
constexpr uint32_t kHabitatRecords = V300(0xa63b78, 0xa44a98), kHabitatRecordSize = 0x28, kHabitatRecordCount = 0x401;
// What each creature wears (new in 3.0.0; 2.0.1a has none, and no row): save root + kWorn + chara * kWornSize, + 8 eight pairs
// {u8 accessory, u8 colour}, + 0x18 eight flags. A creature's part of its looks (actor + kLooksPart: u16 + kLooksActor its actor id, u32
// + kLooksChara its row) has the byte kLooksRedraw: the creature's own update sees it, draws what the row says and clears it, but only
// when the creature has a parent user id. For story characters with no parent user id, the game's own story-flag setter calls
// kLooksRefresh(looks) directly to queue slot changes (+kLooksPending / +kLooksRemove) against what is currently attached (+kLooksAttached).
// From row kWornStandIns on, a creature stands for another one and is drawn from that one's row.
constexpr uint32_t kRotomCdOwn = V300(0x240570, 0), kRotomCdSize = V300(0x20, 0), kRotomCdHostCopy = V300(0x16d3448, 0);
constexpr uint64_t kRotomCdPartOf = V300(0x2d9724, 0), kRotomCdSetSlot = V300(0x43dbd0, 0), kRotomCdPlayCd = V300(0x43dd74, 0);
constexpr uint32_t kWorn = V300(0x250bf0, 0), kWornSize = V300(0x20, 0), kWornHostCopy = V300(0x16df928, 0), kWornStandIns = 0x413;
constexpr uint64_t kLooksPart = V300(0x2528, 0), kLooksActor = 8, kLooksChara = 0xc, kLooksAttached = 0x10, kLooksPending = 0x30,
                   kLooksRemove = 0x40, kLooksRedraw = 0x57;
constexpr uint64_t kLooksRefresh = V300(0x2cbae0, 0);
// Which creatures belong to a running photo contest and where (new in 3.0.0; 2.0.1a has none, and no row): save root + kContestRows +
// chara * kContestRowSize, u8 + 8 area, u8 + 9 place (-1..2). A visitor's game reads its copy at save root + kContestRowsHostCopy.
constexpr uint32_t kContestRows = V300(0x258f30, 0), kContestRowSize = V300(0x10, 0), kContestRowsHostCopy = V300(0x16e7c68, 0);
// Resident comfort (one record per creature): save root + kComfortOwn + chara * kComfortSize.
// A visitor's game reads its host copy at save root + kComfortHostCopy (PC list and comfort getters).
constexpr uint32_t kComfortOwn = 0xa2150u, kComfortSize = 0x610u;
constexpr uint32_t kComfortEnd = kComfortOwn + kCharaCount * kComfortSize;
constexpr uint32_t kComfortHostCopy = V300(0x1535028u, 0x1564d58u);
// In a record: what the creature likes nearby, kComfortDesires desires of kComfortPlaces places each, once at + kComfortExist and once at
// + kComfortUse. A place: i16 x, i16 z, u16 part (0 or from kComfortNoPart on: none), u8 y, u8 not 0 when x, y, z count from a building.
constexpr uint32_t kComfortExist = V300(0x44, 0), kComfortUse = V300(0x184, 0), kComfortDesires = 4, kComfortPlaces = 10, kComfortPlaceSize = 8;
constexpr uint16_t kComfortNoPart = 0xfff;
// The game's bookkeeping of those places when a part goes (x1 part, x2 i16[3] cell, w3 bit 0 on), was moved or was put down. On a visitor
// they write the visitor's copy. Nothing they return is used.
constexpr uint64_t kComfortPartRemoved = V300(0x300e40, 0), kComfortPartMoved = V300(0x3007c0, 0), kComfortPartPlaced = V300(0x300160, 0);
// Dowsing follower readiness (one 16-byte record per creature, byte +8 = Search follower ready to dowse):
// written on the server by f_710042ad08 -> f_710042af5c, read on visitors by f_71005ff1c0 at save root + kSaveDowsingHostCopy.
constexpr uint32_t kSaveDowsing = 0x81450u, kSaveDowsingSize = 0x10u, kSaveDowsingCount = 1050u;
constexpr uint32_t kSaveDowsingHostCopy = V300(0x1514328u, 0x1544058u);
inline constexpr SharedRegion kSharedRegions[] = {
    {kFriendOwn, kFriendOwn + kFriendCount * kFriendSize, "friendship (one record per creature)", true},
#if PKP_GAME_BUILD == 300
    {kCraftWorkOwn, kCraftWorkOwn + kCharaCount * kCraftWorkSize, "material jobs", true},
    {kSaveDowsing, kSaveDowsing + kSaveDowsingCount * kSaveDowsingSize, "dowsing follower readiness (one record per creature)", true},
#endif
    {0x8b860, 0x93ba0, "homes (m_Home: which habitat or house each creature lives in, P7w)"},
    {kTalkRecOwn, kTalkRecEnd, "story talks (one record per creature)", true},   // what the story lets a creature say: its bubble
    {kComfortOwn, kComfortEnd, "resident comfort (one record per creature)"},
    {0x22fef0, 0x23c3d0, "general requests (one entry per chara, P6b)", true},
#if PKP_GAME_BUILD == 300
    {kRotomCdOwn, kRotomCdOwn + kCharaCount * kRotomCdSize, "Rotom CDs", true},
    {kWorn, kWorn + kCharaCount * kWornSize, "what each creature wears", true},
    {kContestRows, kContestRows + kCharaCount * kContestRowSize, "photo contest creatures", true},
#endif
    {V300(0x4aeba0u, 0x4a26a0u), V300(0x4b0d08u, 0x4a4404u), "story and abilities"},
    {V300(0x4b0d0cu, 0x4a4408u), V300(0x4b1d30u, 0x4a5410u), "story and abilities (after the clock)"},
#if PKP_GAME_BUILD == 300
    {0x6b1e10u, 0x6b3960u, "contents and challenge header"},   // pre-3.0.0 challenge block between (not saved on 3.0.0)
    {0x6bb01eu, 0x6cca88u, "challenges and shop stock"},       // pre-3.0.0 shop block between (not saved on 3.0.0)
    {0x6d2ff2u, 0x6ed460u, "shop flags and session"},          // 3.0.0 has the photo contest between
#else
    {0x6a54f0u, 0x6cfdd8u, "contents, challenges, shop"},
#endif
    {V300(0x6ed4b8u, 0x6cfdd8u), V300(0x75f348u, 0x741490u), "histories"},
    {V300(0x75f34cu, 0x741494u), V300(0x75f498u, 0x7415e0u), "area levels and contents (after the own u32)"},
    {V300(0x75f498u, 0x7415e0u), V300(0x75f53a, 0x741682), "stamp card (its own rows: counters tick on both sides of it, and a ticking block is left out whole)", true},
    {V300(0x75f746, 0x741682), V300(0x75f75eu, 0x74169au), "stamp card's dates", true},   // 3.0.0 has the Cloud Islands' stamps between
    {V300(0x75f75eu, 0x74169au), V300(0x75f770, 0x7416ac), "contents before the money (after the stamp card)"},
    {V300(0x75f798u, 0x7416b0u), V300(0x75f7f8, 0x741710), "contents tail (after the money)"},
    {V300(0x75f800, 0x741710), V300(0x75faf0u, 0x7419d0u), "contents tail, rest"},   // 3.0.0 has the Cloud Island's date between
    {kCreatureBuild, kCreatureBuild + kCharaCount * kCreatureBuildSize, "building work of each creature", true},
    {kProfessorTalk, kProfessorTalkEnd, "the professor's story talk", true},
    {V300(0x987c60u, 0x9659a0u), V300(0x98e8c0u, 0x96c600u), "quests (27 KB, PLAN 14; rounded up)"},
#if PKP_GAME_BUILD == 300
    // What the story sets for the world. A creature's story accessory hangs on the first byte.
    {kStoryFlags, kSaveEffectRecord + kEffectWildPop, "story settings: flags, creatures' work and rest", true},
    {kSaveEffectRecord + kEffectMovable, kSaveEffectRecord + kEffectTipId, "story settings: movable object, light, mood, work, weather", true},
    {kSaveEffectRecord + kEffectTipEnd, kSaveEffectRecord + kEffectTimers, "story settings: music, effects, presents", true},
#endif
#if PKP_GAME_BUILD == 300
    {0xa310e0u, 0xa54360u, "gimmicks, growth"},   // the players' home between comes with the game's own event
    {0xa54368u, kHabitatRecords, "placement"},   // the habitat records after it too
#else
    {0xa0ee20u, kHabitatRecords, "gimmicks, growth, placement"},   // the habitat records between come with the game's own event
#endif
    {kHabitatRecords + kHabitatRecordCount * kHabitatRecordSize, V300(0xa70618u, 0xa516a8u), "rooms, buildings, buried items (to kRelicSaveEnd: the last two' cells)"},
    {kFlowerHoney, kFlowerHoneyEnd, "honey flowers taken today (one count for all)", true},
    {V300(0x1400af8u, 0x13d3630u), V300(0x1400afcu, 0x13d3634u), "stage flags (weather lock, Pokemon Center machine)"},
    {V300(0x1402e40u, 0x13d5970u), V300(0x1408c90u, 0x13db7c0u), "common store"},
    {V300(0x1417e78u, 0x13ea9a8u), V300(0x1492d08, 0x1462438), "stage store"},
};
// What only game 3.0.0 keeps in the save and nobody shares yet, all outside the regions above: each gets a line at start
// (domains::log_tables).
struct NotShared {
    uint32_t from, to;
    const char* name;
};
inline constexpr NotShared kNotSharedYet[] = {
    {0x75f53a, 0x75f746, "stamps taken today on Cloud Islands"},
    {0x75f770, 0x75f794, "today's special goods on the player's own Cloud Island"},
    {0x75f7f8, 0x75f800, "when the player's own Cloud Island was made"},
};
// What the game's own events bring to every player on 3.0.0 (events 0x26, 0x27 and the small states). Never a shared range as well: their readers leave out what
// already stands in the save, so bytes that came first would keep the thing itself from appearing. domains::tables_fit checks it.
inline constexpr NotShared kFromEvents[] = {
    {0x6ed460, 0x6ed4b8, "the photo contest"},
    {0x16f4f10, 0x16f4f5c, "the photo contest, where a visitor's game reads it"},
    {0x1400f24, 0x1400f28, "the place of the photo contest"},
    {0x13ff2f0, 0x1400af8, "things in shelves"},
    {0x13ff0ec, 0x13ff2ec, "polished objects"},
    {0x1400b14, 0x1400b18, "party time"},
    {0x16f4ce4, 0x16f4ce5, "offering of the day, where a visitor's game reads it"},
    {0x16f4ce6, 0x16f4cf0, "honey, where a visitor's game reads it"},
    {0xa54360, 0xa54368, "the players' home (kHomeRecord)"},
    {0x16f4c70, 0x16f4ca0, "the players' home, where a visitor's game reads it"},
};
constexpr uint64_t kFriendGain = M(0x3dfb74);    // (comp, s16 amount, w2 flag): every friendship gain; comp +0xc = u32 chara
constexpr uint64_t kFriendGainChara = 0xc;

// World server P6b (modding-docs world-server/P6-NOTES.md P6b; coop-v2/REQUESTS-RE.md 1, U1, U2). The general request entries: one per
// chara (< kGeneralRequestCount) at save root + kGeneralRequests + chara * kGeneralRequestSize (the own CMNDAT copy; offline the game's
// 3-way select takes it): +8 u8 state (0 none, 2 offered, 3 accepted, 4 fulfilled, 5 done), +0xe u8 progress, +0xf u8 type, +0x10 u16 the
// request id, +0x12 u8 the target count, +0x14 u16 the reward item, +0x16 u8 its count, +0x18 u8 active (a request today). The unique
// request manager MU = *(main + kUniqueManager): per id a 16-byte slot at MU + id * 16, +0 u16 the bound resident's actor id.
constexpr uint64_t kGeneralRequests = 0x22fef0, kGeneralRequestSize = 0x30;
constexpr uint64_t kGeneralRequestsHostCopy = V300(0x16c2dc8, 0x16f2af8);   // where a visitor's game reads the host's entries, same rows (SHARED-PROGRESS-201 1b)
constexpr uint32_t kGeneralRequestCount = 0x41a;
// Where a visitor's game reads the host's records instead of its own save's (it picks between the two addresses with the same row
// arithmetic). A client writes these shared records at both places.
struct HostCopy {
    uint32_t from, to;   // in kSharedRegions
    uint32_t copy;       // save root + where `from` is copied to
    uint16_t row;        // bytes per creature, slot or area
    const char* name;
};
inline constexpr HostCopy kHostCopies[] = {
    {kFriendOwn, kFriendOwn + kFriendCount * kFriendSize, kFriendHostCopy, kFriendSize, "friendship"},
#if PKP_GAME_BUILD == 300
    {kCraftWorkOwn, kCraftWorkOwn + kCharaCount * kCraftWorkSize, kCraftWorkHostCopy, kCraftWorkSize, "material jobs"},
    {kSaveDowsing, kSaveDowsing + kSaveDowsingCount * kSaveDowsingSize, kSaveDowsingHostCopy, kSaveDowsingSize, "dowsing follower readiness"},
#endif
    {kComfortOwn, kComfortEnd, kComfortHostCopy, kComfortSize, "resident comfort"},
    {kGeneralRequests, kGeneralRequests + kGeneralRequestCount * kGeneralRequestSize, kGeneralRequestsHostCopy, kGeneralRequestSize, "daily requests"},
    {kTalkRecOwn, kTalkRecEnd, kTalkRecHostCopy, kTalkRecSize, "story talks"},
#if PKP_GAME_BUILD == 300
    {kRotomCdOwn, kRotomCdOwn + kCharaCount * kRotomCdSize, kRotomCdHostCopy, kRotomCdSize, "Rotom CDs"},
    {kWorn, kWorn + kCharaCount * kWornSize, kWornHostCopy, kWornSize, "what creatures wear"},
    {kContestRows, kContestRows + kCharaCount * kContestRowSize, kContestRowsHostCopy, kContestRowSize, "photo contest creatures"},
#endif
    {V300(0x1402e40u, 0x13d5970u), V300(0x1408c90u, 0x13db7c0u), V300(0x16ebe08, 0x170f658), 16, "common store"},   // the boxes the whole world shares, one entry per slot
    {kSaveAreaLevel, kSaveAreaLevel + kAreaStages, kSaveAreaLevelMirror, 1, "area levels"},   // the PC waits for its area's level
    {kSaveGateHistory, kSaveGateHistory + kGateCount, kSaveGateMirror, 1, "opened area gates"},
    {kSaveHome, kSaveHome + kHomeCount * kHomeSize, kSaveHomeMirror, kHomeSize, "homes"},   // the name at a home, "no home" in the lists
};
constexpr uint64_t kGeneralState = 8, kGeneralProgress = 0xe, kGeneralType = 0xf, kGeneralId = 0x10, kGeneralTarget = 0x12;
constexpr uint64_t kGeneralReward = 0x14, kGeneralRewardCount = 0x16, kGeneralActive = 0x18;
// The routine that offers ordinary requests (0x61fac0, every frame): *(main + kRequestManager) + kDailyMachine u32 its state (2 waits an
// hour, 3..10 one step a frame, 11 re-arm), + kDailyPick the pick being built (u16 the creature first), + kDailyTimer f32 seconds left.
constexpr uint64_t kRequestManager = M(0x36e8060), kDailyMachine = 0x32d8, kDailyPick = V300(8, 8), kDailyTimer = V300(0x1c, 0x1c);
constexpr uint64_t kDailyRoutine = V300(0x698d40, 0x61fac0);
constexpr uint64_t kUniqueManager = M(0x36e8060), kUniqueSlotSize = 0x10;
// The bubble a creature shows for its requests. The game's two per-frame steps for one slot, (x0 MU, x1 slot): an
// offered request, and a taken or fulfilled one. Each removes the creature's request bubble and puts up the one that fits the record;
// neither writes the save. kBubbleClear(x0 talk part, w1 kind) removes a kind's bubble. The talk part is what actor vt + kFollowPart returns
// + kTalkPart: u16 + kTalkBubbleScene (0 none), u32 + kTalkBubbleKind, u16 + kTalkBubbleOwner (the creature whose request put it there, when
// it is another one's). The same return + kRequestPartId: u8 the unique request the creature has open, 0 none.
constexpr uint64_t kRequestOfferBubble = V300(0x68a624, 0x61365c), kRequestTakenBubble = V300(0x68c604, 0x61524c), kBubbleClear = V300(0x3edfc0, 0x3b1800);
constexpr uint64_t kTalkPart = V300(0x2bd0, 0x29c0), kTalkBubbleScene = V300(0x18, 0x14), kTalkBubbleKind = V300(0x20, 0x1c), kTalkBubbleOwner = V300(0x24, 0x20);
constexpr uint64_t kRequestPartId = V300(0x2bc8, 0x29b8);
constexpr uint32_t kBubbleKindRequest = 1;
// kBubbleShow(x0 talk part, w1 scene, w2 0, w3 kind, x4 &u16 creature the scene is about (*kNoCreature: none), x5 0): the bubble itself,
// in memory only. The unique requests' table (tables + kUniqueRows): its row's data has the scene of the offer, and another one for an offer
// whose record has kUniqueOtherOffer in its fourth byte.
constexpr uint64_t kBubbleShow = V300(0x3a2bc0, 0), kNoCreature = V300(0x35f98a0, 0), kUniqueRows = 0x1340, kUniqueRowData = 8;
constexpr uint64_t kUniqueRowOffer = 28, kUniqueRowOtherOffer = 30;
constexpr uint8_t kUniqueOtherOffer = 4;
constexpr uint16_t kTalkSceneMax = 2999;
// What the bubble over a creature shows, chosen again every frame (0x3e7ff8, shown by 0x3e8480): the same return + kBubbleView. For the first
// player of this game: u32 + kBubbleHandle the bubble on the screen (-1 none), u16 + kBubbleLine (0 none, 1..1499 a line of text,
// kBubblePicture the picture u8 + kBubbleIcon for a creature of u8 + kBubbleNature), and two records of kBubbleSetSize from + kBubbleSet (+2 u16
// the line) that a script or a mood sets and that win over the talk's own choice. The talk part's lists: + kTalkRequests, + kTalkBubbles,
// + kTalkOthers (u32 how many). u8 + kTalkBusy: not 0 hides what the talk would choose.
constexpr uint64_t kBubbleView = V300(0x36c8, 0x3478), kBubbleHandle = 0x10, kBubbleLine = 0x30, kBubbleIcon = 0x32, kBubbleNature = 0x33;
constexpr uint64_t kBubbleImportant = 0x42;   // u8, non-zero draws the orange/important speech bubble (style 0xa5d)
constexpr uint64_t kBubbleSet = 0x60, kBubbleSetSize = 0x10, kTalkRequests = V300(0x48, 0x28), kTalkOthers = V300(0x128, 0x108), kTalkBusy = V300(0x300, 0x2dc);
constexpr uint16_t kBubblePicture = 1500;
// Sets one of the two short overhead bubble layers on a creature's kBubbleView:
// (view, u8 player_idx, u16 line, u8 icon, u8 nature, u32 layer, u8 arg_type, u32 arg_val; stack: flag0, flag1, flag3, &target_actor).
// On a visitor it writes only the in-memory set entry (+ kBubbleSet + layer * kBubbleSetSize); the client's display pass looks up
// the line in its own language and shows it only to target_actor when target_actor names a player, or to everybody near otherwise.
constexpr uint64_t kBubbleSetFn = V300(0x24eb2c, 0);
constexpr uint64_t kBubbleSetFlags = 0x00, kBubbleSetLine = 0x02, kBubbleSetIcon = 0x04, kBubbleSetNature = 0x05;
constexpr uint64_t kBubbleSetArgType = 0x06, kBubbleSetArgVal = 0x08, kBubbleSetTarget = 0x0c;
constexpr uint8_t kBubbleSetWireFlags = 0x0bu, kBubbleSetDismissed = 0x10u;
// kBubbleMark(view, u8 player of this game, bit, u8 set or clear): a mark the bubble's own update shows once and clears. kBubbleHeart is the
// heart of a friendship that grew. In the game's online play the host sends it, and the visitor's game calls this same function with it.
constexpr uint64_t kBubbleMark = V300(0x42ceec, 0), kBubbleActor = 8;   // view + kBubbleActor: u16 the creature
constexpr uint32_t kBubbleHeart = 0;
// Per-frame timer step on a creature's kBubbleView (view, s0 = dt): counts down the speech (+0x28) and friendship-heart (+0x20) timers.
constexpr uint64_t kBubbleTimerStep = V300(0x2c3440, 0);
constexpr uint64_t kBubbleSpeechTimer = 0x28, kBubblePersistent = 0x3e;   // f32 speech timer; u8 persistent (flags & 0x1) for player 0
// Smooth turn target on a character actor (CharaBase + kActorTurnTarget, idle kTurnIdleYaw = 2*PI from 0x2958c58;
// + kActorTurnBusy u8 AI turn/motion busy byte). Written by f_71004a2e00 (script cmd 0x19/0x1c/0x5f and inline text tags
// <turn>/<$lookat>) and polled by f_71002a6720 (and 4 inlined copies). kActorTurnInstant(actor, s0 = yaw) snaps yaw and resets +kActorTurnTarget.
constexpr uint64_t kActorTurnInstant = V300(0x29fb30ull, 0ull);
constexpr uint64_t kActorTurnTarget = V300(0x25ecull, 0ull), kActorTurnBusy = V300(0x25fcull, 0ull);
constexpr float kTurnIdleYaw = 6.2831854820251465f, kTurnIdleEps = 1.1920929e-5f;
// A UI the game opens for a script's player (by the runner's slot byte, kRunnerSlot) reads and answers that slot's runner
// (ER + slot * kRunnerSize): command 0x42's bag picker (0x43ce14 step 1) takes per slot an enable filter (GOT 0x34857e8 = 0x456cb4 for
// slot 0, 0x34857e0 = 0x456d00 for slot 1 -> 0x46eb30(slot, item): reads the runner's subject actor id at + kRunnerSubject (bit 0xb set
// or kind (id >> 12) not 1..4: every item greyed, A does nothing) and a pick callback (GOT 0x34857f0 = 0x456d4c slot 0, 0x3485800 =
// 0x456d58 slot 1 -> 0x473a60(slot, _, pick)) that opens the confirm and writes its handle to runner(slot) + kRunnerAnswer, which step 2
// polls with 0xaa1f44 (a handle of -1 is never answered: 0xfe20f4). (0x456d64 / 0x456d70 -> 0x473be0 are another picker's pair.)
constexpr uint64_t kRunnerAnswer = 0x1fec, kRunnerSubject = 0x1a86;
constexpr uint64_t kRunnerDexCreature = V300(0x1558, 0);   // runner + u32: the creature whose card 0x25 opens when its script names none
// The part of a runner a script works in, from here to kRunnerSlot; before it are the runner's own table and state words.
constexpr uint64_t kRunnerPlayFrom = kRunnerNext + 4;
// Script register/work area after the 32 tracks (0x38 + 32 * 0xa0 = 0x1438 .. kRunnerSlot): read by text-tag getters.
constexpr uint64_t kRunnerRegsFrom = 0x1438, kRunnerRegsBytes = kRunnerSlot - kRunnerRegsFrom;

// World server P6c (modding-docs world-server/P6-NOTES.md P6c). The workbench crafting screen (UI class 0xe3, one instance, vtable
// pointer main + kCraftScreenVtable): per frame kCraftScreenFrame(x0 screen) while shown; + kCraftScreenState u32 (1 browsing, 6 the
// yes / no confirm, 7 crafting (handler 0xeec9e0), 9 after).
constexpr uint64_t kCraftScreenFrame = M(0xfe84e0), kCraftScreenVtable = M(0x34b3800), kCraftScreenState = 0xa8;
// CM (kCharacterManagerFrame's x0) + kComfortPassBusy: u8 set while a comfort tally pass 0x2c17c0 runs (the pass's cursor u16 at
// CM + 0x800a4); the PC's per-frame open 0x7d41f4 reads it as *(GOT kCharaManagerRoot) + 0x800b8 and opens nothing while it is set.
constexpr uint64_t kComfortPassBusy = V300(0xff2c8ull, 0x800a8ull);
// The player's call of a world object's interaction handler (midhook kObjectPressCall: x0 the object, w1 kind 4 = press; the handler
// is vtable + kObjectPressSlot). The PC object (kPcClass, kPcPending, kPcMenuOpen above) + kPcTimer: f32 the open delay.
constexpr uint64_t kObjectPressCall = M(0x343eb0), kObjectPressSlot = 0x28;
constexpr uint64_t kPcTimer = 0x3c;
// The instruction after each bag count (0x2e9d74) of the quest and unique-request checks: w0 the count of the item in the bag of the
// player in PM slot 0. Quest condition 0x11 (the item word at sp + 0x18); the unique request's item and its second item (sp + 0x28);
// the general request's item (sp + 0x18).
constexpr uint64_t kQuestBagCounted = V300(0x12ce5c, 0x11d118), kUniqueBagCounted = V300(0x68b0a8, 0x614028), kUniqueSecondCounted = V300(0x68b778, 0x614560);
// Unique escort request, just before its no-player branch. x23 holds the follow block, x20 the player to check.
constexpr uint64_t kUniqueEscortPlayer = V300(0x6924bc, 0);
constexpr uint64_t kGeneralBagCounted = V300(0x69bf10, 0x622c50);
// The same after the bag count of the story's item condition (the item word at sp + 0x18).
constexpr uint64_t kStoryBagCounted = V300(0x139078, 0x126f58);
// 3.0.0 only: story condition 0x7da (bag + stage/common stores) after its main-bag count (w0 held, x19 + 8 item word), before stores are added.
constexpr uint64_t kStoryStoreBagCounted = V300(0x61b2d8, 0);
// 3.0.0 only: Silver/Rainbow Feather talks (all four change together): conditions 0xbf/0xc0 (sp + 8 item, w20 held), talk scene pick
// (w21 item, w23 held), and gather before the give event (w9 item, w10 needed).
constexpr uint64_t kFeatherEnoughCounted = V300(0x539d74, 0), kFeatherFewCounted = V300(0x539eb8, 0);
constexpr uint64_t kFeatherTalkCounted = V300(0x4b4164, 0), kFeatherGiveGather = V300(0x4fea9c, 0);
// 3.0.0 only: diploma talk (sp + 8 item 0x727, w21 held) and Roserade Tea getter 38 (sp + 8 item 0x4f, w19 held).
constexpr uint64_t kDiplomaCounted = V300(0x527150, 0), kTeaCounted = V300(0x4d83d8, 0);
// 3.0.0 only: a creature that swaps items for others. Its two talk callbacks count the bag of the player in PM slot 0 themselves; the
// places are the compares after that. The offer: w23 needed, w8 held, x24 the item. The swap, before the game takes the items out of that
// bag: w8 needed for all the swaps, w27 held, x25 the item.
constexpr uint64_t kSwapOffered = V300(0x504ad0, 0), kSwapCounted = V300(0x5051c4, 0);
// The command that asks how many swaps (proto::kAsksSwaps): runner + kRunnerSwapItem u32 the item, and the place after its own count, w20
// how many are held. The most a player can pick follows from it.
constexpr uint64_t kRunnerSwapItem = V300(0x15d0, 0), kSwapsCounted = V300(0x49d804, 0);
// The hand-in's take kRequestTake(x0 &creature id, w1 item, w2 needed): the bag of the player in PM slot 0, nothing when it holds fewer;
// it queues the game's give scene, which removes the items and adds them to the request's progress. The plain store into a bag (no
// "item got", no history, no screen) kBagStore(_, w1 the player's kPlayerModeByte, x2 the stack, x3 a result, w4 0, w5 0, w6 0, w7 -1):
// result + 0 u32 = 2 going in, + kBagStoreLeft u16 what found no room.
constexpr uint64_t kRequestTake = V300(0x697368, 0x61e588), kBagStore = V300(0x315cb8, 0x2e70e0), kBagStoreLeft = 8;
// A request for any item of a kind: the two counts (x0 the player, x1 the kind test (w0 item, w1 kind) -> bit 0, w2 the kind) and the two
// hand-ins that choose one such item from that bag and pass it to kRequestTake: (x0 &creature id, w1 the item named, w2 the kind) and
// (x0 &creature id, w1 the kind), with the kind test each goes by.
constexpr uint64_t kKindCountA = V300(0x68d580, 0x615cc0), kKindCountB = V300(0x68daa0, 0x6161e0), kKindTakeA = V300(0x697080, 0x61e2a0), kKindTakeB = V300(0x697240, 0x61e460);
constexpr uint64_t kKindTestA = V300(0x68d9e0, 0x616120), kKindTestB = V300(0x68def0, 0x616630);
// The count of the requests that only want to see such an item: (x0 the player, x1 a test (w0 item) -> bit 0), no kind.
constexpr uint64_t kShownCount = V300(0x31bbc0, 0x2ece60);
// The count of different music discs, after the player's bag and before the creature's own: sp + kDiscSet the set of the discs seen (a
// disc counts once), sp + kDiscByte the u8 the game hands to the set's insert (x0 the set, x1 &disc). kItemDisc: which disc an item is,
// in its record of kItemTable; 1..kDiscMax.
constexpr uint64_t kDiscsCounted = V300(0x31b560, 0x2ec800), kDiscInsert = V300(0x31ba80, 0x2ecd20);
constexpr uint64_t kDiscSet = 0x10, kDiscByte = 0xc, kItemDisc = 0x27;
constexpr uint8_t kDiscMax = 200;

// ---- World server H6: building kits and construction (BUILDING-RE.md, BUILD-KIT-1205-RE.md, BUILD-KIT-TIMER-RE.md) ----
// Three building classes (all derived from placed-object base 0x32643d0): vtables kBuildClass0/1/2.
// Object fields: +0x18 u32 / +0x1c u16 = 6-byte object key (same 6 bytes kPlacedObjectByKey 0x7716c0 takes),
// +0x51 s8 BuildState (kBuildState), +0x52 u8 pre-screen state (kBuildBeforeScreen), +0x57 u8 scaffold step (kBuildStep),
// +0x59 u8 build record slot 0..15 / 0xff (kBuildSlot).
// Build record R + kBuildRecords + slot * kBuildRecordSize: +0 6-byte key, +6 active (bit 0), +8 u16 worker chara id,
// +0x10 f32 start time, +0x18 s8 state, +0x19 u8 scaffold step, +0x20 u8 worker-at-work.
constexpr uint64_t kBuildClass0 = M(0x33ed740), kBuildClass1 = M(0x33ee0d8), kBuildClass2 = M(0x33eea70);
constexpr uint64_t kBuildObjKey = 0x18, kBuildBeforeScreen = V300(0x56ull, 0x52ull);
constexpr uint64_t kBuildRecordWorker = 0x08, kBuildRecordStep = 0x19, kBuildRecordWorking = 0x20;
// + kBuildRecordMarks u8: bit kBuildUnopened is set when the kit is placed and cleared by the press that opens it, on the presser's game only.
constexpr uint64_t kBuildRecordMarks = 0x1b;
constexpr uint8_t kBuildUnopened = 1;
constexpr uint64_t kBuildCheckMarks = V300(0x913ffc, 0x85a0f0);   // updates bit 3 of + kBuildRecordMarks while a kit screen is open
// A creature's talk part: + kTalkPartActor u16 its actor id, + kTalkBubbles u32 how many bubbles of this sort,
// then entries of kTalkBubbleSize from + kTalkBubbles + 4 (+2 u16 the scene, + kTalkOfferKind i32 its kind).
// kTalkBubbleAdd(x0 part, w1 scene, w2 callback, w3 kind,
// w4 also send, x5 &sender id, x6 target or 0): one scene once, at most 5. kTalkBubbleRemove(x0 part, w1 scene, w2 0, w3 0).
constexpr uint32_t kTalkBubbleMax = 5;
constexpr uint64_t kTalkOfferKind = 8;
constexpr uint64_t kTalkBubbleAdd = V300(0x3d70e0, 0x3a0180), kTalkBubbleRemove = V300(0x3e88e0, 0x3ace20);
// Eevee's friends chain (#1713): finale (event 3975 / 0xf87) done flag (0x4f951c sets (0x6ed4b8) |= 0x400, i.e. 0x6ed4b9 bit 2)
// and Eevee's pending thank-you talk word (u16, 0xf7f..0xf86, read by 0x2c0cc4 on Eevee spawn, cleared by 0x4f91a0).
constexpr uint64_t kEeveeFinaleFlag = V300(0x6ed4b9, 0), kEeveePendingTalk = V300(0x75f7d0, 0);
constexpr uint64_t kTalkPartActor = 8, kTalkBubbles = V300(0xb8ull, 0x98ull), kTalkBubbleSize = 0x14;
// kBubbleUp(handle, kind) -> bit 0: a bubble of this kind is on the screen. kBubbleOrdinary, kBubbleOrange (important), 6 the heart's.
constexpr uint64_t kBubbleUp = V300(0xb73e68, 0);
constexpr uint32_t kBubbleOrdinary = 4, kBubbleOrange = 5;
constexpr uint64_t kBuildKitStart = M(0x91538c);          // kit deposit / start screen close (x0 = building)
// Its screen is one object of the UI: *(*(main + kUiOwner) + kKitPanel), + 0 u32 its state (0 closed, 1 the player chooses, up to kKitPanelDone
// it asks the host and waits, kKitPanelDone cancelled and one more started, until the building closes it), + kKitPanelType u8 and + kKitPanelId
// u32 its box. What the player put in or took out moves when they confirm, in the game's own copies of the bag and of the box.
constexpr uint64_t kKitPanel = V300(0x11a0, 0x11a0), kKitPanelType = 6, kKitPanelId = 8;
// + kKitCreatures the creatures it shows (address, u64 count, kKitCreatureSize each: u16 the creature, + kKitCreatureId u16 its number, u8
// + kKitCreatureFollows, + kKitCreatureNear a request can go to it, + kKitCreatureCalled it is counted), + kKitCreaturesNeeded u32.
constexpr uint64_t kKitCreatures = 0x210, kKitCreatureSize = 0x14, kKitCreatureId = 6, kKitCreatureFollows = 0xc, kKitCreatureNear = 0xd;
constexpr uint64_t kKitCreatureCalled = 0x10, kKitCreaturesNeeded = 0x1228;
constexpr uint32_t kKitPanelDone = 6;
constexpr uint64_t kBuildKitScreenDone = M(0xb778e4);     // () -> bit 0: kit screen closed
// (building, state, member or 0xff, 1): sets the build state. On the host it also sends it to every player, a state it already had too.
constexpr uint64_t kBuildSetState = V300(0x91fe24, 0x865da4);
// (building): what the host does itself when a start it was asked for cannot begin: every creature with a job here is let go.
constexpr uint64_t kBuildLetGo = V300(0x92b670, 0x8712d0);
// RequestNPCTask: a player's kit screen names the creatures for the work. Step 1 starts it (the host gives them the job and notes the first one
// in the build record), step 2 calls the named ones over and lets every other one go. u32 the kit's cell, u16 creatures (0: none),
// u32 the step, u8 the player.
constexpr uint32_t kMsgHashReqNpcTask = 0x2bfa312bu, kMsgHashRespNpcTask = 0x20ec4811u;
constexpr uint64_t kNpcTaskCell = 0x34, kNpcTaskCreatures = 0x38, kNpcTaskStep = 0x64, kNpcTaskMember = 0x68;
constexpr uint32_t kNpcTaskCreatureMax = 22, kNpcTaskStart = 1;
constexpr uint64_t kBuildKitScreenStarted = M(0xb77918);  // () -> bit 0: player chose Start (else Cancel)
constexpr uint64_t kBuildRecall = M(0x92e044);            // vt+0x4b8 of 0x327cf68/0x327e248: state-9 worker recall -> 0xa
constexpr uint64_t kBuildTick7 = M(0x924e50);             // vt+0x870: state-7 construction tick (s0 = dt, x0 = building)
constexpr uint64_t kBuildTick8 = M(0x925480);           // vt+0x878: state-8 construction tick (s0 = dt, x0 = building)
constexpr uint64_t kBuildVtSetState = V300(0x798ull, 0x778ull);           // SetBuildState 0x865da4(obj, state, from, leave_screen)
constexpr uint64_t kBuildVtScreenClose = V300(0x920ull, 0x900ull);        // 0x872160(obj, 0): close presser's kit screen UI
constexpr uint64_t kBuildVtPreStart = V300(0x950ull, 0x928ull);          // called with (obj, 0) before SetBuildState(obj, 6, 0xff, 1)

// World server P7: area travel (modding-docs world-server/P7-NOTES.md, re/R11-AREAS.md). The filers on the trip record (kTripRecord):
// kMoveByStage(rec, stage, w2, w3, w4, w5), on 3.0.0 also w6 and w7 (0 in every call of the game), kMoveByIndex(rec, destination index, w2);
// kIndexStage(index) -> the stage. Save root +
// kVisitedBits u8[4]: a bit per stage visited (byte stage >> 3, bit stage & 7), which the act 0xbcde0 turns into GM + kStateLoadKind
// (1 read STGDAT, 0 reset the stage). Dream Island's filer calls kMoveByStage from three exact return sites.
constexpr uint64_t kMoveByStage = M(0xc7ae0), kMoveByIndex = M(0xc7f80), kIndexStage = M(0xb1f9f8);
constexpr uint64_t kVisitedBits = 0x98;
constexpr uint64_t kDreamIslandMoveRet0 = M(0xa666b8), kDreamIslandMoveRet1 = M(0xa66934), kDreamIslandMoveRet2 = M(0xa67218);
// The map page's departures (UI step 0xfb9270's confirm), each void and followed by the map closing: kDepartEvent(w0 player, w1 event,
// w2 flag, w3 stage) for the events kDepartPlain / kDepartOnline (the same entry starts other events too), kDepartFollower(w0 player,
// x1 &chara, w2 flag, w3 stage) and kDepartFollower2(w0 player, w1 flag, w2 stage). The event's callback 0x4b1b34 files kMoveByStage
// (rec, stage, w2, 1, 0, 0) with w2 = 0, but for kPaletteTown the bit 1 of **(main + kFlagRoot) + kPaletteFlag when kPaletteAsk() is true.
constexpr uint64_t kDepartEvent = M(0x25fd40), kDepartFollower = M(0x4b4580), kDepartFollower2 = M(0x4b4420);
constexpr uint32_t kDepartPlain = 0xeb1, kDepartOnline = 0xed8;
// Return Home list & selectability role checks (already in main.sites): after kIsVisitor (seeds all stages instead of current only)
// and after kIsHost (reads per-stage kSaveStageHistory bit kStageHistoryHome instead of the current-stage-only live check).
constexpr uint64_t kHomeListVisitor = V300(0x10df9ec, 0xfc754c);
constexpr uint64_t kHomeListHost = V300(0x10dfa6c, 0xfc75cc);
constexpr uint64_t kHomeRowHost = V300(0x10df168, 0xfc6cc8);
constexpr uint64_t kHomeConfirmHost = V300(0x10d4034, 0xfbbb94);
constexpr uint64_t kFlagRoot = M(0x35fa568), kPaletteFlag = V300(0x14015a0ull, 0x13d40d0ull), kPaletteAsk = M(0xaca5c);
constexpr uint8_t kPaletteTown = 0xc;
// An area gate's entry kGateEntry(x0 trigger): its door kRoomFind(*(main + kRoomManager), &{u32 trigger + kTriggerKey, u16 + 4}), door +
// kDoorGate s8 the gate id, kGateIndex(gate) -> the destination index (0xff none). Its passage's exit files kMoveByIndex.
constexpr uint64_t kGateEntry = M(0x83e260), kRoomManager = M(0x36fb930), kRoomFind = M(0x7a9f80), kTriggerKey = 0x18, kDoorGate = 0x118;
constexpr uint64_t kGateIndex = M(0x8597fc);
// The gate's press walks the presser's invited followers: x0 = {u16* ids, u64 count} at kGateFollowers (the read of the count). As a visitor
// one that lives in the town lets all of them go and ends the press. kFollowerCanCome(&u16 actor id) -> 1 when the creature may leave the area.
constexpr uint64_t kGateFollowers = M(0x83de94), kFollowerCanCome = M(0x50f3b8);
// Opens a vote among the players: (poll, w1 kind, x2 -> target u8) -> x0 opened. Its one caller, a script command, has its own way on without one.
constexpr uint64_t kVoteOpen = V300(0x59dba8, 0x539408);
// How many story creatures walk along with the player: () -> count. A gate's door and its road refuse with one or more.
constexpr uint64_t kStoryFollowers = V300(0x54a4e0, 0x4e7a40);
// The game's notice line (HUD, no input): kNoticeLine(w0 local player, x1 text, w2 1) -> 1 taken (shown or queued), 0 no HUD or the same text
// is up; kNoticeById(w0 local player, w1 id of the game's system lines, text kind 0x44). A text: u32 bank, + kNoticeTextWord u64 *(*(main + kNoticeTextWordGot)) with the
// id in its low 16 bits, + kNoticeTextArgList -> its arguments at + kNoticeTextArgs (count, room), each kNoticeTextArgSize: u32 type, + 8 value.
constexpr uint64_t kNoticeLine = V300(0xb737c0, 0xa8fba0), kNoticeById = V300(0x9a580, 0x92520), kNoticeTextWordGot = V300(0x35fa8b8, 0x3483e98);
constexpr uint64_t kNoticeTextWord = 8, kNoticeTextArgList = 0x10, kNoticeTextArgCount = 0x18, kNoticeTextArgRoom = 0x20, kNoticeTextArgs = 0x28;
constexpr uint64_t kNoticeTextArgSize = 0x88, kNoticeTextArgMost = 6, kNoticeTextSize = kNoticeTextArgs + kNoticeTextArgMost * kNoticeTextArgSize;
constexpr uint32_t kNoticeTextBankMenu = 0, kNoticeTextArgNone = 0xffffffffu, kNoticeTextArgNumber = 0, kNoticeTextArgInline = 7;
// kNoticeTextBankMenu: "The host is going to <area>", the same for an area nobody has seen; the system lines: "You can't do that right now",
// "Failed to save the game.", "They seem too busy to talk right now." (the talk press's own answer), "You can't break this while another
// player is using it." (the break check's own answer, for this process's own player only). kLineOthersBusy: "You can't do that right now
// because one or more players are busy.", the game's own answer online to what waits for another player.
constexpr uint16_t kLineGoingTo = 0x1e8, kLineGoingToUnknown = 0x1e9, kLineNotNow = 0x1a, kLineSaveFailed = 0x2e, kLineTooBusy = 0xf1;
constexpr uint16_t kLineInUse = 0xa4, kLineOthersBusy = V300(0x128, 0xf1);
// Progress of a move (log hooks): the leave sequence's step kLeaveStep(x0 seq) and the stage loader's step kLoaderStep(x0 loader), each
// u32 state at + kStepState; the loader state 4 body kVisitedWriter (writes the visited bit of the stage it loads).
constexpr uint64_t kLeaveStep = M(0x25c960), kLoaderStep = M(0x25e420), kStepState = 0xc, kVisitedWriter = M(0xbaa80);
// The loader's entry is over at state kLoaderSettled (0x26, after the fade-in of states 0x23 / 0x24, ~6 s headless). Its job thread
// GmSetupSub 0x241e60 (thread slot 8) loops on 100 ms sleeps until the state is 0x26 or 0x28, and the loader's exit 0x241a30 (vtable
// 0x322ee88 slot 3, run by the trip manager 0x113b4dc when the next sequence is swapped in) joins that thread. So a move filed
// before 0x26 deadlocks the game thread in 0x241a30 for good (P7 run s1: filed at state 0x23, no frame after).
constexpr uint32_t kLoaderSettled = 0x26;
// In state kLoaderArrival, after the area's save was read, it runs the arrival that sets the followers of kFollowCarry down.
constexpr uint32_t kLoaderArrival = 0x13;
// The leave sequence's last state: its step unloads the area and starts the loader, which reads the save files. The screen is black by
// then. The record's first phase waits while the scene object (kStateSceneObj) has a running kSceneState or a kSceneHold.
constexpr uint32_t kLeaveUnload = 15, kSceneRunningFirst = 1, kSceneRunningLast = 11;

// World server P7w: the world-state domains (modding-docs world-server/P7W-NOTES.md; extract/save_fields.tsv, serializer 0x5ca320: save
// root = its object + 0x108). One world (owner call): every domain below is one copy, the server's; all of them lie in kSharedRegions.
// Named for the logs (digests, a client's own writes) and the digest of each.
struct WorldDomain {
    uint32_t from, to;
    const char* name;
};
inline constexpr WorldDomain kWorldDomains[] = {
    {0x8b860, 0x93ba0, "homes"},                     // m_Home 0x41a x 0x20 (writer 0x2c6bc0: +8 type, +0xa house id, +0xc stage)
    {V300(0x4aebacu, 0x4a26a8u), V300(0x4aebccu, 0x4a26c8u), "abilities"},               // m_functionFlag, 256 bits (bag capacity reads 0x3f..0x42)
    {V300(0x4b0d04u, 0x4a4400u), V300(0x4b0d05u, 0x4a4401u), "trainer level"},           // m_trainerLevel (only writer 0x10c248)
    {V300(0x6dc4d0u, 0x6bee48u), V300(0x6ec2b8u, 0x6cec30u), "user history"},            // m_UserHistorySaveData
    {V300(0x6ed4b8u, 0x6cfdd8u), V300(0x6ed4c0u, 0x6cfde0u), "tip flags"},               // m_flags, m_flags2 (tutorial / hint bits)
    {V300(0x6ed4ccu, 0x6cfdecu), V300(0x6ef7f4u, 0x6d2114u), "recipes"},                 // m_recipeHistory (kSaveRecipes, 6 B per id)
    {V300(0x6f3859u, 0x6d6179u), V300(0x6f4fc9u, 0x6d7371u), "item history"},            // m_itemHistory (kSaveItemHistory, 1 B per item)
    {V300(0x6f5a4cu, 0x6d7df4u), V300(0x6f5e4cu, 0x6d81f4u), "tutorials"},               // m_tutorialHistory
    {V300(0x6f5f44u, 0x6d82ecu), V300(0x6f614cu, 0x6d84f4u), "skills"},                  // m_pokeSkillHistory + m_pokeSkillWheelHistory
    {V300(0x6f614cu, 0x6d84f4u), V300(0x6f624bu, 0x6d8574u), "emotes"},                  // m_emoteHistory (R9's S35 row named 0x6d6179: that is m_itemHistory)
    {V300(0x6f627bu, 0x6d85a4u), V300(0x71667cull, 0x6f89a4ull), "habitat hints"},           // m_pokemonHistory 0x400 x 0x81
    {V300(0x71667cull, 0x6f89a4ull), V300(0x717e7cu, 0x6fa1a4u), "habitat history"},         // m_habitatHistory 500 x 0xc
    {V300(0x717e7cu, 0x6fa1a4u), V300(0x7186e1u, 0x6faa09u), "dex"},                     // m_pokemonDexHistory, m_pokemonDexReadHistory, m_pokeDexLvFinishHistory
    {V300(0x7187e1u, 0x6fab09u), V300(0x7188b1u, 0x6fabd9u), "photo histories"},         // m_photoDoneHistory, m_photoFrameHistory, m_photoFilterHistory
    {V300(0x718cb2u, 0x6fafdau), V300(0x75820au, 0x73a532u), "challenge history"},       // m_challengeStateHistory (states: kSaveChallenges)
    {V300(0x758f50u, 0x73b278u), V300(0x758fd0u, 0x73b2f8u), "refine recipes"},          // m_refineRecipeTableHistory
    {V300(0x75de9cu, 0x740158u), V300(0x75df01u, 0x7401bdu), "item recipes"},            // m_itemAcquireRecipe
    {V300(0xa63278u, 0xa44198u), kHabitatRecords, "habitat timers"},   // before the stage's habitat records, which the game's own event carries
};
// The world-state writers (log hooks on the server; on a client the decisions are cut while its logic is off):
// kHabitatRecompute (homes; spawns and removes residents 0x1c9dfc / 0x28ccc8) and kPopulationBatch run only while byte GM + 0x8c bit 7
// is set (`ldrsb; tbnz #31`: mask bit 7, set in the offline pattern; coop-story/MASK-RE.md's "bit 31, set = skip" is wrong).
// kHomeWrite(w0 chara, w1 type, w2 house id, w3 stage). kHabitatDetect(x0 habitat manager, w1, w2 placed index): a placed habitat's
// detection (the world scan 0x9aa160 -> 0x9abe40 -> 0x9b1ebc). kHabitatFound(w0 hab) / kHabitatScene(w0 slot, w1 hab, w2 placed, w3
// flag) / kDexSetters[i](w0 creature): bit i of the dex byte / kDexScene(w0 slot, x1 &actor id) / kRecipeLearn (kRecipeMax above):
// coop-v2/DISCOVERY-RE.md. kWeatherTick(W) applies a pending weather and rolls every 1800 s of game time (ENVIRONMENT-RE.md).
constexpr uint64_t kHabitatRecompute = M(0x1e1160), kPopulationBatch = M(0x1e0e40), kHomeWrite = M(0x2f17a0);
constexpr uint64_t kHabitatDetect = M(0xa219d0), kHabitatFound = M(0xb7acbc), kHabitatScene = M(0x4add60);
inline constexpr uint64_t kDexSetters[4] = {M(0xb7c084), M(0xb7c1a8), M(0xb7c2b8), M(0xb7c39c)};
// (w0 data_id, 1..1023) -> u16 species/creature id from file 519 (+0x12), or 0. Not chara (chara = data_id + kSpawnCharaBias).
constexpr uint64_t kCharaCreature = V300(0x2ac7ec, 0);
constexpr uint64_t kDexHistory = V300(0x717e7c, 0);   // m_pokemonDexHistory (1 B per dex_no 1..999; bit 0 befriended, bit 1 seen)
constexpr uint32_t kDexHistoryCount = 1000;
// (w0 player, w1 quiet) -> gives the next reward of the Pokedex level that was not given yet. Not to a visitor. Its callers: the start of an
// area (quiet), a new entry and the end of an event.
constexpr uint64_t kDexLevelReward = V300(0xb7b640, 0);
constexpr uint16_t kDexEvent = 3710;   // the event kDexScene queues
constexpr uint64_t kDexScene = M(0x3f5e60), kRecipeLearn = M(0x315e20), kWeatherTick = M(0x2127e4);
// kWeatherEffects(W, s0 dt), every frame: while it rains (kRainNow) it wets the ground at random places around the player and, on the first
// stage, turns the rock that is too hard to break into the breakable one, in a box around the player, a few cells a frame (0x213220). W +:
// f32 kRainTimer until the next places, f32 kRainRamp the wet look, u32 kRainCursor the place in the box (verified static).
constexpr uint64_t kWeatherEffects = V300(0x2129e0, 0x1fbe00);
constexpr uint64_t kWeatherNow = 0xd, kRainTimer = 0x34, kRainRamp = 0x38, kRainCursor = 0x40;
constexpr uint8_t kRainNow = 3;
// Worker-thread habitat/weather countdown tick: writes R+0xa447e8..0xa447f8 / R+0xa447c8 without checking IsVisitor().
constexpr uint64_t kHabitatCountdownTick = V300(0x2136c0, 0x1fca80);
// m_Home (kSaveHome above, kHomeSize per chara): + kHomeHouse u16 the house id (HOME-RE.md). m_habitatHistory: save root +
// kHabitatHistory + hab * kHabitatHistorySize (hab < kHabitatMax): byte +0 bit 0 found, bit 1 scene shown.
constexpr uint64_t kHomeHouse = 0xa;
constexpr uint64_t kHabitatHistory = V300(0x71667cull, 0x6f89a4ull), kHabitatHistorySize = 0xc;

// ---- World server P7 people domains: followers, passcode boxes, the event queue (modding-docs world-server/P7F-NOTES.md) ----
// The party (offline one party, the local player's): kFollowInvite(PG, &u16 leader id, &u16 creature id, w3, w4) takes, offline,
// only a leader whose player is this process's own (0x658fc0: vt+0x200); kFollowLeave(PG, w1 slot, &leader id, &creature id, w4,
// w5) (w5 bit 0 skips the "still near" test); kFollowLeaveNpc(w0 0, &creature id, w2, w3) = the leave of whoever leads it (it reads
// the leader from the block); kFollowStoryAttach(PG, &leader id, &creature id, x3). A resident (actor vt + kActorIsResident true):
// part = actor vt + kFollowPart; part + kFollowBlock = its party block: + kFollowSaveIndex u32 its follow row index, + kFollowLeader
// u16 its leader's actor id (offline the invite writes none; the follow walk reads it); part + kFollowDataId u16 its data id.
// Follow row (kFollowRows) byte kFollowRowOn: following (0x3f1090).
constexpr uint64_t kFollowInvite = M(0x6d3220), kFollowLeave = M(0x6d4da8), kFollowLeaveNpc = M(0x2cafe0), kFollowStoryAttach = M(0x6d4aa0);
// The story lets a creature follow "the player" (only caller: the story's action): kStoryFollower(&creature id, x1) takes the player in
// slot 0 of the PM as leader and calls kFollowStoryAttach.
constexpr uint64_t kStoryFollower = V300(0x2cb0f4, 0x2a1ed4);
// The story lets it go again: kStoryRelease(&creature id) does nothing without a leader in the creature's block, else it calls
// kFollowStoryLeave(PG, &leader id, &creature id, 0), which does nothing unless the leader is this process's own player. That one empties
// the entries, the leader and the row's kFollowRowStory.
constexpr uint64_t kStoryRelease = V300(0x2cb164, 0x2a1f44), kFollowStoryLeave = V300(0x6d5418, 0x659bf8);
// The game's restore of a marked creature as it is made (no session open) leaves out data id kStoryStaysData while its part's
// vt + kStoryStaysAsk () -> 1 and its u16 index part + kStoryStaysIndex is outside kStoryStaysIndexFirst..Last.
constexpr uint16_t kStoryStaysData = 0x7b, kStoryStaysIndexFirst = 0x400, kStoryStaysIndexLast = 0x415;
constexpr uint64_t kStoryStaysAsk = V300(0x148, 0x148), kStoryStaysIndex = V300(0x3c6a, 0x39f2);
// What a follower's own decision to look for work reads: its AI state's mode byte (3 = follows), the party block's "just joined" mark (cleared
// by its first reaction), its two waits (f32 s, over at 0) in *(part + kFollowerAi), and the leader's busy marks (own game / other games).
constexpr uint64_t kAiStateMode = V300(0xa, 0xa), kFollowJustJoined = V300(0x1d, 0x1d), kFollowerAi = V300(0x3cc0, 0x3a50);
constexpr uint64_t kFollowerWait1 = V300(0x6a4, 0x6a4), kFollowerWait2 = V300(0xd5c, 0xd5c);
constexpr uint64_t kPlayerBusyOwn = V300(0x3a4, 0x284), kPlayerBusyRemote = V300(0xb946, 0xaab6);
// A follower's work next to its leader. kFollowWorkFound: right after the search (x0 bit 0 found; x19 the creature, the search's results
// at + kWorkKind u8 work, + kWorkCell 3 x i16, + kWorkBusy i8 (> 0: there is work, not now), + kWorkLeader u16 of the frame's sp).
// Then the creature works on the cell: kWaterCheckObject(w0 the object's kind, w1) returning to kFollowWorkCheckRet (an ability's hit on
// an object comes the same way), and the object's own answer kWaterCampfireCallback(x0 the campfire, x1 &u16 who).
constexpr uint64_t kFollowWorkFound = V300(0x549e4, 0x511c4), kFollowWorkCheckRet = V300(0x39e218, 0x3699b8);
constexpr uint64_t kWorkLeader = V300(0x8, 0x8), kWorkKind = V300(0x14, 0x14), kWorkBusy = V300(0x18, 0x18), kWorkCell = V300(0x28, 0x28);
// The walk to that work, in the creature's state *(part + kFollowerAi): + kActivityStep u16 the activity's own step (the walk: 0 sets the goal,
// 1 looks for a free spot at it, 2..6 turn, 7 walks, 8..10 arrive), + kActivityControl its control block (+ kControlOwner points back at the
// state; + kControlWork u16 the work, + kControlCell 3 x i16 its cell, + kControlSpot 3 x i16 the spot found, + kControlTries u8 the spots
// looked at, + kControlFlags u16, bit 0 a spot was found, + kControlRetries u32 how often the walk began again), and + kWalker the walker:
// + kWalkerTarget 3 x f32 (in a vec4) the live current destination (updated each tick from + kWalkerTargetActor when tracking an actor),
// + kWalkerPathStep u32 its path search's step, + kWalkerPathResult u32 (2 = none), + kWalkerState u32 (0 rests, 1 straight on, 3 / 4 asks for
// a path), + kWalkerStuck f32 s without getting closer, + kWalkerFlags u32 (bit 0 stopped, bit 3 failed, bit 4 arrived, bit 7 pathfinding
// exhausted, bit 8 A* pathfinding active, bit 9 target valid).
// + kWalkerPath its path search: + kPathPause f32 s it has paused before the next attempt, + kPathAttempts u8 the attempts that failed.
// The AI state's kAiStateWalkTo 3 x f32 is the saved order destination for activities that store one (not updated for idle roaming or actor follow).
constexpr uint64_t kActivityStep = V300(0xdc6, 0xdb6), kActivityControl = V300(0x2e0, 0x2e0), kControlOwner = V300(0x378, 0x378);
constexpr uint64_t kControlWork = V300(0x36e, 0x36e), kControlCell = V300(0x370, 0x370), kControlSpot = V300(0x49a, 0x49a), kControlTries = V300(0x4a6, 0x4a6);
constexpr uint64_t kControlFlags = V300(0x4ad, 0x4ac), kControlRetries = V300(0x6d8, 0x6d8), kAiStateWalkTo = V300(0x17c, 0x17c);
constexpr uint64_t kWalker = V300(0x40, 0x40), kWalkerTarget = V300(0x30, 0x30), kWalkerTargetActor = V300(0xc0, 0xc0);
constexpr uint64_t kWalkerPathStep = V300(0xd4, 0xd4), kWalkerPathResult = V300(0xd8, 0xd8), kWalkerState = V300(0xe0, 0xe0);
constexpr uint64_t kWalkerStuck = V300(0xf8, 0xf8), kWalkerFlags = V300(0x13d, 0x13d), kWalkerPath = V300(0xb0, 0xb0);
constexpr uint32_t kWalkerFlagStopped = 1u << 0, kWalkerFlagFailed = 1u << 3, kWalkerFlagArrived = 1u << 4;
constexpr uint32_t kWalkerFlagPathExhausted = 1u << 7, kWalkerFlagPathing = 1u << 8, kWalkerFlagHasTarget = 1u << 9;
constexpr uint64_t kPathPause = V300(0x190, 0x190), kPathAttempts = V300(0x194, 0x194);
// The player's follow call (likely the d-pad Up handler 0x2da9c0 -> 0x3fc460(x0, player)): per nearby creature kFollowCall(w0 lane,
// &u16 creature id, w2 1, w3 1), which invites with leader = lane 0 ? [PM+0x30]+0x27fe : [PM+0x38]+0x27fe (lane = player vt+0x218).
// kFollowCallFromPlayer: its return address in 0x3fc460. Other callers (0x117b98, 0x12cae4) are the event / contents side (a talk's
// "follow me") (verified static).
constexpr uint64_t kFollowCall = M(0x44c8f4), kFollowCallFromPlayer = M(0x444048);
// The follow prompt state machine kTargetFollowPrompt(component = player + 0x2ac0, player):
// it runs its switch only while u32 player + kFollowPromptMode is 3 and u32 kFollowPromptGmState of the object [[main + kFollowPromptGate]] is 4,
// on the u8 state at component + kFollowPromptState. Read for logs only.
constexpr uint64_t kFollowPromptState = 0xb9c, kFollowPromptMode = V300(0x57c8ull, 0x53a8ull), kFollowPromptGate = V300(0, 0x3484db0), kFollowPromptGmState = V300(0x160ull, 0x140ull);
// The stamp rally (one card for the world, in kSharedRegions): save root + kStampCard .. kStampCardEnd.
// The weekly reset 0x64ecc0 clears +0 .. +0xa2 (u8 +0 the card); u8 +0xa1 flags (bits 3-4 tested); 0x741682 the dates (u64, u32, u64,
// u32). Cloud Island keeps its own at kStampCardCloud (outside every region). The PC's stamp rally screen update kStampScreen (vtable slot
// main+0x333a7e8, per frame while shown) pays the exchange with the coin setter 0x645ebc (verified static; the end 0x74169a likely).
constexpr uint32_t kStampCard = V300(0x75f498u, 0x7415e0u), kStampCardEnd = V300(0x75f75eu, 0x74169au), kStampCardCloud = V300(0x10038acu, 0xfd83f4u);
constexpr uint64_t kStampScreen = M(0x10e6b20);
// The place a creature points at ("what's this?"): its part from actor vt + kPointPart, + kPointPlace three i16 x, y, z. Read by command 0x88.
constexpr uint64_t kPointPart = V300(0x428, 0x410), kPointPlace = V300(0x3860, 0x3640);
constexpr uint64_t kActorIsResident = 0x1d8, kFollowPart = V300(0x420ull, 0x408ull), kFollowBlock = V300(0x3830ull, 0x35e0ull), kFollowSaveIndex = 0xc, kFollowLeader = 0x10, kFollowRefusal = 0x16;
constexpr uint64_t kFollowDataId = V300(0x3c68ull, 0x39f0ull), kFollowRowOn = 9;
// What the game runs when following began (1) or ended (0): (party block, u8, &leader's actor id). On a visitor it writes no save.
constexpr uint64_t kFollowMark = V300(0x4357dc, 0x3f0ef0);
// (party manager): the party's frame step. On a visitor it compares the lists it keeps with the told ones, starts and ends following, and
// asks for the own player's "hold up to part ways" prompt. That prompt's condition: (party manager, player, 1) -> bool, changes nothing.
constexpr uint64_t kPartyStep = V300(0x6d1940, 0x656140), kPartyPromptShown = V300(0x6d4460, 0x658c60);
// The area-move carry (save root + kFollowCarry, kFollowCarryCount entries of kFollowCarrySize: u16 data id, +2 16-byte parents id
// (all zero = empty), +0x12 flag): read and cleared by the arrival 0x6571a0, offline only; each creature is found or spawned beside
// PM slot 0's player and invited to it.
constexpr uint64_t kFollowCarry = V300(0x75de38ull, 0x7400f4ull), kFollowCarrySize = 0x14, kFollowCarryCount = 5, kFollowCarryParents = 2;
// Passcode boxes: kUserIdOf(x0 &16-byte out, x1 player) = the player's user id (offline: the save's own id, save root + kOwnUserId).
// Callers kPasscodeRegisterRet (inside 0x7784a0, the box's registration at placement: x1 = the placing actor (obj+0x40); one box per
// id) and kPasscodeOwnerRet (inside 0x784800, "is this box mine": x1 = PM slot 0's player). Records: save root + kPasscodeBoxes,
// kPasscodeBoxCount of kPasscodeBoxSize: +8 u32 x | y << 16, +0xc u16 z, +0xe bit 0 in use, +0x18 u32 passcode, + kPasscodeOwner 16-byte id.
constexpr uint64_t kUserIdOf = M(0x2fbc28), kPasscodeRegisterRet = M(0x8035b0), kPasscodeOwnerRet = M(0x810d40);
constexpr uint64_t kPasscodeBoxes = V300(0xa58b98ull, 0xa35ad8ull), kPasscodeBoxSize = 0x30, kPasscodeBoxCount = 32, kPasscodeOwner = 0x1c;

// ---- World server H8: Dream Island trips (modding-docs world-server/re/DREAM-ISLAND-WS-RE.md) ----
// Stage 0xb (Dream Island, map 0xb). Enter: kDreamIslandEnter(s0 scale, x0 islandState, w1 requester, w2 seed, w3 theme, w4 themed, w5 param)
// writes seed/theme/themed to *(GM + kDreamGenObj) + kDreamGenSeed/Theme/Themed (memory-only) and islandState = *(main + kDreamStateRoot) +
// kDreamStateOffset (memory-only), then 0x99ae98 saves the return stage into R + kDreamReturnStage (saved in CMNDAT) and files stage 0xb.
// Leave: kDreamIslandLeave(x0 islandState, w1 requester) -> 0x99d380 -> 0x99bea8 -> return stage from R + kDreamReturnStage.
// Save: kSaveRequest(mgr, &req, mode, flag) refuses kind 0/1 when stage_table[stage]+3 == 0; kind 2 passes and writes CMNDAT + STGDAT11 + SCSHDAT.
// Stage 0xb (Dream Island, map 0xb) has no static map data; offline Dream Island runs on stage 0xc (kStageDreamOffline) with w4 = 1
// (GM + 0x41 = 1) and GM + kGmDreamFlags bit 0 set (#1270). Loader state 11 (0xb2748) checks *(islandState + kDreamStateThemed) != 0
// and calls 0x99cac0 with seed/theme/themed from *(GM + kDreamGenObj) + kDreamGenSeed/Theme/Themed; state 22 -> 27 (0xb2834) waits
// for 0x99ae98 terrain gen. islandState + kDreamStateTarget (+0x1f0) is the return stage from R + kDreamReturnStage.
constexpr uint8_t kStageDreamIsland = 0xb, kStageDreamOffline = 0xc;
constexpr uint64_t kGmDreamFlags = 0x10;   // GM + 0x10 bit 0: Dream Island active in-place on stage 0xc
constexpr uint64_t kGmDreamOffline = V300(0x5bull, 0x41ull);  // GM + 0x41 (u8): the move's w4 (1 = offline Dream Island load)
// Read by the loader stall log (#1270, loader states 22 / 27): *(main + kWorld) + these.
constexpr uint64_t kWorldMeshGate = 0x6c05045;       // u8, mesh-build enable (cleared during Dream gen, set in phase 15)
constexpr uint64_t kWorldGenJob = 0x6c050b8;         // terrain generator job object submitted to async queue
constexpr uint64_t kWorldGenDone = 0x6c050c0;        // u32, terrain generator job completion word (job + 8)
constexpr uint64_t kWorldGenProgress = 0x6c050c4;    // f32, terrain generator sub-step progress (job + 12)
constexpr uint64_t kWorldMeshProgress = 0x6c050e8;   // f32, terrain mesh build progress
constexpr uint64_t kDreamIslandEnter = M(0xa6fc4c), kDreamIslandLeave = M(0xa6fe00);
// Online doll script vote-result checks (w9 "goes" byte before cbz; already in main.sites) and enter/leave callback checks
// after IsVisitor (0x39f44), online mask bit 32 (0x20f10), and f_7100016f7c (0x15 actor lock; new 3.0.0 hook sites in main.sites).
constexpr uint64_t kDreamVoteResult0 = M(0x4f24c4), kDreamVoteResult1 = M(0x4f2b38), kDreamVoteResult2 = M(0x4f3254);
constexpr uint64_t kDreamLeaveVoteResult = V300(0x4f36f4ull, 0ull);   // the same check in the script home (w8, the row of vote kind 3)
constexpr uint64_t kDreamEnterVisitor = V300(0x4f2e28ull, 0ull), kDreamEnterNetSend = V300(0x4f2f1cull, 0ull);
constexpr uint64_t kDreamEnterLock = V300(0x4f308cull, 0ull);
constexpr uint64_t kDreamLeaveVisitor = V300(0x4f3e08ull, 0ull), kDreamLeaveNetSend = V300(0x4f3e40ull, 0ull);
constexpr uint64_t kDreamLeaveLock = V300(0x4f3fc0ull, 0ull);
constexpr uint64_t kDreamEventLockRoot = V300(0x36e8000ull, 0ull), kDreamEventLockOff = 0x41f40;
// Resolves doll theme item id -> table-330 index (1..31), or 0 if invalid / locked (causes terrain gen wait-3 spin if 0).
constexpr uint64_t kDreamThemeResolve = V300(0xa68480ull, 0ull);
// Stage asset loaders checked by terrain generator wait 1 / wait 4 (*(*(main + this)) + 0x14 != 0).
constexpr uint64_t kStageAssetLoader1 = V300(0x35faa80ull, 0ull);
constexpr uint64_t kStageAssetLoader2 = V300(0x35faa88ull, 0ull);
constexpr uint64_t kStageAssetLoaderReady = 0x14;
// kOwnMemberIndexFn() -> u8 at kOwnMemberIndex of *(main + kOwnMemberIndexRef): this process's own member index. The enter's 0x99cac0
// keeps island phase 1 only when its requester (w1) equals it, else it sets phase 0 (rig3 run 2: requester 0, phase 0, enter refused).
constexpr uint64_t kOwnMemberIndexFn = M(0x27a9a8);
// The island start itself (x0 islandState, w1 requester): with a theme (the function that comparison is in) and without one. Loader
// state 11 calls them with kDreamAskedAlone, which is the own index only in a game played alone.
constexpr uint64_t kDreamStartThemed = V300(0xa67740ull, 0ull), kDreamStartPlain = V300(0xa67e80ull, 0ull);
constexpr uint8_t kDreamAskedAlone = 0xff;
// The island's step in every frame (x0 islandState): enter phases 1..kDreamEnterLast build the island (1..15) and bring the player onto
// it, then the phase goes back to -1. Phase 0 starts a trip from another area; the leave phases (kDreamStateLeavePhase) end one.
constexpr uint32_t kDreamFrameStep = V300(0xa65448, 0x99a988), kDreamEnterLast = 0x1a;
// Steps of the arrival: no place to land (its fade, the way home), and the first one with the player on the island.
constexpr uint32_t kDreamLandFailFirst = 0x11, kDreamLandFailLast = 0x14, kDreamLanded = 0x16;
constexpr uint64_t kDreamStateRoot = M(0x35fa5d0), kDreamStateOffset = V300(0x342fc0ull, 0x327d40ull);
constexpr uint64_t kDreamStateReq = 0x0, kDreamStatePhase = 0x4, kDreamStateLeavePhase = 0x8;
constexpr uint64_t kDreamStateParam = 0x1b8, kDreamStateScale = 0x1bc, kDreamStateThemed = 0x1dc, kDreamStateTarget = 0x1f0;
constexpr uint64_t kDreamGenObj = V300(0xb8ull, 0x98ull), kDreamGenSeed = 0xa1ec, kDreamGenTheme = 0xa1f0, kDreamGenThemed = 0xa1f2;
constexpr uint64_t kDreamGenFileHandle = 0xa1f8, kDreamGenFileLoaded = 0x28, kDreamGenReady = 0xa200;
constexpr uint64_t kDreamReturnStage = V300(0x75f7c2ull, 0x7416daull);

// ---- World server H11: home-return arrival flag (modding-docs world-server/re/HOME-ARRIVAL-RE.md) ----
// GM + kStateArriveHome u8: copied from kMoveByStage's w3 & 1 (rec+0x10 -> 0xbcde0 GM+0x68 -> GM+0x38 on load).
// When 1 offline, stage arrival 0xb3480 calls 0x4e7c40(home_mgr, 0, 1) reading save root + kHomeRecord (u16 room +0,
// u32 flag +4), and loader 0x24316c queues event 0xeb2 ("Your home could not be found...") when no home exists.
// When 0, 0xb3480 uses normal area entrance / 0x6ffb90 safe arrival and 0x24316c skips event 0xeb2.
constexpr uint64_t kStateArriveHome = V300(0x52ull, 0x38ull);
constexpr uint64_t kHomeRecord = V300(0xa54360ull, 0xa316a0ull);
// Without a session 0x25fd40 queues event 0x1070 when the record's u16 +0 is set, else 0xeb2: no home, or one known by its building (+4) only.
// The home manager *(main + kHomeManager): the stage arrival only works out the place (f32 x, y, z at + kHomePlace); a command in the script
// of either event (0x4910dc) moves the player there: into the building (u8 + kHomeInBuilding, its room number at + kHomeRoom) or by a warp.
// The command then waits for the room sequence, for u8 + kHomeRoomsWait == 0, for the ground's mesh and for the player's form request.
constexpr uint64_t kHomeManager = M(0x36e8020), kHomePlace = 0x50, kHomeRoom = 0x90, kHomeInBuilding = 0x94, kHomeRoomsWait = 0x47;
// ---- World server H14: crafting result replay (world/client/pkp_world_craft.*, world/server/pkp_world_craft.*) ----
// kCraftExecute(x0 workbench, w1 recipe_id 1..1499, w2 count, w3 consume, w4 skip_online): runs local craft, updates
// craft count (R+kCraftCountSave), challenge progress (kChallengeCraft), and reports (kCraftReport).
constexpr uint64_t kCraftExecute = M(0x7d5c00);
constexpr uint64_t kCraftRecipeTable = M(0x35fa4c0);        // GOT: data-table manager (**); recipe table at +0x330 (+0x10)
constexpr uint64_t kCraftResultNullRec = M(0x35fa618);    // GOT: fallback recipe record when [entry+8] == 0
constexpr uint32_t kCraftCountSave = V300(0x75f798u, 0x7416b0u);          // save root +: u16 total craft count (clamped to 9999 = 0x270f)
constexpr uint32_t kItemHistory = V300(0x6f3859u, 0x6d6179u);            // save root +: m_itemHistory (1 B per item, bits 0/1/6)
constexpr uint32_t kItemHistoryMax = V300(0x1770u, 0x11f8u);
constexpr uint32_t kItemIdMax = kItemHistoryMax - 1;      // valid item ids 1..this (verified 2.0.1a host 0x2178c8..0x217914)
constexpr uint32_t kRecipeHistory = V300(0x6ed4ccu, 0x6cfdecu);          // save root +: m_recipeHistory base (0x2328 B)
constexpr uint32_t kRecipeHistoryFlags = V300(0x6ed4d0u, 0x6cfdf0u);      // save root +: flags byte at +id*6 (bit 1 learned, bit 4 crafted)
constexpr uint32_t kRecipeHistoryStride = 6;
constexpr uint32_t kRecipeHistoryMax = 1499;
constexpr uint32_t kRecipeHistoryBytes = 0x2328;
constexpr uint32_t kChallengeHistory = V300(0x718cb2u, 0x6fafdau);        // save root +: m_challengeStateHistory
constexpr uint32_t kChallengeHistoryBytes = 0x3f558;
constexpr uint64_t kItemHistoryMark = M(0x313bb0);          // (player, item_id, show_notice, w3, count): sets R+0x6d6179 bits
constexpr uint64_t kItemAcquireRecipes = M(0x314a00);       // (player, item_id, quiet, out_info, w4): unlocks item-acquire recipes
// Memory pieces: items that go into the world's collection and never into a bag (2.0.1a).
constexpr uint64_t kPieceAnswered = V300(0x23b7e0, 0x222ba0);   // the host's receiver, right after a visitor got one: x21 = the item's entry
constexpr uint64_t kItemPiece = V300(0xb1e4f0, 0);              // (row of kItemTable) -> the piece the item stands for, 0 none
constexpr uint64_t kPieceMark = V300(0x63f5c4, 0x5d1264);       // (save root + kPieceMarkRoot, piece, on): the collection
constexpr uint64_t kPieceTold = V300(0x148480, 0x135e00);       // (*(game state + kStatePieceEvents), piece): what the game starts on a new piece
constexpr uint64_t kPieceMarkRoot = 0x108, kStatePieceEvents = V300(0xf8ull, 0xd8ull);
constexpr uint32_t kPieceSeen = V300(0x75822a, 0x73a552);       // save root +: + piece, bit 0: collected
constexpr uint32_t kPieceMax = 299;
// What the game teaches with a piece, straight after kPieceTold: a row of kPieceGiftTable per piece, u8 kind (1 emote, 2 clothes, 3 hairstyle,
// 4 skin patterns), u16 what. The game's calls for it also open windows; what they write is this. kOutfitKnown and kHairKnown(save root +
// kPieceMarkRoot, id) mark the items that carry it. An emote is bit 0 of save root + kEmoteKnown + id, then kEmoteWheel(pad, id) gives it a
// free place on the wheel.
constexpr uint64_t kPieceGiftTable = V300(0x820, 0), kPieceGiftKind = 0x19, kPieceGiftWhat = 0x16;
constexpr uint64_t kOutfitKnown = V300(0x325060, 0), kHairKnown = V300(0x3258e0, 0), kEmoteWheel = V300(0x324b40, 0);
constexpr uint32_t kEmoteKnown = V300(0x6f614cu, 0x6d84f4u), kEmoteMax = 0xfd, kOutfitMax = 0x32, kHairMax = 0x1e;
constexpr uint32_t kRelicSeen = V300(0x758356, 0x73a67e), kRelicMax = 299;   // the same for relics; bit 1 of both: looked at in the item search
constexpr uint64_t kRecipeCraftedCheck = M(0x49f85c);       // (recipe_id) -> bit 0: m_recipeHistory bit 4 (already crafted)
constexpr uint64_t kChallengeCraft = M(0x6ba120);           // (challenge_mgr, recipe_id, count, is_first_craft)
constexpr uint64_t kRecipeSetCrafted = M(0x629d4c);         // (recipe_id, bool): sets bit 4 (0x10) of R+0x6cfdf0+id*6
constexpr uint64_t kCraftReport = M(0x127d1f4);           // (result_item_id, count, total_craft_count)
// ---- World server H15: photos (world/client/pkp_world_photo.*, world/server/pkp_world_photo.*) ----
// Album (R+0x1718bb0, /G00/SCSHDAT.BIN) stays local per client via the save overlay keep list.
// Photo histories: R+kPhotoHistory (0xd0 B, bit 0 = taken, bit 1 = viewed), reported via kHistoryReport(4, subject).
// Island photo slots: R+kPhotoSlots (inside m_saveStage / STGDAT), 40 slots x 0x6400 B at [mgr + kPhotoSlotBuf],
// sizes u64 at mgr + kPhotoSlotSizes + slot * 8, written by kPhotoSlotWrite(mgr, slot, image, size).
constexpr uint32_t kPhotoHistory = V300(0x7187e1u, 0x6fab09u);
constexpr uint32_t kPhotoHistoryBytes = 0xd0;
// Which photo subject a creature's pose makes: its part (kPointPart) + kPhotoPose: +8 u16 the creature's actor id, + kPhotoPoseSubject i8, 0 none.
// The creature's behaviour sets and clears it (for one 0x37ac90, 0x3c44b4), so on the host; the host then tells the visitors (0x2a9fa0, kind 7).
// The photo screen's step 0x275700 lists the creatures in view by it.
constexpr uint64_t kPhotoPose = V300(0x3950, 0), kPhotoPoseActor = 8, kPhotoPoseSubject = 0x10;
// What the creature does at the machine it makes items with: the same part + kWorkPose: +8 u16 the creature's actor id, + kWorkPoseKind u8, 0
// when it does not work there right now. The behaviour sets and clears it (0x380adc, 0x380848); the host tells the visitors (0x2a9fa0, kind 0x15),
// whose game writes the same field (0x3f1008).
constexpr uint64_t kWorkPose = V300(0x2b98, 0), kWorkPoseActor = 8, kWorkPoseKind = 0x18;
// Whom the creature does it with: the same part + kPhotoPartner: +8 u16 its own actor id, + kPhotoPartnerId u16 the other's. A pose for two or
// more counts only with a partner in the photo (0x280ad0). The behaviour sets it (0x389158); the host tells the visitors (0x2a9fa0, kind 0xc),
// whose game writes the same field (0x2d87f8).
constexpr uint64_t kPhotoPartner = V300(0x3668, 0), kPhotoPartnerActor = 8, kPhotoPartnerId = 0x10;
constexpr uint32_t kPhotoSubjectMax = 0x7f;             // subjects 1..0x7f; the frames and stickers follow in the same bytes
constexpr uint32_t kHistoryPhotoSubject = 4;            // kHistoryReport's kind for a subject. Only the photo screen gives it, right after it set bit 0
constexpr uint64_t kHistoryReport = M(0x127cc80);         // (w0 kind: 2=recipe, 3=item, 4=photo subject; w1 id)
constexpr uint32_t kPhotoSlots = V300(0x125e800u, 0x1232b40u);             // save root +: stage photo slot manager (40 slots)
constexpr uint32_t kPhotoSlotBuf = 0x8;                  // mgr +: u8* buffer (40 * 0x6400 B)
constexpr uint32_t kPhotoSlotSizes = 0x678;              // mgr +: u64 sizes[40]
constexpr uint32_t kPhotoSlotCount = 40;
constexpr uint64_t kPhotoSlotWrite = M(0x687514);         // (mgr, slot < 40, image_ptr, size <= 0x6400) -> 1
// ---- World server H16: server-forwarded moments + client challenge-tick cut ----
// Moments forwarded to the acting client (world/server/pkp_world_moments.*, world/client/pkp_world_moments.*):
//   kDexScene(slot, &actor_id), kRecipeLearn(player, id, quiet, w3..w7) -> kRecipeNotice(slot, id, w2..w6),
//   kHabitatScene(slot, habitat, placed, flag). (kDexScene, kRecipeLearn, kHabitatScene are declared above.)
// Client challenge-history writer (o.client-challenge-history-writer): kChallengeTick(CM) steps 15 challenges/frame
// and calls 0x637040 to reset R+0x6fb0ae+id*0xd8 to 0x01; skipped on a logic-off client.
// kDexScene, kRecipeLearn and kHabitatScene are declared with the P7w writers above (same addresses).
constexpr uint64_t kRecipeNotice = M(0x324500);
constexpr uint64_t kChallengeTick = M(0x6aa920);
// Client fruit-tree gimmick writers (#1269; R+0xa27b98 266 x 72 B fruit slots, the server's). The tick vt+0xb0 0x7a7440 calls fruit
// create 0x7a6e0c per spot; on a failed create it stores -1 into its object and, at kFruitSlotStore0/1 (`str w25, [x8, #16/#40]`,
// x8 = slot + spot*4), into the save slot. The fall 0x7a82a0 clears slots and drops the fruit.
constexpr uint64_t kFruitTreeTick = M(0x8348e0), kFruitTreeFall = M(0x835740);
// The tree's own answer to a hit, (tree, kind, hitter): it shakes, lets its fruit fall a moment later, or gives the empty tree's one item.
// kObjectHitSlot: where a placed object's vtable has it. In the tree: its key (3 x u16), part id, fruit row, cooldown (float), the hanging
// fruit (6 x i32, -1 none) and the pending fall.
constexpr uint64_t kFruitTreeHit = V300(0x836ca0, 0x7a97f0), kObjectHitSlot = V300(0x210, 0x1f8);
constexpr uint64_t kFruitTreeKey = V300(0x18, 0x18), kFruitTreePart = V300(0x34, 0x34), kFruitTreeRow = V300(0x44, 0x44), kFruitTreeCooldown = V300(0x4c, 0x4c);
constexpr uint64_t kFruitTreeHanging = V300(0x50, 0x50), kFruitTreePending = V300(0x80, 0x80);
constexpr unsigned kFruitTreeSpots = 6;
// Crop plant hit (crop, kind, hitter) and its drop helper (crop): Cut (7) and stronger swings (97..99) drop up to 3 ripe crops as
// world items (kGameEventWorldItem) and leave the plant standing. Cell key at +0x18; slots at +0x24 (3 x i32, -1 none), row +0x44, ripe +0x4c.
constexpr uint64_t kCropHit = V300(0x897a18, 0), kCropDrop = V300(0x897138, 0), kCropHitDropReturn = V300(0x897abc, 0);
constexpr uint64_t kCropSlots = 0x24, kCropRow = 0x44, kCropRipe = 0x4c;
constexpr unsigned kCropSlotCount = 3;
constexpr uint64_t kFruitSlotStore0 = M(0x834b18), kFruitSlotStore1 = M(0x834bcc), kFruitSlotOff0 = 16, kFruitSlotOff1 = 40;
// ---- World server: the leave of every follower of the own player, () (world/server/pkp_world_followers.cpp) ----
constexpr uint64_t kFollowLeaveAll = M(0x4c3e60);
// ---- World server H18: lane-1 identity & PM[0] swap (world/server/pkp_world_acting.*) ----
// Save root + kOwnPlayerName (0x13d3a68): 33 B m_PlayerName + 16 B m_UserID at kOwnUserId (0x13d3a89) = 49 B total.
// kMoveInLeaderCmp (0x4dbcbc, midhook in main.sites): inside 0x4db9f4 ("Wanna move in here?"), compares w8 (creature
// leader actor id) against w9 ([PM+0x30]+0x27fe).
constexpr uint64_t kOwnPlayerName = V300(0x1400f38ull, 0x13d3a68ull);
constexpr size_t kOwnPlayerNameSize = 0x21;
constexpr size_t kOwnIdentityBytes = kOwnPlayerNameSize + kUserIdSize;
static_assert(kOwnPlayerName + kOwnPlayerNameSize == kOwnUserId && kOwnIdentityBytes == 49, "49 B identity block");
constexpr uint64_t kMoveInLeaderCmp = M(0x53dccc);
// ---- World server H19: stage-scoped island photo slots + passcode box IDs ----
// R+kPhotoSlots (0x1232b40) = m_saveStage.m_photoSlotSaveData (per-stage STGDAT; serializer 0x610188 writes
// m_sPhotoSlotInfo +0x10, m_bPhotoSlotValid +0x650, m_arImageDataSize +0x678, and the heap buffer [mgr+8] 40*0x6400 B).
// Passcode box (gimmick 0x1b, "safe"): item id 1677 (0x68d), placed variation / part id 2958 (0xb8e, 1x1x1).
constexpr uint32_t kPhotoSlotValid = 0x650;              // mgr +: u8 m_bPhotoSlotValid[40]
constexpr uint32_t kPasscodeBoxItem = 1677;              // 0x68d "safe"
constexpr uint16_t kPasscodeBoxPart = 2958;              // 0xb8e 1x1x1 (gimmick 0x1b)

// ---- Clean-room terminal client M3: rendering parity & pure puppet pipeline ----
// Primary/alternate in-world frame arms and outside-frame cut-roots (main-relative):
constexpr uint64_t kFrameInWorld = M(0xc21c0);
constexpr uint64_t kFrameAltArm = M(0xc1f40);
constexpr uint64_t kGmPostFrame = M(0xc52e4);
constexpr uint64_t kAutoPickup = M(0x443220);
// A player's rest: mode 3 at a rest spot, 4 in a bed. When its motion ends the game looks the place up by the cell kept at the player
// (u16 +0 x, +4 y, +2 z), and only when it finds it leaves the mode and ends kRestEvent (kPlayerEvent), which holds input lock kRestLock.
// k...At(objects, &u16[3] x, y, z) -> the object or 0.
constexpr uint8_t kRestSpotMode = 3, kBedMode = 4;
constexpr uint32_t kRestEvent = 7, kBedEvent = 6, kRestLock = 2;   // kBedEvent: the same event, for a bed (kBedMode)
// kStartMotion(*(main + kMovementManager), u16 movement index, motion row, force) -> bit 0 taken or kept for later. When a motion without rest
// follows a resting one, the game looks the place up and leaves it itself: it gives the place back, leaves the mode and ends the event. Four
// handlers of places leave the mode, force kStandMotion and end the event, as where the place goes away under a player (static reading).
constexpr uint64_t kStartMotion = V300(0x79de40, 0);
constexpr uint32_t kStandMotion = 3;
constexpr uint64_t kRestSpotAt = V300(0x32de00, 0x2fe764), kBedAt = V300(0x3b1f5c, 0x37d070), kRestCell = V300(0x68c6, 0x5a96);
constexpr uint64_t kPlayerPickupStateOff = V300(0x1ff1ull, 0x1ec1ull); // u8: 0x26 walk-over, 0x28 inhale/suck-in
// diagnostics only (2.0.1a, static reading, not runtime-verified): the player hand state u32 (2 = holding), the held liquid item
// u16 and its timer byte. 0 on 3.0.0 disables the read.
constexpr uint64_t kPlayerHandState = V300(0x57c8ull, 0x53a8ull), kPlayerHandItem = V300(0xb7a8, 0xa978), kPlayerHandTimer = V300(0xb7aa, 0xa97a);
constexpr uint32_t kHandHolds = 2;
constexpr uint64_t kHitCellsPtrOff = 0x8, kHitCellsCountOff = 0x10;
constexpr uint64_t kHitDropsOff = 0xa8, kHitDropsCountOff = 0x1a8;
constexpr uint64_t kPlayerLogic = M(0x306960);
// In-world visual/A1/A2/A6 calls and GOT slots:
constexpr uint64_t kStageBringUp = M(0xc31fc);              // 23-state stage/sky/lighting bring-up FSM
constexpr uint64_t kWindAndShader = M(0xc37e0);             // cosmetic wind & shader time
constexpr uint64_t kWorldDirtyReset = M(0xc3cc0);           // world render dirty-flag reset & 3s temp list decay
constexpr uint64_t kMovementMgr = M(0x7213c0);              // slot-0 movement components
constexpr uint64_t kEnvRender = M(0x1f9a20);                // env/sky/lighting render uniforms (eye 0 / 1)
constexpr uint64_t kWeatherVisualApply = M(0x1ef0f0);       // pure visual weather sky/fog/rain applier (no R writes)
constexpr uint64_t kChunkMeshStep = M(0xc4e40);             // focus pos + chunk/terrain mesh updater (0x2015a0)
constexpr uint64_t kStageChangeFsm = M(0xc4ff4);            // stage-change FSM (GM + 0x3bb600)
// kWorldStep (root, s0 dt), once per frame: light cast by objects, sky and ambience, fruit, effects, markers. kWorldStepEnd (root), after the
// frame. root = *(main + kFieldMgr). The parts that belong to the host ask the session for the role, so it runs on a visitor only.
constexpr uint64_t kWorldStep = V300(0xaa7ea4, 0x9c96f8), kWorldStepEnd = V300(0xaa87c0, 0x9c9fe0);
constexpr uint64_t kGotStageBringUp = M(0x35faa18);
constexpr uint64_t kGotWind = M(0x35faa90);
constexpr uint64_t kGotMovement = M(0x35faa58);
constexpr uint64_t kGotCameraMgr = M(0x35fa820);
constexpr uint64_t kGotChunkMesh = M(0x35fa518);
constexpr uint64_t kGotEnvRender = M(0x35faaa8);
constexpr uint64_t kGotWeatherVisual = M(0x35faa50);
constexpr uint64_t kGotTwoPlayerSwitch = M(0x35fa4d8);
constexpr uint64_t kGotReadyA = M(0x35faa80), kGotReadyB = M(0x35faa88);
constexpr uint64_t kGotAttachMgr = M(0x35fb860);
constexpr uint64_t kGotRenderRoot = M(0x35fa5d0);
constexpr uint64_t kBlockPopInMgrOff = 0x20;             // RenderRoot +: BlockPopInMgr (32 standalone 0.2 s block pop-in models)
constexpr uint64_t kBlockPopInTick = V300(0x9f2b80, 0x9302a0);  // (BlockPopInMgr*, dt): ticks pop-in timers & unregisters finished models
constexpr uint64_t kBlockPopInSlotsOff = 0x8210, kBlockPopInSlotStride = 0x18;
constexpr uint32_t kBlockPopInSlotCount = 32;
constexpr uint64_t kBlockPopInSlotDurOff = 0x04, kBlockPopInSlotCellOff = 0x0a, kBlockPopInSlotBlockOff = 0x10, kBlockPopInSlotModeOff = 0x13;
constexpr uint8_t kBlockPopInActiveModeMax = 6;
// Effects that belong to placed parts (the flames of a campfire or stove). An object turned on or off adds or removes entries in one
// table; kPartEffectsTick(table), once per world frame, shows the ones in view and hides the rest. Entry: +kPartEffectShown u16 the live
// effect (1..0x7ff, else none), +kPartEffectOwner u16 the drawn part it belongs to (below kPartEffectOwners, else the entry is free).
constexpr uint64_t kGotPartEffects = V300(0x35fa938, 0x3483f08);          // GOT -> ptr -> the table
constexpr uint64_t kPartEffectsTick = V300(0x9f5ec0, 0x933500);
constexpr uint32_t kPartEffectCount = 1024, kPartEffectSize = 0x60, kPartEffectOwners = 10000;
constexpr uint64_t kPartEffectShown = 0x52, kPartEffectOwner = 0x54;
constexpr uint64_t kGmFlagsOff = 0x10;
constexpr uint8_t kGmActiveBit = 0x20;
constexpr uint64_t kGmPlayerCtrlOff = V300(0xc0ull, 0xa0ull);
constexpr uint64_t kGmActionTimelineOff = V300(0xc8ull, 0xa8ull);
constexpr uint64_t kGmAbilityHitboxOff = V300(0xd0ull, 0xb0ull);
constexpr uint64_t kGmActionLockOff = V300(0x100ull, 0xe0ull);
constexpr uint64_t kGmHazardRespawnOff = V300(0x3fc380, 0x37c300);
constexpr uint64_t kGmHazardRespawn2Off = V300(0x3fc410, 0x37c390);
constexpr uint64_t kHazardStateOff = V300(0x58, 0x58);          // u8 state (0..5 active, 0xff/0xffff idle)
constexpr uint8_t kHazardStateActiveMax = 5;
constexpr uint64_t kHazardReasonOff = 0x59;       // u8: 1 a fall, 3 deep water
constexpr uint8_t kHazardReasonFall = 1;
constexpr uint64_t kHazardGroundWaitOff = 0x84;   // u8: the ground at the target is not loaded yet
constexpr uint64_t kHazardRespawnTick = V300(0x5474cc, 0x4e4a4c);   // (GM + kGmHazardRespawnOff, dt): hazard respawn FSM (deep water / void fall)
constexpr uint64_t kHazardRespawn2Tick = V300(0x548cf0, 0x4e6270);  // (GM + kGmHazardRespawn2Off, dt): companion hazard recovery tick
constexpr uint64_t kGmStageChangeOff = V300(0x43c3e0ull, 0x3bb600ull);
constexpr uint64_t kActionTimelineSlotBase = V300(0x7090ull, 0x4c70ull);
constexpr uint64_t kActionTimelineSlotStride = 2536;
constexpr uint32_t kActionTimelineSlotCount = V300(143u, 75u);
constexpr uint64_t kActionTimelineActorOff = 2424;
constexpr uint64_t kActionTimelineSlotTick = M(0x5eb900); // (slot, dt): advances own-player action timeline (Water Gun/Leafage) & clears action_id
constexpr uint64_t kActionEffectTickA = M(0x5f75e0);      // (mgr + 0x10, dt): terrain/water/leafage ability beam effect pass A
constexpr uint64_t kActionEffectTickB = M(0x5f7960);      // (mgr + 0x10, dt): terrain/water/leafage ability beam effect pass B
constexpr uint64_t kAbilityHitboxTick = M(0x4717c0);        // (*(GM + 0xb0), dt): active ability hitboxes, block/voxel hits, cooldown expiry, interact sensor
constexpr uint64_t kActionLockTick = M(0x47c580);           // (GM + 0xe0, dt): clears player + 0xa9ea[0..2] action-lock bits after ability casts
constexpr uint64_t kGotObjectMgr = M(0x35fa5a0);          // GOT -> ptr -> placed-object / gimmick manager (PC, chest, workbench, door, bed)
constexpr uint64_t kObjectMgrTick = M(0x7f6c20);          // (ObjectMgr, dt): ticks placed-object interact FSMs so pressing A opens PC/Chest/Workbench/Door/Bed
constexpr uint64_t kPadBytesOff = V300(0x708, 0x6a8);
constexpr uint64_t kTwoPlayerFlagOff = 562;
// StageBringUp (0xb93fc) diagnostic / ready fields:
constexpr uint64_t kSbuStateOff = 0x28;                  // u32 FSM state (0..22; 0x16 = ready)
constexpr uint64_t kSbuFlagsOff = 0x30;                  // u32 flags (bit 0 set when 0xbb52c completes)
constexpr uint64_t kSbuStepOff = 0x34;                   // s8 progress counter (>= 7 for state 0x16)
// EnvRender / Weather visual offsets:
constexpr uint64_t kEnvRender2pFlag = 0x80471;
constexpr uint64_t kEnvRender2pClearA = 0x700f0, kEnvRender2pClearB = 0x70114, kEnvRender2pClearC = 0x7011c;
constexpr uint64_t kEnvWeatherActiveOff = 0x150c0;
constexpr uint64_t kEnvWeatherDirtyOff = 0x44;           // (Env + kEnvWeather) + 68: dirty flag set by kSetWeather
constexpr uint64_t kEnvWeatherTimerOff = 0x8;            // (Env + kEnvWeather) + 8: float transition timer
constexpr uint64_t kEnvWeatherHoldOff = 0x108;           // Env + 264: weather hold byte cleared each post-frame
constexpr uint64_t kWorldIndoorFlagOff = V300(0x8bdff48ull, 0x8bba738ull);
// PM +: whose turn it is to be freed from a building it stands in: u32 the slot (players first, then kind 2), u16 that body's actor id. One
// slot further in each frame.
constexpr uint64_t kManagerTurnSlot = V300(0x69b0, 0x6600), kManagerTurnActor = V300(0x69b4, 0x6604);
constexpr uint32_t kManagerTurnSlots = kManagerPlayers + kManagerKind2Count;
constexpr uint16_t kManagerNoTurn = 0xffff;
// Pure puppet pipeline (replaces 0x288574/0x26b0f0 + 0x288c80/vt+0x58/vt+0x60 without AI, warps, or R writes):
constexpr uint64_t kManagerKind3 = V300(0x458ull, 0x250ull);               // PM +: 2 kind-3 special actor slots
constexpr unsigned kManagerKind3Count = 2;
constexpr uint64_t kFigureLook = V300(0x2a20, 0x2800);                 // kind 3 (the figure a screen shows, as in the look editor) + : its appearance component
constexpr uint64_t kFigureStageStep = V300(0xc36c4, 0xb98b0);  // (*kPreviewModelMgr, dt): loads, makes and takes away the figure or thing a screen shows
constexpr uint64_t kManagerKind4 = V300(0x468ull, 0x260ull);               // PM +: 5 kind-4 extra actor slots
constexpr unsigned kManagerKind4Count = 5;
constexpr uint64_t kManagerKind5 = V300(0x490ull, 0ull);       // PM +: camera drone bodies
constexpr uint64_t kPlayerDroneId = V300(0x5740ull, 0ull);   // u16 linked camera drone
constexpr uint64_t kDroneOwnerSlot = V300(0x2c18ull, 0ull);  // u32 local player-manager slot, not the session member
constexpr unsigned kManagerKind5Count = V300(4u, 0u);
// An actor id names its kind in the bits from 12 on: 1 a player, 2 to kActorKinds the lists above. The game's own test for an id that names
// somebody, the same at every place that takes one.
constexpr unsigned kActorKinds = V300(5u, 4u);
constexpr bool names_actor(uint16_t id) { return !(id & 0x800) && (id >> 12) - 1u < kActorKinds; }
constexpr uint64_t kActorRemovedStateOff = V300(0x1ff1ull, 0x1ec1ull);       // u8 == kActorRemoving when actor pending cleanup
constexpr uint8_t kActorRemoving = 8;
constexpr uint64_t kDeleteActor = V300(0x2b8660, 0x28f540);     // (PM, actor): the delete the game's pre-step (0x288640) gives a kind-2 actor in mode 8
constexpr uint64_t kGotPauseGate = M(0x35fb870);
constexpr uint64_t kGotVisCfg = M(0x35fa578);              // GOT -> ptr -> +8 -> +0x6b8 s32 actor fade-in ms (tail of 0x26944c)
constexpr uint64_t kVisCfgPtrOff = 0x08;
constexpr uint64_t kActorVisFadeMsOff = V300(0x6c4ull, 0x6b8ull);
constexpr uint64_t kPauseGateQuery = M(0x8fca4);         // (obj) -> bit 0 paused/cutscene gate
constexpr uint64_t kPlayerCtrlSlot0Off = V300(0x438ull, 0x238ull);   // pctrl +: own-player controller (slot 0); the slots from +0x18 up to it are resident CreatureAIs
constexpr uint64_t kPlayerCtrlOwnInputOff = V300(0x18, 0x18);   // pctrl + 0x18: the slot-0 own-player input component (ticked through its vtable's kPlayerCtrlVtTick)
constexpr uint64_t kPlayerCtrlActiveOff = 0x179;         // ctrl + 0x179: active byte
constexpr uint64_t kPlayerCtrlVtTick = 0x28;             // ctrl->vt[+0x28](ctrl, dt)
constexpr uint64_t kActorVtGetPos = 0x10;
constexpr uint64_t kActorVtPreStep = 0x58;
constexpr uint64_t kActorVtPostStep = 0x60;
constexpr uint64_t kActorVtLogic = 0x108;
constexpr uint64_t kActorVtPostBone = 0x110;
constexpr uint64_t kActorVtModelReady = V300(0x3f8ull, 0x3e0ull);
constexpr uint64_t kActorVtXformPost = V300(0x460ull, 0x438ull);            // actor->vt[+0x438](actor, dt) tail of 0x273abc
constexpr uint64_t kActorVtMoveGate = V300(0x4a0ull, 0x478ull);            // actor->vt[+0x478](actor) -> bit 0 move-sync gate
constexpr uint64_t kActorPreStepA = M(0x28bea0);            // (actor + 0x20)
constexpr uint64_t kActorPreStepB = M(0x28c1f8);            // (actor + 0x08)
constexpr uint64_t kActorSubAnimA = M(0x3fe9f8);            // (actor + 0x4f8, dt)
constexpr uint64_t kActorSubAnimB = M(0x3feb38);            // (actor + 0x4f8)
constexpr uint64_t kActorSubAnimC = M(0x3ff160);            // (actor + 0x4f8, dt)
constexpr uint64_t kActorSubVisA = M(0x28c7e4);             // (actor + 0x598)
constexpr uint64_t kActorSubVisB = M(0x28c988);             // (actor + 0x580)
constexpr uint64_t kActorXformStep = M(0x28caa8);           // (actor + 0x20b0, dt)
constexpr uint64_t kActorVisStep = M(0x28ce80);             // (actor + 0x21c0)
constexpr uint64_t kActorWornStep = V300(0x28e480, 0);                   // (actor + 0x2528), new in 3.0.0: loads and draws the accessories a body wears
constexpr uint64_t kActorDitherQuery = M(0xf70a8);         // (target_actor) -> bit 0 occluded
constexpr uint64_t kActorRenderSubmit = M(0x117be4);        // (render_mgr, render_handle, alpha)
constexpr uint32_t kResidentWaitFade = 16;   // hidden while waiting to appear, controlled by resident AI
constexpr uint32_t kActorTimerFade = V300(14, 13), kActorEdgeFade = V300(15, 14);
constexpr uint64_t kActorFadeSet = M(0x24effc);             // (actor, mode, val, fade_sec)
constexpr uint64_t kActorFlagSync = M(0x28ed90);            // (actor, kind, val)
constexpr uint64_t kActorModelFsm = M(0x28ef00);            // 4-state model/motion-pack loader FSM (sets kActorModelFlag/kActorDrawFlag)
constexpr uint64_t kActorAttachStep = M(0x28f798);          // (slot, dt)
constexpr uint64_t kActorAttachSlotCount = M(0x11a78);     // () -> u32 extra attachment slots
constexpr uint64_t kActorAttachNotify = M(0x28f87c);        // (attach_mgr, byte)
constexpr uint64_t kActorModelPostB = M(0x28fd40);          // (actor + 0xfb0, actor, dt)
constexpr uint64_t kActorModelPostC = M(0x2900d4);          // (actor + 0x1570, actor, dt)
constexpr uint64_t kActorModelPostD = M(0x290420);          // (actor + 0x1980, actor)
// (actor, dt): the motion step; the parts below are its own. On 3.0.0 only its first part, up to kActorAnimGroundB: the body manager then calls
// the body's logic (actor->vt[kActorVtLogic]) and kActorMotionStepEnd itself, for each body in turn.
constexpr uint64_t kActorMotionStep = V300(0x2916bc, 0x26b0f0), kActorMotionStepEnd = V300(0x291898, 0);
constexpr uint64_t kBodyLoop = V300(0x2b0450, 0);        // 3.0.0: the body manager's code for the own player: the three calls
constexpr uint64_t kActorAnimPre = M(0x2919a0);             // (actor + 0x18f8)
constexpr uint64_t kActorAnimPlay = M(0x291c20);            // (actor + 0x1980, actor, dt)
constexpr uint64_t kActorAnimFace = M(0x292158);            // (actor + 0x1f10, actor, dt)
constexpr uint64_t kActorAnimScale = M(0x4344b0);           // (actor + 0x1f80, actor)
constexpr uint64_t kActorAnimGroundA = M(0x292318);         // (actor)
constexpr uint64_t kActorAnimGroundB = M(0x292820);         // (actor)
constexpr uint64_t kActorAnimPostA = M(0x2930f0);           // (actor)
constexpr uint64_t kActorAnimPostB = M(0x2931fc);           // (actor, dt)
constexpr uint64_t kActorAnimPostE = M(0x293ce8);           // (actor)
constexpr uint64_t kActorPostSync = M(0x293f54);            // (actor, 0, dt)
constexpr uint64_t kActorAttachSnap = M(0x29ad34);          // (actor, xform_vec, kind, flag): visual bone/xform snap from 0x273abc
constexpr uint64_t kActorXformBias = M(0x294a5b0);          // rodata float4 visual bias added to actor + 0x2110 in 0x273abc
constexpr uint64_t kActorPlayerPostBone = M(0x442340);      // (player + 0x28b0, player): visual IK/bone post-pass from Player vt+0x110 (0x2df798)
constexpr uint64_t kActorSkelCommit = M(0x42b374);          // (actor + 0x5b8, dt): commits world render skeleton
// (PM, dt): which bodies may ask for their movement data next. 3.0.0 has it at the end of the creature update, which the client's code
// runs from there on (recomp/games/pkp/client_creature_models_300.py): never call it in a program without that change.
constexpr uint64_t kActorModelDataStep = V300(0x28f9a4, 0);   // client lift keeps model requests and fade for resident puppets
constexpr uint64_t kActorVisPending = V300(0x25d1, 0);         // actor +: load / give back
constexpr uint64_t kActorVisBudget = V300(0x2b09a0, 0x288e80);
constexpr uint64_t kActorVisListCount = V300(0x4ecull, 0ull), kActorVisCreated = V300(0x6880ull, 0ull);   // PM +: i32 bodies in its list, i32 bodies listed since their creation (not a waiting count)
// Once a second 3.0.0 chooses which bodies get their data. Actor +: u8 the choice (2 = get it, 1 = give it back, 0 = done); creature +: f32
// seconds it is still chosen first, f32 seconds it still has to wait, set when it is more than 10 blocks from every player. The creature's
// own step counts both down.
constexpr uint64_t kActorVisChoice = V300(0x2a0dull, 0ull), kResidentVisFirst = V300(0x3c3c, 0), kResidentVisWait = V300(0x3c40ull, 0ull);
constexpr uint32_t kActorVisHasData = 0x80;   // in kActorOffEdgeFlags: the body has its model and movement data
// Actor sub-component offsets used by pure puppet steps:
constexpr uint64_t kActorOffPreB = 0x08, kActorOffPreA = 0x20;
constexpr uint64_t kActorOffSubAnim = V300(0x618ull, 0x4f8ull), kActorOffPostDirty = V300(0x635ull, 0x515ull), kActorOffSubVisB = V300(0x6a0ull, 0x580ull);
constexpr uint64_t kActorOffSubVisA = V300(0x6b8ull, 0x598ull), kActorOffSkel = V300(0x6d8ull, 0x5b8ull), kActorOffModelPostB = V300(0x10d0ull, 0xfb0ull);
constexpr uint64_t kActorOffModelPostC = V300(0x1690ull, 0x1570ull), kActorOffAttach0 = V300(0x1980ull, 0x1860ull), kActorOffAttachN = V300(0x1998ull, 0x1878ull);
constexpr uint64_t kActorAttachSlotStride = 24, kActorAttachSlotActiveOff = 15;
constexpr uint64_t kActorOffAnimPre = V300(0x1a18ull, 0x18f8ull), kActorOffAnimFlagSrc = V300(0x1a64ull, 0x1944ull), kActorOffAnimPlay = V300(0x1aa0ull, 0x1980ull);
constexpr uint64_t kActorOffModelPostDGate = V300(0x1f8cull, 0x1e6cull), kActorOffAnimFace = V300(0x2040ull, 0x1f10ull);
constexpr uint64_t kActorOffScaleTimer = V300(0x20b0ull, 0x1f70ull), kActorOffAnimScale = V300(0x20c0ull, 0x1f80ull), kActorAnimScaleValOff = 0xe4;
constexpr uint64_t kActorOffXformStep = V300(0x21f0ull, 0x20b0ull), kActorOffVisStep = kPlayerCarried;
constexpr uint64_t kActorOffWornStep = V300(0x2528, 0);
constexpr uint64_t kActorOffXformVecA = V300(0x2240ull, 0x2100ull), kActorOffXformPos = V300(0x2250ull, 0x2110ull), kActorOffXformVecB = V300(0x2270ull, 0x2130ull), kActorOffXformSkip = V300(0x22f6ull, 0x21b6ull);
constexpr uint64_t kActorOffDitherTarget = V300(0x2510ull, 0x23d0ull), kActorOffRenderClearA = V300(0x2518ull, 0x23d8ull), kActorOffRenderClearB = V300(0x251cull, 0x23dcull);
constexpr uint64_t kActorOffModelReadyFlag = V300(0x2596ull, 0x23eeull), kActorOffAnimFlagByte = V300(0x25cbull, 0x2423ull), kActorOffVisBit = V300(0x25cfull, 0x2427ull);
constexpr uint64_t kActorOffFadeTimer = V300(0x25e0ull, 0x2438ull);
constexpr uint64_t kActorOffMoveDst = V300(0x25e4ull, 0x243cull);
constexpr uint64_t kActorOffAttachByte = V300(0x25feull, 0x2456ull), kActorOffEdgeFlags = V300(0x2606ull, 0x245eull), kActorOffExtraTimer = V300(0x261cull, 0x246cull);
constexpr uint64_t kActorOffPlayerPostBone = V300(0x2ad0ull, 0x28b0ull);
constexpr uint64_t kRenderMgrFromWorld = V300(0x30f5d0ull, 0x2f4350ull);      // [*(GOT 0x3483bc8)] + 3096576 + 848 = 0x2f4350
// Follow camera (via kGotCameraMgr -> CameraManager + 0x10 for local player 0):
constexpr uint64_t kCamMgrFollow0 = 0x10;                // CameraManager + 0x10: player 0 embedded follow camera
constexpr uint64_t kCamOffPitch = 0xa0, kCamOffYaw = 0xa4, kCamOffDist = 0xb0, kCamOffDistTgt = 0xb4, kCamOffDistBase = 0xb8;
constexpr uint64_t kCamOffManual = 0xff, kCamOffPreset = 0x120;
// Which distance preset is in use, the one before it and the one the strafe camera goes back to; what holds a change of distance back.
constexpr uint64_t kCamOffPresetNow = 0x11a, kCamOffPresetLast = 0x11b, kCamOffPresetSaved = 0x11c, kCamOffHold = 0x14a, kCamOffHoldMove = 0x14f;
// u8 of the follow camera: 0, its late step does nothing; u8 x 2: 0 both, or it does not follow (an event camera sets the first, its end clears it).
constexpr uint64_t kCamOffLate = V300(0xfe, 0), kCamOffLock = V300(0x111, 0);
// The game's movie player: ptr main + kMovieManager; + u8 a movie is on, + u32 its state (credits, command 0xa8).
constexpr uint64_t kMovieManager = V300(0x36e3df0, 0), kMovieOn = 76, kMovieState = 88;
constexpr uint64_t kCamMgrActive = V300(0xd08, 0xcc8);   // s8: the number of the camera in use, 0 for the follow camera
constexpr uint64_t kCamOffTwinPitch = 0x124, kCamOffTwinYaw = 0x128, kCamOffIdle = 0x13c, kCamOffSnap = 0x148;
// Title 9-language player name table (R + 0x741799 raw m_PlayerName; R + 0x74187c unpacked table checked by kTitleNameMissing 0xf71250):
constexpr uint64_t kPlayerNameRaw = V300(0x75f881ull, 0x741799ull);           // R +: 9 * 0x19 B raw UTF-8 name per language
constexpr uint64_t kPlayerNameRawStride = 0x19;
constexpr uint64_t kPlayerNameTable = V300(0x75f97cull, 0x74187cull);         // R +: 9 * 0x20 B unpacked (25 B UTF-8 + u32 lang at +0x1c)
constexpr uint64_t kPlayerNameTableStride = 0x20;
constexpr uint64_t kPlayerNameLangOff = 0x1c;
constexpr uint32_t kPlayerNameLangs = V300(10u, 9u);
// Known-players table read when resolving a player name by user id: 100 entries, each holding u8 uuid[16], 25 B UTF-8 name, and u32 lang (0..8).
constexpr uint64_t kKnownPlayers = V300(0x759100, 0x73b428);
constexpr uint64_t kKnownPlayerStride = 0x34, kKnownPlayerNameOff = 0x10, kKnownPlayerLangOff = 0x2c;
constexpr uint32_t kKnownPlayerCount = 0x64;
// u32, the house whose rooms this game's player is in, 0 outside. Each game keeps its own (setter main+0x2e4954; 2.0.1a). Behind the shared
// regions, so it is neither sent nor compared.
constexpr uint64_t kHouseInside = V300(0x75fb38, 0x741a18);
// The map screen's picture: per area a table of 256 x 256 cells, u16 the tile (kMapUncovered: the player has been near) and u16 a second one.
// The game works the tiles out from the blocks around it, so every game makes its own. The areas from 6 on (Palette Town, the islands) share
// the last table: each arrival clears it, uncovers all of it and draws it again.
constexpr uint32_t kMapData = V300(0x4b1d48u, 0u), kMapDataEnd = V300(0x6b1e10u, 0u);
constexpr uint32_t kMapCells = 0x10000, kMapCellSize = 4;
constexpr uint16_t kMapUncovered = 0x8000;
constexpr uint64_t kMapTable = V300(0x672324, 0);   // (map data, area, layer 1 or 2) -> its table; the cells start 8 bytes in
// The map object, *(*(main + kUiOwner) + kUiMap): u8 its area, u8 the layer shown, then for each of four players where it last uncovered ground
// (u16 cell x, u16 cell z, u8 layer). kMapStep(map, player 0..3), every frame: the layer, the ground round the player when that place changed,
// tiles that wait. Taking any of the four is our lift edit (coop_map_players_300.py); the game passes 0.
constexpr uint64_t kUiMap = V300(0x1208, 0), kMapStep = V300(0x1161400, 0);
constexpr uint64_t kMapArea = 0xc, kMapRounds = 0xe, kMapRoundSize = 6, kMapRoundLayer = 4;
constexpr uint8_t kMapLastKept = 5;   // the areas 1..5 have tables of their own
// Bytes in kSharedRegions that are each player's own and never the world's.
struct OwnBytes {
    uint32_t from, to;
};
inline constexpr OwnBytes kClientOwn[] = {
    {V300(0x6ed4c0u, 0x6cfde0u), V300(0x6ed4ccu, 0x6cfdecu)},   // the camera (m_cameraRotationX / Y, m_cameraDistance)
    // u8, how the player acts on what is in hand: 2 while they hold the button that adjusts it (turn, height). The game's player step renews it.
    {V300(0x75f79c, 0x7416b4), V300(0x75f79d, 0x7416b5)},
    {V300(0x75f7c9, 0x7416e1), V300(0x75f7cf, 0x7416e7)},   // the order the player chose for each kind of list (m_SortIndexData)
#if PKP_GAME_BUILD == 300
    // u8, remaining shimmering-trace spawns for the day: each game spawns traces locally around its own player and decrements this byte.
    {0xa63b69u, 0xa63b6au},
#endif
    {kPlayerNameRaw, kPlayerNameRaw + kPlayerNameLangs * kPlayerNameRawStride},   // the player's own name, once per language
    {kPlayerNameTable, kPlayerNameTable + kPlayerNameLangs * kPlayerNameTableStride},
};
// Single bits that are each player's own in a byte whose other bits are the world's.
struct OwnBits {
    uint32_t at;
    uint8_t bits;
};
// The answer to "Always Display Handy Bag": a bit of the word that also holds the menu's tiles and the town's start. The game's setter
// (player, on) reads the word, changes this bit and writes all four bytes back.
constexpr uint32_t kHandyBagWord = V300(0x6ed4b8u, 0u), kHandyBagBit = V300(0x200u, 0u);
constexpr uint64_t kHandyBagSet = V300(0x62db2cull, 0ull);
// The strafe camera (close behind the shoulder, slower steps) is another bit of that word, and only its setter (player, on, keep) writes
// it. The switch (camera, on, keep the zoom) calls the setter and takes the camera and the body into the style or out of it.
constexpr uint32_t kStrafeWord = V300(0x6ed4b8u, 0u);
constexpr uint8_t kStrafeBit = V300(2u, 0u);
constexpr uint64_t kStrafeSet = V300(0x62ef60ull, 0ull), kStrafeSwitch = V300(0x8c30cull, 0ull);
// The area music's own note that the special music which plays while a certain creature is there is over: bit 0x200 of the word whose first
// byte holds the story flags. Its step function writes all four bytes back and changes nothing else. Only the music reads the bit.
constexpr uint32_t kMusicOverWord = V300(0x994e68u, 0u);
constexpr uint64_t kMusicStep = V300(0x10a1d4ull, 0ull);
constexpr uint32_t kCenterMachineWord = V300(0x1400af8u, 0x13d3630u), kCenterMachineBit = 4u;
constexpr uint64_t kCenterMachineCmd = V300(0x48896cull, 0x43c758ull);
inline constexpr OwnBits kClientOwnBits[] = {
    {kHandyBagWord + 1, kHandyBagBit >> 8},
    {kStrafeWord, kStrafeBit},
};
constexpr uint8_t client_own_bits(uint64_t at) {   // the bits of the byte at save root + `at` that are the player's own
    for (const OwnBytes& o : kClientOwn)
        if (at >= o.from && at < o.to) return 0xff;
    uint8_t bits = 0;
    for (const OwnBits& o : kClientOwnBits)
        if (at == o.at) bits |= o.bits;
    return bits;
}
constexpr bool touches_client_own(uint64_t at, uint64_t n) {   // any of the n bytes from save root + `at`
    for (const OwnBytes& o : kClientOwn)
        if (at + n > o.from && at < o.to) return true;
    return false;
}
// Stage-enter daily spawn-date refresh (0xb5340 -> 0x9c8d8c -> 0x993460; writes 18x12 B date slots at R+0x13d3344/0x13d33b8):
constexpr uint64_t kDailySpawnRefresh = M(0xa5df20);
// Native talk Message (0x370 B) & text_ref field offsets for kWinOpen / kWinNext / kWinChoices:
constexpr uint64_t kTextRefTextId = 0x08, kTextRefArgsCount = 0x18, kTextRefArgsCap = 0x20, kTextArgPtrOff = 0x08;
constexpr uint32_t kTextArgTypePtr = 6;
constexpr uint64_t kMsgClosable = 0x366;

// M6: native block outline renderer, and ability wheel/setter:
constexpr uint64_t kResidentDespawnRef = V300(0x3cc0, 0x3a50);
constexpr uint64_t kOutlineMgrOff = 0x20, kOutlineClear = M(0x9f50c0), kOutlineAdd = M(0x9f4c40), kOutlineGroundClear = M(0x9f5508);
// Once a frame for the player, (marks, player, s0 = seconds): the two below and the prompt's. The preview of what the hand holds asks the player for kPlayerHandState (2) and
// kPlayerHandItem (then the bag's chosen slot), the target query for the cell; marks + kMarksPreview: u8, 1 once this call has put one somewhere.
// kMarksShown: the blocks it shows (kMarksShownHandle: u16, 0xffff none); their look: bit 1 it fits, bit 2 it does not.
constexpr uint64_t kTargetMarks = V300(0x30ba30, 0), kMarksPreview = V300(0xbe0, 0), kMarksShown = V300(0x10, 0), kMarksShownStride = 0xd0, kMarksShownCount = 9, kMarksShownLook = 0xc9, kMarksShownHandle = 0x8, kPlayerHandPart = V300(0xb82a, 0);
constexpr uint64_t kTargetAbilityShape = M(0x44cb64), kTargetPlaceGhost = M(0x44cd00), kTargetFollowPrompt = M(0x44eb88);
constexpr uint64_t kGotTargetActive = M(0x35fa560), kGotTargetUiGate = M(0x35fa820), kGotTargetOutlineRoot = M(0x35fa5d0);
constexpr uint64_t kGotEventQueueMgr = M(0x35fa8e0), kEventQueueSlot0Count = 0x20e08;
constexpr uint64_t kAbilitySet = M(0x3277c0), kAbilityCycle = M(0x427578), kAbilityPresent = M(0x30403c);
// Observed only, never to decide: the equipped wheel's raw slot getter (ability component, index 0..7, variant 0) returns the
// stored move id byte and writes nothing. The learned bit is bit 0 of the u64 at R + kSkillHistory + kSkillHistoryStride * id, ids 1..60.
constexpr uint64_t kAbilityWheelSlot = V300(0x42930c, 0x3e534c), kSkillHistory = V300(0x6f5f48, 0x6d82f0), kSkillHistoryStride = 8;
constexpr unsigned kAbilityWheelSlots = 8;
// The wheel layout (m_pokeSkillWheelHistory): kAbilityWheelSlots move ids (0 empty) at R + kSkillWheel, filled by kMoveLearn.
constexpr uint64_t kSkillWheel = V300(0x6f6144, 0x6d84ec);
constexpr uint64_t kHeldAbilityRequest = V300(0x327ae0, 0x2f8920);
// The recovery build owns this interaction. The newer request ABI has a fifth argument.
constexpr uint64_t kPickupModeRequest = V300(0x29a8a8, 0x2740a0);
constexpr uint64_t kInteractionTick = V300(0x3078c0, 0x2da9c0);
constexpr uint64_t kInteractionComponent = V300(0x2a18, 0x2800);
constexpr uint64_t kPendingPickupMode = V300(0x1ff2ull, 0x1ec2ull);
constexpr uint8_t kInhaleMode = 40, kNeutralMode = 2, kLockedMode = 8;
// The native mode enter (0x3ee8fc) mirrors the requested mode into a byte of the save root, one per character: the mode machine
// (actor + kModeMachine) u32 +kModeIndex picks the entry, zero when it is kModeMirrorEntries or more. Observed only.
constexpr uint64_t kModeMachine = V300(0x1fe0, 0x1eb0), kModeIndex = V300(0xc, 0xc), kModePrevious = V300(0x10, 0x10);
constexpr uint32_t kModeMirrorEntries = 1050;
// Save root + kModeMirror + the character's kModeIndex * kModeMirrorSize: u8 at + kModeMirrorByte the mode its body was last put into, read
// back only when that body is made again. The players' bodies have index 0.
constexpr uint64_t kModeMirror = V300(0x867020, 0x846e30), kModeMirrorSize = V300(0x10, 0x10), kModeMirrorByte = V300(8, 8);
constexpr uint64_t kAbilityUse = V300(0x32834cull, 0x2f918cull);
constexpr uint64_t kVolumeRegister = V300(0x472260ull, 0x426ec0ull);
// Native tool shape immediately before construction. Diagnostic reads only.
constexpr uint64_t kToolPitchSite = M(0x77ab38), kToolPitchReturn = M(0x75cb98);
constexpr uint64_t kToolShapeFrame = V300(0x80, 0x80), kVolumeMaskFrame = V300(68, 68);
// The damage of one cell (a virtual of the damage manager, which a swing calls for each cell its shape touches): (x0 unused, record, out
// 0xa1 bytes) -> 1 broken. The record: u16 actor, kDamageFlags, kDamageCell, +0x1a u16 tool, +0x1c u16 power, +0x28 u8 kind (kHitMoves), +0x29
// u8 level.
constexpr uint64_t kDamageHit = V300(0x474d08ull, 0ull);
// What it asks on the way, for a cell and without a hit: what fills it (x, y, z, u16 block, 12 bytes part, 12 bytes box, u16, u8, stack: u16) -> its
// row, 0 none; whether a move does not break that there: too hard, or a kept place (x, y, z, part, box, row, tool, player or 0: no messages, stack:
// a byte of the record + 0x1e, u8 level, u8 out: too hard, u8 kind, 0, 0) -> not 0: it stays; whether the player breaks a too hard one all the
// same (0, u16 actor, kind).
constexpr uint64_t kCellFills = V300(0x193954ull, 0ull), kHitStays = V300(0x452468ull, 0ull), kHitStrong = V300(0x476418ull, 0ull);
constexpr uint64_t kDamageFlags = V300(4, 4), kDamageCell = V300(12, 12);
constexpr uint64_t kToolShapeSite = M(0x75cd50);
constexpr uint64_t kVolumeEnabled = V300(0x12, 0x12);
constexpr uint64_t kImpactDropReturn = V300(0x47795c, 0x42c3dc);
constexpr uint64_t kRemovePartsOnlineReturn = V300(0x149fc8, 0x137868);
// The objects' own list of parts to take away or to change (kind 0x81f5e0 puts mud there under Water Gun). Its worker 0x7f7b80 calls the two
// part writers, which return here. An object: u16 its part, s16 cell[3].
constexpr uint64_t kQueuedRemoveReturn = V300(0x7f7fa4, 0), kQueuedReplaceReturn = V300(0x7f7ef0, 0);
constexpr uint64_t kObjectPart = 0x18, kObjectCell = 0x1a;
constexpr uint64_t kRemovePartsMessage = 88, kRemovePartsSize = 0x50;
constexpr uint64_t kRemovePartsCell = 0x34, kRemovePartsPart = 0x38;
constexpr uint64_t kRemovePartsDrop = 0x3a, kRemovePartsMode = 0x3c;
constexpr uint64_t kRemovePartsHit = 0x3e;   // u8, the kind of hit that broke it
constexpr uint64_t kRemovePartsFlags = 0x40, kRemovePartsMember = 0x44;
constexpr uint64_t kVolumeReturns[] = {V300(0x76920c, 0x6e6818), V300(0x769280, 0x6e688c)};
constexpr uint64_t kIsRemotePlayer = V300(0x312718, 0x2e3dd4);
// Native ChangeBlock transport and scoped receiver network results (recovery lift only).
constexpr uint64_t kChangeBlockDescriptor = 0x34, kChangeBlockCell = 0x4c;
constexpr uint64_t kChangeBlockDesired = 0x50, kChangeBlockOld = 0x52, kChangeBlockPart = 0x54;
constexpr uint64_t kChangeBlockHostBefore = V300(0x5ae618, 0x549db8), kChangeBlockHostAfter = V300(0x5aeb0c, 0x54a2ac);
constexpr uint64_t kChangeBlockMemberResult = V300(0x5aea68, 0x54a208), kChangeBlockMember = V300(0x4a, 0x48);
constexpr uint64_t kChangeBlockAux = 0x56;
// The visitor's own native terrain edit from the pending ability worker (201 only). The worker calls the shared terrain edit at
// kPendingEditCall; that function calls the writer at kTerrainEditWriterCall. The writer's frame is kChangeBlockWriterFrame below its entry SP,
// the completed message kChangeBlockMessage below that frame, and the online query inside it returns to kChangeBlockOnlineReturn.
// The shared terrain edit itself.
constexpr uint64_t kTerrainEdit = V300(0x190680, 0x17c520);
// kTerrainEdit(world, u8* operation, s16 cell[3], descriptor) -> 1 done. Operation 2 is water: it writes the block and then changes the object
// one cell above (dry tall grass revives). Every other operation clears kTerrainEditWaterFlag in the descriptor's flags before the writer.
constexpr uint8_t kTerrainEditWater = 2;
constexpr uint16_t kTerrainEditWaterFlag = 8;
// Water on an object in its own cell (dry tall grass hit directly) goes to the part writer, which returns here.
constexpr uint64_t kTerrainEditPartReturn = V300(0x190d34, 0x17cb90);
// Its other arm calls the break owner instead of the writer; that call returns to kTerrainEditBreakReturn.
constexpr uint64_t kTerrainEditBreakReturn = V300(0x190888, 0x17c838);
constexpr uint64_t kPendingEditCall = V300(0x74d770, 0x6cb5b0), kPendingEditReturn = V300(0x74d774, 0x6cb5b4);
constexpr uint64_t kTerrainEditWriterCall = V300(0x1908a8, 0x17c858);
constexpr uint16_t kTerrainEditFlags = 1;   // descriptor flags of a null-descriptor operation 3 edit
// The rest of that native default descriptor (the shared terrain edit's null-descriptor build, verified static in the 2.0.1a lift, not yet
// runtime-observed): f32 delay at +0 is -1.0, +4..+13 and the last bytes are zero, +kEditDescriptorFill u32 and the member byte are 0xff.
// The terrain edit descriptor's fields the water trace reads (f32 delay at +0): its size, the u16 flags and the u8 member byte.
// 3.0.0 has two bytes more: the flags of bit 12 and up moved into a second u16 at +16 (bit 12 is its bit 0), what follows sits two further,
// and a new byte ends it.
constexpr uint64_t kEditDescriptorSize = V300(24, 22), kEditDescriptorFlags = 14, kEditDescriptorMember = V300(22, 20);
constexpr uint64_t kEditDescriptorActor = 12;   // u16: the actor number of the player who makes the change
constexpr uint64_t kEditDescriptorFill = V300(18, 16), kEditDescriptorFlagsHigh = V300(16, 0);
static_assert(kEditDescriptorMember == kChangeBlockMember - kChangeBlockDescriptor, "the change-block message embeds this descriptor");
constexpr uint64_t kChangeBlockWriterFrame = 96, kChangeBlockMessage = 0xa8;
// The registers the cell writer keeps the descriptor and the block it is asked for in, from its online question to the send.
constexpr unsigned kWriterDescriptorReg = V300(26u, 27u), kWriterDesiredReg = 24;
// Descriptor flag of a block broken by a player under water: the block asked for is the liquid around it (0: there is none), not empty.
constexpr uint16_t kBreakUnderWaterFlag = 0x800;
constexpr uint64_t kChangeBlockSendDone = V300(0x14c180, 0x13995c);
constexpr uint64_t kChangeBlockOnlineReturn = V300(0x14adc8, 0x1385d0);
// Midhook places: after the online question both writers share, and in the cell writer where the session bits (w8) are tested.
constexpr uint64_t kEditOnlineSite = V300(0x276c98, 0x257e54), kEditVisitorSite = V300(0x14ae00, 0x138610);
// the cell writer's return addresses from the liquid uptake (mode 38) and the release (runtime-observed in pass-strength3).
constexpr uint64_t kLiquidUptakeReturn = V300(0x443b10, 0x3fc2cc), kLiquidReleaseReturn = V300(0x1ff094, 0x1e87ac);
// The largest block id a cell holds (the cell's low 11 bits). pass-liquid1 showed an uptake writer call asking for 2047 at a part cell.
constexpr uint16_t kBlockIdMax = 0x7ff;
constexpr uint16_t kObjectBlockFirst = 1158;   // from here to kBlockIdMax a cell holds an object, such as a fence, a path or tall grass
// The byte at kChangeBlockMessage + kChangeBlockFlag14 holds the descriptor's bit 14 (written by the writer's visitor arm; reader unmapped).
constexpr uint64_t kChangeBlockFlag14 = 0x30;
// The byte kSendGate returns, at **(main + kOwnMemberIndexRef) + kSendGateFlag (bit 0 set: the writer applies locally, does not send).
constexpr uint64_t kSendGateFlag = V300(0xb6600, 0xb3348);
constexpr uint64_t kActionFinishFlags = V300(0x9df, 0x9df);
constexpr uint64_t kEventQueueEnqueue = M(0x4ac100);
// kEventQueueEnqueue(Q, lane, &record) -> 1 taken, 0 refused. A taken record is copied and the first free node of the lane points at the copy.
// The runner's states: 0 starts the event, 1 waits for the lane's fade, 2 loads its scripts, 3 runs them, 4 closes the event (story progress is
// written here), 5 runs its callback (waits while the event bus byte GM + kStateEvent -> + kEventHold is set), 6 cleans up, 7 releases the actors, 8
// goes idle; kQueueDispatch starts the next record, and only on an idle runner (2.0.1a, verified static).
// 3.0.0 has a new state 3 before the scripts: it waits until the creatures of the event stand still, 5 s at most, 10 s for two events. The
// states from the scripts on are one higher there (verified static).
constexpr uint32_t kRunnerScript = V300(4, 3), kRunnerRecord = V300(5, 4), kRunnerCleanUp = V300(7, 6), kRunnerTrackMax = 32;
// The events that move the players between areas or back home: the ones the game's own player-position question leaves out as well.
constexpr uint16_t kReturnHomeFallback = 0xeb2, kReturnHomeBuilding = 0x1070;
constexpr uint16_t kTripEvents[] = {0xe90, 0xe99, 0xeb1, kReturnHomeFallback, kReturnHomeBuilding};
constexpr uint64_t kEventHold = 0x688;
// The runner's tracks (u32), and a script command's fields (kScriptCommandSize bytes): u32 id, u64 -> arguments of 8 bytes (u32 tag, u32 value),
// u32 their number.
constexpr uint64_t kRunnerTrackCount = 0x30, kCommandArgs = 8, kCommandArgc = 0x10;
// The talk selector's test before it offers a request, and what it reads: GM + kTalkGateArea, and three bytes from *(main + kTalkGateState).
constexpr uint64_t kTalkGate = V300(0x11d768, 0x10f0c8), kTalkGateArea = V300(0xb8ull, 0x98ull), kTalkGateState = M(0x3671fd8);
constexpr uint64_t kTalkGateByteA = V300(0x8bdff48ull, 0x8bba738ull), kTalkGateByteB = V300(0x8bdff54, 0x8bba744), kTalkGateByteC = V300(0x8bdff55, 0x8bba745);
// kTerrainCandidate(manager, &hit, ...) handles one hit on a cell: hit + 0 is the u16 actor id of who hit. For a hit by any player it posts
// kAbilityHitObjectNotice and kAbilityHitBlockNotice with the move this machine's own player has selected.
constexpr uint64_t kTerrainCandidate = V300(0x474d34, 0x4296b4), kTerrainImpact = V300(0x476708, 0x42b188);
// The rest of a hit, for the log: u8 tool, u16 power, u8 sub kind, u8 kind (HitMove), u8 level.
constexpr uint64_t kDamageTool = 26, kDamagePower = 28, kDamageSub = 30, kDamageKind = 40, kDamageLevel = 41, kDamageRecordSize = 0x2c;
// The cracks a player made: player character + kPlayerCracks, kCrackCount rows by cell. f32 seconds until the game forgets it (each hit sets
// it to 6), u16 x, u16 z, u16 strength left, u16 strength at the first hit, u8 y, u8 in use. Only a hit that takes the rest reaches kTerrainImpact.
constexpr uint64_t kPlayerCracks = V300(0xbf8, 0);   // not looked up on 2.0.1a
constexpr uint64_t kCrackCount = 50, kCrackSize = 24, kCrackX = 4, kCrackZ = 6, kCrackLeft = 12, kCrackFull = 14, kCrackY = 16, kCrackUsed = 20;
constexpr uint16_t kNoVolume = 0xffff;
// Delayed terrain commands with a validated target in the action slot (201 only).
constexpr uint64_t kWaterExecution = V300(0x608700, 0x5a1100);
constexpr uint64_t kTimelineTarget = V300(84, 84);
constexpr uint64_t kWaterObjectLookup = V300(0x39e1f8, 0x369998), kWaterObjectType = V300(0x39e20c, 0x3699ac);
constexpr uint64_t kWaterObjectGate = V300(0x39e218, 0x3699b8), kWaterObjectCall = V300(0x39e230, 0x3699d0);
constexpr uint64_t kWaterObjectDone = V300(0x39e234, 0x3699d4), kWaterAnchorStack = 176;
// The operation-2 tail of the shared terrain edit calls the part activation from kPartActivateTailReturn (201 only).
constexpr uint64_t kPartActivateTailReturn = V300(0x209314, 0x1f2a14);
constexpr uint64_t kLeafExecution = V300(0x604ac0, 0x59d4c0);
constexpr uint64_t kAbilityUseSave = M(0x328880);
// Server-owned credit targets split out of kAbilityUseSave:
constexpr uint64_t kSkillHistoryCount = V300(0x6f5f44u, 0x6d82ecu);    // u32 use count at R + this + move * kSkillHistoryStride (1..60)
constexpr uint64_t kAbilityUseContents = V300(0x1484ec, 0x135e6c);   // (SC, move): contents/story scheduler event kind 18
constexpr uint64_t kQuestEventGot = V300(0x35fb120, 0x3484660);       // **(main + this): quest event manager
constexpr uint64_t kAbilityUseQuest = V300(0x12d8a0, 0x11dae0);      // (quest_mgr, move): quest event type 0x12
constexpr uint64_t kPcUsedQuest = V300(0x12d91c, 0x11db5c);          // (quest_mgr) -> bit 0 a quest took it: quest event type 0x1c, "the PC was used"
constexpr uint64_t kAbilityUseChallenge = V300(0x428c40, 0x3e4c80);  // (*(main + kChallengeManager), move): challenge progress event
struct TimelineAbility {
    uint64_t execution;
    uint16_t action;
    uint8_t ability;
};
constexpr TimelineAbility kTimelineAbilities[] = {
    {kWaterExecution, 880, 3},
    {kLeafExecution, 878, 1},
};
constexpr uint16_t kWaterGunAction = 880, kBrickBreakAction = 881, kCutAction = 883;
constexpr uint8_t kBrickBreakAbility = 4, kCutAbility = 5;
constexpr uint8_t kWaterGunAbility = 3;
// Stronger abilities (world/terminal/pkp_terminal_moves). The power-up table (kTables, one row per ability food can strengthen, ids from 1)
// names a move and its two stronger ones; the move table has the actions of each. Both rows hold their data behind +8.
constexpr uint64_t kPowerUpTable = V300(0x9c, 0) * 8, kMoveTable = V300(0x139, 0) * 8;
constexpr uint32_t kPowerUpRows = 0x1f;
constexpr uint64_t kPowerUpStrong = 0, kPowerUpOrdinary = 1, kPowerUpStrongest = 2;   // u8 each, 0 none
constexpr size_t kMoveRowBytes = 48;
constexpr uint64_t kMoveAction = 0x1c;   // u16: the action of a cast without a charge
// Which move an ability's kind of hit belongs to, as the game's own hit code reads it back (0x4727d8). Other kinds belong to no move here.
struct HitMove { uint8_t kind, move; };
constexpr HitMove kHitMoves[] = {{6, 4}, {7, 5}, {95, 22}, {96, 32}, {97, 23}, {98, 23}, {99, 23}};
constexpr uint64_t kMoveActions[] = {kMoveAction, 0xe, 0x8, 0xa, 0xc};   // u16 each: that one, the charge, a release after no, a short, a full charge
// Rototiller's ability byte (player + kPlayerAbility; action 879), the only ability the terrain edit route carries.
constexpr uint8_t kRototillerAbility = 2;
constexpr uint16_t kRototillerAction = 879;
constexpr uint64_t kMoveController = V300(432, 432), kMotionPendingSlot = V300(0x78, 0x78), kMotionPendingTick = V300(0x74d4d0, 0x6cb310);
constexpr uint64_t kMotionBinding = V300(8, 8), kMotionBindingIndex = V300(28, 28);
constexpr uint64_t kPendingWorkerReturn = V300(0x74d568, 0x6cb3a8);
// Leafage's native part request (201 only). Leafage's cell helper calls the part-add wrapper, which returns there to kLeafPartReturn;
// the wrapper calls the part writer kPartAdd, which returns to kPartWrapperReturn. The writer's frame is kPartWriterFrame below its
// entry SP, its online query returns to kPartOnlineReturn, and its visitor arm builds the AddParts message kAddPartsMessage below that
// frame: the part record at kAddPartsRecord, the descriptor at kAddPartsDescriptor. The helper's terrain edits return to kLeafEditReturn.
constexpr uint8_t kLeafageAbility = 1;
constexpr uint16_t kLeafageAction = 878;
constexpr uint64_t kPartWrapper = V300(0x14193c, 0x12f334);
constexpr uint64_t kLeafPartReturn = V300(0x605914, 0x59e314), kPartWrapperReturn = V300(0x141970, 0x12f368);
constexpr uint64_t kPartWriterFrame = 96, kPartOnlineReturn = V300(0x229d68, 0x212028);
constexpr uint64_t kLeafEditReturn = V300(0x605a60, 0x59e45c);
constexpr uint64_t kAddPartsMessage = 208, kAddPartsRecord = 52, kAddPartsDescriptor = 80;
constexpr size_t kAddPartsRecordBytes = 18, kAddPartsDescriptorBytes = 74;
// The part descriptor words the writer's visitor arm tests (+66 flags, +72 local mask; a terrain edit descriptor's flags are kEditDescriptorFlags).
constexpr uint64_t kPartDescFlags = V300(66, 66), kPartDescLocal = V300(72, 72);
constexpr uint32_t kMsgHashAddParts = 0x0fe9e5c5u;
constexpr size_t kMsgSizeAddParts = 0xa0;
constexpr uint16_t kBaseForm = 1;
// Characters the native form-change writer (kFormRequestWrite) and the native form exit single out: Surf 31, Glide 153, Rollout 206 and
// Magnet Rise 296, the forms of wheel abilities 10, 11, 12 and 13 (text bank 4943). The form runs natively on the visitor; its debit,
// recovery and form report take the same route for each (decision A). Camouflage (ability 6) is not one of them.
constexpr uint16_t kSurfForm = 31, kGlideForm = 153, kRolloutForm = 206, kMagnetForm = 296;
constexpr bool is_move_form(uint16_t form) { return form == kSurfForm || form == kGlideForm || form == kRolloutForm || form == kMagnetForm; }
// The native owner of a form's periodic ability-point debit: (ability component, move). Moves run 1..kMaxNativeMove.
constexpr uint64_t kSustainedDebit = V300(0x323fc0, 0x2f4f40);
constexpr uint8_t kMaxNativeMove = 60;
// The native recovery adjuster: (ability component, amount, notify). The amount is the tuning table's recovery entry, reached as
// deref(deref(deref(main + kRecoveryTableRoot))) + kRecoveryAmount, exactly as the native recovery owner reads it.
constexpr uint64_t kRecoverAdjust = V300(0x328ca0, 0x2f9aa0);
constexpr uint64_t kRecoveryTableRoot = M(0x35fa578), kRecoveryAmount = V300(0x280, 636);
// The same table holds the native cadence, in milliseconds (u32): the recovery owner reloads its interval timer from kRecoveryInterval, and the
// periodic cost owner reloads its timer from one of kCostIntervalCount consecutive entries from kCostIntervalFirst (chosen by its own conditions).
constexpr uint64_t kRecoveryInterval = V300(0x27c, 632), kCostIntervalFirst = V300(0x270, 620), kCostIntervalCount = 3;
constexpr uint64_t kPlayerAbilityComp = V300(0x3c50ull, 0x3950ull);
// Diagnostic reads of the native form-state handler (2.0.1a): ability component fields, its stack frame slots, the flag byte under kFlagRoot.
constexpr uint64_t kFormHoldTimers = V300(0x634, 0x634);  // f32[i] at comp + this + 4 * i
constexpr uint64_t kFormLatchSwap = V300(0x726, 1786), kFormLatchB = V300(0x735, 1801), kFormLatchC = V300(0x738, 1804);
constexpr uint64_t kFormPopupHandle = V300(0x714, 1772), kFormPopupHandleB = V300(0x718, 1776);
constexpr uint64_t kFormFrameFlag = V300(48, 40), kFormFrameExit = V300(0x38ull, 0x30ull), kFormFrameKeep = V300(60, 52);
constexpr uint64_t kFormFrameBlock = V300(0, 68), kFormFrameTarget = V300(80, 72);
constexpr uint64_t kFormTargetBlockA = V300(189, 1953), kFormTargetBlockB = V300(190, 1954);
constexpr uint64_t kMagnetExitFlag = V300(0x1401591, 0x13d40c1);  // byte at **(main + kFlagRoot) + this, bit 1
constexpr uint64_t kOptionFlagsWord = V300(0x1401590, 0x13d40c0);  // u32 m_Flags of the system save, same root; kMagnetExitFlag is its byte 1
// Inputs of the exit block's stack decision (stack[48]): two actor bytes, and the target's byte and u32 mode word.
constexpr uint64_t kFormActorBlockA = V300(0x6915, 0x5ae5), kFormActorBlockB = V300(0x6916, 0x5ae6);
constexpr uint64_t kFormTargetFlag = V300(188, 1952), kFormTargetMode = V300(0, 83);
// Passive state reads for the form-exit and recovery diagnostics (2.0.1a): the game state's session mask word (bit 2 gates the periodic
// cost, bit 4 the recovery owner), the actor's exit latch and the recovery interval timer and flags (actor + 0x5b08 / 0x5b0c / 0x5b0d),
// the input component's exit latch byte, and the recovery tuning entries kRecoveryTableRoot + kRecoveryCaps + 4 * i (the cap tiers).
constexpr uint64_t kGmMaskWord = V300(0xacull, 0x8cull), kActorExitLatch = V300(0x37f1, 0x35d1), kFormExitLatchInput = V300(0x731, 1797);
// The use-press handler's latch gate (read-only diagnostics): it skips a use while the input component's byte +1797 is set, and clears that byte
// when either of two ZR hold timers reaches the hold threshold, tuning object (second pointer of kRecoveryTableRoot) + 8 -> + kHoldThresholdMs.
constexpr uint64_t kFormZrTimerA = V300(1620, 1620), kFormZrTimerB = V300(1628, 1628), kFormUseGateByte = V300(561, 561), kHoldThresholdMs = V300(0x560, 1364);
constexpr uint64_t kActorUseFloat = V300(0x1a50, 6448), kLaneByte = V300(0x6869ull, 0x5a39ull);
constexpr uint64_t kRecoveryTimer = V300(0x6938, 0x5b08), kRecoveryFlagA = V300(0x693c, 0x5b0c), kRecoveryFlagB = V300(0x693d, 0x5b0d);
constexpr uint64_t kRecoveryCaps = V300(0x284, 640), kRecoveryCapCount = 4;
// Live 201 ability component and primary PP. The journal's serialized size is not the native stride.
constexpr uint64_t kAbilityPPIndex = 0xc, kLiveSkillStride = 0x3e0, kPPWorldMode = V300(0x40, 0x28);
constexpr uint64_t kAbilityTuningRoot = M(0x3852568), kInitialPP = V300(0x264, 0x260);  // u32 in tuning table zero
constexpr uint32_t kPPUpgradeFlagBase = 0x66;  // kFlagTest flags 0x66..0x69 select kRecoveryCaps + 4 * tier in 0x3e5080
constexpr uint64_t kSetAbilityPP = V300(0x429040, 0x3e5080);

// M7: drop-spawn notice client cut, pure-visual drop sync (0x9cd380 pools), and block break-drop lookup:
constexpr uint64_t kDropSpawnNotice = M(0x33c634);
constexpr uint64_t kDropVisPos = M(0x439648), kDropVisTick = M(0x43b2cc), kDropVisOff = 0x10;
constexpr uint64_t kDropThird = 0x20810, kDropThirdCount = 128;
constexpr uint64_t kDropCamRefRoot = M(0x35f9820), kDropCamRefOff = 0x30;
constexpr uint64_t kBlockHasDrop = M(0x191820), kBlockDropItem = M(0x20ab60);
constexpr uint64_t kGotBlockDropMgr = M(0x35fa690), kBlockDropMgrOff = 0x11058;

// M8: native Bag (0x8d) open wrapper (0xa99e04(slot=0, flag=0) -> 0xa99cb0), R-writer cuts, and drop intercept:
constexpr uint64_t kBagScreenOpen = M(0xb7dcc4);
constexpr uint64_t kBagHotbarSyncA = M(0x31ecb4), kBagHotbarSyncB = M(0x31aef8);
constexpr uint64_t kBagDropSelected = M(0xf64cd4);
constexpr uint64_t kBagSortR = M(0xf64ad0), kItemAcquireNotice = M(0x314970);
// Native item-acquired HUD toast: kPickupToast(slot=0, item_id, count, is_new) -> UI layer 0x8c (0xf6ab40, zero R writes).
constexpr uint64_t kPickupToast = M(0xb71b4c);
// The messages a player object still has to show: u64 -> the entries, u64 how many. An entry: u16 +4 the item, u16 +6 the count, u8 +8 new.
constexpr uint64_t kToastEntries = V300(0x88b0, 0x7a80), kToastCount = V300(0x88b8, 0x7a88), kToastSize = 0xc, kToastMost = 64;

// M9: native MainMenu (0xba) open wrapper (0xa8977c(slot=0), gated on kFlagTest(kFeatureMainMenu)) and PC/Shop/Challenges/Dex leaf R-writer cuts:
constexpr uint64_t kMainMenuOpen = M(0xb6caa4);
constexpr uint32_t kFeatureMainMenu = 0x4c;
constexpr uint64_t kPcObjCloseR = M(0x863f10);
constexpr uint64_t kPcCloseCheck2p = M(0x20f34);         // (): returns bit 0 = 1 if 2P split-screen active
constexpr uint64_t kGotPcInteractLockArg = M(0x35fa540); // GOT -> arg2 passed to kInteractLockSet (0x74fb80)
constexpr uint64_t kInteractLockSet = M(0x7d7820);       // (mask, set, arg2, slot, 0): sets/clears off-R interact lock (0x10=PC, 0x8=Chest)
constexpr uint64_t kPcTopPopups = M(0xffc8fc);   // the PC's top page works out what to tell when it opens
constexpr uint64_t kChallengeFavR = M(0x1002840);
// The challenge manager's cached list-state store (CM = R + 0x6a6f30, inside the save): kChallengeFlagSet(x0 CM, w1 id 1..kChallengeMax, w2 bit,
// w3 value, w4 kind 0..3) sets or clears one bit of challenge id's flag byte (kind 0: CM + 0x110 + id); the pane builder 0xe560e0 recomputes
// these bits for every listed card each time a challenge list opens, the Challenges UI (0xe554fc, 0xe55828, 0xe56f1c) and the challenge
// manager (0x636580.. 0x648ec4) write them too. kChallengeAreaFlagSet(x0 CM, w1 area, w2 value bit 0, w3 kind 0..2) is the per-area
// counterpart (CM + 0x7450 / 0x7490 + 2 * area), called by the Challenges UI 0xe56e60. Both are R writers (2.0.1a; 3.0.0 unmapped).
constexpr uint64_t kChallengeFlagSet = V300(0x6771cc, 0x605470), kChallengeAreaFlagSet = V300(0x679260, 0x6073e4);
constexpr uint32_t kChallengeAreaVisitorKind = V300(2, 1);   // kChallengeAreaFlagSet kind of an online visitor's own set
constexpr uint64_t kShopSubPaneR = M(0x10154b4);
constexpr uint64_t kOnlineGiftTake = M(0x104d808);   // (screen): takes a gift the game's online service offered

// The coins, and the stamp card's functions (2.0.1a). `rally` is the game state + kStampRally.
constexpr uint64_t kMoneyGet = M(0x6c0108), kMoneySet = M(0x6c00dc);   // (challenge manager[, coins])
constexpr uint64_t kStampRally = V300(0x439ec8, 0x3b90e8);
constexpr uint64_t kStampPress = V300(0x6cb3e8, 0x650a48);         // (rally, place 0..4): today's stamp, once a day for each user id
constexpr uint64_t kStampCheck = M(0x6cb5d4);         // (rally, &u32 why not) -> bit 0: this user can stamp now
constexpr uint64_t kStampNextPlace = V300(0x6cb330, 0x650990);     // (-, &u32 place) -> bit 0: there is an empty place
constexpr uint64_t kStampCardAllowed = V300(0x6cc530, 0x6512ac);   // () -> bit 0: a card can be exchanged or started in this area
constexpr uint32_t kStampKinds = 0x18;                      // the pictures a stamp can have, 1 to this
constexpr uint64_t kStampExchangeSum = M(0x6cb060);            // (rally) -> the coins the card is worth
constexpr uint64_t kStampNewCard = M(0x6cada0);                // (rally): empties the card and sets the next dates
constexpr uint64_t kStampStore = M(0x6cb78c);                  // (rally, place): the store inside kStampPress
constexpr uint64_t kStampAnswer = V300(0xb6ef44, 0xa8b718);        // (0 stamped, 2..5 why not) -> the stamp screen, which waits for it
constexpr uint32_t kStampFailed = 5;
constexpr uint32_t kStampCurrent = V300(0x75ab92u, 0x73ce4eu), kStampCurrentSize = 5;
constexpr uint32_t kStampFlags = V300(0x75f539, 0x741681), kStampWeeks = 0x18;   // u8: stamps can be collected (bit 3) or the card exchanged (bit 4)

// Root-cause fixes: puppet motion-graph local-control gate, ability actor-hit handler, room transition tick & visitor cut, follower idle flag, and unified remote talk UIs:
constexpr uint64_t kMoveIsLocalControlled = M(0x764f00); // (u16 mov_idx) -> bit 0: 1 if locally controlled (0 for remote puppets)
constexpr uint64_t kMoveGraphEval = M(0x753d38);         // (motion_ctrl): per-frame motion-graph transition eval (skips 0x6e25c0 when offline)
constexpr uint64_t kAbilityActorHit = M(0x474520);       // (handler, attacker, target, w3..w7, [sp+0..0x10]): ability hitbox hit on actor
// Who stands in which habitat and who lives there. kHabitatStep(*(main + kHabitatManager), dt) sets each placed habitat's flag for the local
// player, which the home's name window and the button that lights up a home ask; a visitor leaves it before the host's part.
// kHabitatDwellers(CM): the creature of each habitat, from the homes; a tenth of the creatures per call. kHabitatDweller(CM, w1 habitat) reads
// it. The habitat manager: i32 how many, then pointers; a habitat's + kHabitatNumber u32, + kHabitatInside u8 the first local player stands in it,
// + kHabitatAverageAt i32 where the average of its surroundings has got to (-1 done): only while it is not done the step writes the save.
constexpr uint64_t kHabitatStep = V300(0xa1e800, 0x9544c0), kHabitatDwellers = V300(0x2ebfc0, 0x2c1b00), kHabitatDweller = V300(0x2eabbc, 0x2c06fc);
constexpr uint64_t kHabitatNumber = 0x1c, kHabitatInside = 0x20, kHabitatAverageAt = 0x2c;
// The text for the house with the players' house mark, after the question whether the area is Cloud Island (w0 bit 0): in the name window,
// in the house label, and in the label once more before it looks for the host's name. Yes: "Shared house", no name asked.
constexpr uint64_t kHouseWindowShared = V300(0x107b0d0, 0xf67dd0), kHouseLabelShared = V300(0xf99de8, 0xea3c08), kHouseLabelName = V300(0xf99e94, 0xea3cb4);
constexpr uint64_t kRoomManagerTick = M(0xa2a620);       // (RoomManager, dt): room enter/exit transition FSM (zero R writes)
constexpr uint64_t kBuildingVisitorResult = V300(0x91372c, 0x85981c); // building update, immediately after IsVisitor
constexpr uint64_t kRoomInteriorWrite = M(0xa0f920);     // offline/host room interior R+0xa4f880 writer (skipped by Link Play visitors)
constexpr uint64_t kRoomBuilding = 0x14;               // room object +: u8 its building record (kBuildingSaveCount and up: none, the game uses record 0)
constexpr uint64_t kBuildingSave = V300(0xa6dba0, 0xa4eac0), kBuildingSaveSize = 0x20;   // save root + + id * size: one record per building (m_buildingSaveData)
constexpr uint32_t kBuildingSaveCount = 0x6e;
// The rooms that are there, in *(main + kRoomManager): u32 how many at + kRoomList, their objects from + 8. The game's event about a building
// (list and stream pair as above, row its record; part 0 its room, 1 the house's own record): a visitor's reader makes a room not yet there.
constexpr uint8_t kGameEventRoom = 0x13;
constexpr uint64_t kBuildingSaveType = 0xf;   // building record +: s8 what stands there, 0 nothing
constexpr uint64_t kHouseSave = V300(0xa6e960, 0xa4f880), kHouseSaveSize = V300(0x48, 0x50), kHouseSaveCount = 0x2e;   // save root +: the houses' records, right behind the buildings'
static_assert(kBuildingSave + kBuildingSaveCount * kBuildingSaveSize == kHouseSave);
constexpr uint64_t kRoomList = 0x180;
constexpr uint64_t kRoomEventWrite = V300(0xa32d00, 0x968900), kRoomEventRead = V300(0xa33500, 0x969320);
// The house a player is in has its papers twice: in the house's record (kHouseSave), kRoomPapers x u16 at kHouseSavePapers, and in the room
// object at kRoomPapersAt, which is what is drawn. kRoomTakesPapers(room) copies the record's. The world's kRoomInside: u32 the room this
// game's player is in, 0 none; kRoomByNumber(manager, number) -> its object. Room vtable kRoomVtStyle: s8 (room), above 0 it can have papers.
constexpr uint64_t kRoomInside = V300(0x8bdff44, 0x8bba734), kRoomByNumber = V300(0x7aa4c0, 0x724bc0), kRoomVtStyle = V300(0x188, 0x180);
constexpr uint64_t kRoomTakesPapers = V300(0x921848, 0x8677c8), kHouseSavePapers = 0x1e, kRoomPapersAt = 0xf0;
constexpr uint32_t kRoomPapers = 8;
constexpr uint64_t kBuildingSaveCell = 0x8, kBuildingSaveState = 0x10;   // building record +: s16[3] its cell; u8 state (1, 7 under construction, 2 done)
constexpr uint64_t kDoorVtIsAreaGate = V300(0x118ull, 0x110ull); // door vtable slot -> bit 0 = 1 if area gate (0 if indoor/building door)
constexpr uint64_t kPlayerIdleTimer = V300(0x5450ull, 0x5150ull);          // player + 0x5150 f32 standing-idle seconds
constexpr uint64_t kPlayerIdleFlag = V300(0x5454ull, 0x5154ull);           // player + 0x5154 u8 is_standing_idle (read by follower AI 0x484c0 -> 0x281a14)
constexpr uint64_t kPlayerEmote = V300(0x67b4ull, 0ull);                   // player + 0x67b4: u8 remote emote override (1..254, 0 none; read by kPlayerGetEmote)
constexpr uint64_t kPlayerGetEmote = V300(0x30c6a8ull, 0ull);              // Player::vt+0x230(player) -> u8 active emote id (checks +0x67b4, else movement component)
// Unified remote talk UIs (0x42, 0x43, 0x71, 0xcf, 0x4a, 0x88, 0x05, 0x25/0x39/0xca, 0x8a/0x8b, 0x8c/0x8d/0x8e, 0x9b):
constexpr uint64_t kBagPickEligible = M(0x4c0410);       // (u8 lane, u32 item_id) -> bit 0: item eligible for 0x42 bag picker
constexpr uint64_t kBagPickOpen = M(0xb7dd58);           // (u8 slot, const void* params): opens 0x8d bag picker (params = 0xb8 bytes)
constexpr uint64_t kBagPickParamsBytes = 0xb8;         // size of params struct passed to kBagPickOpen (built by 0x43ce14)
constexpr uint64_t kBagPickEmptyFnBase = M(0x36e9a08);    // +0/+8 tail ptrs, +0xe48/+0xe50/+0xe58 default std::function triple
constexpr uint64_t kBagPickCbGotBase = M(0x35fc328);      // 11 GOT slots (A0..A10) for 0x42 mode-indexed callback tables
constexpr uint64_t kBagPickModeFnTable = M(0x33bdfa8);    // mode (0..6) -> u32(*)(u8 lane) for params + 0xa4
constexpr uint64_t kBagPickOpenCheck = M(0xb7e2e4);      // (u8 slot, u32 mode): returns bit 0 = 1 while 0x8d picker is open
constexpr uint64_t kBagPickResult = M(0xb7e5f0);         // (u8 slot) -> u16 picked bag slot (<130 or 0xffff)
constexpr uint64_t kBagPickItemPtr = M(0xb7e5f4);        // (u8 slot) -> Item* of picked bag slot
constexpr uint64_t kQtyReqItemId = M(0x4a5160);          // (u8 lane) -> u32 request item id (0x43)
constexpr uint64_t kQtyStockBag = M(0x318b60);           // (u8 lane, u32 item_id) -> u32 bag stock
constexpr uint64_t kQtyStockStorage = M(0x318d8c);       // (u8 lane, u32 item_id) -> u32 storage stock
constexpr uint64_t kQtyPickOpen = M(0xb7f390);           // (u32 item_id, u32 min, u32 max, u8 flag): opens 0xae qty picker (0x43)
constexpr uint64_t kQtyPickCheck = M(0xb7f430);          // () -> bit 0 = 1 while 0xae qty picker is open (0x43)
constexpr uint64_t kQtyPickResult = M(0xb7f4d8);         // () -> u32 chosen qty (0x43)
constexpr uint64_t kQtyItemBuild = M(0xaa906c);          // (out_item*, u32 item_id)
constexpr uint64_t kQtyPick2Open = M(0xb77094);          // (item*, u32 min, u32 max, u8 flag, u32 stock): opens 0xae (0x71/0xcf)
constexpr uint64_t kQtyPick2Check = M(0xb77138);         // () -> bit 0 = 1 while open (0x71/0xcf)
constexpr uint64_t kQtyPick2Result = M(0xb771e0);        // () -> u32 chosen qty (0x71/0xcf)
constexpr uint64_t kVariantItemOpen = M(0xb7ee74);       // (Item*, u32 mode): opens 0xfd item variant picker (0x4a)
constexpr uint64_t kVariantCheck = M(0xb7efac);          // () -> bit 0 = 1 while 0xfd is open (0x4a/0x88)
constexpr uint64_t kVariantResult = M(0xb7f060);         // () -> const u32[6]* result (0x4a)
constexpr uint64_t kDailyTipTick = V300(0x8ece0, 0x89360);           // ambient reminder trigger and last-shown date commit
constexpr uint64_t kTipPopupOpenA = M(0xb6dbd4);         // (u8 slot, u32 id, u8 a, u8 b): tutorial popup 0xde (0x05)
constexpr uint64_t kTipPopupOpenB = M(0xb706a0);         // (u8 slot, u32 id, u32 a, u8 b): tutorial popup 0x8c (0x05)
constexpr uint64_t kTipPopupCloseB = V300(0xb707e0, 0xa8cd70);  // (u8 slot, u32 id): takes tip `id` out of popup 0x8c
constexpr uint64_t kTipPopupCheck = M(0xb6dd80);         // (u8 slot) -> bit 0 = 1 while 0xde/0x8c open
constexpr uint64_t kTipUnlockCall = M(0x63f980);          // (R + kTipUnlockRoot, u32 id, u8 1): the one unlock of a tip, and of its topic
constexpr uint64_t kTipUnlockRoot = 0x108;
constexpr uint64_t kTipSeenBase = V300(0x6f5a4dull, 0x6d7df5ull);            // R + 0x6d7df5 + id * 2 bit 2 = seen
constexpr uint64_t kInfoCardOpenA = M(0xb6a55c);         // (u32 card_id): 0x25
constexpr uint64_t kInfoCardOpenB = M(0xb6a5fc);         // (u32 card_id, u32 sub): 0x39
constexpr uint64_t kInfoCardOpenC = M(0xb6a690);         // (u32 card_id): 0xca
constexpr uint64_t kInfoCardCheck = M(0xb6a8d0);         // (u8 slot) -> bit 0 = 1 while 0xc3 open
constexpr uint64_t kMaterialsDropCheck = M(0xb788c8);    // (u8 a, u8 b) -> bit 0 = 1 while widget open (0x8b)
constexpr uint64_t kBannerOpenA = M(0xb76624);           // (u32 id): 0x8c
constexpr uint64_t kBannerOpenB = M(0xb766c8);           // (u32 id): 0x8d
constexpr uint64_t kBannerCheck = M(0xb7676c);           // () -> bit 0 = 1 while 0xaa banner open (0x8e)
constexpr uint64_t kRunnerQty43 = V300(0x1670ull, 0x1658ull);              // runner + 0x1658 u32 qty result (0x43)
constexpr uint64_t kRunnerQty71 = V300(0x1690ull, 0x1678ull);              // runner + 0x1678 u32 qty result (0x71)
constexpr uint64_t kRunnerQtyCfItem = V300(0x1628ull, 0x1610ull);          // runner + 0x1610 u32 item_id, +0x1614 u32 cap, +0x1618 u32 result (0xcf)
constexpr uint64_t kRunnerVariantOut = V300(0x16dcull, 0x16c4ull);         // runner + 0x16c4..0x16dc u32s (0x4a)

// D0 native-visitor tunnel spike (2.0.1a):
constexpr uint64_t kNetReliableSend = V300(0x5a38e0, 0x53f300);
constexpr uint64_t kNetSlotSend = V300(0x5ac3b8, 0x547b18);
constexpr uint64_t kNetSessionOk = V300(0x5a29e0, 0x53e400);
constexpr uint64_t kNetTick = V300(0x5a0410, 0x53be50);
constexpr uint64_t kNetSessionAlive = V300(0x25f984, 0x24347c);
constexpr uint64_t kNetDropCheck = M(0xc6fd4);
constexpr uint64_t kNetOnlineCheck = V300(0x44f16c, 0x4073f8);
constexpr uint64_t kNetSessionError = V300(0x5980b0, 0x533a74);
constexpr uint64_t kNetMemberCount = V300(0x598860, 0x534224);
constexpr uint64_t kNetMemberConnected = V300(0x598910, 0x5342d4);
constexpr uint64_t kNetForEachMember = V300(0x598be0, 0x5345a0);
constexpr uint64_t kNetReplState1 = V300(0x340a44, 0x310e04);
constexpr uint64_t kNetJoinSyncTick = V300(0x5d59e0, 0x56f1e0);
constexpr uint64_t kNetSessionGuard63c = V300(0x6b6314, 0x63c0f4);
constexpr uint64_t kKtglSessionOk = V300(0x1cd84a8, 0x1b92208);
constexpr uint64_t kPermMaskBuild = V300(0xba740, 0xb0f60);
constexpr uint64_t kPermMaskStart = V300(0xba754, 0xb0f74);
constexpr uint64_t kPermMaskPattern = V300(0xba810, 0xb1030);
constexpr uint64_t kPermHostPattern = 0x7fffffffull;
// A visitor has every permission of a host. The one bit left out is not one: it switches the shop to a visitor's orders, which are paid here
// but put aside in the host's world instead of the bag. The shop's button, which asks for the bit, is opened by kShopVisitorMay.
constexpr uint64_t kPermVisitorPattern = 0x7f7fffffull;
// 3.0.0 has a permission above the pattern's bits, which online play in an ordinary area always clears: a photo contest may be offered and
// started here. Alone it is set, and online in a town and on the Cloud Island. Nothing else asks for it. Where the mask is done, x19 = the game state.
constexpr uint64_t kPermMaskDone = V300(0xbaa58, 0);
// The pause menu's Save & Quit and the save pages of the options. A visitor has it from the pattern, but not in the free-build town and on the
// Cloud Island, whose own pattern leaves it out online.
constexpr unsigned kPermSaveMenu = 29;
// The bit kPermVisitorPattern leaves out: a visitor's purchases are orders. The pattern of the town and the Cloud Island sets it.
constexpr unsigned kPermOrders = 23;
static_assert(!(kPermVisitorPattern >> kPermOrders & 1) && kPermVisitorPattern >> kPermSaveMenu & 1);
constexpr unsigned kPermPhotoContest = 36;
// That permission lies in the byte of the session bits (kStateSession), so a write of the session bits keeps it. 2.0.1a has none there.
constexpr uint8_t kSessionKeeps = V300(0x10, 0);
static_assert(kSessionKeeps == 0 || (kGmMaskWord + kPermPhotoContest / 8 == kStateSession && kSessionKeeps == 1u << kPermPhotoContest % 8));
constexpr uint64_t kAbilityFlagVisitorCheck = V300(0x122ae8, 0x1140e8);
constexpr uint64_t kReqQueueResetHost = V300(0x22c668, 0x214924);
constexpr uint64_t kReqQueueResetVisitor = V300(0x22c698, 0x214954);
constexpr uint64_t kDropInsertAtSlot = V300(0xaac238, 0x9cd978);
constexpr uint64_t kDropEntrySerial = V300(0xa0, 0xa0);
// Entry +: u8 the member who took the item (0xff none), u8 the item flew to that player. Both are set anew when an item appears and
// stay after its removal. kDropEventRead(mgr, net slot, &{reader, 0}): the visitor's side of the game's own ground item event; a
// removal is u8 0, u8 taker and, for a taker, u8 flew.
constexpr uint64_t kDropEntryTaker = V300(0xc7, 0xc7), kDropEntryFlew = V300(0xc8, 0xc8);
constexpr uint64_t kDropEventRead = V300(0xaadc70, 0x9cf42c);
// Manager +: u32, counts every item sent flying to a player.
constexpr uint64_t kDropFlights = V300(0x29018, 0x29018);
// The save elements of the ground items: the important list, then the normal one. kDropSetPos(entry, &pos vec4, w2 1 = as given): the only
// writer of an item's position while it moves; the item's body asks for it each step.
constexpr uint64_t kDropSave = V300(0x140de70, 0x13e09a0), kDropElemSize = 0x40;
constexpr uint64_t kDropSetPos = M(0xaa96d8);
// The two halves of a frame for the ground items (manager, s0 dt): the step gives an item its body, landing sound and glow; the post step
// puts its model where the item is and clears one that has dissolved. The post step is skipped while kGmPostSkipBit is set.
constexpr uint64_t kDropStep = V300(0xaab9e0, 0x9cd120), kDropPostStep = V300(0xaabc40, 0x9cd380);
constexpr uint8_t kGmPostSkipBit = 4;
constexpr uint64_t kBagMirrorStride = V300(0x820, 0x820);
constexpr uint64_t kBagMirrorValid = V300(0x16f4bd8, 0x1718428);
constexpr uint64_t kMemberAbilityFlags = V300(0x51, 0x51);
// A member's record: a bit per add-on part 1..kAddOnLast it owns, as the game's record builder writes them. kAddOnOwned(*(main + kAddOns), part).
constexpr uint64_t kMemberAddOns = V300(0xb1, 0xb1), kAddOns = V300(0x36e3cd8, 0x3561790), kAddOnOwned = V300(0x1243c0, 0x1154a0);
constexpr uint32_t kAddOnLast = 15;
// (the player manager): the end of the game's own online arrival. Every body goes to its member's own spot around where slot 0 stands:
// the host's on it, the others beside it.
constexpr uint64_t kLineUpPlayers = V300(0x2b6d2c, 0x28de14);
// The pause menu's open, after its test for a running session of the console's network service (w0): picks the online or offline badge.
constexpr uint64_t kMenuOnlineTest = V300(0x10d0c00, 0xfb8760);
// More of a member's record, as the online player list and the name lookups read it: the name block (UTF-8, kMemberNameBytes with its end;
// u32 language at + kMemberNameLang) and the sex, 1..3. The three callbacks handed to kNetForEachMember that only read these records, by
// their operator() (+ kCallbackRun in the callable's vtable; the callable is at + kCallbackSelf of the function object): a row of the
// player list, a name by user id, a sex by user id. Each is run as (callable, &member, &connected, &skip, &stop).
constexpr uint64_t kMemberName = V300(0x28, 0x28), kMemberNameLang = V300(0x1c, 0x1c), kMemberSex = V300(0x48, 0x48);
constexpr size_t kMemberNameBytes = 25;
constexpr uint64_t kMemberRowCallback = V300(0x11e3c64, 0x10a7184), kMemberNameCallback = V300(0x714604, 0x692244), kMemberSexCallback = V300(0x7147ec, 0x69242c);
constexpr uint64_t kCallbackSelf = 0x20, kCallbackRun = 0x30;
constexpr uint64_t kRowCallbackList = 8, kRowListCount = 8;   // the row callable -> the list it fills; u64 rows in it so far
// (member) -> u32: the 4-byte portrait icon (skin colour index, hair colour index, hair style, hat); the player list skips a player without one.
constexpr uint64_t kMemberPicture = V300(0x596f5c, 0x532920);
constexpr uint32_t kMemberPictureFirst = 0x01010101;
// () -> u32: packs that 4-byte portrait icon from save look slot 0 (kLookRecords + kLookPayload). A colour never chosen (0 in the look) becomes
// index 0, with which the list draws its default head; that head has kPictureDefaultColor for both colours.
constexpr uint64_t kMakeMemberPicture = V300(0x59d4e0, 0);
constexpr uint32_t kPictureDefaultColor = 1;
constexpr uint64_t kWriterEnd = V300(0x18d0424, 0x178a184);
constexpr uint64_t kWriterFree = V300(0x18d03d0, 0x178a130);
// The game's own message registry: a tree of {left +0, right +8, type hash +0x18, factory +0x28}, larger hashes to the right. The factory returns
// a constructed message on the game's heap; it is released through its destructor and kNetMsgFree(kNetMsgHeap, message).
constexpr uint64_t kNetMsgRegistry = V300(0x3e71bd8, 0x3ce8bd8);
constexpr uint64_t kRegistryRight = 8, kRegistryHash = 0x18, kRegistryFactory = 0x28;
constexpr uint64_t kNetMsgHeap = V300(0x3e80c78, 0x3cf7c78), kNetMsgFree = V300(0x1cc18a0, 0x1b7b600);
// Types without a binary stream reader (vt kMsgVtRead == 0) go through the game's archive visitor, kMsgVtVisit(message, archive).
constexpr uint64_t kArchiveInit = V300(0x1c2ba54, 0x1ae57b4), kArchiveSharedRelease = V300(0x1c30ed4, 0x1aeac34);
constexpr uint64_t kArchiveOutVt = V300(0x353b800, 0x33c4ed8), kArchiveOutInner = V300(0x1c32a60, 0x1aec7c0), kArchiveOutStream = V300(0x1c32a80, 0x1aec7e0);
constexpr uint64_t kArchiveInVt = V300(0x353b9b0, 0x33c5088), kArchiveInInner = V300(0x1c2ee60, 0x1ae8bc0), kArchiveInStream = V300(0x1c2ee68, 0x1ae8bc8);
constexpr uint64_t kArchiveInnerOff = 0x28, kArchiveOutStreamOff = 0x50, kArchiveInStreamOff = 0x38;
constexpr uint64_t kArchiveBufferOk = 9, kArchiveBufferBegin = 0x10, kArchiveBufferEnd = 0x18;
constexpr uint64_t kSendToHost = V300(0x2f70a0, 0x2cb584);
constexpr uint32_t kMsgHashChangeBlock = 0x22303793u;
constexpr uint32_t kMsgHashSyncPartsActivate = 0x321302e2u;
constexpr uint64_t kActivateSize = V300(0x40, 0x40);
constexpr uint64_t kActivateCell = V300(0x34, 0x34), kActivatePart = V300(0x38, 0x38), kActivateDesired = V300(0x3a, 0x3a);
constexpr uint64_t kWaterFindObject = V300(0x80c180, 0x780980), kWaterCheckObject = V300(0x80c410, 0x780c10);
constexpr uint64_t kWaterCampfireCallback = V300(0x7ee5d4, 0x7648ec);
constexpr uint32_t kMsgHashRemoveParts = 0x3491c412u;
constexpr uint64_t kTerrainPartTable = V300(0x168, 0x148), kTerrainPartTypeTable = V300(0x180, 0x160);
constexpr uint64_t kTerrainBlockTable = V300(0x160ull, 0x140ull), kTerrainSkillTable = V300(0x9c8, 0x8d8);
constexpr uint32_t kMsgHashReqResUse = 0x1aaea0f0u;
constexpr uint32_t kMsgHashReqResUseLarge = 0x0a5c53beu;
constexpr uint32_t kMsgHashRespResUse = 0x307afb2eu;
constexpr uint32_t kMsgHashRespResUseLarge = 0x015060acu;
constexpr uint32_t kMsgHashReqGimmick = 0x0a09a4afu, kMsgHashRespGimmick = 0x175b0a65u, kMsgHashRespGimmickLarge = 0x2f21f0fbu;
// Object reservations. The request names cell (packed), type u16 and seat index u8; the replies echo that block at an offset of their own.
// SyncGimmickOwnership with kGimmickOwnerTake 0 gives an object back, on the host only when the member still has it.
constexpr uint32_t kMsgHashGimmickOwner = 0x32d518ebu, kMsgHashGimmickParam = 0x0b53b78du;
constexpr uint32_t kMsgHashBreakBlock = 0x12a11216u;   // BreakBlock: the effect of a broken block or part (archive form only, fixed-size fields)
constexpr uint32_t kMsgHashOperationDirection = 0x1b6a6762u;   // EntryOperationDirection: an effect at a cell (archive form only, fixed-size fields)
constexpr uint64_t kGimmickReqBlock = 0x34, kGimmickReqMember = 0x48;
constexpr uint64_t kGimmickBlockType = 0x0c, kGimmickBlockIndex = 0x10;
constexpr uint64_t kGimmickReplyBlock = 0xb0, kGimmickReplyLargeBlock = 0x30, kGimmickReplyLargeOk = 0x44;
constexpr uint64_t kGimmickOwnerCell = 0x34, kGimmickOwnerType = 0x38, kGimmickOwnerMember = 0x9e, kGimmickOwnerIndex = 0x9f, kGimmickOwnerTake = 0xa0;
constexpr uint64_t kGimmickParamCell = 0x34, kGimmickParamMember = 0x3a, kGimmickParamValue = 0x3c;
constexpr uint32_t kMsgHashReqRoom = 0x22e55441u, kMsgHashRespRoom = 0x1ee62f9fu, kMsgHashReqCollider = 0x3a077380u, kMsgHashRespCollider = 0x23c671aau;
constexpr uint64_t kRoomReqMember = 0x34, kColliderReqMember = 0x36;
// AccessRoom_Request: u32 room, u32 the room left (kind 2 only, else 0), u8 kind. Its answer: u32 room, u8 kind, u8 others were inside, u8 granted.
constexpr uint64_t kRoomReqRoom = 0x38, kRoomReqLeft = 0x3c, kRoomReqKind = 0x40;
constexpr uint64_t kRoomRespRoom = 0x34, kRoomRespKind = 0x38, kRoomRespOthers = 0x39, kRoomRespGranted = 0x3a;
constexpr uint8_t kRoomKindEnter = 0, kRoomKindLeave = 1, kRoomKindChange = 2;
// What the game's own member departure runs for rooms and for the things one player at a time can use: (manager, member), host only.
constexpr uint64_t kRoomMemberLeave = V300(0xa310c0, 0x966c60);
constexpr uint64_t kColliderRoot = M(0x36e3e48), kColliderTable = V300(0x3429e0, 0x327760), kColliderMemberLeave = V300(0xa5e7cc, 0x993d0c);
constexpr uint32_t kMsgHashReplaceParts = 0x35ea05e4u;
constexpr uint64_t kReplacePartsMember = 0x58, kReplacePartsSize = V300(0x60, 0x60);
constexpr uint64_t kReplacePartsCell = V300(0x40, 0x40), kReplacePartsNew = V300(0x4a, 0x4a), kReplacePartsOld = V300(0x4c, 0x4c), kReplacePartsDrop = V300(0x4e, 0x4e);
constexpr uint64_t kReplacePartsFrameOffset = V300(112, 112);   // the writer's message below its frame
constexpr uint64_t kReplacePartsWater = V300(0x3c, 0x3c);   // 1: water made the change (set by the terrain edit's operation 2)
constexpr uint64_t kReplacePartsCheck = V300(0x5c, 0x5c);   // 1: the host asks again whether the hit counts
// Native Strength pickup. The response echoes the second packed word, part and signed placement argument.
constexpr uint32_t kStrengthRequest = 0x05fe4ac1u, kStrengthResponse = 0x2fd0381fu;
constexpr uint32_t kStrengthRequestSize = 0x60, kStrengthResponseSize = 0x48;
constexpr uint64_t kStrengthMode = 0x3e, kStrengthAnchor = 0x40, kStrengthEcho = 0x44, kStrengthPart = 0x4c, kStrengthMember = 0x4e, kStrengthArg = 0x5d;
constexpr uint64_t kStrengthReplyEcho = 0x34, kStrengthReplyArg = 0x3c, kStrengthReplyPart = 0x3e;
// Placement ops 3..6: packed source (the carry's own anchor) and destination. +0x40 is not written for them.
constexpr uint64_t kStrengthPlaceSource = 0x34, kStrengthPlaceDest = 0x48;
// The host's chunk-loaded query (world, chunk slot) the placement receiver runs on the source chunk.
constexpr uint64_t kChunkLoadedQuery = V300(0xe7ccc, 0xdd18c);
// Server carry ownership (2.0.1a): owner query (world, packed cell*, part) -> member or 0xff, and the native member departure
// (world, member) a genuine disconnect runs.
constexpr uint64_t kCarryOwnerQuery = V300(0x2248c0, 0x20cb80), kMemberDeparture = V300(0x2288e0, 0x210ba0);
constexpr uint64_t kStrengthReplyMode = 0x40, kStrengthReplySuccess = 0x41;
constexpr uint32_t kMsgHashReqPickParts = 0x0527a4f2u;
constexpr uint32_t kMsgHashRespPickParts = 0x10f5ba44u;
constexpr uint32_t kMsgHashNotice = 0x264d2cb8u;
constexpr uint64_t kMsgVtTypeHash = 0x00, kMsgVtDtor = 0x10, kMsgVtVisit = 0x20, kMsgVtOnRecv = 0x80, kMsgVtWrite = 0xe8, kMsgVtRead = 0xf8;
constexpr uint64_t kResUsePayloadOff = 0x38, kResUsePayloadBytes = 0x3b0, kResUseOverflowPtrOff = 0x3e8;
constexpr uint64_t kResUseKindBodyOff = 0x3b8, kResUseSeqBodyOff = 0x3ba, kResUseErrCodeBodyOff = 0x3bc;
constexpr uint64_t kResUseCellBodyOff = 0x258, kResUseItemBodyOff = 0x26c, kResUseDropPosBodyOff = 0x2a0;
constexpr uint64_t kResUseBagCountsBodyOff = 0x2ac, kResUseBarSlotBodyOff = 0x2ce;
constexpr uint64_t kResUseKindOff = 0x3f0, kResUseSeqOff = 0x3f2, kResUseErrCodeOff = 0x3f4, kResUseActorOff = 0x3f8, kResUseOkOff = 0x3fa;
constexpr uint32_t kResUsePartPickup = 0x00u, kResUsePlace = 0x01u, kResUseDropPickup = 0x1cu, kResUseBagSync = 0x1du;
constexpr uint16_t kResUseErrBagReset = 0x00f2u;
constexpr uint64_t kResUseLargeBodyOff = 0x28, kResUseLargeKindOff = 0x3e0, kResUseLargeSeqOff = 0x3e2, kResUseLargeErrCodeOff = 0x3e4;
constexpr uint64_t kResUseLargeActorOff = 0x3e8, kResUseLargeOkOff = 0x3ea;
// The three requests a closing box sends (PC box, 60 slots or pod, 20 slots): the whole bag after the edit, its counts at another place than kind 0x1d's.
constexpr uint32_t kResUsePcBox = 0x0fu, kResUseBigBox = 0x19u, kResUseBox = 0x1au;
constexpr uint64_t kResUseBoxCountsBodyOff = 0x2cf, kResUseObjectTypeBodyOff = 0x2be;
// kResUseSend(request queue, body) -> bit 0: sent; not while another request is open. It fills in the bag and, for a box, its places. The fields
// that say "none" in a box request that is about nothing else, and the state the closed object takes (0, 1 or 6; the materials drop has none
// of its own and gets 1 from us when the player confirmed).
constexpr uint64_t kResUseSend = M(0x22c6b8);
constexpr uint64_t kResUseBoxNoneBodyOff = 0x264, kResUseBoxNoPlayerBodyOff = 0x2c6, kResUseBoxNoCreatureBodyOff = 0x365, kResUseBoxStateBodyOff = 0x367;
constexpr uint16_t kResUseErrNone = 0xf0;
// The end of a visitor's talk in which things moved between the bag and the creature's storage. The host's handler of it is
// kHostTalkEnd(unused, member, record): the bag and the storage after the change must add up to the host's own, else it changes nothing.
// record = message + kResUseLargeBodyOff: the body (bag words and counts, 130 each), the kind, and at kResUseLargeBlockOff a counted block:
// u8 creatures, kTalkEndEntrySize bytes for each (the flag kTalkEndHasStore: its storage follows), then u32 item, u8 count per place.
// kBlockSet(pointer, data, length) copies bytes into such a block. The rest of an entry counts only when the member holds the creature
// (actor vtable + kActorVtHolder -> member index, 0xff nobody).
constexpr uint32_t kResUseTalkEnd = 0x0bu;
constexpr uint64_t kHostTalkEnd = M(0x2315e0), kBlockSet = V300(0x1c1daf4, 0x1ad7854);
constexpr uint64_t kResUseLargeBlockOff = 0x3d8, kTalkEndBagBodyOff = 0x124, kTalkEndCountsBodyOff = 0x32c;
constexpr uint64_t kTalkEndEntrySize = 0x50, kTalkEndEntryFlags = 0x8, kTalkEndEntryActor = 0xe, kActorVtHolder = V300(0x490, 0x468);
constexpr uint32_t kTalkEndHasStore = 0x20000;
// An event the player's own game runs ends with the same request when it gave or took items: what the player got (kTalkEndGot, 16 words and
// 16 counts) is counted against the bag after it, so the plain sum fits. At kTalkEndKind what it was: a honey flower, a daily find, ... With
// one creature its entry is in the body at kTalkEndEntry, without a block. The sender raises the runner's wait byte (runner +
// kRunnerAnswerWait) before it sends and the event ends only when an answer clears it. kTalkEndAnswer(unused, body, accepted) is what the
// visitor's receiver does with the answer: a refusal takes the bag in the body and makes the flower or find takeable again.
constexpr uint64_t kTalkEndAnswer = V300(0x242760, 0x2287a0), kRunnerAnswerWait = V300(0x2020, 0x200a);
constexpr uint64_t kTalkEndGot = 0x60, kTalkEndGotCounts = 0xa0, kTalkEndKind = 0xc4, kTalkEndEntry = 0xd4;
constexpr uint32_t kTalkEndLists = 16;
constexpr uint8_t kTalkEndFlower = 0;   // at kTalkEndKind
// A trade at a creature's stand: the bag after it (counts where a box request has them), the payment, the creature and the ware.
constexpr uint32_t kResUseStandTrade = 0x1eu;
constexpr uint64_t kResUseTradeActorBodyOff = 0x28c, kResUseTradeWareBodyOff = 0x28e;
// "Traded at this creature's stand": kCreatureTradedNotice(story scheduler, &u16 the creature). The trade screen posts it, not for a visitor.
constexpr uint64_t kCreatureTradedNotice = V300(0x148b24, 0);
constexpr uint64_t kContainerRemoveFn = V300(0x3dcf64, 0x3a5e1c);   // (.., slot tuple, wanted stack): takes matching items out of box slots
constexpr uint64_t kBagRemoveMainFn = V300(0x317698, 0x2e8994), kBagRemoveHandyFn = V300(0x317844, 0x2e8b40);
constexpr uint32_t kResUseCraft = 0x13u;                 // a visitor's workbench order: u16 recipe, u16 count in the request body
constexpr uint64_t kResUseCraftRecipeBodyOff = 0x2c2, kResUseCraftCountBodyOff = 0x2c8;
// A visitor cooks: u8 the cooking recipe, u16 the times in the body, one bit of the request's flags (kResUseWorldItemFlagsBodyOff) that
// doubles them. The dishes are the recipe record's u8 yield (table kCookTable of kTables, record +kCookYield) times that.
constexpr uint32_t kResUseCook = 0x15u, kResUseCookDouble = 1u << 24;
constexpr uint64_t kResUseCookRecipeBodyOff = 0x288, kResUseCookTimesBodyOff = 0x2c8;
constexpr uint64_t kCookTable = V300(0x380, 0), kCookYield = 10;
// The cooking screen's own step for the challenges: kChallengeCooked(challenge_mgr, dishes). Raised by the player who cooked.
constexpr uint64_t kChallengeCooked = V300(0x6be240, 0);
// A visitor opens an item ball lying in the world: up to two stacks. The host puts what belongs in a bag into the visitor's and takes the ball
// away. A ball can also hold a recipe, a set of recipes, a habitat hint or a memory piece (in a ball of type kBallOfPieces): those never enter
// a bag, and the visitor's own game records them.
constexpr uint32_t kResUseBall = 0x07u;
// A visitor paints what is at a cell: a block, a placed part, or a rug or poster. The second item word holds the paint and, above the
// item id, the colour. The host tries the bag, recolours and takes one paint; the visitor takes his with the answer.
constexpr uint32_t kResUsePaint = 0x09u, kResUsePaintColourShift = 13;
// A visitor spreads Habitat Honey: the second item word at a home, a habitat (its number, 0 none) or a building. The host brings home the
// creatures that live there and takes one honey; the visitor takes his with the answer. A no carries the game's reason (its error code).
constexpr uint32_t kResUseHoney = 0x08u;
constexpr uint64_t kResUseHoneyHabitatBodyOff = 0x25c, kResUseHoneyBuildingBodyOff = 0x260;
// A visitor pulls up a plant (a wild flower with the Rototiller). The player stays in the pulling motion (kPullUpAction) until the answer:
// kPullUpAnswer(unused, body, accepted), what the visitor's receiver does with it, plays the motion's end for a yes and a no alike.
constexpr uint32_t kResUsePullUp = 0x04u;
constexpr uint64_t kPullUpAnswer = V300(0x241620, 0x227800);
constexpr int kPullUpAction = 0x34c;
// The 3D printer: the first item word is what to print and the second the material, or the first alone the finished piece to take out. A
// full bag is a yes with a count of 0. The music player: the first item word is the disc to take out, the second with kResUseDiscIn the one
// to put in from its bag place, both together a swap. The host's receiver ends the player's reservation of the object itself. The visitor's
// own does not, and a no changes nothing there.
constexpr uint32_t kResUsePrinter = 0x02u, kResUseMusic = 0x03u, kResUseDiscIn = 1u << 14;
// Wallpaper in a larger house: the second item word is the paper, the second count the walls, floor or ceiling it goes on (a bit each), the
// place in the bag kResUseBarSlotBodyOff. The answer says with kResUsePaperTaken that the bag gave it, and names the papers that come back
// from the wall, kResUsePaperBack x u16 at kResUsePaperBackBodyOff. kWallpaperAnswer(unused, body, accepted) is the visitor's receiver.
constexpr uint32_t kResUseWallpaper = 0x06u, kResUsePaperTaken = 1u << 22, kResUsePaperBack = 6;
constexpr uint64_t kResUsePaperBackBodyOff = 0x278, kWallpaperAnswer = V300(0x241fc8, 0x228004);
// The host says yes and does nothing, and nothing in the game sends it.
constexpr uint32_t kResUseUnused = 0x23u;
// Furniture that holds an item, new in 3.0.0: one item put in or taken out, the same with a swap, an item put on a photo contest stand and
// taken back. The body names the cell, the item expected in there (kResUseItemBodyOff) and the one to put in (kResUseItem2BodyOff). The
// first two keep the object reserved for the player until the answer. kFurnitureAnswers[kind - the first](unused, body, accepted) is what the
// visitor's receiver does with it. Taking back with kResUseStandLeave also ends the stand's reservation on the host.
constexpr uint32_t kResUseFurniture = 0x24u, kResUseStandPut = 0x26u, kResUseStandTake = 0x27u, kResUseStandLeave = 1u << 27;
constexpr uint64_t kFurnitureAnswers[] = {V300(0x2450c4, 0), V300(0x24529c, 0), V300(0x2454d0, 0), V300(0x245820, 0)};
constexpr bool is_furniture(uint32_t kind) { return kFurnitureAnswers[0] && kind >= kResUseFurniture && kind <= kResUseStandTake; }
// The visitor's receiver that also has to hear of a no when no answer comes, 0 for the other kinds.
constexpr uint64_t refusal_receiver(uint32_t kind) {
    return is_furniture(kind) ? kFurnitureAnswers[kind - kResUseFurniture] : kind == kResUseWallpaper ? kWallpaperAnswer : 0;
}
constexpr uint64_t kResUseItem2BodyOff = 0x270, kResUseCountBodyOff = 0x2ca, kResUseCount2BodyOff = 0x2cc;
constexpr uint16_t kBallOfPieces = 0x14e;
// What such an item stands for, of its row in kItemTable: a recipe id; a row of kRecipeSetTable (kRecipeSetSize x u16 recipe); a row of
// kHintTable (u16 habitat, u16 creature it draws, 0 none). For a hint with a creature the game then calls kDexSetters[3](creature) and
// kHintTold(creature, habitat), which also marks the habitat as found.
constexpr uint64_t kItemRecipe = V300(0xb1e4bc, 0xa3dc2c), kItemRecipeSet = V300(0xb1e558, 0xa3dcc8), kItemHint = V300(0xb1e524, 0xa3dc94);
constexpr uint64_t kRecipeSetTable = V300(0xd60, 0xbb8), kHintTable = V300(0x658, 0x5a0), kHintTold = V300(0xb7ab88, 0xa96e28);
constexpr uint64_t kTraceInvestigate = V300(0x1d80c0, 0);
constexpr uint64_t kTraceSpawnStep = V300(0x1d7168, 0);
constexpr uint32_t kRecipeSetSize = 11, kHintCreatureMax = 0x3ff;
constexpr uint64_t kPickPartsCellOff = 0x34, kPickPartsMemberOff = 0x3a;
constexpr uint64_t kPickPartsReplyOk = 0x3a;   // the reply: +0x34 cell, +0x38 part, +0x3a u8 accepted
constexpr uint64_t kPlayerInputLockCall = V300(0x260200, 0x243ce0);
// The lock a running script puts on its player: with it the call above also hides the item bar, the ability wheel and the button hints, and
// lets them come back. They stay hidden while the UI owner holds any reason; kHudShow(*(main + kUiOwner), player, reason, 0) takes one away.
constexpr uint32_t kScriptLock = 0, kHudScriptReason = 1;
constexpr uint64_t kHudShow = V300(0x108ba50, 0), kHudHide = V300(0x115be14, 0);
// The lock of a request that waits for the host's reply (items have 8), and the text the game's refusal shows with it.
constexpr uint32_t kReplyLock = 16, kReplyRefusedText = 0xf0;
constexpr uint64_t kPlayerReqLockByte = V300(0xb7b8, 0xa988);
// Server-owned progression/history writers reachable from ResponseResourceUse outside OwnerScope (2.0.1a):
constexpr uint64_t kChallengeProgressCommit = V300(0x5b48c0, 0x54fd60);
constexpr uint64_t kItemCatalogUnlock = V300(0xa4bfe0, 0x981d20);
constexpr uint64_t kGuideUnlock = V300(0x63f640, 0x5d12e0);
constexpr uint64_t kRecipeAutoLearn = M(0x314a00);
constexpr uint64_t kItemHintTutorial = V300(0x314e80, 0x2e6420);
constexpr uint64_t kItemHintEvent = M(0x3156c0);
// Server talk-selector online-gated condition hooks (2.0.1a; sites already in main.sites):
constexpr uint64_t kTalkCond19Mid = M(0x530c10);     // op 0x19 (!IsOnline): after bl IsOnline
constexpr uint64_t kTalkCond22Entry = M(0x5312dc);   // op 0x22 (IsOnline): entry tail-call to IsOnline
constexpr uint64_t kTalkCond60Mid = M(0x535614);     // op 0x60 (!IsOnline && ...): after bl IsOnline
constexpr uint64_t kResidentCharaField = V300(0x2a4c, 0x283c);  // u32 resident chara index on resident part
constexpr uint64_t kResidentActorIdField = V300(0x2a10ull, 0x27feull); // u16 actor id on resident part

// Every online message type of the game by its type hash (vt[0]): this names types, it admits none
// (admission is world/shared/pkp_world_msg_policy's table). reply: the type the game answers it with, 0 when it has no reply.
// (RequestResourceUse can also be answered by its _Large form; world/shared/pkp_world_ledger treats both as the reply.)
struct NetMessageName {
    uint32_t type_hash;
    const char* name;
    uint32_t reply;
};
inline constexpr NetMessageName kNetMessageNames[] = {
    {0x22e55441u, "AccessRoom_Request", 0x1ee62f9fu},
    {0x1ee62f9fu, "AccessRoom_Response", 0},
    {0x0fe9e5c5u, "AddParts", 0},
    {0x2f46ffe3u, "BlockReplication", 0},
    {0x12a11216u, "BreakBlock", 0},
    {0x22303793u, "ChangeBlock", 0},
    {0x12164dcbu, "CharacterHostReplication", 0},
    {0x3e1413d4u, "CharacterOwnerReplication", 0},
    {0x3a077380u, "ColliderInterfaceOwnership_Request", 0x23c671aau},
    {0x23c671aau, "ColliderInterfaceOwnership_Response", 0},
    {0x0b6954d9u, "DamageToCharacter", 0},
    {0x3f07bfc2u, "DeleteNPC", 0},
    {0x280705adu, "Dowsing", 0},
    {0x1b6a6762u, "EntryOperationDirection", 0},
    {0x26ac0588u, "FriendInventory", 0},
    {0x27239ccau, "GameReplication", 0},
    {0x1f4b2424u, "IslandCommand", 0},
    {0x2893b02fu, "JoinSync", 0},
    {0x0baffe68u, "MinigameCommand", 0},
    {0x264d2cb8u, "Notice", 0},
    {0x22222ec4u, "PopSeaLegendChara", 0},
    {0x2757f94du, "RelicHappeningStart", 0},
    {0x3491c412u, "RemoveParts", 0},
    {0x35ea05e4u, "ReplaceParts", 0},
    {0x1f976858u, "RequestAcquaintance", 0},
    {0x3cadfa7bu, "RequestChallengeProgress", 0},
    {0x21bc1f0fu, "RequestCharacterOwnership_Request", 0x06eea045u},
    {0x06eea045u, "RequestCharacterOwnership_Response", 0},
    {0x13a557e9u, "RequestCloseSession", 0},
    {0x2791b850u, "RequestCreateNPC", 0},
    {0x30d8728fu, "RequestDropItem", 0},
    {0x0a09a4afu, "RequestGimmickOwnership_Request", 0x175b0a65u},
    {0x175b0a65u, "RequestGimmickOwnership_Response", 0},
    {0x2f21f0fbu, "RequestGimmickOwnership_Response_Large", 0},
    {0x2866a2c7u, "RequestHomeNaviPartyNPC", 0},
    {0x31014c74u, "RequestJoinSync", 0x2893b02fu},
    {0x05fe4ac1u, "RequestKairikiParts_Request", 0x2fd0381fu},
    {0x2fd0381fu, "RequestKairikiParts_Response", 0},
    {0x2bfa312bu, "RequestNPCTask_Request", 0x20ec4811u},
    {0x20ec4811u, "RequestNPCTask_Response", 0},
    {0x10008621u, "RequestNpcGathering", 0},
    {0x24d48234u, "RequestNpcPopExecutorAccess_Request", 0x0e1a74eeu},
    {0x0e1a74eeu, "RequestNpcPopExecutorAccess_Response", 0},
    {0x0fa91e5cu, "RequestPartyNPC", 0},
    {0x0527a4f2u, "RequestPickUpPlacedParts_Request", 0x10f5ba44u},
    {0x10f5ba44u, "RequestPickUpPlacedParts_Response", 0},
    {0x0db7bfa4u, "RequestRejectMember", 0x04a0827au},
    {0x31f59fe3u, "RequestRepopHomelessNpcForSearch", 0},
    {0x1aaea0f0u, "RequestResourceUse", 0x307afb2eu},
    {0x0a5c53beu, "RequestResourceUse_Large", 0x307afb2eu},
    {0x1c7a4a84u, "RequestReturnNPC", 0},
    {0x0656f887u, "RequestSessionMemberNetworkData", 0},
    {0x35398f1du, "RequestSetNPCParents", 0},
    {0x215f781cu, "RequestStamp", 0},
    {0x2c4bce2du, "RequestUpdatePhotoSlotImage", 0},
    {0x0452a5b2u, "RequestUpdatePhotoSlotInfo", 0},
    {0x3e4cc540u, "ReserveFuwanteCall_Request", 0x027ede6au},
    {0x027ede6au, "ReserveFuwanteCall_Response", 0},
    {0x04a0827au, "ResponseRejectMember", 0},
    {0x307afb2eu, "ResponseResourceUse", 0},
    {0x015060acu, "ResponseResourceUse_Large", 0},
    {0x23ac0282u, "SessionMemberNetworkData", 0},
    {0x3e91ab29u, "SkitForceComplete", 0},
    {0x31039cafu, "SkitPlay", 0},
    {0x05ffc44du, "StageMove", 0},
    {0x0be746cfu, "SurveyCommand", 0},
    {0x0d7382ebu, "SyncCharacterOwnership", 0},
    {0x08ff7071u, "SyncControlHumidity", 0},
    {0x32d518ebu, "SyncGimmickOwnership", 0},
    {0x0b53b78du, "SyncGimmickParam", 0},
    {0x192527fdu, "SyncKairikiParts", 0},
    {0x3d34246eu, "SyncNpcFirstContact_Response", 0},
    {0x321302e2u, "SyncPartsActivate", 0},
    {0x013d777eu, "SyncPickUpPlacedParts", 0},
    {0x17b571c2u, "Tram", 0},
    // Only game 3.0.0 has these.
    {0x2de9e555u, "RequestDeleteEventNPC", 0},
    {0x0c419983u, "OnTakeContestModePhoto", 0},
    {0x0a3a9dbbu, "ItemSearch_Request", 0x1b6121e1u},
    {0x1b6121e1u, "ItemSearch_Response", 0},
};
constexpr size_t kNetMessagesNewIn300 = 4;   // the last rows

// How the game itself says no to a request a player waits for: the reply type, the fields its receiver compares or uses, copied from the
// request, and the accepted byte at its value for no. The item requests are not here (their reply carries the whole request body and the bag).
struct NetRefusalField {
    uint16_t to = 0, from = 0;
    uint8_t size = 0;                 // 0: end of the list
};
struct NetRefusal {
    uint32_t request = 0, reply = 0;
    uint16_t accepted = 0;            // reply offset of the accepted byte
    NetRefusalField fields[5]{};
    uint16_t quiet_off = 0;           // request byte that says nobody waits for a reply (0: always waited for)
    bool quiet_when_set = false;      // that byte is non-zero / zero then
    uint8_t no = 0;                   // the accepted byte of a refusal
};
inline constexpr NetRefusal kNetRefusals[] = {
    {0x0527a4f2u, 0x10f5ba44u, 0x3a, {{0x34, 0x34, 4}, {0x38, 0x38, 2}}},
    {0x22e55441u, 0x1ee62f9fu, 0x3a, {{0x34, 0x38, 4}, {0x38, 0x40, 1}}},
    {0x3a077380u, 0x23c671aau, 0x3c, {{0x34, 0x34, 2}, {0x38, 0x38, 4}}, 0x3c, true},
    {0x0a09a4afu, 0x175b0a65u, 0xc4, {{0xb0, 0x34, 0x13}}},
    {0x21bc1f0fu, 0x06eea045u, 0x157, {{0x40, 0x34, 4}, {0x44, 0x38, 4}, {0x48, 0x40, 1}, {0x156, 0x3d, 1}}},
    {0x2bfa312bu, 0x20ec4811u, 0x38, {{0x34, 0x64, 4}}},
    {0x24d48234u, 0x0e1a74eeu, 0x35, {{0x34, 0x38, 1}}, 0x3a, false},
    {0x3e4cc540u, 0x027ede6au, 0x34, {}, 0x35, true},
    {0x05fe4ac1u, 0x2fd0381fu, 0x41, {{0x40, 0x3e, 1}, {0x34, 0x44, 4}, {0x3e, 0x4c, 2}, {0x3c, 0x5d, 1}}},
    // Item search: the item, and whether the PC or the player on the way asked. The result is where it was found, 0xff nowhere.
    {0x0a3a9dbbu, 0x1b6121e1u, 0x36, {{0x34, 0x36, 2}, {0x50, 0x38, 1}}, 0, false, 0xff},
};
constexpr uint64_t kItemSearchMember = 0x34;   // ItemSearch_Request: u8 the asking member; the host looks around that player
constexpr uint64_t kItemSearchItem = 0x36;     // ItemSearch_Request: u16 the item
constexpr uint32_t kMsgHashItemSearch = 0x0a3a9dbbu;
// Its answer: u16 the item, i8 the result, u16 its number (the member, or the row of a visitor who is away), the name of the latter.
constexpr uint64_t kSearchReplyItem = 0x34, kSearchReplyFound = 0x36, kSearchReplyIndex = 0x38, kSearchReplyName = 0x54, kSearchReplyLang = 0x70;
// A visitor who is away has it: as the host is told, and as a visitor is told (no owner, no name).
constexpr int kSearchFoundAway = 2, kSearchFoundAwayAsked = 3;
// Hook places, 0 on 2.0.1a, which has no search. Host: the answer (at sp) is complete. Visitor: after two calls of kCloudIsland, in the
// answer's receiver (x19 the answer) and where the text gets the name.
constexpr uint64_t kSearchAnswer = V300(0x5c25cc, 0), kSearchReplyCloud = V300(0x5c29c8, 0), kSearchNameCloud = V300(0xf93be4, 0);
// Save root +: visitors who are away (m_UserHistorySaveData), and the one of a cloud island. Two arrays of the same rows, the bag looked up
// by id in the first, the ids counted in the second: {16 bytes id, a whole bag}; between them a third the search does not read.
constexpr uint64_t kAwayBags = V300(0x6dc4d0, 0), kAwayBagsCloud = V300(0x1003a68, 0);
constexpr uint64_t kAwaySaved = 8, kAwayCount = 0xa3c8, kAwayLive = 0xa3d0, kAwayRowSize = 0x830, kAwayRowBag = 0x10;
constexpr size_t kAwayRows = 10;

// Fallen fruit and hand-picked plants, 2.0.1a. A list in the field manager: rows of kWorldItemSize, and per row a pointer to it while it
// is in use. The host raises event kGameEventWorldItem (part 0: create, 1: state) for a row; the writer makes its bytes, a visitor's reader applies
// them. Writer and reader take (list, row, stream pair {reader, writer}, pointer to the parts as bits).
constexpr uint64_t kGameEventRaise = V300(0x50ff70, 0x4b1d54);   // (event list, event, row, part)
constexpr uint8_t kGameEventWorldItem = 0x0a;
constexpr uint8_t kGameEventParty = 0x04;   // row: the member; the creatures that follow it
constexpr uint64_t kWorldItemWrite = V300(0xa0dc54, 0x9476b4), kWorldItemRead = V300(0xa0e028, 0x947a88);
constexpr uint64_t kWorldItemList = V300(0xb3bb0, 0xb5760), kWorldItemFirst = 0x8020, kWorldItemUsed = 0xa8020, kWorldItemSize = 0xa0;
constexpr uint32_t kWorldItemRows = 0x1000;
// What a creature offers at its stand (2.0.1a). Actor + kStandPart: u16 the creature's number (+8), u32 its chara, u8 at its stand, the stand's
// cell (three i16), u8 the stand is still to be told. Save root + kTrades + chara * kTradeSize: its wares, i8 how many, then {u16 ware (0 sold),
// u8 kind, on 3.0.0 also u8 a mark}; on 3.0.0 bit 0 of + kTradeMark, which its host sends before everything else. A visitor's game gets them with its host's record of the creature: kStandRead / kWaresRead(part, stream pair, changes as bits) for
// change kStandChange (all) / kWaresChange (wares only, takes the sold ones off the stand). kStandStep(part, s0 dt) tells a stand that was not
// there. The stand (class vtable kStandClass): u16 its creature, ten goods of kStandGoodSize (i16 below 0: none), i8 how many.
constexpr uint8_t kGameEventStand = 0xf0;   // ours, the game has no such event number: row the creature, one record
constexpr uint8_t kGameEventBubble = 0xf1;  // ours, the game has no such event number: row the creature, two overhead bubble layers
constexpr uint64_t kStandPart = V300(0x2f40, 0x2ce8), kStandChara = 0xc, kStandOpen = 0x1c, kStandCell = 0x1e, kStandTell = 0x28;
constexpr uint64_t kTrades = V300(0x7722a8, 0x754188), kTradeSize = 0x48, kTradeCount = 8, kTradeWares = 0xa, kTradeWareSize = 4;
constexpr uint64_t kTradeMark = V300(0x41, 0), kTradeWareSent = V300(4, 3);   // 0: this version has no such mark; bytes of a ware in the record
// The native specialty check takes a pointer to the actor id and the specialty number.
constexpr uint64_t kActorHasSpecialty = V300(0x2acc20, 0);
constexpr uint32_t kTradeSpecialty = 12;
// Why a creature that can trade does not open its stand; only read, for the log. kMaySell(&u16 actor id, room, w2, w3) -> bit 0: the game lets
// it. (0, 1, 0) is how the game asks before it picks the shop activity; its choice inside a building asks (room, 0, 2 or 3), which counts other
// wares and with a room also asks about the room. Its reasons are among these: + kStandWait f32 s of the stand part, over at 0 (w2 = 1 only); in
// kTrades' record + kTradeSoldOut u8, + kTradeCount2 u8, + kTradeStamp u32 and + kTradeStopped u8 (names likely); 6 in the state byte + kActivityHold.
// The control block (kActivityControl): + kControlJob u16 and its u8 + kControlJobMode, + kControlSkipSearch u8 no search for a room, and
// + kControlRooms 2 x u8 the rooms it found. Save root + kRoomPlan + chara * kRoomPlanSize: where it is and wants to be, + kRoomPlanRoom u32,
// + kRoomPlanKind u8 (2 or 3: in a room), + kRoomPlanWant and + kRoomPlanWant2 u8. Activity kActivityShop keeps the stand, kActivityEnter
// goes into the building first.
constexpr uint64_t kMaySell = V300(0x4b6e0, 0), kStandWait = V300(0x18, 0);
constexpr uint64_t kMaySellInside[] = {2, 3};
constexpr uint64_t kTradeSoldOut = V300(0x32, 0), kTradeCount2 = V300(0x33, 0), kTradeStamp = V300(0x34, 0), kTradeStopped = V300(0x40, 0);
constexpr uint64_t kActivityHold = V300(0xda0, 0), kControlJob = V300(0x366, 0), kControlJobMode = V300(0x36c, 0);
constexpr uint64_t kControlSkipSearch = V300(0x716, 0), kControlRooms = V300(0x717, 0);
constexpr uint64_t kRoomPlan = V300(0x7ca598, 0), kRoomPlanSize = 0x20, kRoomPlanWant = 8, kRoomPlanRoom = 0xc, kRoomPlanKind = 0x10, kRoomPlanWant2 = 0x19;
constexpr uint8_t kActivityShop = V300(0x5e, 0), kActivityEnter = V300(0x42, 0);
constexpr uint64_t kStandRead = V300(0x2d44a0, 0x2aa4a0), kWaresRead = V300(0x2d8ec0, 0x2ae940), kStandStep = V300(0x2c2df8, 0x2998e4);
constexpr uint8_t kStandChange = V300(0x1b, 0x1a), kWaresChange = 0x23;
constexpr uint64_t kStandClass = V300(0x33d7830, 0x326aba8), kStandLeaveSlot = 0x138;
constexpr uint64_t kStandOwner = V300(0x8c, 0x58), kStandGoods = V300(0x4a, 0x5a), kStandGoodSize = 6, kStandCount = V300(0x8f, 0x96);
// kWorldItemStep (list, s0 dt): the list's part of the world frame. It moves the items and frees the rows that are on their way out.
constexpr uint64_t kWorldItemStep = V300(0xa0b920, 0x9458c0);
constexpr uint64_t kWorldItemPos = 0x20, kWorldItemObject = 0x60, kWorldItemItem = 0x90, kWorldItemFlags = 0x92, kWorldItemTaker = 0x94;
constexpr uint16_t kWorldItemLeaving = 8;
// Its pick-up request, a ResourceUse. Without the list bit the row is a rug or poster (kGameEventCover).
constexpr uint32_t kResUseWorldItem = 0x05u, kResUseWorldItemInList = 1u << 5;
constexpr uint64_t kResUseWorldItemRowBodyOff = 0x264, kResUseWorldItemFlagsBodyOff = 0x274;
// What the visitor's receivers ask before they record an item as newly got. The request's flags (kResUseWorldItemFlagsBodyOff): a player
// had it before. A ground item: its net slot in the request, and the same mark in its save element (the drop out of a bag sets it).
constexpr uint32_t kResUseHadBefore = 0x10;
constexpr uint64_t kResUseDropSlotBodyOff = 0x278, kDropElemMarks = 0x30;
constexpr uint8_t kDropElemHadBefore = 1;
constexpr uint64_t kWorldItemHadBefore = V300(0xa9f9a0, 0x9c6130);   // (item id) -> bit 0: this kind of world item never counts as newly got
constexpr uint32_t kResUseFlaggedGive = 0x0cu;   // the host says by the flag above whether it counts, as for a picked up part
constexpr uint32_t kResUseHadBeforeKinds[] = {0x02, 0x03, 0x06, 0x14, 0x16, 0x17, 0x18, 0x24, 0x25, 0x26, 0x27};   // always given as had before

// The PC's shop, 2.0.1a. Its screen is entry kShopUi of the UI list. While a buy is asked of a host the screen waits (u8 + kShopUiWaiting);
// kShopAnswer(&u8 answer) ends the wait, bit 0 = bought. The game itself only waits like this on Cloud Island.
constexpr uint32_t kShopUi = 0x10f, kShopEntryMax = 0x7ff;
// The ordinary world's daily lineup. Quest 24 grants the flag when it closes. See SHOP-DAILY-1577-300.md.
constexpr uint32_t kShopDailyQuest = 24, kShopDailyFlag = 127;
constexpr uint64_t kShopDailySlots = V300(0x6cc9cc, 0x6b77bc), kShopDailyDay = V300(0x6cca80, 0x6b7870);
constexpr uint32_t kShopDailyCount = 15, kShopDailyStride = 12, kShopDailyCondition = 4;   // a slot: u16 entry, u32 + 4 its condition row
constexpr uint64_t kShopPurchases = V300(0x6c3918, 0x6ae708);
constexpr uint32_t kShopPurchaseStride = 8, kShopListedBit = 4;
constexpr uint64_t kShopUiEntry = 0xa8;                            // u16 the entry the screen is open for
constexpr uint64_t kShopUiWaiting = 0xc8, kShopAnswer = V300(0xb6f41c, 0xa8bbf0);
// The PC's "Get Items" page: what was ordered (list 0) and what was put aside (list 1), two slices of the common store. Its five buttons
// (page) each call one take function once and show the outcome: result 0 all of it, 1 a part, 2 no room, and how many pieces. The index
// counts the filled slots only. `half` takes half of the stack instead of one piece; the bag cell is where the pieces went.
constexpr uint8_t kGetItemsBox[] = {0x14, 0x1a};                   // the lists' container types
constexpr uint64_t kGetItemsFlags = V300(0x6ed4bc, 0x6cfddc);      // save root + u32: 0x10 the PC has the tile, 0x40 << list something new is in it
constexpr uint64_t kGetItemsAll = V300(0xf83100, 0xe8d6a0);        // (player, list, &result)
constexpr uint64_t kGetItemsStack = V300(0xf83380, 0xe8d920);      // (player, list, index, {result, pieces})
constexpr uint64_t kGetItemsPieces = V300(0xf835e0, 0xe8db80);     // (player, list, index, half, &bag cell, {result, pieces})
constexpr uint64_t kGetItemsButtons[] = {V300(0x1054a00, 0xf55e40), V300(0x1054760, 0xf55ba0), V300(0x10540a0, 0xf554e0),
                                         V300(0x10542a0, 0xf556e0), V300(0x10544a0, 0xf558e0)};   // in the order of proto::TakeOut
constexpr uint64_t kGetItemsState = 0xd8, kGetItemsList = 0xdc;    // page +: u32 0 while the player can choose, u32 the list
constexpr uint64_t kGetItemsDrawn = 0xa4;                          // page +: u32 how many filled slots it drew
constexpr uint64_t kShopLeft201 = V300(0xf7dba0, 0xe88320);        // (entry) -> how many are left
constexpr uint64_t kShopItemOf = V300(0x6b85d8, 0x63e3b8);         // (challenge manager, entry) -> item id
// What the shop screen itself calls after a buy: the upgrades hang on the story lines, and a hint's habitat counts as found.
constexpr uint64_t kShopBought = V300(0x11bbe0, 0x10d540);         // (event bus, entry): tells the story lines that the entry was bought
constexpr uint64_t kShopHintHabitat = V300(0xf7f6dc, 0xe89e5c);    // (entry) -> the habitat its hint is about
constexpr uint64_t kItemCategory = V300(0xba1a90, 0xabbd90);       // (item id) -> its category
constexpr uint32_t kItemCategoryHint = 0xe, kItemCategoryPiece = 0xd, kItemCategoryAnyHint = 0x10;   // any: the game picks an unknown habitat
constexpr uint64_t kShopVisitorMay = V300(0xf82e80, 0xe8d428);     // (entry or 0) -> bit 0: a visitor may use the shop. Only the PC menu's button asks, with 0
constexpr uint64_t kShopRowShown = V300(0xf7bd14, 0xe86494);       // (entry, page or 0 for any) -> bit 0: the shop's list has the entry
constexpr uint64_t kShopSoloOnly = M(0xf7cae0);       // (entry) -> bit 0: the lists leave it out while the game is online
constexpr uint64_t kItemScene = V300(0x4b6940, 0x4676c0);          // (slot, event): queues the scene a bought upgrade or building kit starts
// What a buy or a claim can change besides the bag and the money: from the stock and the challenges to the histories and the lists'
// marks. Only the server's own copy, taken before one and put back when it fails half way. Never sent, so what is no shared region (on
// 3.0.0 the photo contest lies in between) reaches nobody through it.
constexpr uint32_t kMenuRecordFrom = V300(0x6b1e10u, 0x6a54f0u), kMenuRecordTo = V300(0x75f348u, 0x741490u);
// Habitat hints, m_pokemonHistory: a row per creature, first a bit per habitat whose hint is known, then a bit per hint looked at, then flags.
constexpr uint32_t kHabitatHints = V300(0x6f627bu, 0x6d85a4u), kHabitatHintSize = 0x81, kHabitatHintRows = 0x400, kHabitatHintSeen = 0x40;
constexpr uint32_t kGeneralSeen = 9;   // in a general request entry: the state a list showed last (m_PreStateForUI)
// The PC's "looked at" marks and the furniture's "used once" marks in the save, 2.0.1a: plain values the lists store while they draw
// and the furniture stores when a player starts to use it (save root + from, every `step` bytes).
struct ListMark {
    uint32_t from, to;
    uint16_t step;
    uint8_t width;
    uint32_t bits;   // what a mark may change there
    const char* name;
    uint16_t span = 1;    // how many bytes from each step on are marks
    bool flags = false;   // every bit is a mark of its own
    uint32_t set_only = 0;   // additional marks a stale list update must never clear
};
constexpr uint32_t kChallengeFlags = V300(0x6bb01e, 0x6a7040);       // + id: the byte kChallengeFlagSet writes for its kind 0
constexpr uint32_t kChallengeAreaFlags = V300(0x6bb98c, 0x6ae381);   // + area * 2: the byte kChallengeAreaFlagSet writes for its kind 0
// What the PC's top page showed when it last told about the challenges, the host's set: + id the state it showed, and a bit per id.
constexpr uint32_t kChallengeTold = V300(0x6bb4e8, 0x6a7518), kChallengeToldWhich = V300(0x6bb8f4, 0x6a7924);
constexpr uint32_t kChallengeToldMax = 0x3ff;
constexpr uint32_t kShopGoodsFlags = V300(0x6d2ff2, 0x6b7878);       // + goods id: seven "looked at" flags of the shop's lists, the host's set
constexpr uint32_t kShopGoodsMax = 0x7ff;
constexpr uint32_t kAreaLevelShown = V300(0x6bb98b, 0x6ae380);       // + area * 2: the level the PC's top page showed last
inline constexpr ListMark kListMarks[] = {
    {kFriendOwn + 1, kFriendOwn + kFriendCount * kFriendSize, kFriendSize, 1, 0xff, "a creature's friendship level"},
    {V300(0x4b0b04, 0x4a4200), V300(0x4b0c04, 0x4a4300), 1, 1, 0xff, "a daily request"},
    {V300(0x4b0c04, 0x4a4300), V300(0x4b0d08u, 0x4a4404u), 2, 2, 0xffff, "a story request"},
    {kGeneralRequests + kGeneralRequestSize + kGeneralSeen, kGeneralRequests + kGeneralRequestCount * kGeneralRequestSize, kGeneralRequestSize, 1, 0xff,
     "a creature's request"},
    {kChallengeFlags + 1, kChallengeFlags + 1 + kChallengeMax, 1, 1, 0xff, "a challenge"},
    {kChallengeAreaFlags + 2, kChallengeAreaFlags + 2 * kChallengeAreaMax + 1, 2, 1, 3, "an area's challenges or shop"},
    {kChallengeTold + 1, kChallengeTold + 1 + kChallengeToldMax, 1, 1, 0xff, "a challenge the PC told of"},
    {kChallengeToldWhich, kChallengeToldWhich + (kChallengeToldMax + 8) / 8, 1, 1, 0xff, "which challenges the PC told of", 1, true},
    {kShopGoodsFlags + 1, kShopGoodsFlags + 1 + kShopGoodsMax, 1, 1, 0x7f, "a shop's goods"},
    {kAreaLevelShown + 2, kAreaLevelShown + 2 * (kAreaStages - 1) + 1, 2, 1, 0xff, "an area's level"},
    {kSaveAreaLevelMax + 1, kSaveAreaLevelMax + kAreaStages, 1, 1, 0xff, "an area's highest level"},
    {V300(0x6ed4b8u, 0x6cfdd8u), V300(0x6ed4bc, 0x6cfddc), 4, 4, 0x100780e0, "the menu's tiles or a machine"},
    {V300(0x6ed4bc, 0x6cfddc), V300(0x6ed4c0u, 0x6cfde0u), 4, 4, V300(0x3c1, 0x1c1), "a first-time hint or an arrived order"},
    {V300(0x6ed4d6, 0x6cfdf6), V300(0x6ef7f3, 0x6d2113), 6, 1, 0x28, "a recipe or favourite"},
    {kTipSeenBase + 2, kTipSeenBase + 2 * (kTipMax + 1) + 1, 2, 1, 2, "a tip", 1, true, V300(4u, 0u)},   // Popup B records that the tip was shown
    {kHabitatHints + kHabitatHintSize + kHabitatHintSeen, kHabitatHints + kHabitatHintRows * kHabitatHintSize, kHabitatHintSize, 1, 0xff,
     "a habitat hint", kHabitatHintSeen, true},
    {V300(0x71827d, 0x6fa5a5), V300(0x718664, 0x6fa98c), 1, 1, 0x39, "a Pokedex page"},   // m_pokemonDexReadHistory: a byte per number 1..999
    {V300(0x7187e2, 0x6fab0a), V300(0x718861, 0x6fab89), 1, 1, 2, "a photo"},
    {V300(0x718862, 0x6fab8a), V300(0x7188a1, 0x6fabc9), 1, 1, 3, "a photo frame"},
    {V300(0x7188a2, 0x6fabca), V300(0x7188b1u, 0x6fabd9u), 1, 1, 2, "a photo sticker"},
    {V300(0x75f7ba, 0x7416d2), V300(0x75f7bb, 0x7416d3), 1, 1, 0xff, "how many new creatures"},
    {kFriendOwn + kFriendSize + kFriendFlag17a, kFriendOwn + kFriendCount * kFriendSize, kFriendSize, 1, 1, "a creature"},
    {V300(0x75f539, 0x741681), V300(0x75f53a, 0x741682), 1, 1, 1, "today's stamp page"},
    {V300(0x7188b6, 0x6fabde), V300(0x718bd3, 0x6faefb), 4, 1, 0xff, "a town request"},
    {V300(0x75820b, 0x73a533), V300(0x758214, 0x73a53c), 1, 1, 1, "a shop page"},
    {V300(0x6ef7f4u, 0x6d2114u), V300(0x6ef859, 0x6d2179), 1, 1, 3, "a cooked dish"},
    {V300(0x6f5e4cu, 0x6d81f4u), V300(0x6f5e8c, 0x6d8234), 1, 1, 2, "a kind of workbench"},
    {kItemHistory + 1, kItemHistory + kItemHistoryMax, 1, 1, 4, "an item's guidance"},
    {kPieceSeen + 1, kPieceSeen + kPieceMax + 1, 1, 1, 2, "a memory piece in the item search"},
    {kRelicSeen + 1, kRelicSeen + kRelicMax + 1, 1, 1, 2, "a relic in the item search"},
    {V300(0x758fd1, 0x73b2f9), V300(0x7590fc, 0x73b424), 1, 1, 1, "a memory piece's scene"},
    {V300(0x75aba7, 0x73ce63), V300(0x75abc6, 0x73ce82), 1, 1, 0xff, "how often a scene was watched"},
    {kSaveGateHistory, kSaveGateHistory + kGateCount, 1, 1, 1, "an opened area gate"},
    {kCenterMachineWord, kCenterMachineWord + 4, 4, 4, kCenterMachineBit, "the Pokemon Center machine"},
    {static_cast<uint32_t>(kHabitatHistory + kHabitatHistorySize + 4),
     static_cast<uint32_t>(kHabitatHistory + (kHabitatMax + 1) * kHabitatHistorySize),
     static_cast<uint16_t>(kHabitatHistorySize), 4, 0xffffffffu, "a habitat's trace hint", 1, true},
};
// Shaking grass and habitats, 2.0.1a, as the game sends them to a visitor (event list and stream pair as above, part 0 only; bit 1 of the parts
// is the quiet form for a joining player). Arrivals: *(main + kArrivalManager), kArrivalRows rows. Habitats: two writers and two readers on the
// same bytes, first the placed habitat (the island root + kPlacedHabitats), then the habitat manager's own row. The placed reader comes first.
constexpr uint8_t kGameEventArrival = 0x0d, kGameEventHabitat = 0x10;
constexpr uint64_t kArrivalManager = V300(0x36e3bd8, 0x3561698), kHabitatManager = V300(0x36fb928, 0x3577d98), kPlacedHabitats = V300(0x343eb0, 0x328c30);
// The same manager's u8: the area holds the larger number of creatures (50, else 25). Chosen as an area starts. A creature counts for it while
// bit kCreatureCountsBit of the u32 at kActorOffEdgeFlags is set. kStoryFlagsEnd bit 0: the save's own reason for the larger number.
constexpr uint64_t kArrivalLargeTown = V300(0x2d52, 0);
constexpr unsigned kCreatureCountsBit = 7;
constexpr uint64_t kArrivalWrite = V300(0x1e29e0, 0x1cc5d0), kArrivalRead = V300(0x1e29e4, 0x1cc5d4);
constexpr uint64_t kPlacedHabitatWrite = V300(0xa7e8d8, 0x9b3538), kPlacedHabitatRead = V300(0xa7eb14, 0x9b3774);
constexpr uint64_t kHabitatWrite = V300(0xa23fd4, 0x959c14), kHabitatRead = V300(0xa240c0, 0x959d00);
constexpr uint32_t kArrivalRows = 20, kHabitatRows = 0x400;
constexpr uint64_t kArrivalFirst = 0x2e0, kArrivalSize = V300(0x70, 0x60), kArrivalCreature = V300(0x30, 0x24);   // u16 the creature that waits, 0: no arrival
// For the log: the row's world position (3 floats) and three byte marks its reader acts on. 0: not read on this version.
constexpr uint64_t kArrivalAt = V300(0x10, 0), kArrivalMarkA = V300(0x32, 0), kArrivalMarkB = V300(0x64, 0), kArrivalMarkC = V300(0x65, 0);
// Meeting the creature that waits there. A visitor asks (row, member, u8 1 take / 0 give back), the host's receiver gives the row to the first
// who asks: kArrivalClaim(manager, row, &u8 member, take) -> bit 0. Row + kArrivalHolder u8: who has it, 0xff nobody. Then
// kArrivalMeet(manager, row, 1, lane) queues the scene. A visitor's receiver calls it on a yes and unlocks the player whatever it returns.
constexpr uint32_t kMsgHashReqArrival = 0x24d48234u, kMsgHashRespArrival = 0x0e1a74eeu;
constexpr uint64_t kArrivalReqCell = 0x34, kArrivalReqRow = 0x38, kArrivalReqMember = 0x39, kArrivalReqTake = 0x3a;
constexpr uint64_t kArrivalClaim = V300(0x1e29e8, 0x1cc5d8), kArrivalMeet = V300(0x1e0904, 0x1ca554), kArrivalHolder = V300(0x33, 0x27);
// kArrivalSettle(manager, u16 creature): the arrival is done. The creature's home becomes the row's habitat, the row is cleared, event
// kGameEventArrival tells it. Not on a visitor; without a row it takes the home away. The end of a befriending calls it, and on Cloud Island
// the row's own step for a creature that is a friend already. kFriendOfAny(u16 creature, 0) -> bit 0: somebody befriended it.
constexpr uint64_t kArrivalSettle = V300(0x1d4240, 0), kFriendOfAny = V300(0x2f74e0, 0);
constexpr uint32_t kCreatureChara = 4;       // a creature's CharacterStatus index is its data id + this (0x2aa0f4)
constexpr uint8_t kHomeHabitat = 1;          // of kHomeKind: it lives in a habitat, kHomeHouse says which, 0 none
constexpr uint64_t kHabitatRecordCell = 8, kHabitatRecordId = 0x1c;                       // 3 x u16; u16, 1..kHabitatMax - 1
constexpr uint64_t kHabitatSeen = M(0xb7be00);   // (w0 habitat id): the other bit next to kHabitatFound's
// Daily finds, 2.0.1a: kFindRows rows in the table kColliderRoot + kColliderTable, the first nine of one kind, the rest of the other. One row
// each in the save: 3 x u16 cell, none of them 0, u16 item, u8 count. The host places and removes them and raises kGameEventFind (part 0) for a row.
constexpr uint8_t kGameEventFind = 0x14;
constexpr uint32_t kFindRows = 18, kFindFirstOfSecond = 9;
constexpr uint64_t kFindWrite = V300(0xa5e318, 0x993858), kFindRead = V300(0xa5e520, 0x993a60);
constexpr uint64_t kFindFirst = 0x30, kFindSize = 0x50;
constexpr uint64_t kFindShown = 8;   // u16 its place in the game's search for things near a player, 0: nobody can see or take it
constexpr uint64_t kFindHolder = 0xa, kFindRow = 0x18, kFindState = 0x1c, kFindLane = 0x44, kFindSecond = 0x45;
constexpr uint32_t kFindWaits = 0xb, kFindOver = 0xc;   // a visitor who took it waits for the host's event; the event came
constexpr uint64_t kFindSaveFirst = V300(0x13ff004, 0x13d3344), kFindSaveSecond = V300(0x13ff078, 0x13d33b8), kFindSaveSize = 0xc;
constexpr uint64_t kFindSaveItem = 6, kFindSaveCount = 8;
// Of a find: kFindRenew another recipe when its own is known, kFindTake gives what is in it, kFindRemove (not while this game's player takes
// it), kFindHold(find, u8 member, 1 take / 0 give back). kFindCount(second kind) counts one; kFindTell(*(main + kFindTold), second kind).
// Item-get event for an ordinary find. With no callback the event presents the reward without giving it again.
constexpr uint64_t kFindPresent = V300(0x4b11dc, 0);
constexpr uint32_t kFindNoCallback = 0xff, kFindPresentSource = 7;
constexpr uint64_t kFindRenew = V300(0xa59994, 0x98ef34), kFindTake = V300(0xa59e50, 0x98f3f0), kFindRemove = V300(0xa5a1f0, 0x98f790), kFindHold = V300(0xacc7c, 0xa42d8);
constexpr uint64_t kFindCount = V300(0xa5b744, 0x990ce4), kFindTell = V300(0x6bcca0, 0x642a80), kFindTold = M(0x36e8070);
constexpr unsigned kItemCategoryRecipe = 0xf, kItemCategoryRecipeSet = 0x15;   // of kItemCategory
constexpr uint32_t kFindTip = 0xcd;   // the player's game shows it after the first find it takes, while bit 2 at kTipSeenBase is clear
// Rugs, mats and posters, 2.0.1a: kCoverRows rows in the list kWorldItemList. The host raises kGameEventCover for a row that is made or removed
// (part 0) or gets other colours (part 1). Part 0's record: u8 is there, then u16 object, colours, place and row. One row each in the save, cleared
// with it: 3 x u16 cell, u8 turn, u16 object at +8, three u8 colours.
constexpr uint8_t kGameEventCover = 0x03;
constexpr uint32_t kCoverRows = V300(0x15c, 220);
constexpr uint64_t kCoverWrite = V300(0xa11820, 0x949ee0), kCoverRead = V300(0xa11aa0, 0x94a160);
constexpr uint64_t kCoverFirst = V300(0xc7d80, 0xc7980), kCoverSize = 0xb0, kCoverObject = 0x60, kCoverRow = 0x70;   // u16, 0 none; u32, 0 while unused
constexpr uint64_t kCoverSave = V300(0x125d4f8, 0x1231f38), kCoverSaveSize = 14, kCoverSaveTurn = 6, kCoverSaveColours = 10;
// Things inside shelves, new in 3.0.0 (no rows in 2.0.1a, where event 0x27 is another one): kShelfRows rows, also in the list kWorldItemList. The
// host raises kGameEventShelf (part 0) for a row that is made or removed. Object: u16 item, three u8 colours, u32 row, 0 while unused. The save's
// row (m_inShelfSaveData): u32 cell (x 12 bits, y 8, z 12), u32 item 12 bits and turn 2 bits, u32.
constexpr uint8_t kGameEventShelf = 0x27;
constexpr uint32_t kShelfRows = V300(0x200, 0);
constexpr uint64_t kShelfWrite = V300(0xa13b80, 0), kShelfRead = V300(0xa13d20, 0);
constexpr uint64_t kShelfFirst = 0xe4750, kShelfSize = 0xb0, kShelfItem = 0x60, kShelfColours = 0x64, kShelfRow = 0x70;
constexpr uint64_t kShelfSave = V300(0x13ff2f8, 0), kShelfSaveSize = 0xc, kShelfSaveItem = 4;
// The photo contest, new in 3.0.0 (m_contestInfo; a visitor's game keeps a mirror of its own): one record in kContestParts parts, manager at
// kFieldMgr + kContest. The host raises kGameEventContest (row 0) for a part. Its writer and reader take no row.
constexpr uint8_t kGameEventContest = 0x26;
constexpr uint32_t kContestParts = V300(3, 0);
constexpr uint64_t kContest = V300(0x467d40, 0), kContestWrite = V300(0xa87428, 0), kContestRead = V300(0xa87bb8, 0);
constexpr uint32_t kMsgHashContestPhoto = 0x0c419983u;
constexpr uint64_t kContestPhotoMember = 0x23;   // OnTakeContestModePhoto: u8 sender member index in the base header
// Displayed photos in frames: RequestUpdatePhotoSlotInfo / RequestUpdatePhotoSlotImage (both ways, sender member stamped C->S) and Host Event
// 0x1b (40 rows x 40 B at save root + kPhotoSlots + kPhotoSlotInfoOff). On a visitor the chunk pump kPhotoMgrVisitorTick runs on kFieldMgr + kPhotoMgrOff.
constexpr uint32_t kMsgHashPhotoSlotInfo = 0x0452a5b2u, kMsgHashPhotoSlotImage = 0x2c4bce2du;
constexpr uint64_t kPhotoSlotInfoMember = 0x67, kPhotoSlotImageMember = 0x59;
constexpr uint8_t kGameEventPhotoSlot = 0x1b;
constexpr uint32_t kPhotoSlotRows = V300(kPhotoSlotCount, 0u);
constexpr uint32_t kPhotoSlotInfoOff = 0x10, kPhotoSlotInfoSize = 0x28;
constexpr uint64_t kPhotoMgrOff = V300(0x462ad0, 0), kPhotoMgrVisitorTick = V300(0xa815e0, 0);
constexpr uint64_t kRenderViewPhotoLoaded = V300(0x1441c0, 0);
// Calling Drifloon (ReserveFuwanteCall): member at +0x34, release flag at +0x35; host holds reserved member at **(main + kCharaManagerRoot) + kFuwanteReservedOff (0xff free).
constexpr uint32_t kMsgHashReqFuwante = 0x3e4cc540u, kMsgHashRespFuwante = 0x027ede6au;
constexpr uint64_t kFuwanteMember = 0x34, kFuwanteReservedOff = V300(0x103108, 0);
// Guiding following creatures to a home (RequestHomeNaviPartyNPC): member at +0x34.
constexpr uint32_t kMsgHashHomeNavi = 0x2866a2c7u;
constexpr uint64_t kHomeNaviMember = 0x34;

// Handcar / tram: kTramRows slots in the manager at [kGameState + kTramGameStateOff] + kTramMgrOff. The host raises kGameEventTram for a slot.
// Tram message (0x17b571c2): sub-kinds 0 (start), 2 (board), 4 (dismount) C->S; 1 (start refused), 3 (board refused) S->C.
constexpr uint32_t kMsgHashTram = 0x17b571c2u;
constexpr uint32_t kTramSize = 0x40, kTramKindOff = 0x34, kTramCellOff = 0x38, kTramSlotOff = 0x3c, kTramSeatOff = 0x3d, kTramActorOff = 0x3e;
constexpr uint8_t kGameEventTram = 0x0e;
constexpr uint32_t kTramRows = V300(10, 0);
constexpr uint64_t kTramGameStateOff = V300(0xc0, 0), kTramMgrOff = V300(0x1760, 0);
constexpr uint64_t kTramWrite = V300(0x340fe0, 0), kTramRead = V300(0x341440, 0), kTramLeave = V300(0x341dfc, 0);
// The handcars' own frame step (manager, dt): getting on, riding, getting off. The rest is a row's size and, in it, its slot (kTramRows: free),
// the seat of the driver and the state (1 getting on .. 4 riding).
constexpr uint64_t kTramStep = V300(0x32fea0, 0);
constexpr uint64_t kTramRowSize = V300(0x510, 0), kTramRowSlotOff = V300(0x4e4, 0), kTramRowDriverOff = V300(0x4e5, 0), kTramRowStateOff = V300(0x4e7, 0);

// Timed events (kSaveCampaignHistory): the game's table kCampaignTable has kCampaignRows rows, one per event (the lookup's + 8 -> the row). The manager *(main + kCampaignManager)
// has the running ones as bits (row = bit) at + kCampaignActive. The visitor is the creature with the row's number + kCampaignChara.
// kCampaignAreaOpen(manager, area, 0, 0): events can have their visitor in this area. kCampaignCreatureHere(chara, area, &u8): it lives in no
// other area. kCampaignHidden(): the visitor stays out of sight (server_event_visitor_300.py takes "the game is online" out of its reasons).
// kCampaignCenter(room manager): the area's Pokemon Center, its vtable kCampaignCenterDone and kCampaignCenterReady ask whether it is finished.
constexpr uint32_t kCampaignRows = V300(15, 0);
constexpr uint64_t kCampaignTable = V300(0x500, 0), kCampaignManager = V300(0x36e8030, 0), kCampaignActive = 4;
constexpr uint64_t kCampaignCreature = 4, kCampaignEndHour = 28, kCampaignEndMinute = 29, kCampaignEndDay = 27, kCampaignEndMonth = 30;
constexpr uint64_t kCampaignStartDay = 35, kCampaignStartHour = 36, kCampaignStartMinute = 37, kCampaignStartMonth = 38;
constexpr uint32_t kCampaignChara = 4;
constexpr uint64_t kCampaignHistorySize = 6, kCampaignHistoryArea = 4;   // in kSaveCampaignHistory; byte 0 bit 0: the visitor was met
constexpr uint64_t kCampaignSkipCenterSearch = V300(0x2bb280, 0);
constexpr uint64_t kCampaignAreaOpen = V300(0x2fd3c0, 0), kCampaignCreatureHere = V300(0x400028, 0), kCampaignHidden = V300(0x51880, 0);
// kCampaignSpot(0, &vec4, &f32) -> bit 0: the visitor has a spot in this area, written to the vec4 with its heading. It stays hidden without one.
constexpr uint64_t kCampaignSpot = V300(0x3d7d58, 0);
// The event the Pokemon Center is decorated for: u8 at the manager + kCampaignLook, 0 none. The host chooses it and raises kGameEventCenterLook (row
// 0, one byte). The game's writer and reader of it are inside its event switches; kCenterDecorate(kFieldMgr + kWorldItemList) shows it.
constexpr uint8_t kGameEventCenterLook = 0x02;
constexpr uint32_t kCenterLookRows = V300(1, 0);
constexpr uint64_t kCampaignLook = 0, kCenterDecorate = V300(0xa0e960, 0);
// Planted seeds and crops: kPlantRows slots in PlantManager at *(kEnvironment) + kPlantMgr. The host raises kGameEventPlant (0x09)
// when a slot is planted, watered, grows, or is removed; visitors need it for Rototiller/pull-up item lookup (f_710020ab60).
constexpr uint8_t kGameEventPlant = 0x09;
constexpr uint32_t kPlantRows = V300(1024u, 0u);
constexpr uint64_t kPlantMgr = V300(0x11058, 0), kPlantWrite = V300(0x209a00, 0), kPlantRead = V300(0x209ba0, 0);
// Small states of the world the host tells its visitors by one event each (world/shared/pkp_world_state_events.cpp says whose they are). Writer
// and reader take (owner, row, stream pair, parts). The offering's writer is inside the game's event switch: one byte of the save.
constexpr uint8_t kGameEventBrightness = 0x0f, kGameEventOffering = 0x17, kGameEventHoneyItems = 0x18, kGameEventPartyTime = 0x19,
                  kGameEventCampaigns = 0x21, kGameEventHumidity = 0x22, kGameEventPolished = 0x25;
constexpr uint32_t kStateRows = V300(1, 0), kPolishedRows = V300(64, 0);
constexpr uint64_t kCampaignsWrite = V300(0x550840, 0), kCampaignsRead = V300(0x550c74, 0);
constexpr uint64_t kOfferingRead = V300(0x5e6488, 0), kSaveOffering = V300(0x75f7c3, 0);
constexpr uint64_t kHoneyItems = V300(0x343eaa, 0), kHoneyItemsWrite = V300(0xa745f0, 0), kHoneyItemsRead = V300(0xa74690, 0);
constexpr uint64_t kPartyTime = V300(0x30f5ca, 0), kPartyTimeWrite = V300(0xa46e84, 0), kPartyTimeRead = V300(0xa46ee4, 0);
constexpr uint64_t kBrightness = V300(0x30f560, 0), kBrightnessWrite = V300(0xa4664c, 0), kBrightnessRead = V300(0xa46674, 0);
constexpr uint64_t kHumidity = V300(0xac128, 0), kHumidityWrite = V300(0xa43d5c, 0), kHumidityRead = V300(0xa43dac, 0);
constexpr uint64_t kPolished = V300(0x467930, 0), kPolishedWrite = V300(0xa84604, 0), kPolishedRead = V300(0xa846b8, 0);
// The players' home, the house with the Ditto flag: its place (the writer works it out from kHomeRecord) and how comfortable it is. The list
// of the area's creatures puts the players under "No home" until the second one says otherwise. It takes no row, and from byte
// kHomeComfortShown on it names a player.
constexpr uint8_t kGameEventHome = 0x1a, kGameEventHomeComfort = 0x1e;
constexpr uint64_t kHomeEventWrite = V300(0x5e76f8, 0), kHomeEventRead = V300(0x5e65a0, 0);
constexpr uint64_t kHomeComfort = V300(0x30ef30, 0), kHomeComfortWrite = V300(0xa53680, 0), kHomeComfortRead = V300(0xa537ac, 0);
constexpr uint8_t kHomeComfortShown = 8;
constexpr uint64_t kCampaignCenter = V300(0xa0ec20, 0), kCampaignCenterDone = 160, kCampaignCenterReady = 200;

// Non-follow interactive cameras (3.0.0): room camera (mode 4) and look-around/zoom cameras (modes 5 and 6) right-stick X/Y midhook sites.
constexpr uint64_t kRoomStickX = V300(0x9acd0ull, 0ull), kRoomStickY = V300(0x9ae84ull, 0ull);
constexpr uint32_t kRoomSiteWord = 0x1e2a1000u;   // `fmov s0, #0.25` at both room camera sites
constexpr size_t kRoomPitchRate = 0xac, kRoomYawRate = 0xb0;
constexpr uint64_t kLook1StickX = V300(0x9ca54ull, 0ull), kLook1StickY = V300(0x9cb3cull, 0ull);
constexpr uint64_t kLook2StickX = V300(0x9e1c8ull, 0ull), kLook2StickY = V300(0x9e2b0ull, 0ull);

}  // namespace nxrt::games::pkp::layout
