// SPDX-License-Identifier: GPL-3.0-or-later
// World server mode: the ledger of the game's own online messages (pkp_world_ledger.h).
#include "world/shared/pkp_world_ledger.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <map>
#include <mutex>
#include <string_view>
#include <tuple>

#include "core/pkp_layout.h"
#include "nxrt/diag.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::ledger {
namespace {

using proto::kTag;
constexpr size_t kOutcomes = static_cast<size_t>(Outcome::kCount);
constexpr size_t kRing = 2048;              // records kept per player
constexpr size_t kReportLines = 1200;       // per player in a crash report or freeze dump
constexpr size_t kSlots = 5;                // PM slots 0..3 and one for a player with no seat yet
constexpr double kLineWindow = 10.0;        // log lines per type and outcome in this window ...
constexpr unsigned kLinesSequenced = 100, kLinesUnsequenced = 10;   // ... for messages with a sequence, and for ones dropped before it
constexpr double kMergeSeconds = 10.0;      // equal unsequenced records this close are one record with a count

struct Entry {
    double at = 0, last = 0;
    double ms = -1;
    uint64_t epoch = 0, id = 0;             // id: the sequence, or this end's own number
    uint32_t type = 0, reply_to = 0, repeat = 1;
    int bytes = -1;
    bool c2s = true, local = false;
    Outcome outcome = Outcome::Sent;
    char why[112] = {};
};
struct Open {
    double at = 0;
    uint32_t type = 0;
};
using OpenKey = std::tuple<uint64_t, bool, uint32_t>;   // epoch, c2s, seq
struct Lines {
    double window = -1e9;
    unsigned in_window = 0;
    uint64_t left_out = 0;                  // since the last line that was written
};
struct Player {
    uint32_t session = 0;
    std::string who;
    std::array<Entry, kRing> ring{};
    uint64_t total = 0;
    std::map<uint32_t, std::array<uint64_t, kOutcomes>> counts;
    std::map<std::pair<uint32_t, uint8_t>, Lines> lines;
    std::map<OpenKey, Open> open;
    uint64_t left_out = 0;
    bool changed = false;
    double summary_s = 0;
};
struct State {
    std::mutex mu;
    Side side = Side::Client;
    unsigned own = kSlots - 1;              // client: its own seat, whatever slot an event names
    std::array<Player, kSlots> players;
    uint64_t local_id = 0;
    double flush_s = 0;
    uint64_t ticks = 0;
    double ticks_s = 0;
    bool stalled = false;
};

State& st() {
    static State s;
    return s;
}

unsigned seat(const State& s, unsigned slot) { return s.side == Side::Client ? s.own : slot < kSlots - 1 ? slot : kSlots - 1; }
Player& player(State& s, unsigned slot) { return s.players[seat(s, slot)]; }
const char* side_name(Side s) { return s == Side::Client ? "client" : "server"; }
const char* dir(bool c2s) { return c2s ? "c2s" : "s2c"; }

std::string line_of(Side side, unsigned slot, const Entry& e) {
    char head[256], tail[64] = {}, ms[32] = {}, re[48] = {}, bytes[16] = "?";
    if (e.bytes >= 0) std::snprintf(bytes, sizeof bytes, "%d", e.bytes);
    if (e.ms >= 0) std::snprintf(ms, sizeof ms, " ms=%.1f", e.ms);
    if (e.reply_to) std::snprintf(re, sizeof re, " re=%llu.%s.%u", static_cast<unsigned long long>(e.epoch), dir(!e.c2s), e.reply_to);
    if (e.repeat > 1) std::snprintf(tail, sizeof tail, " repeated=%u over=%.1fs", e.repeat, e.last - e.at);
    std::snprintf(head, sizeof head, "side=%s slot=%u key=%llu.%s.%s%llu type=%s/0x%08x bytes=%s outcome=%s", side_name(side), slot,
                  static_cast<unsigned long long>(e.epoch), dir(e.c2s), e.local ? "L" : "", static_cast<unsigned long long>(e.id),
                  type_name(e.type), e.type, bytes, outcome_name(e.outcome));
    std::string out = std::string(head) + ms + re + tail;
    if (e.why[0]) out += std::string(" why=\"") + e.why + "\"";
    return out;
}

bool loud(Outcome o) { return o == Outcome::NoAnswer || o == Outcome::ToldOkDropped || o == Outcome::Lost || o == Outcome::UnknownType; }

// Under the lock. The ring, the counts and the (limited) log line of one record.
void add(State& s, const Event& e, double ms) {
    Player& p = player(s, e.slot);
    const double now = nxrt::log_elapsed();
    ++p.counts[e.type][static_cast<size_t>(e.outcome)];
    p.changed = true;

    Entry n;
    n.at = n.last = now;
    n.ms = ms;
    n.epoch = e.epoch;
    n.local = e.seq == 0;
    n.type = e.type;
    n.reply_to = e.reply_to;
    n.bytes = e.bytes;
    n.c2s = e.c2s;
    n.outcome = e.outcome;
    std::snprintf(n.why, sizeof n.why, "%s", e.why.c_str());
    if (n.local) {
        // A message the game sends every frame must not push everything else out of the ring.
        for (uint64_t back = 1; back <= 8 && back <= p.total; ++back) {
            Entry& q = p.ring[(p.total - back) % kRing];
            if (q.local && q.type == n.type && q.outcome == n.outcome && q.c2s == n.c2s && q.epoch == n.epoch && now - q.last <= kMergeSeconds &&
                std::string_view(q.why) == n.why) {
                ++q.repeat;
                q.last = now;
                n.id = q.id;
                break;
            }
        }
    }
    const bool merged = n.local && n.id != 0;
    if (!merged) {
        n.id = n.local ? ++s.local_id : e.seq;
        p.ring[p.total % kRing] = n;
        ++p.total;
    }

    Lines& l = p.lines[{e.type, static_cast<uint8_t>(e.outcome)}];
    if (now - l.window >= kLineWindow) {
        l.window = now;
        l.in_window = 0;
    }
    if (l.in_window >= (n.local ? kLinesUnsequenced : kLinesSequenced)) {
        ++l.left_out;
        ++p.left_out;
        return;
    }
    ++l.in_window;
    std::string text = line_of(s.side, seat(s, e.slot), n);
    if (l.left_out) text += " lines_left_out_before=" + std::to_string(l.left_out);
    l.left_out = 0;
    nxrt::logf(loud(e.outcome) ? LogLevel::Warn : LogLevel::Info, kTag, "ledger %s", text.c_str());
}

double take_open(Player& p, uint64_t epoch, bool c2s, uint32_t seq, uint32_t* type) {
    const auto it = p.open.find({epoch, c2s, seq});
    if (it == p.open.end()) return -1;
    const double ms = (qpc::seconds() - it->second.at) * 1000.0;
    if (type) *type = it->second.type;
    p.open.erase(it);
    return ms;
}

void summary(State& s, unsigned slot, const char* why) {
    slot = seat(s, slot);
    Player& p = player(s, slot);
    p.changed = false;
    p.summary_s = qpc::seconds();
    std::array<uint64_t, kOutcomes> all{};
    for (const auto& [type, n] : p.counts) {
        std::string t;
        for (size_t o = 0; o < kOutcomes; ++o) {
            all[o] += n[o];
            if (n[o]) t += std::string(" ") + outcome_name(static_cast<Outcome>(o)) + "=" + std::to_string(n[o]);
        }
        NXLOG_I(kTag, "ledger-summary side=%s slot=%u session=%08x (%s) type=%s/0x%08x%s", side_name(s.side), slot, p.session, why,
                type_name(type), type, t.c_str());
    }
    std::string t;
    for (size_t o = 0; o < kOutcomes; ++o)
        if (all[o]) t += std::string(" ") + outcome_name(static_cast<Outcome>(o)) + "=" + std::to_string(all[o]);
    NXLOG_I(kTag, "ledger-summary side=%s slot=%u session=%08x player='%s' (%s) all types:%s; %zu still open, %llu lines left out", side_name(s.side),
            slot, p.session, p.who.c_str(), why, t.empty() ? " none" : t.c_str(), p.open.size(), static_cast<unsigned long long>(p.left_out));
}

void abandon_locked(State& s, unsigned slot, uint64_t keep_epoch, const char* why) {
    Player& p = player(s, slot);
    for (auto it = p.open.begin(); it != p.open.end();) {
        const auto [epoch, c2s, seq] = it->first;
        if (keep_epoch && epoch == keep_epoch) {
            ++it;
            continue;
        }
        Event e;
        e.slot = slot;
        e.c2s = c2s;
        e.epoch = epoch;
        e.seq = seq;
        e.type = it->second.type;
        e.outcome = Outcome::Lost;
        e.why = why;
        const double ms = (qpc::seconds() - it->second.at) * 1000.0;
        it = p.open.erase(it);
        add(s, e, ms);
    }
}

std::string report() {
    State& s = st();
    std::unique_lock<std::mutex> lk(s.mu, std::try_to_lock);
    if (!lk) return "online message ledger: (busy)\n";
    std::string out = "online message ledger (" + std::string(side_name(s.side)) + ", the last " + std::to_string(static_cast<int>(kKeepSeconds)) + " s):\n";
    const double cutoff = nxrt::log_elapsed() - kKeepSeconds;
    char t[48];
    for (unsigned slot = 0; slot < kSlots; ++slot) {
        const Player& p = s.players[slot];
        if (!p.total) continue;
        uint64_t from = p.total > kRing ? p.total - kRing : 0;
        while (from < p.total && p.ring[from % kRing].last < cutoff) ++from;
        if (p.total - from > kReportLines) {
            out += "  slot " + std::to_string(slot) + ": " + std::to_string(p.total - from - kReportLines) + " older records left out\n";
            from = p.total - kReportLines;
        }
        for (uint64_t i = from; i < p.total; ++i) {
            std::snprintf(t, sizeof t, "  [%10.6f] ", p.ring[i % kRing].at);
            out += t + line_of(s.side, slot, p.ring[i % kRing]) + "\n";
        }
        for (const auto& [k, o] : p.open)
            out += "  still open: " + std::to_string(std::get<0>(k)) + "." + dir(std::get<1>(k)) + "." + std::to_string(std::get<2>(k)) + " " +
                   type_name(o.type) + "\n";
    }
    return out;
}

}  // namespace

