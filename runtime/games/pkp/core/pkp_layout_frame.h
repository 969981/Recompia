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
    {V300(0x2129e0, 0x1fbe00), StepBy::Missing, "weather effects; can change blocks, so not before that part is known"},
    {kClockTick, StepBy::Server, "clock"},
    {V300(0x1fc528, 0x1e5c48), StepBy::Server, "cells that change by themselves"},
    {V300(0x205aa0, 0x1ef1c0), StepBy::Server, "crops"},
    {V300(0x20e5e0, 0x1f7ce0), StepBy::Server, "network of placed objects"},
    {V300(0x1275e7c, 0x112f9ac), StepBy::Helper, "wait for a worker"},
    {V300(0x1275ea4, 0x112f9d4), StepBy::Helper, "signal a worker"},
    {V300(0x288bf50, 0x2745dd0), StepBy::Helper, "lock"},
    {V300(0x288bf60, 0x2745de0), StepBy::Helper, "lock"},
    {V300(0x288bfa0, 0x2745e20), StepBy::Helper, "lock"},
    {kContentsHold, StepBy::Helper, "asks whether the story holds the world"},
    {V300(0x32fba0, 0x300080), StepBy::Ours, "input parts of all bodies; ours runs the handcars and the own player's, the creatures' are the server's"},
    {kMovementMgr, StepBy::Game, "movement input"},
    {V300(0x2afed0, 0x288574), StepBy::Ours, "all bodies; ours keeps creature AI and other players' logic out"},
    {kCharacterManagerFrame, StepBy::Ours, "character manager, comfort; ours keeps only the list of who lives in which habitat"},
    {kDropStep, StepBy::Game, "ground items"},
    {V300(0x18188c, 0x16d56c), StepBy::Server, "world edits in steps"},
    {V300(0x1823f4, 0x16e0d4), StepBy::Server, "world edits in steps"},
    {V300(0x182634, 0x16e314), StepBy::Server, "world edits in steps"},
    {V300(0x5ef380, 0x588500), StepBy::Ours, "action timelines of all bodies; ours runs the own player's only"},
    {kObjectMgrTick, StepBy::Game, "placed objects"},
    {kAbilityHitboxTick, StepBy::Game, "ability hit areas"},
    {kWorldStep, StepBy::Game, "world step; its own list is below"},
    {kEnvRender, StepBy::Game, "sky and light values"},
    {V300(0xc3e20, 0xb9fe0), StepBy::Missing, "play areas; whether a visitor needs it is not known"},
    {kContentsSchedulerTick, StepBy::Server, "contents scheduler"},
    {kStoryPumpTick, StepBy::Server, "story"},
    {V300(0xc4774, 0xba774), StepBy::Missing, "closes tip windows; tips do not open in co-op"},
    {kQueueStep, StepBy::Game, "event queue, and the end of the hold after leaving a room"},
    {V300(0x4c7ee0, 0x475e40), StepBy::Ours, "event runner; ours lets the server's moments through only"},
    {kScriptArchiveTick, StepBy::Game, "script archives"},
    {V300(0x51c2c0, 0x4bbde0), StepBy::Server, "talk selector"},
    {kActionLockTick, StepBy::Game, "action locks"},
    {V300(0x54f4a8, 0x4ec434), StepBy::Server, "campaigns; the game skips it on a visitor"},
    {kHazardRespawnTick, StepBy::Game, "water and fall recovery"},
    {kHazardRespawn2Tick, StepBy::Game, "water and fall recovery, second part"},
    {V300(0x54af5c, 0x4e84bc), StepBy::Server, "roster, makes creatures"},
    {kHabitatStep, StepBy::Game, "habitats: who stands in which; a visitor leaves it before the host's part"},
    {kRoomManagerTick, StepBy::Game, "rooms"},
    {kPopulationDriver, StepBy::Server, "population; a visitor's 3 second scan inside is not known"},
    {V300(0x6a74fc, 0x62dddc), StepBy::Server, "requests"},
    {V300(0x6a7e38, 0x62e718), StepBy::Helper, "empty in this version"},
    {V300(0x6aa720, 0x631020), StepBy::Server, "challenges; the server counts a visitor's progress itself"},
    {V300(0x6c9c30, 0x64f3ac), StepBy::Server, "stamps"},
    {V300(0xc4ca8, 0xbac08), StepBy::Missing, "minigames; not open in co-op yet"},
    {V300(0xe5aa8, 0xdb0a8), StepBy::Server, "busy creatures"},
    {kFigureStageStep, StepBy::Game, "the figure or thing a screen shows"},
    {V300(0x5e9614, 0x582480), StepBy::Server, "votes"},
    {kChunkMeshStep, StepBy::Game, "terrain meshes"},
    {kStageChangeFsm, StepBy::Game, "stage change"},
    {V300(0x616558, 0x5adbb0), StepBy::Server, "autosave"},
    {V300(0xb72c0, 0), StepBy::Missing, "a change of the light in five stages; who starts it is not known"},
};

