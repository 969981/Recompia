// SPDX-License-Identifier: GPL-3.0-or-later
// The mods host (nxrt/mods.h): the Modtopia core's calls in the order its docs/HOST.md section 3 gives, the hook points it built into the
// game exe registered as runtime hooks, the core events and the Link Play list. The backend the core calls back is modtopia_backend.cpp.
#define _SILENCE_CXX20_U8PATH_DEPRECATION_WARNING
#include "nxrt/mods.h"

#include <algorithm>
#include <filesystem>
#include <utility>
#include <vector>

#include "modtopia_files.h"
#include "mods_internal.h"
#include "nxrt/config.h"
#include "nxrt/game.h"
#include "nxrt/log.h"
#include "nxrt/mod_draw.h"
#include "nxrt/module.h"
#include "nxrt/notices.h"
#include "nxrt/services.h"
#include "nxrt/services_api.h"

namespace stdfs = std::filesystem;

namespace nxrt::mods {

namespace detail {
Host& host() {
    static Host h;
    return h;
}
}  // namespace detail

namespace {

using detail::Built;
using detail::host;
using detail::Stop;

constexpr const char* kTag = "mods";

std::string utf8_of(const stdfs::path& p) {
    const std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

// The hook points the game build has, at their guest addresses (read_built_points, modtopia_files.h). The site column names the lifter
// site that serves the plan's kind, which is the kind the runtime hook must be registered as. Missing file: none.
size_t read_built(const std::string& path, const MtBackend& be) {
    size_t n = 0;
    std::vector<std::string> refused;
    for (const detail::BuiltPoint& p : detail::read_built_points(path, nullptr, &refused)) {
        Built b;
        b.plan_kind = p.kind;
        bool site_ok = true;
        if (p.site == "inline") b.site = HookKind::Inline;
        else if (p.site == "midhook") b.site = HookKind::Mid;
        else if (p.site == "entryhook") b.site = HookKind::Entry;
        else site_ok = false;
        const uint64_t base = be.module_base(be.user, p.module.c_str());
        if (!site_ok || !base) {
            NXLOG_W(kTag, "mods: %s: a point this host cannot use is left out: %s+%#llx %s", path.c_str(), p.module.c_str(),
                    static_cast<unsigned long long>(p.offset), p.site.c_str());
            continue;
        }
        host().built[base + p.offset] = b;
        ++n;
    }
    for (const std::string& t : refused) NXLOG_W(kTag, "mods: %s: a line this host cannot use is left out: %s", path.c_str(), t.c_str());
    return n;
}

// The runtime hooks at the built points: each runs the core's handlers with the stopped thread's registers. "Handled" (take over, replace)
// returns from the game function. An entry stop that call_original asked to skip carries on into the function this once.
void on_inline(::Ctx* c, uint64_t addr, void*) {
    Stop s{c, addr};
    core_api().hook_dispatch(host().L, addr, &s);
}
int on_mid(::Ctx* c, uint64_t addr, void*) {
    Stop s{c, addr};
    return core_api().hook_dispatch(host().L, addr, &s) == MT_HANDLED ? 1 : 0;
}
int on_entry(::Ctx* c, uint64_t addr, void*) {
    if (detail::take_skip(addr)) return 0;
    Stop s{c, addr};
    return core_api().hook_dispatch(host().L, addr, &s) == MT_HANDLED ? 1 : 0;
}

// One runtime hook at every address a mod that is on uses and the game build has, by the site that was built there.
void register_hooks(MtLoader* L) {
    const auto& api = core_api();
    std::vector<uint64_t> done;
    for (int i = 0, n = api.loader_point_count(L); i < n; ++i) {
        uint64_t addr = 0;
        int kind = 0;
        const char *mod = nullptr, *name = nullptr;
        if (api.loader_point(L, i, &addr, &kind, &mod, &name) != MT_OK || !addr) continue;
        if (std::find(done.begin(), done.end(), addr) != done.end()) continue;
        const auto it = host().built.find(addr);
        if (it == host().built.end()) continue;   // not built in: the core turns the mod off at start (hook_built_in)
        done.push_back(addr);
        switch (it->second.site) {
            case HookKind::Inline: hook_add_inline(addr, &on_inline); break;
            case HookKind::Mid: hook_add_mid(addr, &on_mid); break;
            case HookKind::Entry: hook_add_entry(addr, &on_entry); break;
        }
    }
}

// The data mods' folders over the game's RomFS (index 0 highest), under the player's own [fs] romfs_mod. While code is held, a code mod's
// folders wait with its code: the core lists them at scan although its code is off this time (no_code), and drops them only when the
// patches step builds the list again, so without this a code mod's files would be served or not depending on whether any patch applied.
void lay_overlay(MtLoader* L) {
    const auto& api = core_api();
    std::vector<std::string> roots;
    for (int i = 0, n = api.loader_overlay_count(L); i < n; ++i) {
        const char* r = api.loader_overlay_root(L, i);
        if (!r) continue;
        if (host().code_held) {
            const char* id = api.loader_overlay_mod(L, i);
            const MtModInfo* m = id ? api.loader_info(L, api.loader_find(L, id)) : nullptr;
            if (m && (m->flags & MT_MOD_HAS_CODE)) continue;
        }
        roots.emplace_back(r);
    }
    services::fsapi::set_romfs_overlays(roots);
}

// A replica skips the function containing this stop. The core dispatches by address, so only an exclusive
// declaration is safe. Check before init: a mod that later fails to start can have registered handlers already.
uint64_t visitor_site(MtLoader* L, const VisitorMod& v, std::string* why) {
    const auto& api = core_api();
    uint64_t site = 0;
    for (int i = 0, n = api.loader_point_count(L); i < n; ++i) {
        uint64_t addr = 0;
        int kind = 0;
        const char *id = nullptr, *point = nullptr;
        if (api.loader_point(L, i, &addr, &kind, &id, &point) != MT_OK) {
            if (why) *why = "loader_point failed";
            return 0;
        }
        if (!id || !point || v.id != id || v.point != point) continue;
        const auto built = host().built.find(addr);
        if (site) { if (why) *why = "declared twice"; return 0; }
        if (!addr) { if (why) *why = "address 0"; return 0; }
        if (kind != MT_HOOK_TAKE_OVER) { if (why) *why = "kind " + std::to_string(kind) + " (not take_over)"; return 0; }
        if (built == host().built.end()) { if (why) *why = "hook point not built"; return 0; }
        if (built->second.site != HookKind::Mid) { if (why) *why = "built site is not midhook"; return 0; }
        site = addr;
    }
    if (!site) {
        if (why) *why = "point not declared";
        return 0;
    }
    std::string shared_with;
    int count = 0;
    for (int i = 0, n = api.loader_point_count(L); i < n; ++i) {
        uint64_t addr = 0;
        const char *id = nullptr, *point = nullptr;
        if (api.loader_point(L, i, &addr, nullptr, &id, &point) != MT_OK) return 0;
        if (addr != site) continue;
        // Ignore held/disabled mods: only an active mod can share the runtime hook at this address.
        const int mi = id ? api.loader_find(L, id) : -1;
        const MtModInfo* m = mi >= 0 ? api.loader_info(L, mi) : nullptr;
        if (m && m->state != MT_STATE_OK) continue;
        ++count;
        if (id && v.id != id) shared_with += (shared_with.empty() ? "" : ", ") + std::string(id) + (point ? ":" + std::string(point) : "");
    }
    if (count != 1 && why) *why = shared_with.empty() ? "count=" + std::to_string(count) : "shared with " + shared_with;
    return count == 1 ? site : 0;
}

// Apply the same policy to the initial scan and the fallback scan without code. Holds never change saved switches.
void hold_for_coop(MtLoader* L, const StartOptions& opt) {
    const auto& api = core_api();
    host().required.clear();   // a second scan replaces the first
    std::vector<std::string> no_point;   // the mods with a hook point this program does not have
    const char* mod = nullptr;
    uint64_t addr = 0;
    for (int i = 0; api.loader_point(L, i, &addr, nullptr, &mod, nullptr) == MT_OK; ++i)
        if (mod && !host().built.count(addr)) no_point.emplace_back(mod);
    std::vector<std::pair<std::string, std::string>> held;   // first the list: each hold orders the mods anew
    for (int i = 0, n = api.loader_count(L); i < n; ++i) {
        const MtModInfo* m = api.loader_info(L, i);
        if (!m || m->state != MT_STATE_OK) continue;
        const bool shared = m->scope == MT_SCOPE_ALL && std::find(opt.shared.begin(), opt.shared.end(), m->id) != opt.shared.end();
        const auto visitor = std::find_if(opt.visitors_only.begin(), opt.visitors_only.end(),
                                          [&](const auto& v) { return v.id == m->id; });
        const bool visitors_only = visitor != opt.visitors_only.end();
        const bool local = opt.role == Role::Visitor && m->scope == MT_SCOPE_CLIENT;
        const auto& named = opt.held;
        const auto it = std::find_if(named.begin(), named.end(), [&](const auto& h) { return h.first == m->id; });
        if (it != named.end()) held.push_back(*it);
        else if (visitors_only && (m->scope != MT_SCOPE_ALL || visitor->version != m->version))
            held.emplace_back(m->id, "dedicated co-op requires the all-player version " + visitor->version);
        else if (visitors_only && opt.role == Role::Dedicated) {
            // The dedicated server has no player to control. Require only the version the host actually allowed.
            if (m->flags & MT_MOD_NEW_CODE) {
                held.emplace_back(m->id, "allow this visitor mod in the launcher's Mods page before requiring it");
            } else {
                host().required.emplace_back(std::string(m->id) + "@" + m->version);
                held.emplace_back(m->id, "required on every visitor, runs only on visitors");
            }
        } else if (!shared && !local && !visitors_only) held.emplace_back(m->id, m->scope == MT_SCOPE_CLIENT
            ? "this mod runs on players' computers only" : "this shared mod is not supported in dedicated co-op yet");
        else if (std::find(no_point.begin(), no_point.end(), m->id) != no_point.end())
            held.emplace_back(m->id, "this co-op program was built without its hook points");
    }
    for (const auto& [id, why] : held) api.loader_hold(L, id.c_str(), why.c_str());
    host().visitor_points.clear();
    if (opt.role != Role::Visitor) return;
    for (const VisitorMod& v : opt.visitors_only) {
        const int i = api.loader_find(L, v.id.c_str());
        const MtModInfo* m = i >= 0 ? api.loader_info(L, i) : nullptr;
        if (!m || m->state != MT_STATE_OK) continue;
        std::string why;
        const uint64_t site = visitor_site(L, v, &why);
        if (!site || !(m->flags & MT_MOD_HAS_CODE)) {
            if (site && !(m->flags & MT_MOD_HAS_CODE)) why = "mod has no code";
            NXLOG_W(kTag, "mods: %s needs an exclusive %s hook for other players (%s)", v.id.c_str(), v.point.c_str(), why.c_str());
            api.loader_hold(L, v.id.c_str(), "the hook for showing other players is missing or shared with another mod");
        } else host().visitor_points.emplace_back(v.id, site);
    }
}

// The player hears which of the mods they switched on stay off here.
void tell_held(MtLoader* L) {
    const auto& api = core_api();
    std::string names;
    for (int i = 0, n = api.loader_count(L); i < n; ++i) {
        const MtModInfo* m = api.loader_info(L, i);
        if (m && (m->flags & MT_MOD_HELD)) names += (names.empty() ? "" : ", ") + std::string(m->name && *m->name ? m->name : m->id);
    }
    if (!names.empty()) notices::post("mods", "Mods that are off while you play on a server: " + names, 12);
}

// A new loader on the host's folders, the mods found and resolved. no_code: no code mod is loaded this time (data mods still are).
MtLoader* open_loader(const MtBackend& be, const StartOptions& opt, const std::string& account, bool no_code) {
    const auto& api = core_api();
    detail::Host& h = host();
    MtOptions o{};
    o.mods_dir = h.mods_dir.c_str();
    o.mappings_dir = h.mappings_dir.c_str();
    if (!h.cache_dir.empty()) o.cache_dir = h.cache_dir.c_str();
    o.no_code = no_code ? 1 : 0;
    MtLoader* L = api.loader_new(&o, &be);
    if (!L) {
        NXLOG_E(kTag, "mods: the mod loader could not start");
        return nullptr;
    }
    // Select the same mod settings that supplied the hook plan. The world's owner or the joining player's save identity stays intact.
    if (!account.empty() && api.loader_set_config_account(L, account.c_str()) != MT_OK) {
        NXLOG_E(kTag, "mods: cannot select the launcher's co-op mod profile, none loaded");
        api.loader_free(L);
        return nullptr;
    }
    if (api.loader_scan(L) < 0) {
        NXLOG_E(kTag, "mods: %s cannot be read, none loaded", h.mods_dir.c_str());
        api.loader_free(L);
        return nullptr;
    }
    if (opt.role != Role::Solo) hold_for_coop(L, opt);
    return L;
}

// The code mods that are on after the scan, those with code the player has not allowed (new, or changed since the launcher recorded the
// player's yes) when fresh, the others otherwise.
std::vector<std::string> code_mods(MtLoader* L, bool fresh) {
    const auto& api = core_api();
    std::vector<std::string> out;
    for (int i = 0, n = api.loader_count(L); i < n; ++i) {
        const MtModInfo* m = api.loader_info(L, i);
        if (m && m->state == MT_STATE_OK && (m->flags & MT_MOD_HAS_CODE) && !(m->flags & MT_MOD_NEW_CODE) == !fresh) out.emplace_back(m->id);
    }
    return out;
}

// After a start with code held: one line a new mod, and the reason in each held code mod's message (the in-game Mods list shows it). The
// note goes in after mt_loader_start, which sets the message of each code mod it leaves off.
void report_held(MtLoader* L, const std::vector<std::string>& waiting) {
    const auto& api = core_api();
    for (const std::string& id : host().new_code) {
        const MtModInfo* m = api.loader_info(L, api.loader_find(L, id.c_str()));
        NXLOG_W(kTag, "mods: %s %s has new or changed code: allow it in Recompia's Mods page", id.c_str(), m ? m->version : "?");
        api.loader_note(L, id.c_str(), "new or changed code: allow it in Recompia's Mods page");
        notices::post("mods:" + id, std::string("Mod ") + (m && m->name && *m->name ? m->name : id.c_str()) +
                      " has new or changed code and did not run: allow it in Recompia's Mods page", 12);
    }
    for (const std::string& id : waiting)
        api.loader_note(L, id.c_str(), "waits until the new code of another mod is allowed in Recompia's Mods page");
}

// The mods that are on and use a hook point the game build does not have: the core switches them off at start.
std::vector<std::string> mods_not_built(MtLoader* L, const MtBackend& be) {
    const auto& api = core_api();
    std::vector<std::string> out;
    for (int i = 0, n = api.loader_point_count(L); i < n; ++i) {
        uint64_t addr = 0;
        int kind = 0;
        const char *mod = nullptr, *name = nullptr;
        if (api.loader_point(L, i, &addr, &kind, &mod, &name) != MT_OK || !addr || be.hook_built_in(be.user, addr, kind)) continue;
        if (std::find(out.begin(), out.end(), mod) == out.end()) out.emplace_back(mod);
    }
    return out;
}

// ... and what the player can do about it, over the picture: a start that did not go through the launcher (or the Android app, which does
// not hold Play for it) would otherwise leave the mod off without a word. One the core found broken for another reason has its own message.
void report_not_built(MtLoader* L, const std::vector<std::string>& ids) {
    const auto& api = core_api();
    for (const std::string& id : ids) {
        const MtModInfo* m = api.loader_info(L, api.loader_find(L, id.c_str()));
        if (!m || m->state != MT_STATE_OFF) continue;
        notices::post("mods:" + id, std::string("Mod ") + (m->name && *m->name ? m->name : id.c_str()) +
                      " did not run: its hook points are not built into the game yet. Set up again in Recompia builds them", 12);
    }
}

// For bug reports, once the mods are started, patched and checked: one line a mod (its state this run, id, version, what it holds, and the
// core's message: why it is off, or a note), then the Link Play mods (all-player and host-only).
void log_mods(MtLoader* L) {
    const auto& api = core_api();
    for (int i = 0, n = api.loader_count(L); i < n; ++i) {
        const MtModInfo* m = api.loader_info(L, i);
        if (!m) continue;
        const int f = m->flags;
        const char* state = m->state == MT_STATE_OK ? "on" : m->state == MT_STATE_OFF ? "off" : "error";
        const char* sc = f & MT_MOD_GAMEPLAY ? " [gameplay]" : f & MT_MOD_HOST_ONLY ? " [host]" : f & MT_MOD_LOCAL ? " [local]" : "";
        const bool has_tags = m->tags && *m->tags;
        const bool msg = m->message && *m->message;
        NXLOG_AT(m->state == MT_STATE_ERROR ? LogLevel::Warn : LogLevel::Info, kTag, "mods: %-5s %s %s%s%s%s%s%s%s%s%s%s%s%s", state, m->id, m->version,
                 f & MT_MOD_HAS_CODE ? " [code]" : "", f & MT_MOD_NEW_CODE ? " [new code]" : "", f & MT_MOD_HAS_DATA ? " [data]" : "",
                 f & MT_MOD_HAS_PATCHES ? " [patches]" : "", f & MT_MOD_LAYEREDFS ? " [LayeredFS]" : "", sc,
                 has_tags ? " [" : "", has_tags ? m->tags : "", has_tags ? "]" : "",
                 msg ? ": " : "", msg ? m->message : "");
    }
    auto join = [](const std::vector<std::string>& items) {
        std::string list;
        for (const std::string& s : items) list += (list.empty() ? "" : ", ") + s;
        return list;
    };
    const std::vector<std::string> gameplay = gameplay_mods();
    if (!gameplay.empty())
        NXLOG_I(kTag, "mods: Link Play: every player in a session needs these gameplay mods: %s", join(gameplay).c_str());
    const std::vector<std::string> host_only = host_mods();
    if (!host_only.empty())
        NXLOG_I(kTag, "mods: Link Play: host-only mods (only the host needs these): %s", join(host_only).c_str());
}

// A comma- or blank-separated ini list (the launcher writes `a, b`).
std::vector<std::string> ini_list(const char* key) {
    std::vector<std::string> out;
    std::string item;
    for (const char ch : config_get_str("mods", key, "") + ",") {
        if (ch == ',' || ch == ' ' || ch == '\t') {
            if (!item.empty()) out.push_back(std::move(item));
            item.clear();
        } else {
            item += ch;
        }
    }
    return out;
}

void on_save_committed() {
    // The fs service calls this on the thread that committed the save, which need not be the game's frame thread: queue the event for
    // frame() (the core calls mt_loader_frame and mt_loader_save_written one thread at a time, modtopia_host.h, so a mod's handlers must
    // never run on two threads at once).
    host().saves_pending.fetch_add(1, std::memory_order_release);
}

}  // namespace

void start(const StartOptions& opt) {
    detail::Host& h = host();
    const game::Info& gi = game::info();
    if (!gi.mods || h.L || h.off) return;
    // Start without mods: the player's way out when a mod keeps the game from starting (the launcher passes it for one start). Nothing
    // of the mods is touched: no scan, no files laid over the game's, the player's switches and the mods' settings stay as they are.
    if (config_get_bool("mods", "off", false)) {
        h.off = true;
        NXLOG_I(kTag, "mods: [mods] off: this start runs without mods");
        notices::post("mods", "Started without mods: they are back at the next start", 10);
        return;
    }
    h.locked = ini_list("locked");
    h.locked_settings = ini_list("locked_settings");
    std::error_code ec;
    const stdfs::path mods_dir = stdfs::absolute(stdfs::u8path(gi.mods->mods_dir), ec);
    if (ec || !stdfs::is_directory(mods_dir, ec)) {
        NXLOG_I(kTag, "mods: no %s folder, none loaded", gi.mods->mods_dir);
        return;
    }
    h.mods_dir = utf8_of(mods_dir);
    // [mods] cache_dir: where the core unpacks packages and keeps known-code.toml (empty: its default, <mods>/.modtopia). A host app whose
    // mods folder is on storage it cannot load code from (Android's shared storage is mounted noexec) points it at its private storage.
    h.cache_dir = config_get_str("mods", "cache_dir", "");
    const stdfs::path mappings_path = stdfs::absolute(stdfs::u8path(gi.mods->mappings_dir), ec);
    h.mappings_dir = utf8_of(mappings_path);
    h.host_name = std::string(gi.mods->host) + (opt.host_version && *opt.host_version ? std::string(" ") + opt.host_version : std::string());
    h.game_version = gi.version;
    const Module* main = module_by_name("main");
    h.build_id = main ? main->build_id() : std::string();
    h.save_dir = services::save_dir();
    const std::string account = opt.role == Role::Solo ? "" : config_get_str("mods", "config_account", "");
    detail::load_dynamic(utf8_of(mappings_path.parent_path()), !account.empty());
    for (const std::string& err : detail::write_mappings(h.mappings_dir)) NXLOG_W(kTag, "mods: cannot write the mappings: %s", err.c_str());

    // HOST.md section 3, before the game's first instruction: find and resolve the mods, lay the data over the RomFS, start the code. The
    // game's files are read from its folders, so the patches and the data check run now too (step 4), before the game opens its RomFS.
    //
    // Code the player has not allowed never runs, also when the game is started without the launcher (which asks and records the yes with
    // mt_loader_trust_mod). The core only flags it (MT_MOD_NEW_CODE) and would load it, and it has no per-mod switch for one run that is
    // not saved to the player's list. So when a mod that is on has new code, the loader is made again with no_code: no code mod runs this
    // time, the player's saved switches stay as they are, data-only mods still load.
    const auto& api = core_api();
    const MtBackend be = detail::make_backend();
    // [mods] hooks_built: the record of the points the game library has, for a host app that keeps it in its private storage (Android)
    const std::string record = config_get_str("mods", "hooks_built", opt.hooks_built ? opt.hooks_built : "");
    const size_t built = read_built(record.empty() ? gi.mods->hooks_built : record, be);
    MtLoader* L = open_loader(be, opt, account, false);
    if (!L) return;
    h.new_code = code_mods(L, true);
    if (!h.new_code.empty()) {
        api.loader_free(L);   // nothing was started: it unloads nothing
        h.code_held = true;
        if (!(L = open_loader(be, opt, account, true))) return;
    }
    h.L = L;
    if (!h.code_held) register_hooks(L);   // held: no code runs, so no handler could be at any point
    lay_overlay(L);
    const std::vector<std::string> waiting = h.code_held ? code_mods(L, false) : std::vector<std::string>();
    const std::vector<std::string> unbuilt = h.code_held ? std::vector<std::string>() : mods_not_built(L, be);
    const int code = api.loader_start(L);
    if (code > 0) detail::install_input();   // the pads mods read and hold, only once a code mod runs
    if (h.code_held) report_held(L, waiting);
    report_not_built(L, unbuilt);
    if (api.loader_apply_patches(L) > 0) lay_overlay(L);
    api.loader_check_data(L);
    log_mods(L);
    if (opt.role == Role::Visitor) tell_held(L);
    services::fsapi::romfs_game_release();
    if (opt.role != Role::Visitor) services::fsapi::set_save_commit_listener(&on_save_committed);   // a visitor's save is on the server: no SaveWritten here

    int on = 0;
    const int found = api.loader_count(L);
    for (int i = 0; i < found; ++i) {
        const MtModInfo* m = api.loader_info(L, i);
        if (!m || m->state != MT_STATE_OK) continue;
        ++on;
        if (opt.role == Role::Solo || m->scope != MT_SCOPE_ALL || ((m->flags & MT_MOD_HAS_CODE) && !m->started)) continue;
        if (std::find(opt.shared.begin(), opt.shared.end(), m->id) != opt.shared.end())
            h.shared.emplace_back(m->id);
        else h.visitors_only.emplace_back(m->id);
    }
    NXLOG_I(kTag, "mods: %d found, %d on, %d code; hooks built: %zu", found, on, code, built);
}

void visitor_hook(const char* id, const ::Ctx* c, uint64_t x0) {
    const auto& h = host();
    for (const auto& [mod, site] : h.visitor_points) {
        if (mod != id || !session_required(id)) continue;   // only after successful startup
        ::Ctx copy = *c;
        copy.x[0] = x0;
        Stop stop{&copy, site};
        core_api().hook_dispatch(h.L, site, &stop);
        return;
    }
}

void frame() {
    detail::Host& h = host();
    if (MtLoader* L = h.L) {
        const auto& api = core_api();
        // The saves committed since the last frame, on this thread, before this frame's FrameStart: the fs listener only queues them.
        for (uint32_t n = h.saves_pending.exchange(0, std::memory_order_acq_rel); n; --n) api.loader_save_written(L);
        mod_draw::next_frame();   // what the mods drew since the last frame goes on the picture
        api.loader_frame(L);
    }
}

namespace {
std::vector<std::string> collect_mods(int (*fn)(MtLoader*, void (*)(void*, const char*), void*)) {
    std::vector<std::string> out;
    if (MtLoader* L = host().L)
        fn(L, [](void* user, const char* id) { static_cast<std::vector<std::string>*>(user)->emplace_back(id); }, &out);
    std::sort(out.begin(), out.end());
    return out;
}
}  // namespace

std::vector<std::string> coop_mods() {
    auto mods = gameplay_mods();
    const auto& required = host().required;
    mods.insert(mods.end(), required.begin(), required.end());
    std::sort(mods.begin(), mods.end());
    return mods;
}

std::vector<std::string> gameplay_mods() { return collect_mods(core_api().loader_gameplay_mods); }
std::vector<std::string> host_mods() { return collect_mods(core_api().loader_host_mods); }

MtLoader* loader() { return host().L; }
bool started_without() { return host().off; }

bool session_locked(const char* id) {
    const auto& shared = host().shared;
    return id && std::find(shared.begin(), shared.end(), id) != shared.end();
}

bool session_required(const char* id) {
    const auto& personal = host().visitors_only;
    return session_locked(id) || (id && std::find(personal.begin(), personal.end(), id) != personal.end());
}

bool locked(const char* id) {
    if (session_required(id)) return true;
    const std::vector<std::string>& l = host().locked;
    return id && std::find(l.begin(), l.end(), id) != l.end();
}

bool setting_locked(const char* id, const char* key) {
    if (!id || !key) return false;
    if (session_locked(id)) return true;
    const std::vector<std::string>& l = host().locked_settings;
    return std::find(l.begin(), l.end(), std::string(id) + ":" + key) != l.end();
}

}  // namespace nxrt::mods
