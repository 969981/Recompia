// SPDX-License-Identifier: GPL-3.0-or-later
// Terminal client: photos count for the world's challenges (pkp_terminal_photo_count.h).
#include "world/terminal/pkp_terminal_photo_count.h"

#include <mutex>
#include <utility>

#include "core/pkp_guest.h"
#include "core/pkp_hook_set.h"
#include "core/pkp_layout.h"
#include "nxrt/abi.h"
#include "nxrt/log.h"

namespace nxrt::games::pkp::world::terminal::photo_count {
namespace {

namespace L = layout;
using proto::kTag;

std::mutex g_mu;
std::vector<proto::Photo> g_out;
uint32_t g_seq = 0;

void report(proto::PhotoType type, uint16_t mark) {
    proto::Photo p;
    p.type = type;
    p.subject_or_slot = mark;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        p.seq = ++g_seq;
        g_out.push_back(p);
    }
    if (type == proto::PhotoType::TookSubject)
        NXLOG_I(kTag, "photo count: photo subject %u is marked as photographed here, report %u goes to the server", static_cast<unsigned>(mark), p.seq);
    else if (type == proto::PhotoType::WithCreature)
        NXLOG_I(kTag, "photo count: creature %u is in a photo with this player, report %u goes to the server", static_cast<unsigned>(mark), p.seq);
    else
        NXLOG_I(kTag, "photo count: this player kept a photo (%s, mark %u), report %u goes to the server", proto::photo_type_name(type),
                static_cast<unsigned>(mark), p.seq);
}

// The counts themselves are left out here: the challenges are the server's.
int on_photo(::Ctx* c, uint64_t, void*) {
    report(proto::PhotoType::Kept, static_cast<uint8_t>(c->x[1]));
    return 1;
}

int on_creature_photo(::Ctx*, uint64_t, void*) {
    report(proto::PhotoType::KeptCreature, 0);
    return 1;
}

// The photo screen looks whether this creature wants a photo with the player. The requests are the server's, and so is the answer.
int on_photo_request(::Ctx* c, uint64_t, void*) {
    if (uint16_t id = 0; guest::read(c->x[1], id) && id) report(proto::PhotoType::WithCreature, id);
    return 1;
}

// The photo screen has just marked its subject in this game's copy of the save. The world's save is the server's.
int on_history_report(::Ctx* c, uint64_t, void*) {
    if (static_cast<uint32_t>(c->x[0]) == L::kHistoryPhotoSubject) report(proto::PhotoType::TookSubject, static_cast<uint16_t>(c->x[1]));
    return 0;
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_out.clear();
        g_seq = 0;
    }
    if (L::kPhotoChallenge) hooks.add_entry(base + L::kPhotoChallenge, &on_photo);
    if (L::kPhotoCreatureChallenge) hooks.add_entry(base + L::kPhotoCreatureChallenge, &on_creature_photo);
    if (L::kPhotoRequest) hooks.add_entry(base + L::kPhotoRequest, &on_photo_request);
    hooks.add_entry(base + L::kHistoryReport, &on_history_report);
}

std::vector<proto::Photo> take() {
    std::lock_guard<std::mutex> lk(g_mu);
    return std::exchange(g_out, {});
}

}  // namespace nxrt::games::pkp::world::terminal::photo_count
