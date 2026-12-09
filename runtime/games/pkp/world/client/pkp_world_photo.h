// SPDX-License-Identifier: GPL-3.0-or-later
// World client: photo histories and island photo slots (H15, kind 30).
// - Album (SCSHDAT.BIN, R+0x1718bb0): kept local via fsapi::set_save_image_provider keep list
//   in world/pkp_world.cpp (each player owns their personal album and 3D printer references).
// - Photo histories (R+0x6fab09..0x6fabd9): hooks kHistoryReport (0x1136580) for kind 4 (photo
//   subject), sends Photo::TookSubject, and tracks in-flight seq with a deadline so the drift
//   guard does not count client photo-history writes as contested.
// - Island photo slots (R+0x1232b40, 40 slots x 0x6400 B): hooks kPhotoSlotWrite (0x610d14) to
//   send Photo::PlaceSlot with the image bytes, and applies PlaceSlot broadcasts from the server.
#pragma once
#include <cstdint>
#include <vector>

#include "core/pkp_hook_set.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::client::photo {

inline constexpr double kInFlightDeadlineS = 10.0;

void install(HookSet& hooks, uint64_t base);
void remove();
// Main thread: outbound Photo messages queued by the game thread.
std::vector<proto::Photo> take_out();
// Main thread: server broadcast of a placed island photo slot.
void on_photo(proto::Photo p);
// Main thread: clear in-flight photo-history tags when a FieldDelta touches 0x6fab09..0x6fabd9.
void on_field_delta(const proto::FieldDelta& d);
// Game thread: apply incoming PlaceSlot broadcasts and expire timed-out in-flight tags.
void game_frame(bool stage_up, double now_s);
// Game thread (for client/pkp_world_drift.*): true if `save_off` is in photo histories while
// a Photo::TookSubject intent is in flight.
bool in_flight(uint32_t save_off, uint32_t* out_seq);

}  // namespace nxrt::games::pkp::world::client::photo
