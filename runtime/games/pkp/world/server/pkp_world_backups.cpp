// SPDX-License-Identifier: GPL-3.0-or-later
// World server: timed autosaves and folder backups (pkp_world_backups.h).
#include "world/server/pkp_world_backups.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <mutex>
#include <thread>

#include "core/pkp_save_files.h"
#include "nxrt/log.h"
#include "world/proto/pkp_world_proto.h"

namespace nxrt::games::pkp::world::server::backups {
namespace {

using proto::kTag;
namespace fs = std::filesystem;

Config g_cfg{};
double g_last_autosave_s = 0;
int g_autosave_count = 0;
bool g_autosave_pending = false;
bool g_manual_pending = false;
bool g_started = false;

std::mutex g_notes_mu;
std::vector<std::string> g_notes;

std::mutex g_worker_mu;
std::thread g_worker;
std::atomic<bool> g_worker_running{false};

void push_note(std::string line) {
    std::lock_guard<std::mutex> lk(g_notes_mu);
    g_notes.push_back(std::move(line));
}

std::string timestamp_name() {
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char buf[32];
    std::snprintf(buf, sizeof buf, "%04d%02d%02d-%02d%02d%02d",
                  tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec);
    return buf;
}

bool is_skipped_name(const std::string& name) {
    if (name.find(".work.") != std::string::npos) return true;
    if (name.size() >= 4 && name.compare(name.size() - 4, 4, ".tmp") == 0) return true;
    if (name.size() >= 4 && name.compare(name.size() - 4, 4, ".log") == 0) return true;
    if (name.find(".log.prev") != std::string::npos) return true;
    return false;
}

bool is_backup_dir_name(const std::string& name) {
    if (name.size() < 15 || name[8] != '-') return false;
    for (int i = 0; i < 15; ++i) {
        if (i == 8) continue;
        if (name[i] < '0' || name[i] > '9') return false;
    }
    return true;
}

struct CopyStats {
    size_t files = 0;
    uint64_t bytes = 0;
};

bool copy_tree(const fs::path& src_root, const fs::path& dst_root, const fs::path& skip_dir, CopyStats* stats, std::string* err) {
    std::error_code ec;
    fs::create_directories(dst_root, ec);
    if (ec) {
        *err = "cannot create " + save_files::u8(dst_root) + ": " + ec.message();
        return false;
    }
    for (auto it = fs::recursive_directory_iterator(src_root, fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const fs::path p = it->path();
        std::error_code eq_ec;
        if (fs::equivalent(p, skip_dir, eq_ec) && !eq_ec) {
            it.disable_recursion_pending();
            continue;
        }
        const std::string fname = save_files::u8(p.filename());
        if (is_skipped_name(fname)) {
            if (it->is_directory(ec)) it.disable_recursion_pending();
            continue;
        }
        const fs::path rel = fs::relative(p, src_root, ec);
        if (ec || rel.empty()) continue;
        const fs::path out = dst_root / rel;
        if (it->is_directory(ec)) {
            fs::create_directories(out, ec);
            if (ec) {
                *err = "cannot create " + save_files::u8(out) + ": " + ec.message();
                return false;
            }
        } else if (it->is_regular_file(ec)) {
            fs::create_directories(out.parent_path(), ec);
            fs::copy_file(p, out, fs::copy_options::overwrite_existing, ec);
            if (ec) {
                *err = "cannot copy " + save_files::u8(rel) + ": " + ec.message();
                return false;
            }
            std::error_code sz_ec;
            const uint64_t sz = fs::file_size(out, sz_ec);
            if (!sz_ec) stats->bytes += sz;
            ++stats->files;
        }
    }
    if (ec) {
        *err = "walk failed: " + ec.message();
        return false;
    }
    return true;
}

size_t prune_old(const fs::path& backups_root, int keep) {
    if (keep < 1) keep = 1;
    std::error_code ec;
    std::vector<std::string> names;
    for (const auto& entry : fs::directory_iterator(backups_root, ec)) {
        if (!entry.is_directory(ec)) continue;
        const std::string n = save_files::u8(entry.path().filename());
        if (is_backup_dir_name(n)) names.push_back(n);
    }
    std::sort(names.begin(), names.end(), std::greater<std::string>());
    size_t pruned = 0;
    for (size_t i = static_cast<size_t>(keep); i < names.size(); ++i) {
        std::error_code rm_ec;
        fs::remove_all(backups_root / save_files::from_u8(names[i]), rm_ec);
        if (!rm_ec) ++pruned;
        else NXLOG_W(kTag, "backups: could not remove old backup %s: %s", names[i].c_str(), rm_ec.message().c_str());
    }
    return pruned;
}

void run_backup(fs::path world_dir, int keep, std::string reason) {
    const auto t0 = std::chrono::steady_clock::now();
    const fs::path backups_root = world_dir / "world-server" / "backups";
    std::error_code ec;
    fs::create_directories(backups_root, ec);

    std::string base = timestamp_name();
    std::string name = base;
    for (int suffix = 2; fs::exists(backups_root / save_files::from_u8(name), ec); ++suffix)
        name = base + "-" + std::to_string(suffix);

    const fs::path dst = backups_root / save_files::from_u8(name);
    CopyStats stats;
    std::string err;
    const bool ok = copy_tree(world_dir, dst, backups_root, &stats, &err);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();

    if (!ok) {
        NXLOG_W(kTag, "backups: backup (%s) to %s failed: %s (%.1f ms)", reason.c_str(), save_files::u8(dst).c_str(), err.c_str(), ms);
        push_note("backup failed: " + err);
    } else {
        const size_t pruned = prune_old(backups_root, keep);
        NXLOG_I(kTag, "backups: backup (%s) written to %s (%zu files, %llu bytes, %.1f ms; pruned %zu old, keeping %d)",
                reason.c_str(), save_files::u8(dst).c_str(), stats.files, static_cast<unsigned long long>(stats.bytes), ms, pruned, keep);
        char note[256];
        std::snprintf(note, sizeof note, "backup: %s (%zu files, %llu bytes, %.1f ms)",
                      name.c_str(), stats.files, static_cast<unsigned long long>(stats.bytes), ms);
        push_note(note);
    }
    g_worker_running.store(false, std::memory_order_release);
}

void start_worker(const std::string& reason) {
    std::lock_guard<std::mutex> lk(g_worker_mu);
    if (g_worker_running.load(std::memory_order_acquire)) {
        NXLOG_W(kTag, "backups: skipping backup (%s): a previous backup is still copying", reason.c_str());
        push_note("backup skipped: another backup is still running");
        return;
    }
    if (g_worker.joinable()) g_worker.join();
    const fs::path world_dir = save_files::save_dir();
    const int keep = g_cfg.backups_kept > 0 ? g_cfg.backups_kept : 1;
    g_worker_running.store(true, std::memory_order_release);
    g_worker = std::thread(run_backup, world_dir, keep, reason);
}

}  // namespace

void start(const Config& cfg, double now_s) {
    g_cfg = cfg;
    g_last_autosave_s = now_s;
    g_autosave_count = 0;
    g_autosave_pending = false;
    g_manual_pending = false;
    g_started = true;
    NXLOG_I(kTag, "backups: started (autosave every %d min%s, backup every %d autosaves%s, keep %d; world %s)",
            g_cfg.autosave_minutes, g_cfg.autosave_minutes <= 0 ? " [off]" : "",
            g_cfg.backup_every, g_cfg.backup_every <= 0 ? " [manual only]" : "",
            g_cfg.backups_kept, save_files::u8(save_files::save_dir()).c_str());
}

void stop() {
    g_started = false;
    std::lock_guard<std::mutex> lk(g_worker_mu);
    if (g_worker.joinable()) g_worker.join();
    g_worker_running.store(false, std::memory_order_release);
}

bool autosave_due(double now_s, bool world_up, bool save_busy) {
    if (!g_started || g_cfg.autosave_minutes <= 0 || !world_up || save_busy) return false;
    const double interval_s = static_cast<double>(g_cfg.autosave_minutes) * 60.0;
    if (now_s - g_last_autosave_s < interval_s) return false;
    g_last_autosave_s = now_s;
    g_autosave_pending = true;
    NXLOG_I(kTag, "backups: timed autosave due (%d min elapsed)", g_cfg.autosave_minutes);
    return true;
}

void request_manual_backup() {
    g_manual_pending = true;
}

void on_save_finished(bool ok, const std::string& why, size_t raw_bytes, double save_s) {
    if (!g_started) return;
    const bool was_manual = g_manual_pending;
    const bool was_autosave = g_autosave_pending;
    g_manual_pending = false;
    g_autosave_pending = false;

    const std::string folder = save_files::u8(save_files::save_dir());
    if (!ok) {
        NXLOG_W(kTag, "backups: world save failed (folder %s, %.2f s): %s", folder.c_str(), save_s, why.c_str());
        if (was_manual) push_note("backup cancelled: world save failed (" + why + ")");
        return;
    }

    NXLOG_I(kTag, "backups: world save complete (folder %s, %zu bytes, %.2f s)", folder.c_str(), raw_bytes, save_s);

    bool do_backup = false;
    std::string reason;
    if (was_manual) {
        do_backup = true;
        reason = "console";
    }
    if (was_autosave) {
        ++g_autosave_count;
        if (g_cfg.backup_every > 0 && (g_autosave_count % g_cfg.backup_every) == 0) {
            do_backup = true;
            if (reason.empty()) reason = "autosave #" + std::to_string(g_autosave_count);
            else reason += "+autosave";
        }
    }
    if (do_backup) start_worker(reason);
}

std::vector<std::string> take_notes() {
    std::lock_guard<std::mutex> lk(g_notes_mu);
    std::vector<std::string> out;
    out.swap(g_notes);
    return out;
}

}  // namespace nxrt::games::pkp::world::server::backups