inline constexpr FrameStep kSceneSteps[] = {
    {V300(0xb4a60, 0xab960), StepBy::Missing, "scene manager; scenes come from the server"},
    {kStageBringUp, StepBy::Game, "stage bring-up"},
    {kMovementMgr, StepBy::Game, "movement input"},
    {V300(0x2afed0, 0x288574), StepBy::Ours, "all bodies, as in the normal frame"},
    {kContentsHold, StepBy::Helper, "asks whether the story holds the world"},
    {V300(0x18188c, 0x16d56c), StepBy::Server, "world edits in steps"},
    {V300(0x1823f4, 0x16e0d4), StepBy::Server, "world edits in steps"},
    {V300(0x182634, 0x16e314), StepBy::Server, "world edits in steps"},
    {kObjectMgrTick, StepBy::Game, "placed objects"},
    {kFigureStageStep, StepBy::Game, "the figure or thing a screen shows"},
};

inline constexpr FrameStep kPostSteps[] = {
    {V300(0x2b09a0, 0x288c80), StepBy::Ours, "last step of all bodies, run earlier in the frame"},
    {kDropPostStep, StepBy::Game, "ground items"},
    {V300(0x20eb9c, 0x1f829c), StepBy::Server, "applies a changed weather preset; the server's weather is applied directly"},
    {kWorldStepEnd, StepBy::Game, "end of the world step"},
    {V300(0x7f80e0, 0x76df60), StepBy::Missing, "end of the placed objects' step; may change shared state, not checked"},
    {kPartyStep, StepBy::Missing, "following; the server decides it"},
};

