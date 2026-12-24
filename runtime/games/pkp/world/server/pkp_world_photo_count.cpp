// SPDX-License-Identifier: GPL-3.0-or-later
// World server: a photo a player kept counts for the world's challenges (pkp_world_photo_count.h).
#include "world/server/pkp_world_photo_count.h"

#include <mutex>
#include <utility>
#include <vector>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_residents.h"

namespace nxrt::games::pkp::world::server::photo_count {
namespace {

namespace L = layout;
using proto::kTag;

struct Report {
    unsigned slot = 0;
    uint32_t seq = 0;
    proto::PhotoType type = proto::PhotoType::Kept;
    uint16_t mark = 0;
};

std::mutex g_mu;
std::vector<Report> g_queue;

void count(::Ctx* c, uint64_t base, const Report& r) {
    const uint64_t cm = guest::deref(base + L::kChallengeManager);
    const uint64_t fn = r.type == proto::PhotoType::Kept ? L::kPhotoChallenge : L::kPhotoCreatureChallenge;
    if (!fn || !guest::ok(cm + L::kChallengeListCount, 2)) {
        NXLOG_W(kTag, "photo count: report %u of player %u NOT counted: %s", r.seq, r.slot, fn ? "no challenges here" : "not in this game version");
        return;
    }
    const uint64_t sp = guest::scratch(c);
    // What the game's count asks for before it counts.
    const uint64_t island = guest::deref(guest::deref(base + L::kIslandRoot));
    uint32_t phase = 0;
    const bool have_phase = guest::read(island + L::kIslandPhase, phase);
    const bool allowed = L::kMaskBit18 && (guest::call(c, base + L::kMaskBit18, 0, 0, 0, 0, 0, sp) & 1);
    guest::call(c, base + fn, cm, static_cast<uint8_t>(r.mark), 0, 0, 0, sp);
    NXLOG_I(kTag, "photo count: report %u of player %u (%s, mark %u) given to the game's own count: %d challenges listed, counting %s, island phase %d", r.seq,
            r.slot, proto::photo_type_name(r.type), static_cast<unsigned>(r.mark), static_cast<int>(guest::rd<int16_t>(cm + L::kChallengeListCount)),
            allowed ? "allowed" : "NOT allowed", have_phase ? static_cast<int>(phase) : -1);
}

// The game decides whether the creature waits for a photo. Its answer is not returned, so the log compares the request's progress.
void with_creature(::Ctx* c, uint64_t base, const Report& r) {
    const uint64_t manager = guest::deref(base + L::kRequestManager), actor = residents::actor_by_id(base, r.mark);
    const uint32_t chara = actor ? residents::chara_of(base, actor) : L::kCharaCount;
    const uint64_t entry = guest::deref(base + L::kSaveRoot) + L::kGeneralRequests + chara * L::kGeneralRequestSize;
    if (!L::kPhotoRequest || !manager || chara >= L::kGeneralRequestCount || !guest::ok(entry, L::kGeneralRequestSize)) {
        NXLOG_W(kTag, "photo count: report %u of player %u: creature %u NOT looked at: %s", r.seq, r.slot, static_cast<unsigned>(r.mark),
                actor ? "no requests here" : "it is not here");
        return;
    }
    if (guest::rd<uint8_t>(entry + L::kGeneralType) != L::kGeneralTypePhoto) return;   // most creatures in a photo asked for nothing
    const uint8_t before = guest::rd<uint8_t>(entry + L::kGeneralProgress);
    const uint64_t sp = guest::scratch(c, 0x40), id = sp + 0x20;
    guest::wr<uint16_t>(id, r.mark);
    guest::call(c, base + L::kPhotoRequest, manager + L::kGeneralManager, id, 0, 0, 0, sp);
    NXLOG_I(kTag, "photo count: report %u of player %u: creature %u (chara %u) asks for a photo (request state %u): progress %u -> %u of %u", r.seq, r.slot,
            static_cast<unsigned>(r.mark), chara, static_cast<unsigned>(guest::rd<uint8_t>(entry + L::kGeneralState)), static_cast<unsigned>(before),
            static_cast<unsigned>(guest::rd<uint8_t>(entry + L::kGeneralProgress)), static_cast<unsigned>(guest::rd<uint8_t>(entry + L::kGeneralTarget)));
}

// Needs only the save, no area. A player's game reports a subject once, so a report is not left out for an area that is going.
void mark_subject(uint64_t base, const Report& r) {
    const uint64_t root = guest::deref(base + L::kSaveRoot), at = root + L::kPhotoHistory + r.mark;
    uint8_t before = 0;
    if (!r.mark || r.mark > L::kPhotoSubjectMax || !root || !guest::read(at, before)) {
        NXLOG_W(kTag, "photo count: report %u of player %u: photo subject %u NOT marked: %s", r.seq, r.slot, static_cast<unsigned>(r.mark),
                !r.mark || r.mark > L::kPhotoSubjectMax ? "there is no such subject" : "the save is not up");
        return;
    }
    if (!(before & 1)) guest::wr<uint8_t>(at, static_cast<uint8_t>(before | 1));
    NXLOG_I(kTag, "photo count: report %u of player %u: photo subject %u is photographed, for the whole world%s", r.seq, r.slot,
            static_cast<unsigned>(r.mark), before & 1 ? " (it was already)" : "");
}

}  // namespace

void push(unsigned slot, const proto::Photo& photo) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_queue.push_back({slot, photo.seq, photo.type, photo.subject_or_slot});
}

void game_frame(::Ctx* c, uint64_t base, bool stage_up) {
    std::vector<Report> work;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        work = std::exchange(g_queue, {});
    }
    for (const Report& r : work) {
        if (r.type == proto::PhotoType::TookSubject)
            mark_subject(base, r);
        else if (stage_up && r.type == proto::PhotoType::WithCreature)
            with_creature(c, base, r);
        else if (stage_up)
            count(c, base, r);
        else   // it was taken in the area that is going: the count asks where the players are
            NXLOG_W(kTag, "photo count: report %u of player %u NOT counted: no area is up", r.seq, r.slot);
    }
}

void stop() {
    std::lock_guard<std::mutex> lk(g_mu);
    g_queue.clear();
}

}  // namespace nxrt::games::pkp::world::server::photo_count
