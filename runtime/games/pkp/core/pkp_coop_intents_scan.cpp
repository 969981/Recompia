// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: seamless co-op intents, the authority's look at its contents scheduler (pkp_coop_intents_internal.h): rule 2 of
// pkp_coop_intents.cpp (a notice no record took is retired only when no live record of its own trigger list waits on it and the
// active contents entries hold still). RE: modding-docs coop-v2/sync-overhaul/RE-Q5-Q11-Q14-scheduler.md (Q14).
#include "core/pkp_contents_lists.h"
#include "core/pkp_coop_intents_internal.h"
#include "core/pkp_guest.h"
#include "core/pkp_layout.h"

#include <algorithm>
#include <cstdint>

namespace nxrt::games::pkp::coop::intents::scan {

namespace {

// The trigger list a kind's notice evaluates, its leaf kind (0: not known) and the leaf's arguments to match.
struct Leaf {
    uint64_t list = 0;
    uint32_t kind = 0;
    uint32_t arg8 = 0, arg12 = 0, arg16 = 0;
    bool has12 = false, has16 = false;
};

Leaf leaf_of(const Intent& it) {
    Leaf l;
    switch (it.kind) {
    case Kind::Talked: l = {layout::kContentsTalkedList, layout::kCondTalked, it.a}; break;
    case Kind::Ended:
        l = {layout::kContentsEndedList, it.b == 0 ? layout::kCondSceneEnded : it.b == 1 ? layout::kCondIdEnded : 0u, it.a};
        break;
    case Kind::Used: {
        const uint32_t use = it.b & 0x1ff, mode = it.b >> 12 & 3;
        if (!mode) l = {layout::kContentsUsedList, layout::kCondUsed, it.a, use, 0, true, false};
        else l = {layout::kContentsUsedModeList, layout::kCondUsedMode, it.a, use, mode, true, true};
        break;
    }
    default: break;
    }
    return l;
}

// The condition words at cond have the leaf with its arguments (not negated). Over-matching keeps an intent longer, never less;
// words that cannot be read count as waiting.
bool cond_has(uint64_t cond, const Leaf& l) {
    constexpr uint64_t kLargestLeaf = 20;   // layout::kCondUsedMode
    return contentslists::each_leaf(cond, l.kind, kLargestLeaf, [&l](uint64_t leaf, uint64_t left) {
               if (guest::rd<uint16_t>(leaf + 8) != l.arg8) return false;
               if (l.has12 && (left < 16 || guest::rd<uint16_t>(leaf + 12) != l.arg12)) return false;
               if (l.has16) {
                   if (left < 20) return false;
                   const uint32_t mode = guest::rd<uint32_t>(leaf + 16);
                   if (mode != 1 && mode != l.arg16) return false;
               }
               return true;
           }) != contentslists::Scan::None;
}

}  // namespace

// Q14: a live record of the notice's own list waits on this intent (a snapshot: it says nothing about contents armed later).
bool record_waits(uint64_t sc, const Intent& it) {
    const Leaf leaf = leaf_of(it);
    if (!leaf.list) return true;   // no list known: kept
    // A list or node that cannot be read keeps it, as a record found does.
    return contentslists::each_record(sc, leaf.list, [sc, &leaf](uint64_t rec) {
               if (!guest::ok(rec, layout::kContentsRecCond + 8)) return false;
               if (guest::rd<uint8_t>(rec + layout::kContentsRecOff) & 3) return false;   // disabled
               const uint16_t state = guest::rd<uint16_t>(rec + layout::kContentsRecState);
               if (state & 2) return false;                                              // queued: it runs this frame
               const uint32_t index = guest::rd<uint32_t>(rec + layout::kContentsRecEntry);
               if (index >= layout::kContentsEntryCount) return false;
               const uint64_t entry = sc + layout::kContentsEntries + index * layout::kContentsEntrySize;
               if (!guest::ok(entry, layout::kContentsEntryStatus + 4) ||
                   guest::rd<uint32_t>(entry + layout::kContentsEntryStatus) >= layout::kContentsEntryAlive)
                   return false;                                                         // its content is not alive
               if (guest::rd<uint32_t>(rec + layout::kContentsRecMode) == 1 && (state & 1))
                   return false;   // an edge record already done
               if (!leaf.kind) return true;   // the leaf is not known: any live record counts
               const uint64_t cond = guest::rd<uint64_t>(rec + layout::kContentsRecCond);
               return cond && cond_has(cond, leaf);
           }) != contentslists::Walk::Ended;
}

// The active contents entries as one value (FNV-1a over each entry's pointer, content id and status), and whether one is loading.
uint64_t entries_sig(uint64_t sc, bool* loading) {
    *loading = false;
    uint64_t h = 0xcbf29ce484222325ull;
    auto mix = [&h](uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            h ^= (v >> (i * 8)) & 0xff;
            h *= 0x100000001b3ull;
        }
    };
    if (!guest::ok(sc + layout::kContentsActiveFirst, 8)) return h;
    const uint32_t n = std::min(guest::rd<uint32_t>(sc + layout::kContentsActive), layout::kContentsEntryCount);
    mix(n);
    auto look = [&](uint64_t slot) {
        const uint64_t e = guest::rd<uint64_t>(slot);
        mix(e);
        if (!e || !guest::ok(e, layout::kContentsEntryStatus + 4)) return;
        const uint32_t status = guest::rd<uint32_t>(e + layout::kContentsEntryStatus);
        if (status < layout::kContentsEntryLoaded) *loading = true;
        mix(status);
        mix(guest::rd<uint16_t>(e + layout::kContentsEntryId));
    };
    // the tick's loading pass reads every pointer from SC + 8 (entry 0's too); its free pass reads entry 0's at SC + 0x170
    if (n) look(sc + layout::kContentsActiveFirst);
    for (uint32_t i = 0; i < n; ++i) look(sc + layout::kContentsActiveList + i * 8ull);
    return h;
}

}  // namespace nxrt::games::pkp::coop::intents::scan