inline constexpr FrameStep kWorldSteps[] = {
    {kLocalPlayerCount, StepBy::Helper, "number of local players"},
    {kIsOnline, StepBy::Helper, "asks whether online"},
    {kIsVisitor, StepBy::Helper, "asks whether a visitor"},
    {kIsHost, StepBy::Helper, "asks whether the host"},
    {V300(0x4b384, 0x48564), StepBy::Helper, "getter"},
    {V300(0x2a9a00, 0x2828b4), StepBy::Helper, "getter"},
    {V300(0x305450, 0x2d8664), StepBy::Helper, "getter"},
    {V300(0x435e70, 0x3f1590), StepBy::Helper, "getter"},
    {kBlockPopInTick, StepBy::Game, "models that appear or fade"},
    {V300(0x9fbaf4, 0x937f74), StepBy::Game, "light cast by placed objects"},
    {V300(0x9ef0e0, 0x92c740), StepBy::Game, "gives back finished models"},
    {V300(0x9fa060, 0x936e60), StepBy::Game, "small models of placed objects"},
    {V300(0x589b00, 0x525b7c), StepBy::Game, "timed effects with sound"},
    {V300(0xa00980, 0x93b440), StepBy::Game, "scans around the players, one per frame"},
    {V300(0xa54b20, 0x98a0e0), StepBy::Server, "the game skips it on a visitor"},
    {V300(0xa42020, 0x977e60), StepBy::Server, "the game skips it on a visitor"},
    {V300(0xa17144, 0x94d004), StepBy::Game, "item finder; a visitor asks the host"},
    {kWorldItemStep, StepBy::Game, "fruit and hand-picked plants"},
    {V300(0xa57400, 0x98c9a0), StepBy::Game, "list entries whose time is over"},
    {V300(0xa473c4, 0x97d184), StepBy::Game, "glow of dig spots"},
    {V300(0xa529c0, 0x987f80), StepBy::Server, "the game skips it on a visitor"},
    {V300(0xa51d80, 0x987340), StepBy::Game, "markers on the ground"},
    {V300(0xa51ebc, 0x98747c), StepBy::Game, "markers on the ground"},
    {V300(0xa44f30, 0x97acf0), StepBy::Game, "dig spots; a visitor leaves it at once"},
    {V300(0xa46700, 0x97c4c0), StepBy::Server, "host's part of the dig spots"},
    {V300(0xa57d20, 0x98d2c0), StepBy::Game, "level of the surroundings of a player"},
    {V300(0xa58684, 0x98dc24), StepBy::Game, "queue of requests to placed objects"},
    {V300(0xa617e0, 0x996d20), StepBy::Game, "preview around the player for an ability"},
    {V300(0xa5c634, 0x991bcc), StepBy::Game, "daily finds; what is in one is given on the server"},
    {V300(0xa65448, 0x99a988), StepBy::Missing, "Dream Island; changes the area and the save, so the client build leaves it out"},
    {V300(0xa716a0, 0x9a6420), StepBy::Server, "the game skips it on a visitor"},
    {V300(0xa7ffa0, 0x9b4a00), StepBy::Game, "markers or name plates"},
    {V300(0xa80f80, 0x9b59e0), StepBy::Server, "host's part of the photos"},
    {V300(0xa815e0, 0x9b5fe0), StepBy::Missing, "a visitor's part of the photos; writes the save, so the client build leaves it out"},
    {V300(0xa82ae0, 0x9b75c0), StepBy::Game, "zone the player stands in"},
    {V300(0xa02e80, 0x93d940), StepBy::Game, "small models of placed objects"},
    {V300(0xa753e0, 0x9aa160), StepBy::Server, "habitat scan; the game skips it on a visitor"},
    {V300(0xa8682c, 0), StepBy::Server, "how the photo contest goes on; the game skips it on a visitor"},
    {V300(0xa869bc, 0), StepBy::Game, "bubbles of the photo contest"},
    {V300(0xa83844, 0x9b82a4), StepBy::Game, "effects and sounds of marked objects"},
    {kPartEffectsTick, StepBy::Game, "lasting effects of placed objects"},
    {V300(0x1e30fc, 0x1cccec), StepBy::Game, "sky and ambience"},
    {V300(0x1e85a0, 0x1d1ea0), StepBy::Game, "sky and ambience"},
    {V300(0x1e7d7c, 0x1d167c), StepBy::Game, "sky and ambience"},
    {V300(0x1eb788, 0x1d4fe8), StepBy::Game, "sky and ambience"},
    {V300(0x1f2420, 0x1dbbe0), StepBy::Game, "sky and ambience"},
    {V300(0x1f61e0, 0x1df900), StepBy::Game, "sky and ambience"},
    {V300(0xb4240, 0xab140), StepBy::Game, "light, closing part"},
    {V300(0xae9960, 0xa09b40), StepBy::Game, "sorts the lights"},
    {V300(0x117820, 0x1098e0), StepBy::Game, "light, closing part"},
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
    {V300(0x28e7e8, 0), StepBy::Server, "a creature of the photo contest goes home; clears its row in the save"},
    {V300(0x28e900, 0x268490), StepBy::Missing, "delayed warp"},
    {kActorFlagSync, StepBy::Game, "flags of the model"},
    {kActorModelFsm, StepBy::Game, "loads the model"},
    {kActorAttachStep, StepBy::Game, "attachments"},
    {kActorAttachNotify, StepBy::Game, "attachments"},
    {V300(0x28f9a4, 0x26944c), StepBy::Ours, "carrying and gestures; ours runs its visibility only"},
    {kActorModelPostB, StepBy::Game, "model, later part"},
    {kActorModelPostC, StepBy::Game, "model, later part"},
    {kActorModelPostD, StepBy::Game, "model, later part"},
    {V300(0x290dd0, 0x26a81c), StepBy::Missing, "mode of the body"},
    {V300(0x29141c, 0x26ae58), StepBy::Missing, "change of action"},
    {V300(0x29e534, 0x277bf4), StepBy::Missing, "choice by action and look"},
    {V300(0x29e7c8, 0x277e78), StepBy::Missing, "choice by action and look"},
    {V300(0x29e9c0, 0x277fe0), StepBy::Missing, "effects by action"},
    {kActorSubAnimA, StepBy::Game, "face"},
    {kActorSubAnimB, StepBy::Game, "face"},
    {kActorSubAnimC, StepBy::Game, "face"},
    {V300(0x5ebc80, 0x584ae0), StepBy::Missing, "end of an action"},
    {V300(0x720370, 0x69e3b0), StepBy::Missing, "reads one value"},
    {V300(0x7a3780, 0x71ef60), StepBy::Missing, "test of one table"},
};

