// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-room terminal client: requests that wait for a native reply (pkp_terminal_reply_wait.h).
#include "world/terminal/pkp_terminal_reply_wait.h"

#include <deque>

#include "core/pkp_layout.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"
#include "world/shared/pkp_world_ledger.h"
#include "world/shared/pkp_world_msg_refusal.h"

namespace nxrt::games::pkp::world::terminal::reply_wait {
namespace {

using proto::kTag;

constexpr uint64_t kReplyDeadlineNs = 10000000000ull;   // invariant 7
constexpr size_t kMaxLate = 32;

struct Wait {
    uint32_t request = 0;
    uint64_t epoch = 0;
    uint32_t seq = 0;          // 0: never sent
    uint64_t since_ns = 0;
    msg_refusal::Reply refusal;
    std::string why;           // set: due now
};

struct Forced {
    uint64_t epoch = 0;
    uint32_t seq = 0;
};

struct State {
    uint64_t base = 0;
    Deliver deliver;
    std::deque<Wait> waits;
    std::deque<Forced> forced;   // answered with a refusal; the server's own reply may still come
};

State& st() {
    static State s;
    return s;
}

bool make(::Ctx* c, uint32_t type, uint64_t msg, Wait* w) {
    std::string why;
    const auto r = msg_refusal::build(c, st().base, type, msg, &w->refusal, &why);
    if (r == msg_refusal::Result::Failed)
        NXLOG_W(kTag, "terminal tunnel: no refusal could be built for %s: %s; if it goes unanswered the game keeps waiting",
                ledger::type_name(type), why.c_str());
    w->request = type;
    w->since_ns = qpc::now_ns();
    return r == msg_refusal::Result::Built;
}

void answer(::Ctx* c, const Wait& w) {
    State& s = st();
    std::string why;
    const bool ok = s.deliver && s.deliver(c, w.refusal.type, w.refusal.payload, w.epoch, w.seq, &why);
    NXLOG_W(kTag, "terminal tunnel: gave the game its own refusal of %s seq=%u after %.3f s: %s (delivered=%d%s%s)",
            ledger::type_name(w.request), w.seq, static_cast<double>(qpc::now_ns() - w.since_ns) / 1e9, w.why.c_str(), int(ok),
            why.empty() ? "" : ", ", why.c_str());
    if (!w.seq) return;
    s.forced.push_back({w.epoch, w.seq});
    if (s.forced.size() > kMaxLate) s.forced.pop_front();
}

void answer_due(::Ctx* c) {
    std::deque<Wait> due;   // the receiver can send a new request, which lands in `waits`
    std::erase_if(st().waits, [&](Wait& w) {
        if (w.why.empty()) return false;
        due.push_back(std::move(w));
        return true;
    });
    for (const Wait& w : due) answer(c, w);
}

}  // namespace

void install(uint64_t base, Deliver deliver) {
    st().base = base;
    st().deliver = std::move(deliver);
}

bool refuse(::Ctx* c, uint32_t type, uint64_t msg, const std::string& why) {
    Wait w;
    if (!make(c, type, msg, &w)) return false;
    w.why = why;
    st().waits.push_back(std::move(w));
    return true;
}

void sent(::Ctx* c, uint32_t type, uint64_t msg, uint64_t epoch, uint32_t seq) {
    Wait w;
    if (type == layout::kStrengthRequest || !make(c, type, msg, &w)) return;
    w.epoch = epoch;
    w.seq = seq;
    st().waits.push_back(std::move(w));
}

bool arrived(uint32_t type, uint64_t epoch, uint32_t seq) {
    State& s = st();
    if (!seq) return true;
    for (const Forced& f : s.forced)
        if (f.epoch == epoch && f.seq == seq) {
            NXLOG_W(kTag, "terminal tunnel: late %s for request seq=%u dropped, the game already has its refusal", ledger::type_name(type), seq);
            return false;
        }
    std::erase_if(s.waits, [&](const Wait& w) {
        const uint32_t want = ledger::reply_type(w.request);
        const bool match = w.epoch == epoch && w.seq == seq &&
                           (type == want || (type == layout::kMsgHashRespGimmickLarge && w.request == layout::kMsgHashReqGimmick));
        return match;
    });
    return true;
}

void frame(::Ctx* c, uint64_t epoch) {
    const uint64_t now = qpc::now_ns();
    for (Wait& w : st().waits) {
        if (!w.why.empty()) continue;
        if (epoch && w.epoch != epoch) w.why = "its stream ended before the server answered";
        else if (now - w.since_ns >= kReplyDeadlineNs) w.why = "no answer from the server within the deadline";
    }
    answer_due(c);
}

void finish(::Ctx* c, bool stage_up, const char* why) {
    State& s = st();
    if (c && stage_up) {
        for (Wait& w : s.waits)
            if (w.why.empty()) w.why = why;
        answer_due(c);
    } else if (!s.waits.empty()) {
        NXLOG_I(kTag, "terminal tunnel: %zu waiting requests ended with their stage (%s)", s.waits.size(), why);
    }
    s.waits.clear();
}

}  // namespace nxrt::games::pkp::world::terminal::reply_wait
