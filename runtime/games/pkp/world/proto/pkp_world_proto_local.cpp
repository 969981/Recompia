// SPDX-License-Identifier: GPL-3.0-or-later
// World server protocol: this process's own hello fields (pkp_world_proto.h local_hello): the game layer's source hash
// ("src-" PKP_WORLD_SOURCE_HASH, identical across Windows and Linux builds of the same commit), main's NSO build id
// and the hook sites' hash. Kept apart from the codec so a tool that is not the game (world/bot/) can link the codec alone.
#include "world/proto/pkp_world_proto.h"

#include "nxrt/log.h"
#include "nxrt/mods.h"
#include "nxrt/module.h"
#include "modtopia/modtopia_host.h"

#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <string_view>

#ifndef PKP_SITES_HASH
#define PKP_SITES_HASH "unknown"
#endif
#ifndef PKP_WORLD_SOURCE_HASH
#define PKP_WORLD_SOURCE_HASH "unknown"
#endif

namespace nxrt::games::pkp::world::proto {

// Both roles build their first Hello after mod startup. Use the loader's running set and effective values,
// never the config files. The order of settings in a manifest and the machine's numeric locale can differ.
static std::string shared_mods() {
    const auto& api = mods::core_api();
    auto* loader = mods::loader();
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10);
    for (const auto& entry : mods::coop_mods()) {
        const auto at = entry.find('@');
        if (at == std::string::npos || at + 1 == entry.size() || entry.size() > kMaxSharedMods ||
            entry.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_@.+-") != std::string::npos)
            return kInvalidSharedMods;
        if (out.tellp() > 0) out << ", ";
        out << entry;
        const auto id = entry.substr(0, at);
        if (!mods::session_locked(id.c_str())) continue;  // visitor requirement only, personal settings stay local
        const int mod = loader ? api.loader_find(loader, id.c_str()) : -1;
        if (mod < 0) return kInvalidSharedMods;
        const auto append = [&](const char* key) {
            for (int i = 0; i < api.setting_count(loader, mod); ++i) {
                const auto* info = api.setting_info(loader, mod, i);
                if (!info || info->type != MT_SET_NUMBER || std::string_view(info->key) != key) continue;
                const double value = api.setting_get_number(loader, mod, i);
                if (!std::isfinite(value)) return false;
                out << ' ' << key << '=' << value;
                return true;
            }
            return false;
        };
        const bool complete = (id == "bigger_stacks" && append("size")) ||
                              (id == "gathering_boost" && append("factor")) ||
                              (id == "run_speed" && append("walk") && append("run"));
        if (!complete) {
            NXLOG_W(kTag, "cannot read shared numeric settings for %s", entry.c_str());
            return kInvalidSharedMods;
        }
    }
    const auto result = out.str();
    return result.size() <= kMaxSharedMods ? result : kInvalidSharedMods;
}

Hello local_hello(uint64_t main_base) {
    Hello h;
    h.runtime_build = "src-" PKP_WORLD_SOURCE_HASH;
    const nxrt::Module* m = nxrt::module_at(main_base);
    h.main_build = m ? m->build_id() : std::string();
    h.sites = PKP_SITES_HASH;
    h.shared_mods = shared_mods();
    NXLOG_I(kTag, "co-op mods for join: %s", h.shared_mods.empty() ? "none" : h.shared_mods.c_str());
    return h;
}

}  // namespace nxrt::games::pkp::world::proto
