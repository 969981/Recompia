// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: short lines on the game's own notice line, with the game's own texts. It takes no input and closes by itself. The game
// queues a line while another is up and refuses it while its HUD is not there, so a line is offered every frame until it is taken.
#pragma once
#include <cstdint>

struct Ctx;

namespace nxrt::games::pkp::world::terminal::notice {

// A line the game did not take by then is dropped, with a log line. kLineSeconds is for the server's lines.
// kPressSeconds is for the answer to a press or a swing, which means nothing later on; it also drops the repeats of a button mashed under the same line.
inline constexpr double kShowSeconds = 10.0, kLineSeconds = 30.0, kPressSeconds = 1.0;

void install(uint64_t base);
void stop();
// Any thread. `why` is for the log only.
void refused(const char* why);                          // "you can't do that right now"
void too_busy(const char* why);                         // a creature: "they seem too busy to talk right now"
void others_busy(const char* why);                      // "you can't do that right now because one or more players are busy"
void travelling(uint8_t stage, uint8_t requester);        // where everyone is going
void line(uint16_t id, const char* why);                // one of the game's system lines, sent by the server
void clear();
void game_frame(::Ctx* c, bool up);                     // game thread

}  // namespace nxrt::games::pkp::world::terminal::notice
