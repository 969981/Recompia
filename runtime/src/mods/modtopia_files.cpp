// SPDX-License-Identifier: GPL-3.0-or-later
#define _SILENCE_CXX20_U8PATH_DEPRECATION_WARNING
#include "modtopia_files.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string_view>

#include "modtopia/modtopia_host.h"
#include "modtopia_mappings.gen.h"
#include "nxrt/file_write.h"
#include "nxrt/text.h"

namespace stdfs = std::filesystem;

namespace nxrt::mods::detail {

std::vector<std::string> write_mappings(const std::string& dir) {
    std::vector<std::string> errors;
    const stdfs::path base = stdfs::u8path(dir);
    const stdfs::path managed = base / ".managed";
    bool preserve_existing = false;
    if (std::ifstream min(managed, std::ios::binary); min) {
        const std::string ver = text::trim(std::string(std::istreambuf_iterator<char>(min), {}));
        if (!ver.empty() && mt_version_compare(ver.c_str(), MT_CORE_VERSION) >= 0) {
            preserve_existing = true;
        } else {
            min.close();
            std::error_code ec;
            stdfs::remove(managed, ec);
        }
    }
    for (const ModtopiaMapping& m : kModtopiaMappings) {
        const stdfs::path p = base / m.name;
        const std::string_view want(reinterpret_cast<const char*>(m.data), m.size);
        if (preserve_existing && stdfs::is_regular_file(p)) continue;
        std::ifstream in(p, std::ios::binary);
        const std::string have = in ? std::string(std::istreambuf_iterator<char>(in), {}) : std::string();
        in.close();
        if (have == want) continue;
        const std::u8string u8 = p.u8string();
        std::string err;
        if (!write_file_atomic(std::string(u8.begin(), u8.end()), want, &err)) errors.push_back(err);
    }
    return errors;
}

std::vector<BuiltPoint> read_built_points(const std::string& path, std::string* hash, std::vector<std::string>* refused) {
    std::vector<BuiltPoint> out;
    std::ifstream in(stdfs::u8path(path), std::ios::binary);
    for (std::string line; std::getline(in, line);) {
        const std::string t = text::trim(line);
        if (hash && t.rfind("# hash ", 0) == 0) *hash = text::trim(t.substr(7));
        if (t.empty() || t[0] == '#') continue;
        std::istringstream f(t);
        BuiltPoint p;
        std::string offset, kind, word;
        f >> p.module >> offset >> kind >> word >> p.site;
        p.offset = std::strtoull(offset.c_str(), nullptr, 0);
        p.kind = kind == "observe" ? MT_HOOK_OBSERVE : kind == "take_over" ? MT_HOOK_TAKE_OVER : kind == "replace" ? MT_HOOK_REPLACE : 0;
        if (f && p.kind) out.push_back(p);
        else if (refused) refused->push_back(t);
    }
    return out;
}

}  // namespace nxrt::mods::detail