const char* outcome_name(Outcome o) {
    switch (o) {
        case Outcome::Received: return "received";
        case Outcome::Sent: return "sent";
        case Outcome::Asked: return "sent-awaiting-answer";
        case Outcome::Handled: return "handled";
        case Outcome::AnsweredOk: return "answered-ok";
        case Outcome::AnsweredRefused: return "answered-refused";
        case Outcome::Answered: return "answered";
        case Outcome::RefusedByGate: return "refused-by-gate";
        case Outcome::UnknownType: return "unknown-type";
        case Outcome::NoAnswer: return "never-answered";
        case Outcome::ToldOkDropped: return "told-ok-but-dropped";
        case Outcome::ToldFailed: return "told-failed";
        case Outcome::Lost: return "lost";
        case Outcome::CoveredElsewhere: return "covered-by-another-path";
        case Outcome::kCount: break;
    }
    return "?";
}

const char* type_name(uint32_t type) {
    for (const auto& m : layout::kNetMessageNames)
        if (m.type_hash == type) return m.name;
    return "unknown";
}

uint32_t reply_type(uint32_t type) {
    for (const auto& m : layout::kNetMessageNames)
        if (m.type_hash == type) return m.reply;
    return 0;
}

void start(Side side) {
    static std::once_flag once;
    std::call_once(once, [] { diag_add_report(&report); });
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    s.side = side;
    s.own = kSlots - 1;
    for (Player& p : s.players) {
        p.total = 0;
        p.counts.clear();
        p.lines.clear();
        p.open.clear();
        p.left_out = 0;
        p.changed = false;
    }
    s.ticks = 0;
    s.ticks_s = 0;
    s.stalled = false;
}

