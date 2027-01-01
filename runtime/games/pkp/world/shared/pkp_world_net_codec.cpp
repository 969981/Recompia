// SPDX-License-Identifier: GPL-3.0-or-later
// The game's own message codec and receivers (pkp_world_net_codec.h).
#include "world/shared/pkp_world_net_codec.h"

#include <cstring>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_ledger.h"

namespace nxrt::games::pkp::world::net_codec {
namespace {

namespace L = layout;

constexpr uint64_t kStack = 0x200;   // room below the game's frame for a call made from here
constexpr int kRegistryDepth = 64;

// The registry's factory for the type, 0 when the game has no such type.
uint64_t factory_of(uint64_t base, uint32_t type_hash) {
    uint64_t node = base && L::kNetMsgRegistry ? guest::deref(base + L::kNetMsgRegistry) : 0;
    for (int depth = 0; node && depth < kRegistryDepth && guest::ok(node, L::kRegistryFactory + 8); ++depth) {
        const uint32_t hash = guest::rd<uint32_t>(node + L::kRegistryHash);
        if (hash == type_hash) return guest::rd<uint64_t>(node + L::kRegistryFactory);
        node = guest::rd<uint64_t>(node + (hash > type_hash ? 0 : L::kRegistryRight));
    }
    return 0;
}

uint64_t slot(uint64_t msg, uint64_t offset) {
    const uint64_t vt = guest::deref(msg);
    return vt ? guest::deref(vt + offset) : 0;
}

uint64_t at(const void* p) { return reinterpret_cast<uint64_t>(p); }

bool fail(std::string* why, const char* reason) {
    if (why) *why = reason;
    return false;
}

struct alignas(16) Stream { uint8_t bytes[L::kWriterBytes]{}; };
struct alignas(16) Archive { uint8_t bytes[0x80]{}; };

// The archive visitor's integers: the top three bits of the first byte are the count of further bytes (7 means 8).
bool skip_int(const std::vector<uint8_t>& p, size_t* pos) {
    if (*pos >= p.size()) return false;
    const unsigned more = p[*pos] >> 5;
    *pos += 1 + (more == 7 ? 8 : more);
    return *pos <= p.size();
}

// The large forms carry one block whose length the native archive reader trusts. It must end inside the payload.
bool block_fits(uint32_t type_hash, const std::vector<uint8_t>& p) {
    const bool item = type_hash == L::kMsgHashReqResUseLarge || type_hash == L::kMsgHashRespResUseLarge;
    if (!item && type_hash != L::kMsgHashRespGimmickLarge && type_hash != L::kMsgHashPhotoSlotImage) return true;
    size_t pos = 0;
    if (!skip_int(p, &pos)) return false;
    if (item) pos += L::kResUsePayloadBytes;
    uint64_t length = 0;
    for (unsigned shift = 0; shift < 35; shift += 7) {
        if (pos >= p.size()) return false;
        const uint8_t b = p[pos++];
        length |= uint64_t{b & 0x7fu} << shift;
        if (!(b & 0x80)) return length <= p.size() - pos;
    }
    return false;
}

// The game sends most messages twice: a short binary copy and the full archive copy. Two say less in the short one. The grant of an object:
// a box's contents are in the archive copy alone, and without them the visitor's game empties its own copy of the box. The request to meet a
// new creature: the habitat's cell is missing, and the host refuses without it.
bool binary_form(uint64_t msg, uint32_t type_hash) {
    return type_hash != L::kMsgHashRespGimmick && type_hash != L::kMsgHashReqArrival && slot(msg, L::kMsgVtRead);
}

// Archive types whose fields all have a fixed size, or whose length is checked above. The grant's list of slots comes from the server only.
bool archive_readable(uint32_t type_hash) {
    return type_hash == L::kMsgHashOperationDirection || type_hash == L::kMsgHashBreakBlock || type_hash == L::kCharacterHit ||
           type_hash == L::kMsgHashRespGimmick ||
           type_hash == L::kMsgHashReqResUseLarge || type_hash == L::kMsgHashRespResUseLarge || type_hash == L::kMsgHashRespGimmickLarge ||
           type_hash == L::kMsgHashReqArrival || type_hash == L::kMsgHashPhotoSlotImage || type_hash == L::kMsgHashContestPhoto;
}

}  // namespace

bool StrengthPickup::bind(uint64_t request, uint8_t seat) {
    if (pending || seat >= L::kMemberCount || !guest::ok(request, L::kStrengthRequestSize) ||
        guest::rd<uint8_t>(request + L::kStrengthMember) != seat) return false;
    mode = guest::rd<uint8_t>(request + L::kStrengthMode);
    if (mode < 1 || mode > 6) return false;
    const bool place = mode >= 3;
    anchor = guest::rd<uint32_t>(request + (place ? L::kStrengthPlaceSource : L::kStrengthAnchor));
    dest = place ? guest::rd<uint32_t>(request + L::kStrengthPlaceDest) : 0;
    echo = guest::rd<uint32_t>(request + L::kStrengthEcho);
    part = guest::rd<uint16_t>(request + L::kStrengthPart);
    arg = guest::rd<uint8_t>(request + L::kStrengthArg);
    pending = true;
    return true;
}

bool StrengthPickup::matches_reply(uint64_t response) const {
    return pending && guest::ok(response, L::kStrengthResponseSize) &&
           guest::rd<uint8_t>(response + L::kStrengthReplyMode) == mode &&
           guest::rd<uint8_t>(response + L::kStrengthReplySuccess) <= 1 &&
           guest::rd<uint32_t>(response + L::kStrengthReplyEcho) == echo &&
           guest::rd<uint16_t>(response + L::kStrengthReplyPart) == part &&
           guest::rd<uint8_t>(response + L::kStrengthReplyArg) == arg;
}

bool add_parts_cell(uint64_t msg, uint32_t* word) {
    if (!guest::ok(msg, L::kMsgSizeAddParts)) return false;
    const auto rec = msg + L::kAddPartsRecord;
    const int x = guest::rd<int16_t>(rec + 2), y = guest::rd<int16_t>(rec + 4), z = guest::rd<int16_t>(rec + 6);
    if (x < 0 || x >= 2048 || y < 0 || y >= 128 || z < 0 || z >= 2048) return false;
    *word = proto::cell_word(x, y, z);
    return true;
}

const char* type_name(uint32_t type_hash) { return ledger::type_name(type_hash); }

bool is_item_request(uint32_t t) { return t == L::kMsgHashReqResUse || t == L::kMsgHashReqResUseLarge; }

bool is_item_reply(uint32_t t) { return t == L::kMsgHashRespResUse || t == L::kMsgHashRespResUseLarge; }

ItemFields item_fields(uint32_t t) {
    if (t == L::kMsgHashReqResUseLarge || t == L::kMsgHashRespResUseLarge)
        return {L::kResUseLargeBodyOff, L::kResUseLargeKindOff, L::kResUseLargeSeqOff, L::kResUseLargeErrCodeOff, L::kResUseLargeActorOff, L::kResUseLargeOkOff};
    return {L::kResUsePayloadOff, L::kResUseKindOff, L::kResUseSeqOff, L::kResUseErrCodeOff, L::kResUseActorOff, L::kResUseOkOff};
}

bool carries_bag(uint32_t kind) {
    return kind == L::kResUseBagSync || kind == L::kResUsePcBox || kind == L::kResUseBigBox || kind == L::kResUseBox;
}

bool ends_reservation(uint32_t kind) {
    return (carries_bag(kind) && kind != L::kResUseBagSync) || kind == L::kResUsePrinter || kind == L::kResUseMusic;
}

bool settles_bag(uint32_t kind) { return carries_bag(kind) || kind == L::kResUseStandTrade || kind == L::kResUseTalkEnd; }

void put_bag(uint64_t body, uint32_t kind, const std::vector<proto::BagSlot>& bag) {
    const uint64_t words = body + (kind == L::kResUseTalkEnd ? L::kTalkEndBagBodyOff : 0);
    const uint64_t counts = body + (kind == L::kResUseTalkEnd ? L::kTalkEndCountsBodyOff : kind == L::kResUseBagSync ? L::kResUseBagCountsBodyOff :
                                    L::kResUseBoxCountsBodyOff);
    for (size_t i = 0; i < bag.size() && i < proto::kBagSlots; ++i) {
        guest::wr<uint32_t>(words + i * 4, bag[i].item & 0x7fffffffu);
        guest::wr<uint8_t>(counts + i, bag[i].count);
    }
}

std::optional<ObjectRef> object_of(uint32_t type_hash, uint64_t msg) {
    if (type_hash == L::kMsgHashGimmickOwner)
        return ObjectRef{guest::rd<uint32_t>(msg + L::kGimmickOwnerCell), guest::rd<uint16_t>(msg + L::kGimmickOwnerType),
                         guest::rd<uint8_t>(msg + L::kGimmickOwnerIndex)};
    const uint64_t block = type_hash == L::kMsgHashReqGimmick ? L::kGimmickReqBlock : type_hash == L::kMsgHashRespGimmick ? L::kGimmickReplyBlock :
                           type_hash == L::kMsgHashRespGimmickLarge ? L::kGimmickReplyLargeBlock : 0;
    if (!block) return std::nullopt;
    return ObjectRef{guest::rd<uint32_t>(msg + block), guest::rd<uint16_t>(msg + block + L::kGimmickBlockType),
                     guest::rd<uint8_t>(msg + block + L::kGimmickBlockIndex)};
}

std::optional<bool> reply_accepted(uint32_t type_hash, uint64_t msg) {
    uint64_t at = is_item_reply(type_hash) ? item_fields(type_hash).ok : type_hash == L::kMsgHashRespGimmickLarge ? L::kGimmickReplyLargeOk : 0;
    uint8_t no = 0;
    for (const auto& r : L::kNetRefusals)
        if (r.reply == type_hash) at = r.accepted, no = r.no;
    uint8_t ok = 0;
    if (!at || !guest::read(msg + at, ok)) return std::nullopt;
    return ok != no;
}

uint32_t type_hash_of(::Ctx* c, uint64_t msg) {
    if (!c || !msg || !guest::ok(msg, 8)) return 0;
    const uint64_t vt = guest::rd<uint64_t>(msg);
    if (!vt || !guest::ok(vt + L::kMsgVtTypeHash, 8)) return 0;
    const uint64_t fn = guest::rd<uint64_t>(vt + L::kMsgVtTypeHash);
    if (!fn) return 0;
    return static_cast<uint32_t>(guest::call(c, fn, msg));
}

Message::Message(::Ctx* c, uint64_t base, uint32_t type_hash) : c_(c), base_(base) {
    const uint64_t factory = c ? factory_of(base, type_hash) : 0;
    if (factory) ptr_ = guest::call(c, factory, 0, 0, 0, 0, 0, guest::scratch(c, kStack));
}

Message::~Message() {
    if (!ptr_) return;
    const uint64_t sp = guest::scratch(c_, kStack);
    if (const uint64_t dtor = slot(ptr_, L::kMsgVtDtor)) guest::call(c_, dtor, ptr_, 0, 0, 0, 0, sp);
    guest::call(c_, base_ + L::kNetMsgFree, base_ + L::kNetMsgHeap, ptr_, 0, 0, 0, sp);
}

void Message::give_back(const ObjectRef& object, uint8_t member) {
    guest::wr<uint32_t>(ptr_ + L::kGimmickOwnerCell, object.cell);
    guest::wr<uint16_t>(ptr_ + L::kGimmickOwnerType, object.type);
    guest::wr<uint8_t>(ptr_ + L::kGimmickOwnerIndex, object.index);
    guest::wr<uint8_t>(ptr_ + L::kGimmickOwnerMember, member);
    guest::wr<uint8_t>(ptr_ + L::kGimmickOwnerTake, 0);
}

void Message::enter_room(uint32_t room, uint8_t member) {
    guest::wr<uint8_t>(ptr_ + L::kRoomReqMember, member);
    guest::wr<uint32_t>(ptr_ + L::kRoomReqRoom, room);
    guest::wr<uint32_t>(ptr_ + L::kRoomReqLeft, 0);
    guest::wr<uint8_t>(ptr_ + L::kRoomReqKind, L::kRoomKindEnter);
}

uint32_t Message::receive() {
    return static_cast<uint32_t>(guest::call(c_, slot(ptr_, L::kMsgVtOnRecv), ptr_, 0, 0, 0, 0, guest::scratch(c_, kStack)));
}

bool serialize(::Ctx* c, uint64_t base, uint64_t msg, std::vector<uint8_t>* out, std::string* why) {
    if (!c || !base || !msg || !out || !L::kWriterEnd || !L::kWriterFree) return fail(why, "codec unavailable");
    if (!guest::ok(msg, 8)) return fail(why, "unreadable message pointer");
    const uint64_t sp = guest::scratch(c, kStack);
    std::vector<uint8_t> buf(proto::kMaxNativeTunnelBytes);
    size_t used = 0;
    if (binary_form(msg, type_hash_of(c, msg))) {
        const uint64_t write_fn = slot(msg, L::kMsgVtWrite);
        if (!write_fn) return fail(why, "message has no writer");
        Stream writer;
        guest::call(c, base + L::kWriterInit, at(&writer), 0, 0, 0, 0, sp);
        guest::call(c, base + L::kWriterSet, at(&writer), at(buf.data()), 0, buf.size(), 0, sp);
        const uint64_t pair[2] = {0, at(&writer)};
        guest::call(c, write_fn, msg, at(pair), 0, 0, 0, sp);
        used = static_cast<size_t>(guest::call(c, base + L::kWriterUsed, at(&writer), 0, 0, 0, 0, sp));
        guest::call(c, base + L::kWriterEnd, at(&writer), 0, 0, 0, 0, sp);
        guest::call(c, base + L::kWriterFree, at(&writer), 0, 0, 0, 0, sp);
        if (used > buf.size()) return fail(why, "serialized payload exceeded cap");
    } else {
        const uint64_t visit = slot(msg, L::kMsgVtVisit);
        if (!visit) return fail(why, "message has no writer");
        Stream stream;
        Archive archive;
        guest::call(c, base + L::kArchiveOutStream, at(&stream), at(buf.data()), buf.size(), 0, 0, sp);
        guest::call(c, base + L::kArchiveInit, at(&archive), 0, 0, 0, 0, sp);
        guest::wr<uint64_t>(at(&archive), base + L::kArchiveOutVt);
        guest::call(c, base + L::kArchiveOutInner, at(&archive) + L::kArchiveInnerOff, 0, 0, 0, 0, sp);
        guest::wr<uint64_t>(at(&archive) + L::kArchiveOutStreamOff, at(&stream));
        guest::call(c, visit, msg, at(&archive), 0, 0, 0, sp);
        const bool ok = guest::rd<uint8_t>(at(&stream) + L::kArchiveBufferOk) != 0;
        const uint64_t begin = guest::rd<uint64_t>(at(&stream) + L::kArchiveBufferBegin);
        const uint64_t end = guest::rd<uint64_t>(at(&stream) + L::kArchiveBufferEnd);
        guest::call(c, base + L::kArchiveSharedRelease, at(&archive) + L::kArchiveInnerOff, 0, 0, 0, 0, sp);
        guest::call(c, base + L::kArchiveSharedRelease, at(&stream), 0, 0, 0, 0, sp);
        // A stream that outgrew the buffer moved to one of its own.
        if (!ok || begin != at(buf.data()) || end < begin || end - begin > buf.size()) return fail(why, "serialized payload exceeded cap");
        used = static_cast<size_t>(end - begin);
    }
    buf.resize(used);
    *out = std::move(buf);
    return true;
}

namespace {

// Fills the message. *content: some native readers also compare what they read with the loaded world (does this object stand there)
// and say no; the fields are filled either way.
bool fill(::Ctx* c, uint64_t base, uint32_t type_hash, uint64_t msg, const std::vector<uint8_t>& payload, bool* content, std::string* why) {
    *content = true;
    if (!c || !base || !msg) return fail(why, "codec unavailable");
    if (payload.size() > proto::kMaxNativeTunnelBytes) return fail(why, "payload out of range");
    const uint64_t sp = guest::scratch(c, kStack);
    // The native readers take the length they are given; the copy keeps them away from the queue's own bytes.
    std::vector<uint8_t> buf(payload);
    buf.resize(payload.size() + 16);
    if (binary_form(msg, type_hash)) {
        const uint64_t read_fn = slot(msg, L::kMsgVtRead);
        Stream reader;
        guest::call(c, base + L::kStreamInit, at(&reader), 0, 0, 0, 0, sp);
        guest::call(c, base + L::kStreamSet, at(&reader), at(buf.data()), 0, payload.size(), 0, sp);
        const uint64_t pair[2] = {at(&reader), 0};
        const uint64_t ok = guest::call(c, read_fn, msg, at(pair), 0, 0, 0, sp);
        guest::call(c, base + L::kStreamEnd, at(&reader), 0, 0, 0, 0, sp);
        guest::call(c, base + L::kStreamFree, at(&reader), 0, 0, 0, 0, sp);
        // The item messages copy a raw record that holds a counted heap pointer (kResUseOverflowPtrOff). It is cleared at once, before
        // any check or destructor can follow bytes from the wire.
        if (type_hash == L::kMsgHashReqResUse || type_hash == L::kMsgHashRespResUse)
            guest::wr<uint64_t>(msg + L::kResUseOverflowPtrOff, 0);
        *content = (ok & 1u) != 0;
        return true;
    }
    const uint64_t visit = slot(msg, L::kMsgVtVisit);
    if (!visit || !archive_readable(type_hash)) return fail(why, "no bounded reader for this type");
    if (!block_fits(type_hash, payload)) return fail(why, "block length outside the payload");
    uint64_t stream[2]{};
    Archive archive;
    guest::call(c, base + L::kArchiveInStream, at(stream), at(buf.data()), payload.size(), 0, 0, sp);
    guest::call(c, base + L::kArchiveInit, at(&archive), 0, 0, 0, 0, sp);
    guest::wr<uint64_t>(at(&archive), base + L::kArchiveInVt);
    guest::call(c, base + L::kArchiveInInner, at(&archive) + L::kArchiveInnerOff, 0, 0, 0, 0, sp);
    guest::wr<uint64_t>(at(&archive) + L::kArchiveInStreamOff, at(stream));
    guest::call(c, visit, msg, at(&archive), 0, 0, 0, sp);
    return stream[0] == stream[1] || fail(why, "native archive decode did not end with the payload");
}

}  // namespace

bool deserialize(::Ctx* c, uint64_t base, uint32_t type_hash, uint64_t msg, const std::vector<uint8_t>& payload, std::string* why) {
    bool content = false;
    if (!fill(c, base, type_hash, msg, payload, &content, why)) return false;
    return content || fail(why, "the game's reader refused the content (native stream decode returned false)");
}

bool read_fields(::Ctx* c, uint64_t base, uint32_t type_hash, uint64_t msg, const std::vector<uint8_t>& payload, std::string* why) {
    bool content = false;
    return fill(c, base, type_hash, msg, payload, &content, why);
}

bool dispatch(::Ctx* c, uint64_t base, uint32_t type_hash, const std::vector<uint8_t>& payload,
              const std::function<bool(uint64_t msg, std::string* why)>& before_recv, uint32_t* recv_result, std::string* why,
              const std::function<void(uint64_t msg, uint32_t result)>& after_recv,
              const std::function<std::optional<uint32_t>(uint64_t msg)>& instead) {
    Message msg(c, base, type_hash);
    if (!msg) return fail(why, "type not in the game's registry");
    if (!slot(msg.ptr(), L::kMsgVtOnRecv)) return fail(why, "type has no receiver");
    if (!deserialize(c, base, type_hash, msg.ptr(), payload, why)) return false;
    if (before_recv && !before_recv(msg.ptr(), why)) return false;
    const std::optional<uint32_t> done = instead ? instead(msg.ptr()) : std::nullopt;
    const uint32_t res = done ? *done : msg.receive();
    if (recv_result) *recv_result = res;
    if (after_recv) after_recv(msg.ptr(), res);
    return true;
}

bool check_type(::Ctx* c, uint64_t base, uint32_t type_hash, std::string* why) {
    const Message first(c, base, type_hash), second(c, base, type_hash);
    if (!first || !second) return fail(why, "type not in the game's registry");
    if (type_hash_of(c, first.ptr()) != type_hash) return fail(why, "the registry built another type");
    std::vector<uint8_t> a, b;
    bool content = false;   // an empty message names nothing that stands in the world, so a no here says nothing about the codec
    if (!serialize(c, base, first.ptr(), &a, why) || !fill(c, base, type_hash, second.ptr(), a, &content, why) ||
        !serialize(c, base, second.ptr(), &b, why))
        return false;
    return a == b || fail(why, "write, read and write again differ");
}

bool make_negative_res_use(::Ctx* c, uint64_t base, uint32_t req_type, uint8_t slot, const std::vector<uint8_t>& req_payload,
                           uint16_t* out_req_seq, std::vector<uint8_t>* out_resp_payload, std::string* why,
                           const std::vector<proto::BagSlot>* authoritative_bag, uint32_t* out_box_cell) {
    if (!c || !base || slot >= L::kMemberCount || !out_resp_payload || !is_item_request(req_type)) return fail(why, "negative response codec unavailable");
    const uint32_t resp_type = req_type == L::kMsgHashReqResUseLarge ? L::kMsgHashRespResUseLarge : L::kMsgHashRespResUse;
    const Message req(c, base, req_type), resp(c, base, resp_type);
    if (!req || !resp) return fail(why, "resource messages not in the game's registry");
    if (!read_fields(c, base, req_type, req.ptr(), req_payload, why)) return false;
    const uint64_t req_msg = req.ptr(), resp_msg = resp.ptr();
    const ItemFields from = item_fields(req_type), to = item_fields(resp_type);

    // The 0x3b0-byte body and the scalar tail, without the counted pointer behind the body.
    std::memcpy(reinterpret_cast<void*>(resp_msg + to.body), reinterpret_cast<const void*>(req_msg + from.body), L::kResUsePayloadBytes);
    const uint16_t kind = guest::rd<uint16_t>(req_msg + from.kind);
    const uint16_t seq = guest::rd<uint16_t>(req_msg + from.seq);
    uint16_t err_code = guest::rd<uint16_t>(req_msg + from.error);
    if (settles_bag(kind) && authoritative_bag && authoritative_bag->size() == proto::kBagSlots) {
        put_bag(resp_msg + to.body, kind, *authoritative_bag);
        if (kind == L::kResUseBagSync || !carries_bag(kind)) err_code = L::kResUseErrBagReset;   // as the game's own refusals
    }
    const uint16_t actor_id = static_cast<uint16_t>(0x1000u | (slot + 1));
    guest::wr<uint16_t>(resp_msg + to.kind, kind);
    guest::wr<uint16_t>(resp_msg + to.seq, seq);
    guest::wr<uint16_t>(resp_msg + to.error, err_code);
    guest::wr<uint16_t>(resp_msg + to.actor, actor_id);
    guest::wr<uint8_t>(resp_msg + to.ok, 0);
    if (out_req_seq) *out_req_seq = seq;
    if (out_box_cell) *out_box_cell = ends_reservation(kind) ? guest::rd<uint32_t>(req_msg + from.body + L::kResUseCellBodyOff) : 0;

    return serialize(c, base, resp_msg, out_resp_payload, why);
}

}  // namespace nxrt::games::pkp::world::net_codec
