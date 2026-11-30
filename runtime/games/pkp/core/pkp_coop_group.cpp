// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: seamless co-op's group record (pkp_coop_internal.h group). The shared save fields whose truth is the authority's,
// held in our own memory with sequence numbers and brought into the save of every process at every area load and on change.
//
// Why (modding-docs coop-v2/sync-overhaul PLAN.md 3.1-3.3, RE-Q1-Q2-stage-entry.md): an area move is, on every process, a save
// (maybe: the pre-trip save at GM+0x78 needs mask bit 28, and its result is not looked at), a reset of the save block and a reload
// of CMNDAT. So a value that only save memory held can go back to the last disk save at any move, on the authority too, and a
// member's copy of a field the authority's story wrote was only as good as the last message. The record holds those fields outside
// save memory; save memory is only where they are applied. Between sessions it lives in the group-state file, which travels with
// the save copy (pkp_coop_groupfile.cpp).
//
// The fields (CMNDAT, save root R +; offsets checked in the m_story serializer 0x5d7520 and the writers, gate G3 in
// RE-Q7-Q8-fields.md section 8):
//   1 town flags     R+0x4a27cc  u8 per chara index, 0x400 (m_charaTownFlag): effects 0x06 (bit 3) and 0x37 (bit 6) set or clear,
//                                story-line step action 6 (0x10c270) bit 0; the talk conditions and 0x115ee4 read it live (bit 4, a
//                                move pending, is acted on only by 0x115ee4, which skips a visitor: harmless as copied)
//   2 town targets   R+0x4a32e0  u8 per chara index, 0x400 (m_targetStageForEnableMoveStage): step action 6 writes 0
//   3 stage flags    R+0x4a26cc  8 bytes per stage 0..31 (m_storyStageUniqueFlag): effects 0x2d (bit 2) and 0x38 (bit 3) set or
//                                clear the byte of the running process's stage GM+0x18 (0x11b4a0, 0x123160)
//   4 mission UI     R+0x4a4100  u8 per mission row 1..200 (m_storyQuestUIState): the quest UI rows of a played scene, moved to 3
//                                or 5 by 0x1188c0
//   5 trainer level  R+0x4a4400  u8 (m_trainerLevel): story-line step action 5 (0x10c248, += 1); the rank condition 0xaf0 reads it
//   6 story flags    R+0x4a26c8  flags 1..20, bit n & 7 of byte n >> 3 (m_storyCtrlFlag): contents action 0xbbd (0x12c46c) sets
//                                at value 1, clears otherwise; contents condition 0x32 reads it
// Not here: m_storyStageState R+0x4a2bcc (8 bytes per stage). Its bit 0 is half of a pair with the stage's building object state:
// contents action 0x122a (0x12e1d0) and 0x44a724 set the object's state through vt+0x2b0 and then the bit, on the process that runs
// them (0x114c1c reads the bit). The authority's bit alone would leave bit and building apart on a member, so it waits for the
// two-way fields (slice 3b).
// Every one is "authority + sequence, never union" (PLAN.md 3.5): each has a writer that clears or lowers it. The trainer level is
// an ordered value whose join maximum the story lines give (the authority steps every line a member is ahead on,
// pkp_coop_events.cpp), so it is the authority's too. None of the six has a visitor mirror (RE-Q7-Q8-fields.md 2.1: a member's
// readers read its own save for all of them), so the apply writes the own save; a field with one (mirror != 0) is written in both
// copies on a visitor, so its readers see it and the member's save keeps it (PLAN.md 3.4 rule 3).
//
// Who does what:
//   the authority  keeps the record. At loader state 0xc of each of its area loads (0xb2874, on_stage_data) it applies the record
//                  to its save: a move whose pre-trip save did not run reloaded older bytes. That is after the CMNDAT read and before
//                  the stage start 0xb2920, whose story lines run their step 0 actions (0xb2f00 -> 0x10aaa8 -> 0x10afc0: stage
//                  flags, the trainer level's +1, the town record) on the record's bytes, and before 0xb4240 replays the messages
//                  its trip window held (a member's StoryFlagSet writes its save there). So what the load writes lands on top and
//                  the next look takes it. At each look outside its trip window with its player in the world, it reads its save,
//                  and a field that changed takes the next sequence number and goes to the members (GroupState: the changed
//                  fields, and all of them at a member's pull and every kAllEvery). Its first load seeds the record: from the
//                  group-state file when the save has one, else from its own save. It keeps the record while it plays alone (the
//                  next session and the file use it).
//   a member       keeps the authority's copy (each field the newest sequence), applies it at each 0xb4240 (after the held
//                  GroupState messages ran, so the copy is the newest) and, once a frame at a safe moment (it can walk and talks to
//                  no one; the story flags at any moment), wherever its save differs: its own writers (the story's contents
//                  actions that run on its process, its replayed steps) are put back to the group's. Bits it asked the authority
//                  to set (a story flag: StoryFlagSet) are held set over the copy until the copy has them or kHoldFor passes
//                  (hold(); a load that lost them gets them back). Its copy is dropped when it joins or leaves a session: the next
//                  copy comes from the next pull.
// A member never changes the record; only the authority's save does.
#include "core/pkp_coop_internal.h"
#include "core/pkp_guest.h"
#include "core/pkp_journal.h"
#include "core/pkp_layout.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <iterator>
#include <vector>