void begin(unsigned slot, uint32_t session, const std::string& who) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (s.side == Side::Client) s.own = slot < kSlots - 1 ? slot : kSlots - 1;
    Player& p = player(s, slot);
    if (!p.who.empty()) {   // the player's old connection was replaced without an end
        abandon_locked(s, slot, 0, "a new session took the seat");
        summary(s, slot, "a new session took the seat");
    }
    p.session = session;
    p.who = who;
    p.counts.clear();
    p.open.clear();
    p.left_out = 0;
    p.changed = false;
    p.summary_s = qpc::seconds();
    NXLOG_I(kTag, "ledger-begin side=%s slot=%u session=%08x player='%s'", side_name(s.side), slot, session, who.c_str());
}

void end(unsigned slot, const char* why) {
    State& s = st();
    {
        std::lock_guard<std::mutex> lk(s.mu);
        Player& p = player(s, slot);
        if (p.who.empty() && p.counts.empty()) return;   // ended already
        abandon_locked(s, slot, 0, why);
        summary(s, slot, why);
        p.counts.clear();
        p.who.clear();
        p.changed = false;
    }
    nxrt::log_flush();
}

void record(const Event& e) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    add(s, e, -1);
}

void open(const Event& e) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    if (e.seq) player(s, e.slot).open[{e.epoch, e.c2s, e.seq}] = {qpc::seconds(), e.type};
    add(s, e, -1);
}

