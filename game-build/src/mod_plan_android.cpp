// SPDX-License-Identifier: GPL-3.0-or-later
// libmodplan_exec.so: the mods' hook plan for the Android app (Mods.kt), as the launcher makes it on a PC (launcher/src-tauri/src/mods.rs):
// the Modtopia core itself scans the mods folder, with no mod code ever loaded, and code the player has not allowed left out of the plan.
// A program of its own because the app's process holds no runtime; named lib*.so because Android only runs files from the app's native
// library folder.
//   libmodplan_exec.so <mods dir> <cache dir> <mappings dir> <game version> <[account] uid, may be ""> <built record> [<plan to write>]
// The plan file is written when a mod needs a hook point and removed when none does; without it only the report is made. The report, on
// stdout, tab-separated:
//   plan  <hash, "" when no mod needs a point>  <hash of the plan the game library was built from>
//   mod   <file or folder in mods/>  <1: the game runs it, 0: not>  <points the library does not have>  <the core's message>
// Exit: 0 done, 1 the mods folder cannot be read, 2 wrong arguments, 3 the plan cannot be written.
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>
#include <system_error>

#include "modtopia/modtopia_host.h"
#include "modtopia_files.h"
#include "nxrt/text.h"

namespace {

// A made-up base for each module, so a point's address says its module and offset (the core asks for guest addresses only to tell
// points apart; nothing is read from them).
uint64_t module_base(void*, const char* name) {
    static std::map<std::string, uint64_t> bases;
    return bases.try_emplace(name, uint64_t{bases.size() + 1} << 40).first->second;
}

void log_line(void*, int, const char* line) { std::fprintf(stderr, "mods: %s\n", line); }

std::string one_line(const char* s) {
    std::string out = s ? s : "";
    for (char& c : out)
        if (static_cast<unsigned char>(c) < ' ') c = ' ';
    return out;
}

// The folder name of the account the game plays, whose mod switches count (be_save_identity, the launcher's account_key_of): [account] uid
// as two u64, each in little-endian bytes; without one the runtime's own user (pkp_core.cpp).
std::string account_key(const std::string& uid) {
    std::string h;
    for (const char c : uid)
        if (std::isxdigit(static_cast<unsigned char>(c))) h += c;
    if (h.size() != 32) h = "000000000000000141434e4852656370";
    std::string key;
    for (const int half : {0, 16})
        for (int i = 14; i >= 0; i -= 2) key += h.substr(static_cast<size_t>(half + i), 2);
    return nxrt::text::lower(key);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 7 && argc != 8) return 2;
    namespace fs = std::filesystem;
    using namespace nxrt::mods;
    for (const std::string& err : detail::write_mappings(argv[3])) std::fprintf(stderr, "mods: cannot write the mappings: %s\n", err.c_str());

    MtBackend be{};
    be.size = sizeof be;
    be.host_name = "Recompia";
    be.game_version = argv[4];
    be.log = &log_line;
    be.module_base = &module_base;
    MtOptions opt{};
    opt.mods_dir = argv[1];
    opt.cache_dir = argv[2];
    opt.mappings_dir = argv[3];
    opt.no_code = 2;   // never load code; code the player has not allowed stays out of the plan
    MtLoader* L = mt_loader_new(&opt, &be);
    mt_loader_set_config_account(L, account_key(argv[5]).c_str());
    if (mt_loader_scan(L) < 0) return 1;

    if (argc == 8) {
        std::error_code ec;
        const fs::path plan(argv[7]), tmp(plan.string() + ".tmp");
        if (mt_plan_count(L) == 0) {
            fs::remove(plan, ec);
        } else {
            fs::create_directories(plan.parent_path(), ec);
            if (mt_plan_write(L, tmp.c_str()) == 0) fs::rename(tmp, plan, ec);
            else ec = std::make_error_code(std::errc::io_error);
        }
        if (ec) {
            std::fprintf(stderr, "mods: cannot write %s: %s\n", plan.c_str(), ec.message().c_str());
            return 3;
        }
    }

    std::string built_hash;
    std::map<uint64_t, int> built;   // as the runtime's be_hook_built_in: the kind built at an address serves the weaker ones
    for (const detail::BuiltPoint& p : detail::read_built_points(argv[6], &built_hash, nullptr))
        built[module_base(nullptr, p.module.c_str()) + p.offset] = p.kind;
    std::map<std::string, int> missing;
    for (int i = 0, n = mt_loader_point_count(L); i < n; ++i) {
        uint64_t addr = 0;
        int kind = 0;
        const char *mod = nullptr, *name = nullptr;
        if (mt_loader_point(L, i, &addr, &kind, &mod, &name) != MT_OK) continue;
        const auto it = built.find(addr);
        if (it == built.end() || it->second < kind) ++missing[mod];
    }
    std::printf("plan\t%s\t%s\n", mt_plan_hash(L), built_hash.c_str());
    for (int i = 0, n = mt_loader_count(L); i < n; ++i) {
        const MtModInfo* m = mt_loader_info(L, i);
        const bool on = m->state == MT_STATE_OK;
        std::printf("mod\t%s\t%d\t%d\t%s\n", one_line(m->source).c_str(), on ? 1 : 0, on ? missing[m->id] : 0, one_line(m->message).c_str());
    }
    mt_loader_free(L);
    return 0;
}
