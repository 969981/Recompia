// SPDX-License-Identifier: GPL-3.0-or-later
// Passive observations only. Never replay a condition, even when it looks like a getter.
#include "world/server/pkp_world_why.h"

#include <array>
#include <atomic>
#include <charconv>
#include <map>
#include <mutex>
#include <unordered_map>

#include "core/pkp_guest.h"
#include "core/pkp_layout.h"
#include "core/pkp_tables.h"
#include "nxrt/log.h"
#include "nxrt/qpc.h"
#include "world/proto/pkp_world_proto.h"
#include "world/server/pkp_world_acting.h"

namespace nxrt::games::pkp::world::server::why {
namespace {
namespace L = layout;
using std::to_string;
constexpr uint64_t second = 1'000'000'000;
uint64_t base = 0;
std::vector<uint16_t> quests;
std::map<unsigned, std::string> gates;
struct Snapshot {
    std::vector<uint16_t> words;
    std::map<unsigned, std::string> rows;
};
std::mutex mu;
Snapshot published;
struct Wait {
    std::string progress;
    uint64_t due;
};
std::map<unsigned, Wait> waits;

// What the trace itself takes, for `why cost`: the three reads at the condition test and the sample of the story's look.
struct Cost {
    std::atomic<uint64_t> ns{0}, calls{0}, max_ns{0};
    void add(uint64_t from) {
        const uint64_t took = qpc::now_ns() - from;
        ns += took;
        ++calls;
        if (took > max_ns) max_ns = took;   // one writer
    }
    std::string text() const {
        const uint64_t n = calls, total = ns;
        return std::to_string(n) + " calls, " + std::to_string(total / 1000) + " us in all, " + std::to_string(n ? total / n : 0) + " ns each, longest " +
               std::to_string(max_ns / 1000) + " us";
    }
};
Cost read_cost, sample_cost;
const uint64_t cost_from = qpc::now_ns();

struct Answer {
    uint64_t at = 0, pass = 0;
    unsigned kind = 0;
    unsigned raw = 0, value = 0, tried = 0, yes = 0;
    int acting = -1;
};
struct Frame {
    uint64_t words;
    Answer answer;
};
thread_local std::array<Frame, 32> stack;
thread_local unsigned depth = 0;
thread_local uint64_t pass = 0;
thread_local std::unordered_map<uint64_t, Answer> answers;

void begin(const ::Ctx* c) {
    if (!depth) ++pass;
    if (depth < stack.size()) {
        auto& frame = stack[depth];
        frame = {c->x[2], {}};
        frame.answer.pass = pass;
        guest::read(frame.words, frame.answer.kind);
    }
    ++depth;
}

void raw(const ::Ctx* c) {
    if (depth && depth <= stack.size()) guest::read(c->x[19], stack[depth - 1].answer.raw);
}

void finish(const ::Ctx* c) {
    // Null conditions skip begin and return a null next pointer.
    if (!c->x[22] || !depth || --depth >= stack.size()) return;
    auto& f = stack[depth];
    if (f.words != c->x[20] || c->x[22] <= f.words || !guest::read(c->x[19], f.answer.value)) return;
    f.answer.at = qpc::now_ns();
    f.answer.acting = acting::current_slot();
    if (answers.size() >= 8192 && !answers.contains(f.words)) answers.clear();
    answers[f.words] = f.answer;
}

struct Last {
    uint64_t ns = 0;
    int slot = -1;
    unsigned seq = 0, arg = 0;
};
thread_local std::array<Last, L::kContentsListsCount> lists;
std::array<Last, 101> arrivals;
thread_local std::array<Last, 3> events;

std::string last(const Last& l) {
    if (!l.ns) return "null";
    return "{\"ms\":" + to_string(l.ns / 1000000) + ",\"slot\":" + to_string(l.slot) +
           ",\"seq\":" + to_string(l.seq) + ",\"arg\":" + to_string(l.arg) + "}";
}

// Small index for the log prefix. False children in alternatives are evidence, not a computed verdict.
std::string false_leaves;
unsigned record_id = 0;
std::string answer(uint64_t at, unsigned kind, uint64_t evaluation) {
    auto it = answers.find(at);
    if (it == answers.end() || it->second.kind != kind || it->second.pass != evaluation) return "\"value\":null,\"reason\":\"not observed; no replay (writes or player context possible)\"";
    const auto& a = it->second;
    if (!a.value && kind != L::kContentsCondAnd && kind != L::kContentsCondOr && false_leaves.size() < 240)
        false_leaves += (false_leaves.empty() ? "" : ",") + to_string(record_id) + "/" + to_string(kind);
    return "\"value\":" + to_string(a.value) + ",\"raw\":" + to_string(a.raw) + ",\"ms\":" + to_string(a.at / 1000000) +
           ",\"acting\":" + to_string(a.acting) + ",\"askedMask\":" + to_string(a.tried) + ",\"yesMask\":" + to_string(a.yes);
}

// Native leaf widths excluding kind and inversion, from the 3.0.0 skip switch. No predicate semantics.
const std::map<unsigned, unsigned> widths{
    {1, 1}, {10, 2}, {20, 4}, {25, 4}, {30, 3}, {31, 3}, {50, 2}, {1000, 1},
    {1010, 1}, {1020, 1}, {1030, 1}, {1040, 2}, {1130, 1}, {1132, 1}, {1150, 1}, {1200, 1},
    {1201, 1}, {1205, 1}, {1290, 2}, {1295, 8}, {1300, 3}, {1310, 2}, {1320, 1}, {1400, 1},
    {1401, 3}, {1402, 2}, {1403, 2}, {1410, 2}, {1450, 0}, {1500, 1}, {1510, 1}, {1515, 1},
    {1525, 1}, {1527, 1}, {1528, 1}, {1530, 0}, {1550, 1}, {1600, 2}, {2010, 3}, {2020, 3},
    {2021, 3}, {2025, 1}, {2100, 1}, {2101, 1}, {2110, 2}, {2120, 0}, {2155, 1}, {2160, 1},
    {2165, 2}, {2170, 1}, {2172, 1}, {2180, 3}, {2185, 0}, {2190, 1}, {2200, 1}, {2220, 3},
    {2280, 1}, {2285, 1}, {2410, 1}, {2450, 0}, {2500, 2}, {2510, 2}, {2515, 1}, {2580, 3},
    {2585, 2}, {2590, 2}, {2600, 2}, {2605, 2}, {2615, 2}, {2620, 2}, {2625, 0}, {2627, 3},
    {2630, 1}, {2635, 1}, {2700, 1}, {2800, 2}, {2820, 1}, {2821, 1}, {2825, 1}, {2830, 1},
    {2850, 0}, {2900, 3}, {2910, 3}, {2912, 4}, {2914, 7}, {2915, 8}, {2920, 3}, {2925, 8},
    {2930, 6}, {2935, 2}, {2940, 3}, {2945, 1}, {2956, 2}, {3000, 6}, {3010, 7}, {3200, 2},
    {3201, 2}, {3250, 4}, {3300, 4}, {3301, 4}, {3410, 4}, {3710, 3}, {3750, 1},
};

bool node(uint64_t& at, uint64_t end, unsigned level, std::string& out, uint64_t evaluation = 0) {
    uint32_t w[4]{};
    if (level > 24 || at > end || end - at < 8 || !guest::read(at, w, 8) || w[1] > 1) return false;
    if (!level) {
        const auto it = answers.find(at);
        if (it != answers.end() && it->second.kind == w[0]) evaluation = it->second.pass;
    }
    out += "{\"kind\":" + to_string(w[0]) + ",\"invert\":" + to_string(w[1]) + "," + answer(at, w[0], evaluation);
    if (w[0] == L::kContentsCondAnd || w[0] == L::kContentsCondOr) {
        if (end - at < 16 || !guest::read(at, w, 16) || w[3] > (end - at - 16) / 4) return false;
        at += 16;
        const auto limit = at + 4 * w[3];
        out += ",\"children\":[";
        for (unsigned i = 0; i < w[2]; ++i) {
            if (i) out += ",";
            if (!node(at, limit, level + 1, out, evaluation)) return false;
        }
        out += "]}";
        return at == limit;
    }
    auto it = widths.find(w[0]);
    if (it == widths.end() || end - at < 8 + 4 * it->second) return false;
    at += 8;
    out += ",\"args\":[";
    for (unsigned i = 0; i < it->second; ++i, at += 4) {
        uint32_t arg;
        if (!guest::read(at, arg)) return false;
        out += (i ? "," : "") + to_string(arg);
    }
    out += "]";
    if (w[0] == L::kCondTalked) out += ",\"talk\":" + last(events[0]);
    if (w[0] == L::kCondSceneEnded) out += ",\"sceneEnd\":" + last(events[1]) + ",\"sceneRequest\":" + last(arrivals[100]);
    if (w[0] == L::kCondIdEnded) out += ",\"eventEnd\":" + last(events[2]);
    out += "}";
    return true;
}

// Trigger list numbers in the native posting wrappers. A client arrival need not reach the wrapper.
unsigned wire_kind(unsigned list) {
    using K = proto::StoryNoticeKind;
    switch (list) {
        case 8: return unsigned(K::Placed);
        case 10: return unsigned(K::Broken);
        case 14: case 15: return unsigned(K::Used);
        case 20: return unsigned(K::AbilityHit);
        case 30: return unsigned(K::PcPage);
        case 31: return unsigned(K::Got);
        default: return 0;
    }
}

using Triggers = std::unordered_map<uint64_t, std::string>;
Triggers triggers(uint64_t sc) {
    Triggers result;
    for (unsigned i = 3; i < lists.size(); ++i) {
        const auto list = sc + L::kContentsLists + i * L::kContentsListSize;
        uint64_t n;
        uint32_t count;
        if (!guest::read(list + L::kContentsListCount, count) || count > L::kContentsPoolMax ||
            !guest::read(list + L::kContentsListFirst, n)) continue;
        for (unsigned j = 0; j < count && n && n != list; ++j) {
            uint64_t rec;
            if (!guest::read(n, rec) || !guest::read(n + L::kContentsNodeNext, n)) break;
            auto& text = result[rec];
            if (!text.empty()) text += ",";
            text += "{\"list\":" + to_string(i) + ",\"lastNative\":" + last(lists[i]);
            if (const auto kind = wire_kind(i))
                text += ",\"kind\":" + to_string(kind) + ",\"lastRequest\":" + last(arrivals[kind]);
            text += "}";
        }
    }
    return result;
}

unsigned content(::Ctx* c, unsigned id) {
    const unsigned zone = id <= 800 ? (id - 1) / 160 : 5 + (id - 801) / 200;
    const unsigned index = id - (zone < 5 ? zone * 160 : 800 + (zone - 5) * 200);
    const auto row = tables::row(c, base, L::kQuestTables[zone], index);
    const auto data = row ? guest::deref(row + 8) : 0;
    uint16_t key = 0;
    if (data) guest::read(data + L::kQuestContentId, key);
    return key;
}

std::string steps(uint64_t e, const Triggers& by_record, std::string& progress
#if NXRT_TESTTOOLS
                  , std::string* ran_out = nullptr
#endif
) {
    uint32_t count;
    if (!e || !guest::read(e + L::kContentsEntryRecCount, count) || count > L::kContentsPoolMax) {
#if NXRT_TESTTOOLS
        if (ran_out) *ran_out = "null";
#endif
        return "null";
    }
    std::string result = "[";
#if NXRT_TESTTOOLS
    std::string ran = "[";
#endif
    for (unsigned i = 0; i < count; ++i) {
        uint64_t rec;
        if (!guest::read(e + L::kContentsEntryRecs + i * 8, rec) || !rec || !guest::ok(rec, L::kContentsPoolRecSize)) {
#if NXRT_TESTTOOLS
            if (ran_out) *ran_out = "null";
#endif
            return "null";
        }
        const auto state = guest::rd<uint16_t>(rec + L::kContentsRecState);
        const auto p = guest::rd<uint64_t>(rec + L::kContentsRecProgress);
        uint8_t phase = 0;
        if (p && !guest::read(p + L::kContentsProgState, phase)) {
#if NXRT_TESTTOOLS
            if (ran_out) *ran_out = "null";
#endif
            return "null";
        }
        if ((guest::rd<uint8_t>(rec + L::kContentsRecOff) & 3) || (state & 1) || phase == L::kContentsProgSpent) {
#if NXRT_TESTTOOLS
            if (ran_out) {
                uint32_t id = 0;
                uint16_t runs = 0;
                uint64_t at = 0;
                if (guest::read(rec + L::kContentsRecRuns, runs) && runs > 0 &&
                    guest::read(rec + L::kContentsRecId, id) && guest::read(rec + L::kContentsRecCond, at)) {
                    std::string tree;
                    const auto saved_false = false_leaves.size();
                    const bool ok = at && guest::ok(at, 8) && node(at, at + 16384, 0, tree);
                    false_leaves.resize(saved_false);
                    if (ran.size() > 1) ran += ",";
                    ran += "{\"record\":" + to_string(id) + ",\"phase\":" + to_string(phase) +
                           ",\"runs\":" + to_string(runs) + ",\"condition\":" +
                           (ok ? tree : at ? "{\"error\":\"unknown span\"}" : "null") + "}";
                }
            }
#endif
            continue;
        }
        const auto id = guest::rd<uint32_t>(rec + L::kContentsRecId);
        const auto runs = guest::rd<uint16_t>(rec + L::kContentsRecRuns);
        const auto header = "{\"record\":" + to_string(id) + ",\"state\":" + to_string(state) +
                            ",\"phase\":" + to_string(phase) + ",\"runs\":" + to_string(runs);
        progress += header;
        if (result.size() > 1) result += ",";
        result += header + ",\"triggers\":[";
        if (auto it = by_record.find(rec); it != by_record.end()) result += it->second;
        uint64_t at = guest::rd<uint64_t>(rec + L::kContentsRecCond);
        record_id = id;
        std::string tree;
        const bool ok = at && node(at, at + 16384, 0, tree);
        result += "],\"condition\":" + (ok ? tree : at ? "{\"error\":\"unknown span\"}" : "null") + "}";
    }
#if NXRT_TESTTOOLS
    if (ran_out) *ran_out = ran + "]";
#endif
    return result + "]";
}

std::string state(unsigned id, uint16_t word) {
    return "{\"quest\":" + to_string(id) + ",\"state\":" + to_string(word & 255) + ",\"word\":" + to_string(word) + ",\"flag\":" + to_string((word >> 8) & 1);
}
}  // namespace

bool open(uint16_t word) { return (word & 255) > 1 && (word & 255) < L::kQuestDone; }

void install(uint64_t b) {
    if (L::kWhyBegin) base = b;
}

void unload() {
    if (quests.empty() && answers.empty() && waits.empty() && !depth) return;
    quests.clear();
    answers.clear();
    waits.clear();
    depth = 0;
    std::lock_guard lock(mu);
    published = {};
}

void reset() {
    unload();
    base = 0;
    lists = {};
    events = {};
    arrivals = {};
}

void words(const std::vector<uint16_t>& qs) { if (base) quests = qs; }
void begin_sample() { gates.clear(); }

void timed(unsigned id) {
    auto& g = gates[id];
    if (!g.empty()) g += ",";
    g += "{\"timed\":true}";
}

void gate(unsigned id, bool start, bool told, bool met, uint64_t out) {
    auto& g = gates[id];
    if (!g.empty()) g += ",";
    g += "{\"start\":" + to_string(start) + ",\"noticeOnly\":" + to_string(told) + ",\"met\":" + to_string(met) +
         ",\"type\":" + to_string(guest::rd<uint8_t>(out)) + ",\"raw16\":[";
    for (unsigned i = 2; i < 16; i += 2) g += (i == 2 ? "" : ",") + to_string(guest::rd<uint16_t>(out + i));
    g += "]}";
}

void asked(unsigned slot, bool yes) {
    if (!depth || depth > stack.size() || slot >= 32) return;
    auto& a = stack[depth - 1].answer;
    a.tried |= 1u << slot;
    if (yes) a.yes |= 1u << slot;
}

void received(unsigned kind, unsigned slot, unsigned seq, unsigned arg) {
    if (kind < arrivals.size()) arrivals[kind] = {qpc::now_ns(), int(slot), seq, arg};
}

void native(uint64_t sc, uint64_t list) {
    if (!base || !sc) return;
    const auto delta = list - sc - L::kContentsLists;
    const auto i = delta / L::kContentsListSize;
    if (i >= lists.size() || delta % L::kContentsListSize) return;
    uint32_t kind;
    if (!guest::read(sc + L::kContentsNoticeKind, kind)) return;
    Last l{qpc::now_ns(), acting::current_slot(), 0, kind};
    lists[i] = l;
    uint16_t arg;
    if (kind == 1 && guest::read(sc + L::kWhyTalk, arg)) events[0] = {l.ns, l.slot, 0, arg};
    if (kind == 2) {
        if (guest::read(sc + L::kWhyScene, arg) && arg) events[1] = {l.ns, l.slot, 0, arg};
        if (guest::read(sc + L::kWhyEvent, arg) && arg) events[2] = {l.ns, l.slot, 0, arg};
    }
}

void sample(::Ctx* c, uint64_t gm) {
    if (!base || quests.empty()) return;
    const uint64_t sc = guest::deref(gm + L::kContentsScheduler);
    std::map<unsigned, uint64_t> loaded;
    uint32_t n;
    if (sc && guest::read(sc + L::kContentsActive, n) && n <= L::kContentsEntryCount) {
        for (unsigned i = 0; i < n; ++i) {
            uint64_t e;
            uint32_t status;
            if (guest::read(sc + L::kContentsActiveList + i * 8, e) && e && guest::read(e + L::kContentsEntryStatus, status) &&
                status == L::kContentsEntryLoaded) loaded[guest::rd<uint16_t>(e + L::kContentsEntryId)] = e;
        }
    }
    const uint64_t from = qpc::now_ns();
    struct Timed {
        uint64_t from;
        ~Timed() { sample_cost.add(from); }
    } timed_sample{from};
    const auto by_record = sc ? triggers(sc) : Triggers{};
    const auto now = qpc::now_ns();
    Snapshot next{quests, {}};
    unsigned budget = 2;
    for (unsigned id = 1; id < quests.size(); ++id) {
        if (!open(quests[id])) { waits.erase(id); continue; }
        const auto key = content(c, id);
        auto row = state(id, quests[id]) + ",\"content\":" + to_string(key) + ",\"gates\":[" + gates[id] + "]";
        auto progress = row;
        false_leaves.clear();
        if (!key || !loaded.contains(key)) row += ",\"reason\":\"content unavailable or not loaded\"";
#if NXRT_TESTTOOLS
        std::string ran;
        const auto pending = steps(key ? loaded[key] : 0, by_record, progress, &ran);
        row += ",\"ms\":" + to_string(now / 1000000) + ",\"steps\":" + pending +
               ",\"ran_steps\":" + ran + "}";
#else
        row += ",\"ms\":" + to_string(now / 1000000) + ",\"steps\":" + steps(key ? loaded[key] : 0, by_record, progress) + "}";
#endif
        auto& w = waits[id];
        if (w.progress != progress) w = {progress, now + 90 * second};
        if (budget && now >= w.due) {
            NXLOG_I(proto::kTag, "why unchanged quest=%u false(record/kind)=[%s] %.1400s%s", id, false_leaves.c_str(), row.c_str(), row.size() > 1400 ? " ... see gather-logs" : "");
            w.due = now + 300 * second;
            --budget;
        }
        next.rows.emplace(id, std::move(row));
    }
    std::lock_guard lock(mu);
    published = std::move(next);
}

bool json(unsigned id, std::string* out) {
    std::lock_guard lock(mu);
    if (id >= published.words.size()) return false;
    if (id) {
        const auto it = published.rows.find(id);
        *out = it == published.rows.end() ? state(id, published.words[id]) + "}" : it->second;
        return true;
    }
    *out = "[";
    for (const auto& [key, row] : published.rows) {
        if (out->size() > 1) *out += ",";
        *out += row;
    }
    *out += "]";
    return true;
}

std::vector<std::string> lines(const std::string& arg) {
    if (arg == "cost")
        return {"why cost over " + to_string((qpc::now_ns() - cost_from) / second) + " s: condition reads " + read_cost.text(),
                "why cost: samples " + sample_cost.text()};
    if (!arg.empty()) {
        unsigned id = 0;
        const auto end = arg.data() + arg.size();
        const auto parsed = std::from_chars(arg.data(), end, id);
        if (parsed.ec != std::errc{} || parsed.ptr != end || !id || id > L::kQuestWordCount) return {"why [quest id 1.." + to_string(L::kQuestWordCount) + "]"};
        std::string row;
        return {json(id, &row) ? "why " + row : "why: no current snapshot"};
    }
    std::lock_guard lock(mu);
    if (published.words.empty()) return {"why: no current snapshot"};
    if (published.rows.empty()) return {"why: no open quests"};
    std::vector<std::string> out;
    for (const auto& [id, row] : published.rows) out.push_back("why " + row);
    return out;
}

}  // namespace nxrt::games::pkp::world::server::why

// The game's condition test (server_why_300.py): at its first read of a condition, before an inversion and with the answer written.
namespace why = nxrt::games::pkp::world::server::why;
namespace {
void timed_read(const ::Ctx* c, void (*act)(const ::Ctx*)) {
    if (!why::base) return;
    const uint64_t from = nxrt::qpc::now_ns();
    act(c);
    why::read_cost.add(from);
}
}  // namespace
extern "C" void pkp_why_begin(const ::Ctx* c) { timed_read(c, &why::begin); }
extern "C" void pkp_why_raw(const ::Ctx* c) { timed_read(c, &why::raw); }
extern "C" void pkp_why_answer(const ::Ctx* c) { timed_read(c, &why::finish); }
