// SPDX-License-Identifier: GPL-3.0-or-later
// World client: photo histories and island photo slots (pkp_world_photo.h).
#include "world/client/pkp_world_photo.h"

#include <chrono>
#include <cstring>
#include <deque>
#include <mutex>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "world/shared/pkp_world_trip.h"

namespace nxrt::games::pkp::world::client::photo {
namespace {

using proto::kTag;
namespace L = layout;

struct InFlight {
    uint32_t seq = 0;
    uint16_t subject = 0;
    double sent_s = 0.0;
};

struct State {
    uint64_t base = 0;
    std::mutex mu;
    std::vector<proto::Photo> out;
    std::deque<proto::Photo> incoming;
    std::deque<InFlight> inflight;
    uint32_t next_seq = 0;
    uint64_t sent_subject = 0;
    uint64_t sent_slot = 0;
    uint64_t applied_slot = 0;
    uint64_t cleared = 0;
    uint64_t expired = 0;
};

State& st() {
    static State s;
    return s;
}

double now_sec() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

bool is_photo_history(uint32_t off) {
    return off >= L::kPhotoHistory && off < L::kPhotoHistory + L::kPhotoHistoryBytes;
}

bool touches_photo_history(uint32_t off, uint32_t len) {
    const uint64_t end = static_cast<uint64_t>(off) + len;
    return off < L::kPhotoHistory + L::kPhotoHistoryBytes && end > L::kPhotoHistory;
}

// Entry hook on kHistoryReport (0x1136580): w0 = kind (4 = photo subject), w1 = id.
int on_history_report(::Ctx* c, uint64_t, void*) {
    State& s = st();
    if (!s.base) return 0;
    const uint32_t kind = static_cast<uint32_t>(c->x[0]);
    if (kind != 4u) return 0;
    const uint32_t subject = static_cast<uint32_t>(c->x[1] & 0xffu);
    if (subject < 1u || subject >= L::kPhotoHistoryBytes) return 0;

    const double t = now_sec();
    uint32_t seq = 0;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        seq = ++s.next_seq;
        proto::Photo p;
        p.type = proto::PhotoType::TookSubject;
        p.seq = seq;
        p.subject_or_slot = static_cast<uint16_t>(subject);
        s.out.push_back(std::move(p));
        s.inflight.push_back(InFlight{seq, static_cast<uint16_t>(subject), t});
        ++s.sent_subject;
    }
    NXLOG_I(kTag, "photo: client took photo of subject %u (seq %u): queued Photo::TookSubject", subject, seq);
    return 0;
}

// Entry hook on kPhotoSlotWrite (0x610d14): x0 = R+0x1232b40, w1 = slot (0..39), x2 = image ptr, x3 = size (<= 0x6400).
int on_photo_slot_write(::Ctx* c, uint64_t, void*) {
    State& s = st();
    if (!s.base) return 0;
    const uint32_t slot = static_cast<uint32_t>(c->x[1] & 0xffu);
    const uint64_t img_ptr = c->x[2];
    const uint64_t img_size = c->x[3];
    if (slot >= L::kPhotoSlotCount || img_size > proto::kPhotoSlotMaxBytes) return 0;
    if (img_size > 0 && !guest::ok(img_ptr, static_cast<size_t>(img_size))) return 0;
    const int st_id = trip::stage(s.base);
    const uint8_t stage = st_id > 0 && st_id <= 0xff ? static_cast<uint8_t>(st_id) : 0;

    proto::Photo p;
    p.type = proto::PhotoType::PlaceSlot;
    p.stage = stage;
    p.subject_or_slot = static_cast<uint16_t>(slot);
    if (img_size > 0) {
        p.image.resize(static_cast<size_t>(img_size));
        std::memcpy(p.image.data(), reinterpret_cast<const void*>(img_ptr), static_cast<size_t>(img_size));
    }
    uint32_t seq = 0;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        seq = ++s.next_seq;
        p.seq = seq;
        s.out.push_back(std::move(p));
        ++s.sent_slot;
    }
    NXLOG_I(kTag, "photo: client placed photo in stage %u island slot %u (%llu B, seq %u): queued Photo::PlaceSlot",
            static_cast<unsigned>(stage), slot, static_cast<unsigned long long>(img_size), seq);
    return 0;
}