inline constexpr FrameStep kMotionSteps[] = {
    {kActorFind, StepBy::Helper, "finds a body"},
    {V300(0x763390, 0x6e0ad0), StepBy::Helper, "asks whether the body may move"},
    {kActorAnimPre, StepBy::Game, "before the motion"},
    {kActorAnimPlay, StepBy::Game, "plays the motion"},
    {kActorAnimFace, StepBy::Game, "face"},
    {kActorAnimScale, StepBy::Game, "size"},
    {kActorAnimGroundA, StepBy::Game, "ground"},
    {kActorAnimGroundB, StepBy::Game, "ground"},
    {kActorAnimPostA, StepBy::Game, "after the motion"},
    {V300(0x298f20, 0x272680), StepBy::Missing, "the numbers a walk is chosen by, to come from the body's own game"},
    {kActorAnimPostB, StepBy::Missing, "chooses walk, run or idle by those numbers"},
    {V300(0x2935e0, 0x26d020), StepBy::Missing, "look direction for other players"},
    {V300(0x293778, 0x26d1b8), StepBy::Missing, "place told by another game; ours comes from the server's rows"},
    {kActorAnimPostE, StepBy::Game, "end of the motion"},
    {V300(0x293e48, 0x26d944), StepBy::Server, "frees a body stuck in a building; the game that owns the body does it"},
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
    {"world step", kWorldStep, V300(0x92c, 0x8e8), kWorldSteps},
    {"other bodies, first step", V300(0x28b6e0, 0x265780), V300(0x7c8, 0x7a0), kFirstSteps},
    {"other bodies, motion step", kActorMotionStep, 0x2dc, kMotionSteps},
};

// actor->vt[+kActorVtOwner](actor) -> u8 the member that owns this body, 0xff the host. actor->vt[+kActorVtMoveGate](actor) bit 0: this game does.
constexpr uint64_t kActorVtOwner = V300(0x490, 0x468);
// The lights that placed objects cast: **(main + kGotLights) + kLightCount, how many are in the list now.
constexpr uint64_t kGotLights = V300(0x35fa8c8, 0x3483e90), kLightCount = 0x8310;

}  // namespace nxrt::games::pkp::layout
