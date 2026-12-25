// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::server::executor {

struct PromptOut {
    int slot = -1;
    proto::Prompt prompt;
};

struct CueOut {
    int slot = -1;   // -1 = broadcast to all connected players
    proto::Cue cue;
};

void install(HookSet& hooks, uint64_t base);
void start(uint64_t base);
void stop();
void on_leave(int slot);

const char* on_raw_input(int slot, proto::RawInput in);
uint64_t bind_abilities(int slot, uint32_t session, uint32_t snapshot, const std::string& uuid);

// Game thread (30 Hz): resolves Prompts on ray changes and executes queued RawInput commands inside ActingScope.
void game_frame(::Ctx* c, bool stage_up);

std::vector<PromptOut> take_prompts();
std::vector<CueOut> take_cues();
// Any thread: a cue for the player in `slot`, -1 for everyone here.
void cue(int slot, proto::Cue c);

}  // namespace nxrt::games::pkp::world::server::executor
