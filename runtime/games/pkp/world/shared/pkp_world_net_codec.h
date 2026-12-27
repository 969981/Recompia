// SPDX-License-Identifier: GPL-3.0-or-later
// Reads, writes and runs the game's own online messages. Every type goes through the game's message registry: its factory builds the
// object, its own reader and writer (the binary stream, or the archive visitor for the types without one) fill or empty it, its own
// receiver (vt kMsgVtOnRecv) runs it. Which types co-op admits is world/shared/pkp_world_msg_policy. Game thread only.
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "world/proto/pkp_world_proto.h"

struct Ctx;

namespace nxrt::games::pkp::world::net_codec {

// AddParts encodes a signed cell triple rather than the tunnel's packed word.
bool add_parts_cell(uint64_t msg, uint32_t* word);

// Correlate only the fields echoed by the native receiver. No carry or placement state. Pickup and cancel carry their
// anchor; placement ops 3..6 carry their source and destination instead (pkp_layout.h kStrengthPlace*).
struct StrengthPickup {
    uint32_t anchor = 0, echo = 0, dest = 0;
    uint16_t part = 0;
    uint8_t mode = 0, arg = 0;
    bool pending = false;

    bool bind(uint64_t request, uint8_t seat);
    bool matches_reply(uint64_t response) const;
};

const char* type_name(uint32_t type_hash);   // the game's own name

// Where the item request and its reply keep their fields. The large form (long drop lists, big boxes) has the same body elsewhere.
struct ItemFields {
    uint64_t body, kind, seq, error, actor, ok;
};
bool is_item_request(uint32_t type_hash);
bool is_item_reply(uint32_t type_hash);
ItemFields item_fields(uint32_t type_hash);
// The item requests that carry the whole bag after an edit: closing the bag or a box. Refusing one puts the server's bag back.
bool carries_bag(uint32_t kind);
// The host's receiver ends the player's reservation of the object named: closing a box, the 3D printer, the music player.
bool ends_reservation(uint32_t kind);
// These, a trade at a creature's stand and an event that gave or took items: the answer settles the whole bag, so a refusal carries the server's.
bool settles_bag(uint32_t kind);
// The server's bag into a request or reply body, where this kind keeps its bag.
void put_bag(uint64_t body, uint32_t kind, const std::vector<proto::BagSlot>& bag);

// What a reservation message names. Large and small replies, the request and the ownership message each keep it at their own place.
struct ObjectRef {
    uint32_t cell = 0;
    uint16_t type = 0;
    uint8_t index = 0;
};
std::optional<ObjectRef> object_of(uint32_t type_hash, uint64_t msg);

// One message object from the game's registry, on the game's heap, released through its own destructor. Empty when the type is not
// in the registry.
class Message {
public:
    Message(::Ctx* c, uint64_t base, uint32_t type_hash);
    ~Message();
    Message(const Message&) = delete;
    Message& operator=(const Message&) = delete;
    explicit operator bool() const { return ptr_ != 0; }
    uint64_t ptr() const { return ptr_; }
    // The game's own give-back of an object (SyncGimmickOwnership), for a message built as that type.
    void give_back(const ObjectRef& object, uint8_t member);
    // The game's own "this member enters that room" (AccessRoom_Request), for a message built as that type.
    void enter_room(uint32_t room, uint8_t member);
    // Runs the game's receiver on it.
    uint32_t receive();

private:
    ::Ctx* c_;
    uint64_t base_;
    uint64_t ptr_ = 0;
};

// What a reply message says: accepted or refused, empty for a type whose result this build does not read. For logs only.
std::optional<bool> reply_accepted(uint32_t type_hash, uint64_t msg);

// Calls msg->vt[0](msg) to obtain the message's native type hash (0 on unreadable pointer/vtable).
uint32_t type_hash_of(::Ctx* c, uint64_t msg);

// Writes a live native message into `out` with its own writer. False when it does not fit the tunnel.
bool serialize(::Ctx* c, uint64_t base, uint64_t msg, std::vector<uint8_t>* out, std::string* why = nullptr);

// Fills `msg` from `payload` with its own reader. Lengths the native readers do not bound are checked against the payload first.
bool deserialize(::Ctx* c, uint64_t base, uint32_t type_hash, uint64_t msg, const std::vector<uint8_t>& payload, std::string* why = nullptr);

// Like deserialize, without the native reader's own verdict on whether what it read stands in this world.
bool read_fields(::Ctx* c, uint64_t base, uint32_t type_hash, uint64_t msg, const std::vector<uint8_t>& payload, std::string* why = nullptr);

// Builds the message, reads it, runs `before_recv` (sender stamping, co-op checks), then the game's receiver, then `after_recv`.
// `instead` names the result of another function of the game that did the message's work; without a value the receiver runs.
bool dispatch(::Ctx* c, uint64_t base, uint32_t type_hash, const std::vector<uint8_t>& payload,
              const std::function<bool(uint64_t msg, std::string* why)>& before_recv,
              uint32_t* recv_result = nullptr, std::string* why = nullptr,
              const std::function<void(uint64_t msg, uint32_t result)>& after_recv = nullptr,
              const std::function<std::optional<uint32_t>(uint64_t msg)>& instead = nullptr);

// The registry builds this type, it names itself with this hash, and an empty message written, read and written again gives the same
// bytes. Run once per admitted type before the first message (both ends).
bool check_type(::Ctx* c, uint64_t base, uint32_t type_hash, std::string* why);

// Builds a serialized native negative (ok = 0) item reply matching a refused item request (small or large form) payload,
// preserving its 0x3b0-byte body, kind, request sequence, and server-stamped visitor actor ID.
// For the kinds that carry the bag, when `authoritative_bag` has 130 slots it replaces the body's bag slots (all but a
// closing box also get error code 0xf2) so the visitor's native response handler converges immediately to the server's bag. *out_box_cell: the
// object whose box the request closes, 0 for any other kind.
bool make_negative_res_use(::Ctx* c, uint64_t base, uint32_t req_type, uint8_t slot, const std::vector<uint8_t>& req_payload,
                           uint16_t* out_req_seq, std::vector<uint8_t>* out_resp_payload, std::string* why = nullptr,
                           const std::vector<proto::BagSlot>* authoritative_bag = nullptr, uint32_t* out_box_cell = nullptr);

}  // namespace nxrt::games::pkp::world::net_codec
