// SPDX-License-Identifier: GPL-3.0-or-later
// write_file_atomic (nxrt/file_write.h).
#include "nxrt/file_write.h"

#include <filesystem>
#include <fstream>
#include <system_error>

#if !defined(_WIN32)
#include <fcntl.h>
#include <unistd.h>
#endif

namespace nxrt {

#if !defined(_WIN32)
namespace {
// Some Linux file systems (XFS) may write the rename to the disk before the bytes, so a power cut leaves an empty file under the
// final name. Best effort: a file system that cannot flush keeps the write as it was.
void flush_to_disk(const std::string& path) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;
    (void)::fsync(fd);
    ::close(fd);
}
}  // namespace
#endif

bool write_file_atomic(const std::string& path, std::string_view data, std::string* err) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path target(path);
    if (target.has_parent_path()) {
        fs::create_directories(target.parent_path(), ec);
        if (ec) {
            if (err) *err = "cannot create folder for " + path + ": " + ec.message();
            return false;
        }
    }
    const std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            if (err) *err = "cannot write " + tmp;
            return false;
        }
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        out.flush();
        if (!out) {
            if (err) *err = "cannot write " + tmp;
            out.close();
            fs::remove(tmp, ec);
            return false;
        }
    }
#if !defined(_WIN32)
    flush_to_disk(tmp);
#endif
    fs::rename(tmp, target, ec);   // replaces an existing file on Windows
    if (ec) {
        std::error_code rm_ec;
        fs::remove(tmp, rm_ec);
        if (err) *err = "cannot replace " + path + ": " + ec.message();
        return false;
    }
#if !defined(_WIN32)
    flush_to_disk(target.has_parent_path() ? target.parent_path().string() : std::string("."));
#endif
    return true;
}

}  // namespace nxrt