#include "nxrt/log.h"
#include "nxrt/qpc.h"

namespace nxrt::games::pkp::coop::group {

namespace {

constexpr const char* kTag = "pkp";

// Flags 1..20 of m_storyCtrlFlag (bits 1..20 of the four bytes read as one u32), byte by byte.
constexpr uint8_t kStoryFlagMask[layout::kStoryFlagBytes] = {0xfe, 0xff, 0x1f, 0x00};

struct Field {
    Domain id;
    const char* name;
    uint64_t own;          // save root +: the field's first byte in this process's own save
    uint64_t mirror;       // save root +: the copy a visitor's readers read (0: none)
    size_t size;
    const uint8_t* mask;   // per byte, the bits that are the group's (nullptr: every bit)
    bool live;             // a member writes it at any moment, not only when it can walk and talks to no one: its readers test
                           // the bit live and no screen caches it (RE-Q7-Q8-fields.md 2.2: the story flags, contents condition 0x32)
};
constexpr Field kFields[] = {
    {Domain::TownFlags, "town flags", layout::kSaveTownFlags, 0, layout::kTownRecordBytes, nullptr, false},
    {Domain::TownTargets, "town targets", layout::kSaveTownTargets, 0, layout::kTownRecordBytes, nullptr, false},
    {Domain::StageFlags, "stage flags", layout::kSaveStageFlags, 0, layout::kStageFlagsBytes, nullptr, false},
    {Domain::MissionUi, "mission UI", layout::kSaveMissionUi, 0, layout::kMissionUiBytes, nullptr, false},
    {Domain::TrainerLevel, "trainer level", layout::kSaveTrainerLevel, 0, 1, nullptr, false},
    {Domain::StoryFlags, "story flags", layout::kSaveStoryFlags, 0, layout::kStoryFlagBytes, kStoryFlagMask, true},
};
constexpr size_t kCount = std::size(kFields);
static_assert(kCount == kDomainCount, "a row per domain");
constexpr bool ids_in_order() {
    for (size_t i = 0; i < kCount; ++i)
        if (static_cast<size_t>(kFields[i].id) != i + 1) return false;
    return true;
}
static_assert(ids_in_order(), "domain d is row d - 1");
constexpr size_t kMaxBytes = layout::kTownRecordBytes;
static_assert(layout::kStageFlagsBytes <= kMaxBytes && layout::kMissionUiBytes <= kMaxBytes, "every field fits a copy");

constexpr double kLookEvery = 1.0;   // the authority's look for changes
constexpr double kAllEvery = 30.0;   // every field to the members again
constexpr double kHoldFor = 20.0;    // a member's asked set kept over the copy at most this long (the authority may have cleared it)
constexpr double kLogGap = 30.0;     // a member's "put back" line, at most once per this many seconds per field

struct Copy {
    bool have = false;
    uint64_t seq = 0;   // the record's sequence when this field last changed
    std::array<uint8_t, kMaxBytes> bytes{};   // masked: the bits outside the field's mask are 0
};

// A member: bits it asked the authority to set, kept set over the copy until the copy has them or `until` passes.
struct Hold {
    std::array<uint8_t, kMaxBytes> mask{};
    std::array<double, kMaxBytes> until{};
};

std::array<double, kCount> never() {
    std::array<double, kCount> a;
    a.fill(-1e9);
    return a;
}

struct State {
    Copy rec[kCount];            // the authority: the record; a member: the authority's copy
    uint64_t seq = 0;            // the record's sequence (the highest field sequence)
    bool seeded = false;         // the authority: the record exists
    bool authority = false;      // the side the record is kept for
    // The authority's sends.
    uint64_t sent[kCount] = {};  // per field: the sequence the members were last sent
    bool send_all = true;
    double look_at = -1e9, all_at = -1e9;
    // A member.
    Hold holds[kCount];
    std::array<double, kCount> logged_at = never();
    unsigned unlogged[kCount] = {};
};
State& st() {
    static State s;
    return s;
}

uint8_t mask_of(const Field& f, size_t j) { return f.mask ? f.mask[j] : 0xff; }

uint64_t save_root() { return guest::rd<uint64_t>(base() + layout::kSaveRoot); }

bool field_ok(uint64_t root, const Field& f) {
    return root && guest::ok(root + f.own, f.size) && (!f.mirror || guest::ok(root + f.mirror, f.size));
}

// The field's group bits as this process's own save holds them.
void read_field(uint64_t root, const Field& f, uint8_t* out) {
    std::memcpy(out, reinterpret_cast<const void*>(root + f.own), f.size);
    for (size_t j = 0; j < f.size; ++j) out[j] &= mask_of(f, j);
}

// The record runs on this process's own side: in a session the authority, outside one the launch's host (its world is the group's).
bool acting_authority() { return link::in_session() ? link::is_authority() : role() == CoopRole::Host; }

bool member_here() { return link::in_session() && !link::is_authority() && (session_bits() & layout::kSessionVisitor); }

bool safe_now(bool in_game) { return session::can_walk(in_game) && !talk::talking(); }

// Field i of the record into the save (and its mirror on a visitor), a member's held bits set; how many bytes changed.
size_t apply_field(uint64_t root, size_t i, double now) {
    const Field& f = kFields[i];
    const Copy& r = st().rec[i];
    Hold& h = st().holds[i];
    const bool mirror = f.mirror && (session_bits() & layout::kSessionVisitor);
    size_t written = 0;
    for (size_t j = 0; j < f.size; ++j) {
        const uint8_t m = mask_of(f, j);
        if (!m) continue;
        const uint64_t at = root + f.own + j;
        const uint8_t here = guest::rd<uint8_t>(at);
        uint8_t keep = 0;
        if (h.mask[j]) {
            if (now >= h.until[j] || (r.bytes[j] & h.mask[j]) == h.mask[j]) h.mask[j] = 0;   // the copy has them, or given up
            else keep = h.mask[j];
        }
        const uint8_t take = m & static_cast<uint8_t>(~keep);
        const uint8_t want = static_cast<uint8_t>((here & ~take) | (r.bytes[j] & take) | keep);
        if (want != here) {
            guest::wr<uint8_t>(at, want);
            ++written;
        }
        if (mirror) {
            const uint64_t mat = root + f.mirror + j;
            const uint8_t was = guest::rd<uint8_t>(mat);
            const uint8_t now_m = static_cast<uint8_t>((was & ~take) | (r.bytes[j] & take) | keep);
            if (now_m != was) guest::wr<uint8_t>(mat, now_m);
        }
    }
    return written;
}

// Every field the record has, into the save; how many bytes changed (fields: how many fields had one).
size_t apply_all(uint64_t root, size_t* fields) {
    const double now = qpc::seconds();
    size_t bytes = 0;
    *fields = 0;
    for (size_t i = 0; i < kCount; ++i) {
        if (!st().rec[i].have || !field_ok(root, kFields[i])) continue;
        const size_t n = apply_field(root, i, now);
        bytes += n;
        *fields += n != 0;
    }
    return bytes;
}

// ---- the record's image: the GroupState body and the group-state file's (u64 record sequence, u8 count n, then n times: u8
// field, u64 its sequence, u16 its size, its masked bytes) ----

void put_image(wire::Writer& w, const bool* which) {
    State& s = st();
    uint8_t n = 0;
    for (size_t i = 0; i < kCount; ++i) n += which[i] && s.rec[i].have;
    w.u64(s.seq).u8(n);
    for (size_t i = 0; i < kCount; ++i) {
        if (!which[i] || !s.rec[i].have) continue;
        w.u8(static_cast<uint8_t>(kFields[i].id)).u64(s.rec[i].seq).u16(static_cast<uint16_t>(kFields[i].size));
        w.bytes(s.rec[i].bytes.data(), kFields[i].size);
    }
}

// False when the image is cut short or names a field or a size this build does not have (no older layout is read).
bool get_image(wire::Reader& r, Copy* out, uint64_t* seq) {
    *seq = r.u64();
    const uint8_t n = r.u8();
    for (uint8_t k = 0; k < n && r.ok(); ++k) {
        const uint8_t id = r.u8();
        const uint64_t fseq = r.u64();
        const uint16_t size = r.u16();
        if (id < 1 || id > kCount || size != kFields[id - 1].size) return false;
        Copy& c = out[id - 1];
        r.bytes(c.bytes.data(), size);
        for (size_t j = 0; j < size; ++j) c.bytes[j] &= mask_of(kFields[id - 1], j);
        c.have = true;
        c.seq = fseq;
    }
    return r.ok();
}

void forget(State& s) {
    for (Copy& c : s.rec) c = Copy{};
    for (Hold& h : s.holds) h = Hold{};
    s.seq = 0;
    s.seeded = false;
}

// The authority's record made: from the group-state file when the save has one (written into the save at once), else from the save.
void seed(uint64_t root, const char* at) {
    State& s = st();
    std::vector<uint8_t> image;
    Copy file[kCount];
    uint64_t file_seq = 0;
    bool from_file = false;
    if (groupfile::read(&image)) {
        wire::Reader r(image.data(), image.size());
        from_file = get_image(r, file, &file_seq);
        if (!from_file) NXLOG_W(kTag, "Co-op group: the group-state file does not hold this build's record; the record starts from this save");
    }
    size_t missing = 0;
    for (size_t i = 0; i < kCount; ++i) {
        if (from_file && file[i].have) {
            s.rec[i] = file[i];
            continue;
        }
        if (!field_ok(root, kFields[i])) continue;
        Copy& c = s.rec[i];
        read_field(root, kFields[i], c.bytes.data());
        c.have = true;
        c.seq = from_file ? file_seq : 1;
        missing += from_file;
    }
    s.seq = from_file ? file_seq : 1;
    s.seeded = true;
    s.authority = true;
    s.send_all = true;
    size_t fields = 0;
    const size_t bytes = from_file ? apply_all(root, &fields) : 0;
    journal::Rec rec(journal::Area::Sync, "group seed");
    rec.in("at=%s from=%s", at, from_file ? "the group-state file" : "this save")
        .out("%zu fields, sequence %llu; %zu bytes in %zu fields written into the save", kCount, static_cast<unsigned long long>(s.seq),
             bytes, fields);
    if (missing) rec.note("%zu fields were not in the file: taken from this save", missing);
}

// The authority: every field its save changed since the last look takes the next sequence.
void look(uint64_t root) {
    State& s = st();
    for (size_t i = 0; i < kCount; ++i) {
        const Field& f = kFields[i];
        if (!field_ok(root, f)) continue;
        std::array<uint8_t, kMaxBytes> now{};
        read_field(root, f, now.data());
        Copy& c = s.rec[i];
        if (c.have && !std::memcmp(c.bytes.data(), now.data(), f.size)) continue;
        size_t differ = 0;
        for (size_t j = 0; j < f.size; ++j) differ += now[j] != c.bytes[j];
        c.bytes = now;
        c.have = true;
        c.seq = ++s.seq;
        journal::Rec(journal::Area::Sync, "group change")
            .in("%s: %zu bytes", f.name, differ)
            .out("sequence %llu", static_cast<unsigned long long>(c.seq));
    }
}

// The authority: the fields the members were not sent yet (all of them when due).
void send(double now) {
    State& s = st();
    if (!link::is_authority() || !link::member_count()) return;
    const bool whole = s.send_all;
    const bool all = whole || now - s.all_at >= kAllEvery;
    bool which[kCount] = {};
    size_t n = 0;
    for (size_t i = 0; i < kCount; ++i) {
        which[i] = s.rec[i].have && (all || s.rec[i].seq > s.sent[i]);
        n += which[i];
    }
    if (!n) return;
    wire::Writer w(link::self());
    put_image(w, which);
    link::to_members(wire::Type::GroupState, w.take());
    for (size_t i = 0; i < kCount; ++i)
        if (which[i]) s.sent[i] = s.rec[i].seq;
    if (all) {
        s.send_all = false;
        s.all_at = now;
    }
    journal::Rec(journal::Area::Sync, "group send")
        .in("%zu fields, sequence %llu", n, static_cast<unsigned long long>(s.seq))
        .out("to %zu members (%s)", link::member_count(),
             whole ? "the whole record" : all ? "every field again" : "a change");
}

// A member: the copy into its save wherever it differs (a line per field at most every kLogGap); outside a safe moment only the
// live fields.
void take(uint64_t root, bool safe) {
    State& s = st();
    const double now = qpc::seconds();
    for (size_t i = 0; i < kCount; ++i) {
        if (!s.rec[i].have || (!safe && !kFields[i].live) || !field_ok(root, kFields[i])) continue;
        const size_t n = apply_field(root, i, now);
        if (!n) continue;
        ++s.unlogged[i];
        if (now - s.logged_at[i] < kLogGap) continue;
        NXLOG_I(kTag, "Co-op group: %s: %zu bytes here differed from the group's record (sequence %llu) and are put back (%u writes since "
                "the last line)", kFields[i].name, n, static_cast<unsigned long long>(s.rec[i].seq), s.unlogged[i]);
        s.logged_at[i] = now;
        s.unlogged[i] = 0;
    }
}

// The record into the save at a load (the journal line names where, the area entry it belongs to, and whose). The authority's
// apply at loader state 0xc comes before that entry's 0xb4240 counts it: it prints the coming epoch.
void apply_at(uint64_t root, const char* at, bool authority) {
    State& s = st();
    size_t fields = 0;
    const size_t bytes = apply_all(root, &fields);
    size_t have = 0;
    for (const Copy& c : s.rec) have += c.have;
    journal::Rec(journal::Area::Sync, "group apply")
        .in("at=%s epoch=%u role=%s record=%llu fields=%zu", at, entry::epoch() + (authority ? 1 : 0), authority ? "host" : "member",
            static_cast<unsigned long long>(s.seq), have)
        .out("%zu bytes in %zu fields written into the save", bytes, fields)
        .note(bytes ? "the load gave older values than the record" : "the save held the record");
}

}  // namespace

void on_stage_data() {
    State& s = st();
    const uint64_t root = save_root();   // no character or world yet at this state: the save alone
    if (!root || !acting_authority()) return;
    if (!s.seeded) seed(root, "stage data");
    else apply_at(root, "stage data", true);
    s.look_at = -1e9;   // the first look after the window takes what the load and the held messages wrote
}

void on_area_entry() {
    const uint64_t root = save_root();
    if (root && !acting_authority() && member_here()) apply_at(root, "area entry", false);
}

void on_trip_filed() {
    // The last changes before the move: the pre-trip save may write them to disk, and the entry's apply must not take them back.
    const uint64_t root = save_root();
    if (root && local_player() && acting_authority() && st().seeded) look(root);
}

void tick(bool in_game) {
    State& s = st();
    const uint64_t root = save_root();
    if (!root || !local_player()) return;   // no save, or no player in a world (the title)
    if (acting_authority()) {
        if (!s.seeded) {
            if (session::area_settled(in_game) && safe_now(in_game)) seed(root, "first look");
            return;
        }
        const double now = qpc::seconds();
        if (now - s.look_at >= kLookEvery) {
            s.look_at = now;
            look(root);
        }
        send(now);
        return;
    }
    if (member_here()) take(root, safe_now(in_game));
}

void on_state_message(::Ctx*, int, uint8_t, wire::Reader& r) {
    State& s = st();
    if (link::is_authority()) return;
    Copy got[kCount];
    uint64_t seq = 0;
    if (!get_image(r, got, &seq)) {
        journal::Rec(journal::Area::Sync, "group state").refused("this build cannot read it; not taken");
        return;
    }
    size_t taken = 0, fields = 0;
    for (size_t i = 0; i < kCount; ++i) {
        fields += got[i].have;
        if (!got[i].have || (s.rec[i].have && got[i].seq <= s.rec[i].seq)) continue;
        s.rec[i] = got[i];
        ++taken;
    }
    s.seq = std::max(s.seq, seq);
    journal::Rec(journal::Area::Sync, "group state")   // the end line of every "group send"
        .in("sequence %llu, %zu fields", static_cast<unsigned long long>(seq), fields)
        .out(taken ? "%zu newer fields kept; written at the next safe moment" : "the copy here was up to date (%zu newer)", taken);
}

bool have(Domain d) { return st().rec[static_cast<size_t>(d) - 1].have; }

uint8_t byte(Domain d, size_t at) {
    const size_t i = static_cast<size_t>(d) - 1;
    return at < kFields[i].size ? st().rec[i].bytes[at] : 0;
}

void hold(Domain d, size_t at, uint8_t mask) {
    const size_t i = static_cast<size_t>(d) - 1;
    if (at >= kFields[i].size) return;
    Hold& h = st().holds[i];
    h.mask[at] |= mask & mask_of(kFields[i], at);
    h.until[at] = qpc::seconds() + kHoldFor;
}

bool held(Domain d, size_t at, uint8_t mask) {
    const size_t i = static_cast<size_t>(d) - 1;
    if (at >= kFields[i].size) return false;
    const Hold& h = st().holds[i];
    return (h.mask[at] & mask) && qpc::seconds() < h.until[at];
}

bool image(std::vector<uint8_t>* out) {
    if (!st().seeded) return false;
    bool all[kCount];
    std::fill(std::begin(all), std::end(all), true);
    wire::Writer w(0);
    put_image(w, all);
    *out = w.take();
    out->erase(out->begin(), out->begin() + wire::kHeader);   // the file holds the body alone
    return true;
}

void on_session_change(bool joined, bool authority) {
    State& s = st();
    const bool side = joined ? authority : role() == CoopRole::Host;
    if (!(side && s.authority && s.seeded)) forget(s);   // a member's copy is the authority's; a new authority seeds its own
    s.authority = side;
    for (Hold& h : s.holds) h = Hold{};
    std::fill(std::begin(s.sent), std::end(s.sent), 0);
    std::fill(std::begin(s.unlogged), std::end(s.unlogged), 0);
    s.send_all = true;
}

void send_whole() { st().send_all = true; }

bool whole_due() { return st().send_all && st().seeded && link::member_count(); }

void reset() { st() = State{}; }

}  // namespace nxrt::games::pkp::coop::group
