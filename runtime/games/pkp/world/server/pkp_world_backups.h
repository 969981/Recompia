// SPDX-License-Identifier: GPL-3.0-or-later
// World server: timed autosaves and folder backups (modding-docs world-server/PLAN.md section 9).
// Copies the world folder (<save dir>) into <save dir>/world-server/backups/<yyyymmdd-hhmmss>/, skipping the backups folder itself,
// and prunes older backups past backups_kept. A backup runs only right after a world save finishes (on_save_finished), on a worker
// thread so the server's main loop never stalls. Main thread calls start, stop, autosave_due, request_manual_backup, on_save_finished
// and take_notes.
#pragma once
#include <cstddef>
#include <string>
#include <vector>

namespace nxrt::games::pkp::world::server::backups {

struct Config {
    int autosave_minutes = 10;   // [pkp] world_autosave_minutes (0 = off)
    int backup_every = 6;        // [pkp] world_backup_every (0 = manual backup only)
    int backups_kept = 10;       // [pkp] world_backups_kept (>= 1)
};

void start(const Config& cfg, double now_s);
void stop();

// True when the autosave interval has passed with the world up and no save in flight. Resets the timer and records that the
// resulting save is a timed autosave (so every backup_every-th one triggers a backup).
bool autosave_due(double now_s, bool world_up, bool save_busy);

// Console `backup`: marks that the next finished world save should write a backup.
void request_manual_backup();

// Called when a world save finishes (Server::on_snapshot). Logs the save summary and starts a backup worker when owed.
void on_save_finished(bool ok, const std::string& why, size_t raw_bytes, double save_s);

// Console notes produced by completed backups; emptied.
std::vector<std::string> take_notes();

}  // namespace nxrt::games::pkp::world::server::backups