void apply_slot(uint64_t base, const proto::Photo& p) {
    State& s = st();
    const uint16_t slot = p.subject_or_slot;
    if (slot >= L::kPhotoSlotCount || p.image.size() > proto::kPhotoSlotMaxBytes) return;
    const int cur_i = trip::stage(base);
    const uint8_t cur_stage = cur_i > 0 && cur_i <= 0xff ? static_cast<uint8_t>(cur_i) : 0;
    if (p.stage != 0 && cur_stage != 0 && p.stage != cur_stage) {
        NXLOG_I(kTag, "photo: IGNORED server Photo::PlaceSlot stage=%u (client in stage=%u) slot=%u size=%zu B seq=%u",
                static_cast<unsigned>(p.stage), static_cast<unsigned>(cur_stage), static_cast<unsigned>(slot), p.image.size(), p.seq);
        return;
    }
    const uint64_t r = guest::deref(base + L::kSaveRoot);
    if (!r) return;
    const uint64_t mgr = r + L::kPhotoSlots;
    if (!guest::ok(mgr + L::kPhotoSlotSizes + uint64_t{slot} * 8, 8)) return;
    const uint64_t buf = guest::rd<uint64_t>(mgr + L::kPhotoSlotBuf);
    if (!buf || !guest::ok(buf + uint64_t{slot} * proto::kPhotoSlotMaxBytes, proto::kPhotoSlotMaxBytes)) return;

    const uint64_t old_size = guest::rd<uint64_t>(mgr + L::kPhotoSlotSizes + uint64_t{slot} * 8);
    guest::wr<uint8_t>(mgr + L::kPhotoSlotValid + slot, p.image.empty() ? 0u : 1u);
    guest::wr<uint64_t>(mgr + L::kPhotoSlotSizes + uint64_t{slot} * 8, static_cast<uint64_t>(p.image.size()));
    if (!p.image.empty()) {
        std::memcpy(reinterpret_cast<void*>(buf + uint64_t{slot} * proto::kPhotoSlotMaxBytes), p.image.data(), p.image.size());
    }
    ++s.applied_slot;
    NXLOG_I(kTag, "photo: APPLIED server Photo::PlaceSlot stage=%u slot=%u (%llu -> %zu B, seq %u)",
            static_cast<unsigned>(p.stage ? p.stage : cur_stage), static_cast<unsigned>(slot),
            static_cast<unsigned long long>(old_size), p.image.size(), p.seq);
}

}  // namespace

void install(HookSet& hooks, uint64_t base) {
    State& s = st();
    {
        std::lock_guard<std::mutex> lk(s.mu);
        s.base = base;
        s.out.clear();
        s.incoming.clear();
        s.inflight.clear();
        s.next_seq = 0;
        s.sent_subject = s.sent_slot = s.applied_slot = s.cleared = s.expired = 0;
    }
    hooks.add_entry(base + L::kHistoryReport, &on_history_report);
    hooks.add_entry(base + L::kPhotoSlotWrite, &on_photo_slot_write);
    NXLOG_I(kTag, "photo: client hooks installed at 0x%llx (history) and 0x%llx (island slots); album SCSHDAT kept local",
            static_cast<unsigned long long>(L::kHistoryReport), static_cast<unsigned long long>(L::kPhotoSlotWrite));
}

void remove() {
    State& s = st();
    uint64_t ss = 0, sl = 0, ap = 0, cl = 0, ex = 0;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        ss = s.sent_subject;
        sl = s.sent_slot;
        ap = s.applied_slot;
        cl = s.cleared;
        ex = s.expired;
        s.out.clear();
        s.incoming.clear();
        s.inflight.clear();
        s.base = 0;
    }
    NXLOG_I(kTag, "photo: client off (%llu subjects sent, %llu slots sent, %llu slots applied, %llu cleared, %llu expired)",
            static_cast<unsigned long long>(ss), static_cast<unsigned long long>(sl),
            static_cast<unsigned long long>(ap), static_cast<unsigned long long>(cl),
            static_cast<unsigned long long>(ex));
}

std::vector<proto::Photo> take_out() {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    std::vector<proto::Photo> v;
    v.swap(s.out);
    return v;
}

void on_photo(proto::Photo p) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (!s.base) return;
    s.incoming.push_back(std::move(p));
}

void on_field_delta(const proto::FieldDelta& d) {
    bool touches = false;
    for (const proto::FieldRun& run : d.runs) {
        if (touches_photo_history(run.at, static_cast<uint32_t>(run.bytes.size()))) {
            touches = true;
            break;
        }
    }
    if (!touches) return;
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (s.inflight.empty()) return;
    const InFlight f = s.inflight.front();
    s.inflight.pop_front();
    ++s.cleared;
    NXLOG_I(kTag, "photo: FieldDelta seq %u touched photo histories: cleared in-flight seq %u (subject %u; %zu remaining)",
            d.seq, f.seq, static_cast<unsigned>(f.subject), s.inflight.size());
}

void game_frame(bool stage_up, double now_s) {
    State& s = st();
    if (!s.base || !stage_up) return;
    std::deque<proto::Photo> work;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        work.swap(s.incoming);
        while (!s.inflight.empty() && now_s - s.inflight.front().sent_s > kInFlightDeadlineS) {
            const InFlight f = s.inflight.front();
            s.inflight.pop_front();
            ++s.expired;
            NXLOG_W(kTag, "photo: in-flight TookSubject seq %u (subject %u) timed out after %.1f s without FieldDelta; releasing drift guard",
                    f.seq, static_cast<unsigned>(f.subject), now_s - f.sent_s);
        }
    }
    for (const proto::Photo& p : work) {
        if (p.type == proto::PhotoType::PlaceSlot) apply_slot(s.base, p);
    }
}

bool in_flight(uint32_t save_off, uint32_t* out_seq) {
    if (!is_photo_history(save_off)) return false;
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (s.inflight.empty()) return false;
    if (out_seq) *out_seq = s.inflight.front().seq;
    return true;
}

}  // namespace nxrt::games::pkp::world::client::photo
