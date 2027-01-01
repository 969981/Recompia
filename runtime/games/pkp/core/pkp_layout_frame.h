// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: the steps of the game's own frame, and who runs each on the co-op client. The client's frame (world/terminal/pkp_terminal_frame)
// stands in for these functions, so a step that is not run is not run at all. pkp_terminal_frame_steps compares this list with the game's
// code at start-up. A change to what the client runs changes the list in the same commit. Offsets in main; 2.0.1a only. A function that has a
// name in pkp_layout.h is listed by that name; the others are declared here only.
#pragma once
#include <cstdint>
#include <span>

#include "core/pkp_layout.h"

namespace nxrt::games::pkp::layout {

enum class StepBy : uint8_t {
    Game,      // the client calls the game's function
    Ours,      // the client runs a version of its own, or a part of it
    Server,    // left out: the server owns it, or the game itself skips it on a visitor
    Missing,   // left out, and it is the player's side or not known whose it is
    Helper,    // a question, a lock or a getter, no step
};

struct FrameStep {
    uint32_t fn;
    StepBy by;
    const char* what;
};

struct FramePart {
    const char* name;
    uint32_t fn, size;   // the function that calls the steps
    std::span<const FrameStep> steps;
};

inline constexpr FrameStep kNormalSteps[] = {
    {kStageBringUp, StepBy::Game, "stage bring-up"},
    {kWindAndShader, StepBy::Game, "wind and shader time"},
    {kWorldDirtyReset, StepBy::Game, "world changed-marks"},
    {kWeatherTick, StepBy::Server, "rolls the weather"},
    {kWeatherEffects, StepBy::Server, "rain on the ground and the rock; the server runs it around every player"},
    {kClockTick, StepBy::Server, "clock"},
    {0x1fc528, StepBy::Server, "cells that change by themselves"},
    {0x205aa0, StepBy::Server, "crops"},
    {0x20e5e0, StepBy::Server, "network of placed objects"},
    {0x1275e7c, StepBy::Helper, "wait for a worker"},
    {0x1275ea4, StepBy::Helper, "signal a worker"},
    {0x288bf50, StepBy::Helper, "lock"},
    {0x288bf60, StepBy::Helper, "lock"},
    {0x288bfa0, StepBy::Helper, "lock"},
    {kContentsHold, StepBy::Helper, "asks whether the story holds the world"},
    {0x32fba0, StepBy::Ours, "input parts of all bodies; ours runs the handcars and the own player's, the creatures' are the server's"},
    {kMovementMgr, StepBy::Game, "movement input"},
    {0x2afed0, StepBy::Ours, "all bodies; ours keeps creature AI and other players' logic out"},
    {kCharacterManagerFrame, StepBy::Ours, "character manager, comfort; ours keeps only the list of who lives in which habitat"},
    {kDropStep, StepBy::Game, "ground items"},
    {0x18188c, StepBy::Server, "world edits in steps"},
    {0x1823f4, StepBy::Server, "world edits in steps"},
    {0x182634, StepBy::Server, "world edits in steps"},
    {0x5ef380, StepBy::Ours, "action timelines of all bodies; ours runs the own player's only"},
    {kObjectMgrTick, StepBy::Game, "placed objects"},
    {kAbilityHitboxTick, StepBy::Game, "ability hit areas"},
    {kWorldStep, StepBy::Game, "world step; its own list is below"},
    {kEnvRender, StepBy::Game, "sky and light values"},
    {0xc3e20, StepBy::Missing, "play areas; whether a visitor needs it is not known"},
    {kContentsSchedulerTick, StepBy::Server, "contents scheduler"},
    {kStoryPumpTick, StepBy::Server, "story"},
    {0xc4774, StepBy::Missing, "closes tip windows; tips do not open in co-op"},
    {kQueueStep, StepBy::Game, "event queue, and the end of the hold after leaving a room"},
    {0x4c7ee0, StepBy::Ours, "event runner; ours lets the server's moments through only"},
    {kScriptArchiveTick, StepBy::Game, "script archives"},
    {0x51c2c0, StepBy::Server, "talk selector"},
    {kActionLockTick, StepBy::Game, "action locks"},
    {0x54f4a8, StepBy::Server, "campaigns; the game skips it on a visitor"},
    {kHazardRespawnTick, StepBy::Game, "water and fall recovery"},
    {kHazardRespawn2Tick, StepBy::Game, "water and fall recovery, second part"},
    {0x54af5c, StepBy::Server, "roster, makes creatures"},
    {kHabitatStep, StepBy::Game, "habitats: who stands in which; a visitor leaves it before the host's part"},
    {kRoomManagerTick, StepBy::Game, "rooms"},
    {kPopulationDriver, StepBy::Server, "population; a visitor's 3 second scan inside is not known"},
    {0x6a74fc, StepBy::Server, "requests"},
    {0x6a7e38, StepBy::Helper, "empty in this version"},
    {0x6aa720, StepBy::Server, "challenges; the server counts a visitor's progress itself"},
    {0x6c9c30, StepBy::Server, "stamps"},
    {0xc4ca8, StepBy::Missing, "minigames; not open in co-op yet"},
    {0xe5aa8, StepBy::Server, "busy creatures"},
    {kFigureStageStep, StepBy::Game, "the figure or thing a screen shows"},
    {0x5e9614, StepBy::Server, "votes"},
    {kChunkMeshStep, StepBy::Game, "terrain meshes"},
    {kStageChangeFsm, StepBy::Game, "stage change"},
    {0x616558, StepBy::Server, "autosave"},
    {0xb72c0, StepBy::Missing, "a change of the light in five stages; who starts it is not known"},
};

inline constexpr FrameStep kSceneSteps[] = {
    {0xb4a60, StepBy::Missing, "scene manager; scenes come from the server"},
    {kStageBringUp, StepBy::Game, "stage bring-up"},
    {kMovementMgr, StepBy::Game, "movement input"},
    {0x2afed0, StepBy::Ours, "all bodies, as in the normal frame"},
    {kContentsHold, StepBy::Helper, "asks whether the story holds the world"},
    {0x18188c, StepBy::Server, "world edits in steps"},
    {0x1823f4, StepBy::Server, "world edits in steps"},
    {0x182634, StepBy::Server, "world edits in steps"},
    {kObjectMgrTick, StepBy::Game, "placed objects"},
    {kFigureStageStep, StepBy::Game, "the figure or thing a screen shows"},
};

inline constexpr FrameStep kPostSteps[] = {
    {0x2b09a0, StepBy::Ours, "last step of all bodies, run earlier in the frame"},
    {kDropPostStep, StepBy::Game, "ground items"},
    {0x20eb9c, StepBy::Server, "applies a changed weather preset; the server's weather is applied directly"},
    {kWorldStepEnd, StepBy::Game, "end of the world step"},
    {0x7f80e0, StepBy::Missing, "end of the placed objects' step; may change shared state, not checked"},
    {kPartyStep, StepBy::Missing, "following; the server decides it"},
};

inline constexpr FrameStep kWorldSteps[] = {
    {kLocalPlayerCount, StepBy::Helper, "number of local players"},
    {kIsOnline, StepBy::Helper, "asks whether online"},
    {kIsVisitor, StepBy::Helper, "asks whether a visitor"},
    {kIsHost, StepBy::Helper, "asks whether the host"},
    {0x4b384, StepBy::Helper, "getter"},
    {0x2a9a00, StepBy::Helper, "getter"},
    {0x305450, StepBy::Helper, "getter"},
    {0x435e70, StepBy::Helper, "getter"},
    {kBlockPopInTick, StepBy::Game, "models that appear or fade"},
    {0x9fbaf4, StepBy::Game, "light cast by placed objects"},
    {0x9ef0e0, StepBy::Game, "gives back finished models"},
    {0x9fa060, StepBy::Game, "small models of placed objects"},
    {0x589b00, StepBy::Game, "timed effects with sound"},
    {0xa00980, StepBy::Game, "scans around the players, one per frame"},
    {0xa54b20, StepBy::Server, "the game skips it on a visitor"},
    {0xa42020, StepBy::Server, "the game skips it on a visitor"},
    {0xa17144, StepBy::Game, "item finder; a visitor asks the host"},
    {kWorldItemStep, StepBy::Game, "fruit and hand-picked plants"},
    {0xa57400, StepBy::Game, "list entries whose time is over"},
    {0xa473c4, StepBy::Game, "glow of dig spots"},
    {0xa529c0, StepBy::Server, "the game skips it on a visitor"},
    {0xa51d80, StepBy::Game, "markers on the ground"},
    {0xa51ebc, StepBy::Game, "markers on the ground"},
    {0xa44f30, StepBy::Game, "dig spots; a visitor leaves it at once"},
    {0xa46700, StepBy::Server, "host's part of the dig spots"},
    {0xa57d20, StepBy::Game, "level of the surroundings of a player"},
    {0xa58684, StepBy::Game, "queue of requests to placed objects"},
    {0xa617e0, StepBy::Game, "preview around the player for an ability"},
    {0xa5c634, StepBy::Game, "daily finds; what is in one is given on the server"},
    {kDreamFrameStep, StepBy::Game, "Dream Island; only while the island is built and entered, the trips are the server's"},
    {0xa716a0, StepBy::Server, "the game skips it on a visitor"},
    {0xa7ffa0, StepBy::Game, "markers or name plates"},
    {0xa80f80, StepBy::Server, "host's part of the photos"},
    {0xa815e0, StepBy::Missing, "a visitor's part of the photos; writes the save, so the client build leaves it out"},
    {0xa82ae0, StepBy::Game, "zone the player stands in"},
    {0xa02e80, StepBy::Game, "small models of placed objects"},
    {0xa753e0, StepBy::Server, "habitat scan; the game skips it on a visitor"},
    {0xa8682c, StepBy::Server, "how the photo contest goes on; the game skips it on a visitor"},
    {0xa869bc, StepBy::Game, "bubbles of the photo contest"},
    {0xa83844, StepBy::Game, "effects and sounds of marked objects"},
    {kPartEffectsTick, StepBy::Game, "lasting effects of placed objects"},
    {0x1e30fc, StepBy::Game, "sky and ambience"},
    {0x1e85a0, StepBy::Game, "sky and ambience"},
    {0x1e7d7c, StepBy::Game, "sky and ambience"},
    {0x1eb788, StepBy::Game, "sky and ambience"},
    {0x1f2420, StepBy::Game, "sky and ambience"},
    {0x1f61e0, StepBy::Game, "sky and ambience"},
    {0xb4240, StepBy::Game, "light, closing part"},
    {0xae9960, StepBy::Game, "sorts the lights"},
    {0x117820, StepBy::Game, "light, closing part"},
};

inline constexpr FrameStep kFirstSteps[] = {
    {kLocalPlayerCount, StepBy::Helper, "number of attachments"},
    {kIsOnline, StepBy::Helper, "asks whether online"},
    {kActorFind, StepBy::Helper, "finds a body"},
    {kActorDitherQuery, StepBy::Game, "hidden behind something"},
    {kActorRenderSubmit, StepBy::Game, "hands the model to the renderer"},
    {kActorFadeSet, StepBy::Ours, "fades; the fade-in of an arriving player is left out"},
    {kActorPreStepA, StepBy::Game, "look, first part"},
    {kActorPreStepB, StepBy::Game, "look, second part"},
    {kActorSubVisA, StepBy::Game, "visibility"},
    {kActorSubVisB, StepBy::Game, "visibility"},
    {kActorXformStep, StepBy::Game, "place of the model"},
    {kActorVisStep, StepBy::Game, "look, third part"},
    {kActorWornStep, StepBy::Game, "accessories a creature wears"},
    {0x28e7e8, StepBy::Server, "a creature of the photo contest goes home; clears its row in the save"},
    {0x28e900, StepBy::Missing, "delayed warp"},
    {kActorFlagSync, StepBy::Game, "flags of the model"},
    {kActorModelFsm, StepBy::Game, "loads the model"},
    {kActorAttachStep, StepBy::Game, "attachments"},
    {kActorAttachNotify, StepBy::Game, "attachments"},
    {0x28f9a4, StepBy::Ours, "carrying and gestures; ours runs its visibility only"},
    {kActorModelPostB, StepBy::Game, "model, later part"},
    {kActorModelPostC, StepBy::Game, "model, later part"},
    {kActorModelPostD, StepBy::Game, "model, later part"},
    {0x290dd0, StepBy::Missing, "mode of the body"},
    {0x29141c, StepBy::Missing, "change of action"},
    {0x29e534, StepBy::Missing, "choice by action and look"},
    {0x29e7c8, StepBy::Missing, "choice by action and look"},
    {0x29e9c0, StepBy::Missing, "effects by action"},
    {kActorSubAnimA, StepBy::Game, "face"},
    {kActorSubAnimB, StepBy::Game, "face"},
    {kActorSubAnimC, StepBy::Game, "face"},
    {0x5ebc80, StepBy::Missing, "end of an action"},
    {0x720370, StepBy::Missing, "reads one value"},
    {0x7a3780, StepBy::Missing, "test of one table"},
};

inline constexpr FrameStep kMotionSteps[] = {
    {kActorFind, StepBy::Helper, "finds a body"},
    {0x763390, StepBy::Helper, "asks whether the body may move"},
    {kActorAnimPre, StepBy::Game, "before the motion"},
    {kActorAnimPlay, StepBy::Game, "plays the motion"},
    {kActorAnimFace, StepBy::Game, "face"},
    {kActorAnimScale, StepBy::Game, "size"},
    {kActorAnimGroundA, StepBy::Game, "ground"},
    {kActorAnimGroundB, StepBy::Game, "ground"},
    {kActorAnimPostA, StepBy::Game, "after the motion"},
    {0x298f20, StepBy::Missing, "the numbers a walk is chosen by, to come from the body's own game"},
    {kActorAnimPostB, StepBy::Missing, "chooses walk, run or idle by those numbers"},
    {0x2935e0, StepBy::Missing, "look direction for other players"},
    {0x293778, StepBy::Missing, "place told by another game; ours comes from the server's rows"},
    {kActorAnimPostE, StepBy::Game, "end of the motion"},
    {0x293e48, StepBy::Server, "frees a body stuck in a building; the game that owns the body does it"},
};

// 3.0.0: the motion step in its two parts, the body manager's own calls of them, and the jobs that run the creatures' update between them.
inline constexpr FrameStep kMotionFirstSteps[] = {
    {kActorFind, StepBy::Helper, "finds a body"},
    {kActorAnimPre, StepBy::Game, "before the motion"},
    {kActorAnimPlay, StepBy::Game, "plays the motion"},
    {kActorAnimFace, StepBy::Game, "face"},
    {kActorAnimScale, StepBy::Game, "size"},
    {kActorAnimGroundA, StepBy::Game, "ground"},
    {kActorAnimGroundB, StepBy::Game, "ground"},
};
inline constexpr FrameStep kMotionEndSteps[] = {
    {0x763390, StepBy::Helper, "asks whether the body may move"},
    {kActorAnimPostA, StepBy::Game, "after the motion"},
    {0x298f20, StepBy::Missing, "the numbers a walk is chosen by, to come from the body's own game"},
    {kActorAnimPostB, StepBy::Missing, "chooses walk, run or idle by those numbers"},
    {0x2935e0, StepBy::Missing, "look direction for other players"},
    {0x293778, StepBy::Missing, "place told by another game; ours comes from the server's rows"},
    {kActorAnimPostE, StepBy::Game, "end of the motion"},
    {0x293e48, StepBy::Server, "frees a body stuck in a building; the game that owns the body does it"},
};
inline constexpr FrameStep kBodyLoopSteps[] = {
    {kActorMotionStep, StepBy::Game, "motion step, first part"},
    {kActorMotionStepEnd, StepBy::Game, "motion step, last part"},
};
inline constexpr FrameStep kCreatureJobSteps[] = {
    {kActorMotionStep, StepBy::Ours, "motion step, first part"},
    {kResidentUpdate, StepBy::Server, "the creature's own update, first part"},
    {kResidentUpdateMid, StepBy::Server, "the creature's own update, second part"},
    {kResidentUpdateEnd, StepBy::Server, "the creature's own update, last part"},
    {kActorMotionStepEnd, StepBy::Ours, "motion step, last part"},
};
inline constexpr FramePart kSplitFrameParts[] = {
    {"other bodies, motion step, first part", kActorMotionStep, 0x1dc, kMotionFirstSteps},
    {"other bodies, motion step, last part", kActorMotionStepEnd, 0x108, kMotionEndSteps},
    {"own body in the body manager", kBodyLoop, 0x30, kBodyLoopSteps},
    {"creature jobs", 0x2bdb9c, 0x9c, kCreatureJobSteps},
};

// The last two hold for every body but the own player's, which runs both of the game's own.
inline constexpr FramePart kFrameParts[] = {
    {"normal frame", kFrameInWorld, 0x9c0, kNormalSteps},
    {"scene frame", kFrameAltArm, 0x280, kSceneSteps},
    {"post-frame", kGmPostFrame, 0x110, kPostSteps},
    {"world step", kWorldStep, 0x92c, kWorldSteps},
    {"other bodies, first step", 0x28b6e0, 0x7c8, kFirstSteps},
    {"other bodies, motion step", kActorMotionStep, 0x2dc, kMotionSteps},
};

// actor->vt[+kActorVtOwner](actor) -> u8 the member that owns this body, 0xff the host. actor->vt[+kActorVtMoveGate](actor) bit 0: this game does.
constexpr uint64_t kActorVtOwner = 0x490;
// The lights that placed objects cast: **(main + kGotLights) + kLightCount, how many are in the list now.
constexpr uint64_t kGotLights = 0x35fa8c8, kLightCount = 0x8310;

}  // namespace nxrt::games::pkp::layout