void close(const Event& e) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    add(s, e, take_open(player(s, e.slot), e.epoch, e.c2s, e.seq, nullptr));
}

void answered(const Event& reply, std::optional<bool> ok) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    Player& p = player(s, reply.slot);
    if (reply.reply_to) {
        const auto it = p.open.find({reply.epoch, !reply.c2s, reply.reply_to});
        const uint32_t want = it == p.open.end() ? 0 : reply_type(it->second.type);
        const bool is_reply = want && (want == reply.type || (want == layout::kMsgHashRespResUse && reply.type == layout::kMsgHashRespResUseLarge) ||
                                       (it->second.type == layout::kMsgHashReqGimmick && reply.type == layout::kMsgHashRespGimmickLarge));
        if (is_reply) {
            Event r;
            r.slot = reply.slot;
            r.c2s = !reply.c2s;
            r.epoch = reply.epoch;
            r.seq = reply.reply_to;
            r.outcome = !ok ? Outcome::Answered : *ok ? Outcome::AnsweredOk : Outcome::AnsweredRefused;
            r.why = reply.why;
            const double ms = take_open(p, r.epoch, r.c2s, r.seq, &r.type);
            add(s, r, ms);
        }
    }
    add(s, reply, -1);
}

void abandon(unsigned slot, uint64_t keep_epoch, const char* why) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    abandon_locked(s, slot, keep_epoch, why);
}

void tick() {
    State& s = st();
    bool flush = false;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        const double now = qpc::seconds();
        if (now - s.flush_s < 1.0) return;
        s.flush_s = now;
        for (unsigned slot = 0; slot < kSlots; ++slot) {
            Player& p = s.players[slot];
            for (auto it = p.open.begin(); it != p.open.end();) {
                if (now - it->second.at < kAnswerSeconds) {
                    ++it;
                    continue;
                }
                Event e;
                e.slot = slot;
                e.epoch = std::get<0>(it->first);
                e.c2s = std::get<1>(it->first);
                e.seq = std::get<2>(it->first);
                e.type = it->second.type;
                e.outcome = Outcome::NoAnswer;
                const double ms = (now - it->second.at) * 1000.0;
                it = p.open.erase(it);
                add(s, e, ms);
            }
            flush |= p.changed;
            if (p.changed && slot == seat(s, slot) && now - p.summary_s >= kSummarySeconds) summary(s, slot, "periodic");
        }
    }
    if (flush) nxrt::log_flush();
}

void watch(uint64_t game_ticks) {
    State& s = st();
    double still = 0;
    {
        std::lock_guard<std::mutex> lk(s.mu);
        const double now = qpc::seconds();
        if (game_ticks != s.ticks || !s.ticks_s) {
            if (s.stalled) NXLOG_W(kTag, "ledger: the game thread ticks again after %.1f s", now - s.ticks_s);
            s.ticks = game_ticks;
            s.ticks_s = now;
            s.stalled = false;
            return;
        }
        if (s.stalled || now - s.ticks_s < kStallSeconds || !game_ticks) return;
        s.stalled = true;
        still = now - s.ticks_s;
    }
    NXLOG_W(kTag, "ledger: the game thread has not ticked for %.1f s (tick %llu): the online messages before it follow", still,
            static_cast<unsigned long long>(game_ticks));
    const std::string text = report();
    for (size_t a = 0; a < text.size();) {
        const size_t b = std::min(text.find('\n', a), text.size());
        NXLOG_I(kTag, "ledger-stall %s", text.substr(a, b - a).c_str());
        a = b + 1;
    }
    nxrt::log_flush();
}

std::vector<std::string> tail(unsigned slot, size_t n) {
    State& s = st();
    std::lock_guard<std::mutex> lk(s.mu);
    const Player& p = player(s, slot);
    std::vector<std::string> out;
    const uint64_t have = std::min<uint64_t>(std::min<uint64_t>(p.total, kRing), n);
    char t[32];
    for (uint64_t i = p.total - have; i < p.total; ++i) {
        std::snprintf(t, sizeof t, "[%.3f] ", p.ring[i % kRing].at);
        out.push_back(t + line_of(s.side, seat(s, slot), p.ring[i % kRing]));
    }
    return out;
}

}  // namespace nxrt::games::pkp::world::ledger
