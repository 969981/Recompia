// SPDX-License-Identifier: GPL-3.0-or-later
// Game layer: the hooks one feature module registered (nxrt/hooks.h), owned by the feature registry (pkp_feature.h). A module adds
// its hooks through the set it is given at install; the registry removes every hook of the set when play mode stops, so removal is
// complete whatever the module registered. A module that drops one of its hooks while it runs (Link Play's arming) removes it here.
// Main thread only (install, remove and play mode's frame).
//
// A replacement (replace_entry) is our complete body for the game function at an entry site: it does the function's whole job, sets
// the function's results (x0.., keeping sp and the callee-saved registers) and never calls the original. It cannot decline: the set
// reports every call as handled, a gameplay refusal included, so the original body never runs behind it. The world programs log a
// census of the replacements at start-up (pkp_hook_census.h).
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "nxrt/hooks.h"

namespace nxrt::games::pkp {

using ReplaceFn = void (*)(::Ctx* c, void* user);

struct Replacement {
    uint32_t id = 0;
    uint64_t addr = 0;
    ReplaceFn fn = nullptr;
    void* user = nullptr;
    const char* owner = "";   // what it replaces, for the census line
};

class HookSet {
public:
    // As nxrt::hook_add_*; the id (0 for a null function, which is not kept).
    uint32_t add_inline(uint64_t addr, InlineHookFn fn, void* user = nullptr) { return keep(hook_add_inline(addr, fn, user), HookKind::Inline, addr); }
    uint32_t add_mid(uint64_t addr, SiteHookFn fn, void* user = nullptr) { return keep(hook_add_mid(addr, fn, user), HookKind::Mid, addr); }
    uint32_t add_entry(uint64_t addr, SiteHookFn fn, void* user = nullptr) { return keep(hook_add_entry(addr, fn, user), HookKind::Entry, addr); }
    // The complete replacement of the function at entry site addr (see above); the id, 0 for a null function.
    uint32_t replace_entry(uint64_t addr, ReplaceFn fn, const char* owner, void* user = nullptr) {
        if (!fn) return 0;
        // Never freed: a guest thread may still be inside the replacement after its hook is removed (nxrt keeps retired hook
        // snapshots alive for the same reason). One small record per replacement per install.
        auto* rep = new Replacement{0, addr, fn, user, owner ? owner : ""};
        rep->id = keep(hook_add_entry(addr, &run_replacement, rep), HookKind::Entry, addr);
        if (!rep->id) return 0;
        replacements_.push_back(rep);
        return rep->id;
    }
    const std::vector<const Replacement*>& replacements() const { return replacements_; }
    struct Place {
        HookKind kind;
        uint64_t addr;
    };
    // Every place this set was given since it was last cleared, also of hooks removed again. For the census.
    const std::vector<Place>& places() const { return places_; }

    // Removes one hook of this set; false when the set does not hold it.
    bool remove(uint32_t id) {
        const auto it = std::find(ids_.begin(), ids_.end(), id);
        if (it == ids_.end()) return false;
        ids_.erase(it);
        const bool removed = hook_remove(id);
        std::erase_if(replacements_, [id](const Replacement* rep) { return rep->id == id; });
        return removed;
    }
    // Removes every hook of the set, the last added first.
    void clear() {
        for (auto it = ids_.rbegin(); it != ids_.rend(); ++it) hook_remove(*it);
        ids_.clear();
        places_.clear();
        replacements_.clear();   // after their hooks are gone; the records stay allocated (replace_entry)
    }
    size_t size() const { return ids_.size(); }

private:
    static int run_replacement(::Ctx* c, uint64_t, void* user) {
        const auto* rep = static_cast<const Replacement*>(user);
        rep->fn(c, rep->user);
        return 1;   // always handled: the original body never runs
    }
    uint32_t keep(uint32_t id, HookKind kind, uint64_t addr) {
        if (id) ids_.push_back(id), places_.push_back({kind, addr});
        return id;
    }
    std::vector<uint32_t> ids_;
    std::vector<const Replacement*> replacements_;
    std::vector<Place> places_;
};

}  // namespace nxrt::games::pkp
