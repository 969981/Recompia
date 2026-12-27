// SPDX-License-Identifier: GPL-3.0-or-later
// World server: a creature's storage after the player's screen (pkp_world_talk_storage.h).
#include "world/server/pkp_world_talk_storage.h"

#include <algorithm>
#include <cstring>
#include <utility>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "world/shared/pkp_world_bag.h"
#include "world/shared/pkp_world_container.h"
#include "world/shared/pkp_world_net_codec.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::server::talk_storage {
namespace {

namespace L = layout;
using Slots = std::vector<proto::BagSlot>;

constexpr uint32_t kItemWord = 0x7fffffffu;
constexpr size_t kPlaceBytes = 5;

// Only the storage-only record constructed here may keep the server's hold.
// An ordinary TalkEnd on the same thread must still release the creature.
thread_local uint64_t kept_record = 0;

struct KeepHolder {
    explicit KeepHolder(uint64_t record) : previous(std::exchange(kept_record, record)) {}
    ~KeepHolder() { kept_record = previous; }
    uint64_t previous;
};

bool same(const Slots& a, const Slots& b) {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                      [](const proto::BagSlot& x, const proto::BagSlot& y) { return ((x.item ^ y.item) & kItemWord) == 0 && x.count == y.count; });
}

// The block of the request: this one creature, and its storage.
std::vector<uint8_t> block(uint16_t creature, const Slots& storage) {
    std::vector<uint8_t> b(1 + L::kTalkEndEntrySize + storage.size() * kPlaceBytes);
    b[0] = 1;
    std::memcpy(&b[1 + L::kTalkEndEntryFlags], &L::kTalkEndHasStore, 4);
    std::memcpy(&b[1 + L::kTalkEndEntryActor], &creature, 2);
    uint8_t* at = &b[1 + L::kTalkEndEntrySize];
    for (const proto::BagSlot& s : storage) {
        const uint32_t item = s.item & kItemWord;
        std::memcpy(at, &item, 4);
        at[4] = s.count;
        at += kPlaceBytes;
    }
    return b;
}

}  // namespace

extern "C" uint32_t pkp_server_keep_storage_holder(uint64_t record) {
    return record && record == kept_record;
}

std::string settle(::Ctx* c, uint64_t base, unsigned slot, uint16_t creature, const proto::Answer& a) {
    if (a.bag.empty()) return "nothing came back: bag and storage stay";
    bag::Contents own;
    container::Slice place;
    if (!bag::read(base, &own) || !container::slice(c, base, proto::kStoragePanel, proto::kStorageType, creature, &place)) return "REFUSED: no storage here";
    if (place.count != a.storage.size())
        return "REFUSED: " + std::to_string(a.storage.size()) + " places came for a storage of " + std::to_string(place.count);
    const Slots before = container::read(place);
    if (same(own.slots, a.bag) && same(before, a.storage)) return "nothing moved";
    // The handler goes on with the creature when the sender holds it. The server does, for the whole talk.
    const uint64_t actor = residents::actor_by_id(base, creature), vt = actor ? guest::deref(actor) : 0, fn = vt ? guest::deref(vt + L::kActorVtHolder) : 0;
    const unsigned holder = fn ? guest::call(c, fn, actor, 0, 0, 0, 0, guest::scratch(c, 0x200)) & 0xff : 0xffu;
    const bool keep = holder == 0 && slot == 0;
    if (!fn || (holder == slot && !keep)) return "REFUSED: the creature is held by member " + std::to_string(holder) + ", the player themselves or nobody readable";
    const net_codec::Message msg(c, base, L::kMsgHashReqResUseLarge);
    if (!L::kHostTalkEnd || !msg || !bag::write_mirror(base, slot, own.slots)) return "REFUSED: the request cannot be made";
    const uint64_t record = msg.ptr() + L::kResUseLargeBodyOff;
    std::memset(reinterpret_cast<void*>(record), 0, L::kResUsePayloadBytes);
    for (size_t i = 0; i < a.bag.size(); ++i) {
        guest::wr<uint32_t>(record + L::kTalkEndBagBodyOff + i * 4, a.bag[i].item & kItemWord);
        guest::wr<uint8_t>(record + L::kTalkEndCountsBodyOff + i, a.bag[i].count);
    }
    guest::wr<uint16_t>(msg.ptr() + L::kResUseLargeKindOff, L::kResUseTalkEnd);
    const std::vector<uint8_t> bytes = block(creature, a.storage);
    guest::call(c, base + L::kBlockSet, msg.ptr() + L::kResUseLargeBlockOff, reinterpret_cast<uint64_t>(bytes.data()), bytes.size(), 0, 0, guest::scratch(c, 0x200));
    bool taken;
    {
        const KeepHolder hold(keep ? record : 0);
        taken = guest::call(c, base + L::kHostTalkEnd, 0, slot, record, 0, 0, guest::scratch(c, 0x200)) & 1;
    }
    const uint64_t vt_after = guest::deref(actor);
    const unsigned after = vt_after == vt ? guest::call(c, fn, actor, 0, 0, 0, 0, guest::scratch(c, 0x200)) & 0xff : 0xffu;
    const std::string sums = "stacks: bag " + std::to_string(bag::used(own.slots)) + " -> " + std::to_string(bag::used(a.bag)) + ", storage " +
                             std::to_string(bag::used(before)) + " -> " + std::to_string(bag::used(a.storage)) + "; creature held by member " + std::to_string(holder) +
                             " -> " + std::to_string(after) + (keep ? " (server talk)" : "");
    if (!taken) return "REFUSED by the game, it does not add up; " + sums;
    if (!bag::read_mirror(base, slot, &own.slots) || !bag::write(base, own)) return "taken by the game, but the bag could NOT be written; " + sums;
    return "taken by the game" + std::string(same(container::read(place), a.storage) ? "" : ", but the storage DIFFERS from the player's") + "; " + sums;
}

}  // namespace nxrt::games::pkp::world::server::talk_storage
