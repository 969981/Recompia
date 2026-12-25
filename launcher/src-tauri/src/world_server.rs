// SPDX-License-Identifier: GPL-3.0-or-later
//! Co-op v3 (World Server): spawning and stopping a local world server, piping stdin commands, tailing server.log,
//! copying a single-player save into a new world folder, and launching a client against a world server.
//!
//! Server configuration is owned by `<world>/server.toml` (written atomically on start with `port`, `password`,
//! `max_players`, preserving any operator keys like `world_name`, `autosave_minutes`, `backup_every`, `backups_kept`,
//! `log_level`). Because `NXRT_PKP_WORLD_PORT` / `PASSWORD` / `MAX_PLAYERS` are NOT set in the server's environment
//! (and explicitly cleared), a server started by hand from the same world folder behaves identically to one started
//! from the launcher.
//!
//! Server process (`pkp.exe --log <world>/world-server/server.log`, stdin piped):
//!   NXRT_PKP_WORLD_MODE=server
//!   NXRT_FS_SAVE_DIR=<world folder>        single-player save layout owned by the server
//!   NXRT_BOOT_GFX=null                     no window, no GPU
//!   NXRT_AUDIO_SINK=null                   no audio device
//!   NXRT_ALLOW_MULTIPLE=1                  server and local client can run side by side
//!   NXRT_PLAY_CAPTURE_MOUSE=0
//!   NXRT_DIAG_WATCHDOG_SECONDS=86400
//!   NXRT_TEST_FREEZE_EXIT=false
//!
//! Client process (`pkp.exe --log <client-dir>/client.log`):
//!   NXRT_PKP_WORLD_MODE=client
//!   NXRT_PKP_WORLD_CONNECT=<host:port>
//!   NXRT_PKP_WORLD_PASSWORD=<text>         optional
//!   NXRT_FS_SAVE_DIR=<client save folder>  under the launcher's data folder; holds S00 system data only (~17 KB)
//!   NXRT_MEMORY_LAZY_COMMIT=on             required while running server + client on one PC
//!   NXRT_ALLOW_MULTIPLE=1
//!   NXRT_DIAG_WATCHDOG_SECONDS=86400

use serde::{Deserialize, Serialize};
use std::collections::HashMap;
use std::fs;
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::process::{Child, ChildStdin, Stdio};
use std::sync::{Arc, Mutex};
mod shutdown;
use shutdown::refresh_locked;
pub use shutdown::stop_server;
use std::thread;
use std::time::{Instant, SystemTime, UNIX_EPOCH};

use crate::config::{WORLD_MAX_PLAYERS, WORLD_MIN_PLAYERS};
use crate::world_version::{self, Game};
use crate::{fsutil, host, paths, play, saveimport, world_album, world_source};

pub const READY_MARKER: &str = "bodies: stage up";
// The server's save alarm (Server::save_alarm_frame and on_world_saved, pkp_world_server_deltas.cpp).
const SAVE_FAILS_MARKER: &str = "server: the world CANNOT be saved";
const SAVE_WORKS_MARKER: &str = "server: the world is saved again";
// The server's relay lines (world_link.cpp): the first answer to its registration, or a refusal with its status.
const RELAY_OK_MARKER: &str = " registered server id '";
const RELAY_REJECTED_MARKER: &str = " rejected server id '";
/// The server registers every 5 s, and the relay keeps a stopped server's ID for 7 s: only after this long is no registration a fault.
const RELAY_GRACE_SECS: u64 = 15;
const CLIENT_EXIT_TAIL_LINES: usize = 12;
/// How far back the reason of a client's end is looked for: other threads still write while it closes.
const CLIENT_REASON_TAIL_LINES: usize = 500;
const DEFAULT_TAIL_LINES: usize = 80;
const LOG_TAIL_MAX_BYTES: u64 = 64 * 1024;

#[derive(Serialize, Clone, Debug)]
pub struct WorldFolder {
    pub name: String,
    pub path: String,
    pub has_save: bool,
    /// The game version it belongs to ("2.0.1a", "3.0.0", "newer"); None before it has a world.
    pub game: Option<&'static str>,
    /// Outcome of bringing the importing player's photo album to this PC ("copied", "kept_existing", "game_running", "failed").
    #[serde(skip_serializing_if = "Option::is_none")]
    pub album: Option<&'static str>,
}

#[derive(Serialize, Clone, Debug)]
#[serde(rename_all = "camelCase")]
pub struct WorldBackup {
    pub name: String,
    pub path: String,
    pub bytes: u64,
}

#[derive(Deserialize, Clone, Debug)]
#[serde(rename_all = "camelCase")]
pub struct StartOptions {
    pub world_dir: String,
    pub port: u16,
    #[serde(default)]
    pub password: String,
    pub max_players: u8,
    /// "relay" (default) or "direct" (opt-in under Advanced).
    #[serde(default)]
    pub mode: String,
    #[serde(default)]
    pub relay: String,
    #[serde(default)]
    pub server_id: String,
}

#[derive(Serialize, Clone, Default, Debug)]
#[serde(rename_all = "camelCase")]
pub struct ServerStatus {
    pub running: bool,
    pub ready: bool,
    pub stopping: bool,
    pub port: u16,
    pub world_dir: String,
    pub log_path: String,
    pub exit_code: Option<i32>,
    /// The running server cannot save its world: what is played now is lost.
    pub save_fails: bool,
    /// The running server's registration with its relay: "" (direct connect), "waiting", "ok", "id_in_use" or "unreachable".
    pub relay_state: &'static str,
    pub log_tail: Vec<String>,
    /// Per profile: its last game client, when that ended abnormally or right after launch. Oldest first.
    pub client_exits: Vec<ClientExit>,
    /// Outcome of bringing an already-imported world's photo album to this PC on server start.
    #[serde(skip_serializing_if = "Option::is_none")]
    pub album: Option<&'static str>,
}

/// A game client started by Join that ended abnormally, within `CLIENT_EARLY_EXIT_SECS` of launch, or for a reason its log names.
#[derive(Serialize, Clone, Debug)]
#[serde(rename_all = "camelCase")]
pub struct ClientExit {
    /// Counts client runs this launcher session, so the page shows each outcome once.
    pub seq: u64,
    pub profile_id: String,
    pub profile_name: String,
    pub code: Option<i32>,
    pub run_secs: u64,
    /// Why it ended, when its log says so (`client_end_reason`), else "".
    pub reason: &'static str,
    pub log_path: String,
    pub log_tail: Vec<String>,
}

/// A client that ends sooner than this after launch never reached the world: the player is left at the launcher.
const CLIENT_EARLY_EXIT_SECS: u64 = 20;

/// True when a client run that ended with `code` after `run_secs` is a failure the player has to be told about.
fn client_exit_is_failure(code: Option<i32>, run_secs: u64) -> bool {
    code != Some(0) || run_secs < CLIENT_EARLY_EXIT_SECS
}

/// Why the client's session ended, by the last such line of its log; "" when the player closed the game or nothing says why.
fn client_end_reason(lines: &[String]) -> &'static str {
    if lines.iter().any(|l| l.contains("graphics device lost")) {
        return "device_lost";
    }
    let Some(end) = lines.iter().rposition(|l| l.contains("terminal: session ended (")) else {
        return "";
    };
    if lines[end].contains("(kicked by the server") {
        return "kicked";
    }
    // "terminal: refused: refused (code 0x104 password): wrong password", just before it (codes: pkp_world_proto.h, world_link.h)
    let code = lines[..end]
        .iter()
        .rev()
        .find(|l| l.contains("terminal: refused: ") || l.contains("terminal: disconnected: "))
        .and_then(|l| l.split("(code 0x").nth(1))
        .and_then(|l| u16::from_str_radix(l.split([' ', ')']).next()?, 16).ok());
    if lines[end].contains("(refused: ") {
        return match code {
            _ if lines[end].contains("the server is still starting") => "starting",
            // "this server plays game 3.0.0, yours is 2.0.1a: ..." (check_build in pkp_world_proto_handshake.cpp)
            Some(0x102) if lines[end].contains("plays game 3.0.0, yours is 2.0.1a") => "server_newer_game",
            Some(0x102) if lines[end].contains("plays game 2.0.1a, yours is 3.0.0") => "server_older_game",
            Some(0x100..=0x103) => "other_package",
            Some(0x104) => "password",
            Some(0x105 | 1) => "full",
            _ => "",
        };
    }
    if lines[end].contains("(connection lost: ") {
        return if code == Some(0x180) { "server_stopped" } else { "lost" };
    }
    if lines[end].contains("(could not join: ") || lines[end].contains("(cannot connect to ") {
        return "no_answer";
    }
    // the end of the house wait (pkp_terminal_own_waits.cpp)
    if lines[end].contains("(a house did not load") {
        return if lines[end].contains("graphics memory is full") { "house_memory_full" } else { "house_not_loaded" };
    }
    ""
}

struct RunningServer {
    child: Child,
    stdin: Option<ChildStdin>,
    port: u16,
    world_dir: PathBuf,
    log_path: PathBuf,
    ready: bool,
    stopping: bool,
    log_scan_pos: u64,
    save_fails: bool,
    save_scan_pos: u64,
    relay_state: &'static str,
    relay_scan_pos: u64,
    started: Instant,
}

impl Drop for RunningServer {
    fn drop(&mut self) {
        if let Some(mut stdin) = self.stdin.take() {
            let _ = writeln!(stdin, "stop");
            let _ = stdin.flush();
        }
    }
}

#[derive(Default)]
struct Inner {
    running: Option<RunningServer>,
    last_port: u16,
    last_world_dir: PathBuf,
    last_log_path: PathBuf,
    last_exit_code: Option<i32>,
    client_seq: u64,
    client_exits: Vec<ClientExit>,
    running_clients: HashMap<String, u64>,
    /// The game playing a fresh world's opening, and that world's folder.
    opening: Option<(Child, PathBuf)>,
}

impl Inner {
    /// The folder of the fresh world whose opening is being played now.
    fn opening_world(&mut self) -> Option<PathBuf> {
        let (child, dir) = self.opening.as_mut()?;
        if matches!(child.try_wait(), Ok(None)) {
            return Some(dir.clone());
        }
        self.opening = None;
        None
    }
}

#[derive(Default)]
pub struct WorldServerState(Mutex<Inner>);

impl WorldServerState {
    fn reserve_client_profile(&self, profile_id: &str, profile_name: &str) -> Result<u64, String> {
        let mut inner = self.0.lock().unwrap();
        if inner.running_clients.contains_key(profile_id) {
            return Err(format!(
                "A co-op client is already running for profile \"{}\". Close it first or choose another profile.",
                profile_name
            ));
        }
        inner.client_seq += 1;
        let seq = inner.client_seq;
        inner.client_exits.retain(|e| e.profile_id != profile_id);
        inner.running_clients.insert(profile_id.to_string(), seq);
        Ok(seq)
    }

    fn release_client_profile(&self, profile_id: &str, seq: u64) {
        let mut inner = self.0.lock().unwrap();
        if inner.running_clients.get(profile_id).copied() == Some(seq) {
            inner.running_clients.remove(profile_id);
        }
    }

    pub fn is_client_running(&self, profile_id: &str) -> bool {
        self.0.lock().unwrap().running_clients.contains_key(profile_id)
    }
}

/// Where the launcher stores created world server folders.
pub fn worlds_root(game_dir: &Path) -> PathBuf {
    paths::local_data_dir()
        .unwrap_or_else(|| game_dir.to_path_buf())
        .join("world-servers")
}

fn client_save_dir_in(base: &Path, profile_id: &str) -> Result<PathBuf, String> {
    if !crate::profiles::is_id(profile_id) {
        return Err("Invalid profile id.".into());
    }
    if profile_id == crate::profiles::DEFAULT_ID {
        Ok(base.join("world-client-save"))
    } else {
        Ok(base.join(format!("world-client-save-{profile_id}")))
    }
}

/// Per-profile co-op client folder. The default profile keeps `world-client-save` so existing
/// players keep their identity, bag, and name; additional profiles get isolated sibling folders.
pub fn client_save_dir_for_profile(game_dir: &Path, profile_id: &str) -> Result<PathBuf, String> {
    let base = paths::local_data_dir().unwrap_or_else(|| game_dir.to_path_buf());
    client_save_dir_in(&base, profile_id)
}

/// Sanitizes a user-chosen world name into a safe single folder segment.
pub fn sanitize_world_name(raw: &str) -> String {
    let mut out = String::new();
    for ch in raw.trim().chars() {
        if ch.is_ascii_alphanumeric() || ch == '-' || ch == '_' || ch == ' ' {
            out.push(ch);
        }
    }
    let trimmed = out.trim().trim_matches('.').to_string();
    if trimmed.is_empty() {
        format!("world-{}", unix_secs())
    } else {
        trimmed
    }
}

fn unix_secs() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0)
}

/// True when `dir` looks like a game save folder (has `account/` or `G00/`).
pub fn looks_like_save(dir: &Path) -> bool {
    dir.join("account").is_dir() || dir.join("G00").is_dir()
}

/// True when `dir` contains an initialized world save (`G00/` directly or under `account/<key>/G00/`).
/// Unlike `looks_like_save`, an `S00`-only folder (system data without a world save) returns `false`.
pub fn has_world_save(dir: &Path) -> bool {
    if dir.join("G00").is_dir() {
        return true;
    }
    let acc = dir.join("account");
    let Ok(rd) = fs::read_dir(&acc) else {
        return false;
    };
    for entry in rd.flatten() {
        if entry.path().join("G00").is_dir() {
            return true;
        }
    }
    false
}

/// Lists world folders under `worlds_root(game_dir)`.
pub fn list_worlds(game_dir: &Path) -> Vec<WorldFolder> {
    let root = worlds_root(game_dir);
    let Ok(rd) = fs::read_dir(&root) else {
        return Vec::new();
    };
    let mut list = Vec::new();
    for entry in rd.flatten() {
        let path = entry.path();
        if !path.is_dir() {
            continue;
        }
        let name = entry.file_name().to_string_lossy().to_string();
        list.push(WorldFolder {
            name,
            has_save: has_world_save(&path),
            game: world_version::world_game(&path).map(Game::name),
            path: path.display().to_string(),
            album: None,
        });
    }
    list.sort_by(|a, b| a.name.to_lowercase().cmp(&b.name.to_lowercase()));
    list
}

/// Copies one player's save out of a save folder: that account and nothing of the other profiles, whose worlds are other worlds.
fn copy_account_into_world(src: &Path, key: &str, dst: &Path) -> Result<(), String> {
    let (from, to) = (src.join("account"), dst.join("account"));
    let meta = format!("{key}.meta");
    let copy = || -> std::io::Result<()> {
        copy_dir_filtered(&from.join(key), &to.join(key), false)?;
        for (file, copy) in [(from.join(&meta), to.join(&meta)), (src.join("device.meta"), dst.join("device.meta"))] {
            if file.is_file() {
                fs::copy(file, copy)?;
            }
        }
        for dir in ["device", "cache"] {
            if src.join(dir).is_dir() {
                copy_dir_filtered(&src.join(dir), &dst.join(dir), false)?;
            }
        }
        Ok(())
    };
    copy().map_err(|e| format!("Failed copying save into world folder: {e}"))
}

/// Copies a folder without the game's and the launcher's temporary files. At the top level, what a server or co-op v2 keeps beside a
/// save stays out too. The source is only read.
fn copy_dir_filtered(src: &Path, dst: &Path, top_level: bool) -> std::io::Result<()> {
    fs::create_dir_all(dst)?;
    for entry in fs::read_dir(src)? {
        let entry = entry?;
        let name = entry.file_name().to_string_lossy().to_string();
        if top_level
            && matches!(
                name.as_str(),
                "world-server"
                    | "coop.marker"
                    | "coop.json"
                    | "stamp.json"
                    | "group.bin"
                    | "peers.json"
                    | "incoming"
                    | "split"
            )
        {
            continue;
        }
        if name.contains(".work.") || name.ends_with(".tmp") || name == "play_time.ini" {
            continue;
        }
        let from = entry.path();
        let to = dst.join(entry.file_name());
        if entry.metadata()?.is_dir() {
            copy_dir_filtered(&from, &to, false)?;
        } else {
            fs::copy(&from, &to)?;
        }
    }
    Ok(())
}

/// Copies only the system data a client needs (`account/<key>.meta`, `account/<key>/S00/**`, `device.meta`, `cache/**`),
/// skipping `G00/` world files so we don't duplicate tens of MB of the player's single-player world.
pub fn copy_client_system_data(src: &Path, dst: &Path) -> Result<(), String> {
    if !src.is_dir() {
        return Err(format!("Source save folder does not exist: {}", src.display()));
    }
    fs::create_dir_all(dst).map_err(|e| format!("Cannot create client save folder {}: {e}", dst.display()))?;

    for name in ["device.meta", "coop-uid.txt"] {
        let f = src.join(name);
        if f.is_file() {
            let _ = fs::copy(&f, dst.join(name));
        }
    }
    let cache = src.join("cache");
    if cache.is_dir() {
        let _ = copy_dir_filtered(&cache, &dst.join("cache"), false);
    }

    let acc_src = src.join("account");
    if acc_src.is_dir() {
        let acc_dst = dst.join("account");
        fs::create_dir_all(&acc_dst).map_err(|e| format!("Cannot create {}: {e}", acc_dst.display()))?;
        let rd = fs::read_dir(&acc_src).map_err(|e| format!("Cannot read {}: {e}", acc_src.display()))?;
        for entry in rd.flatten() {
            let name = entry.file_name().to_string_lossy().to_string();
            if name.contains(".work.") || name.ends_with(".tmp") {
                continue;
            }
            let from = entry.path();
            if from.is_file() && name.ends_with(".meta") {
                fs::copy(&from, acc_dst.join(&name))
                    .map_err(|e| format!("Failed copying {}: {e}", from.display()))?;
            } else if from.is_dir() {
                let s00 = from.join("S00");
                if s00.is_dir() {
                    copy_dir_filtered(&s00, &acc_dst.join(&name).join("S00"), false)
                        .map_err(|e| format!("Failed copying S00 system data: {e}"))?;
                }
            }
        }
    } else if src.join("S00").is_dir() {
        copy_dir_filtered(&src.join("S00"), &dst.join("S00"), false)
            .map_err(|e| format!("Failed copying S00 system data: {e}"))?;
    }
    Ok(())
}

/// Copies only the requested profile's S00 system data (never G00/B00 and never another profile's S00)
/// into a per-profile co-op client folder.
pub fn copy_client_profile_system_data(src: &Path, account_key: &str, dst: &Path) -> Result<(), String> {
    fs::create_dir_all(dst).map_err(|e| format!("Cannot create client save folder {}: {e}", dst.display()))?;
    for name in ["device.meta"] {
        let f = src.join(name);
        if f.is_file() {
            let _ = fs::copy(&f, dst.join(name));
        }
    }
    let acc_src = src.join("account");
    let prof_src = acc_src.join(account_key);
    if prof_src.join("S00").is_dir() {
        let acc_dst = dst.join("account");
        fs::create_dir_all(&acc_dst).map_err(|e| format!("Cannot create {}: {e}", acc_dst.display()))?;
        let meta = acc_src.join(format!("{account_key}.meta"));
        if meta.is_file() {
            fs::copy(&meta, acc_dst.join(format!("{account_key}.meta")))
                .map_err(|e| format!("Failed copying {}: {e}", meta.display()))?;
        }
        copy_dir_filtered(&prof_src.join("S00"), &acc_dst.join(account_key).join("S00"), false)
            .map_err(|e| format!("Failed copying S00 system data: {e}"))?;
    }
    Ok(())
}

/// In a world made from a save of the first online co-op: its owner's bag, for the server's import (pkp_world_v2_bag.h).
const V2_BAG: &str = "v2-bag.bin";

/// The client save's copy of the player's own single-player common save (`look-source/CMNDAT.BIN`), from which the client reads the
/// player's look at join (#1264: the client save holds only S00, so its own G00 has no look). Outside `account/`, so the game never
/// loads it as a save. Refreshed on every join (a look changed in single player comes along); removed when there is no source.
pub const LOOK_SOURCE_DIR: &str = "look-source";

pub fn copy_client_look_source(sp_save: &Path, key: &str, client_save: &Path) -> Result<bool, String> {
    let src = sp_save.join("account").join(key).join("G00").join("CMNDAT.BIN");
    let dir = client_save.join(LOOK_SOURCE_DIR);
    if !src.is_file() {
        let _ = fs::remove_dir_all(&dir);
        return Ok(false);
    }
    fs::create_dir_all(&dir).map_err(|e| format!("Cannot create {}: {e}", dir.display()))?;
    fs::copy(&src, dir.join("CMNDAT.BIN")).map_err(|e| format!("Failed copying {}: {e}", src.display()))?;
    Ok(true)
}

/// Where a bundled or user-provided post-intro starter world template lives (H5 / R10-NEW-WORLD.md).
/// Checks `<local_data_dir>/world-starter` first, then `<game_dir>/world-starter`. One the co-op programs cannot read does not count.
pub fn starter_world_dir(game_dir: &Path) -> Option<PathBuf> {
    let mut candidates = Vec::new();
    if let Some(local) = paths::local_data_dir() {
        candidates.push(local.join("world-starter"));
    }
    candidates.push(game_dir.join("world-starter"));
    let program = coop_game(game_dir);
    candidates
        .into_iter()
        .find(|p| p.is_dir() && looks_like_save(p) && world_version::may_copy(p, program).is_ok())
}

/// True when a valid starter world template is available for "New world".
pub fn has_starter_world(game_dir: &Path) -> bool {
    starter_world_dir(game_dir).is_some()
}

/// Allocates a unique sanitized world folder path under `worlds_root(game_dir)`.
fn allocate_world_dir(game_dir: &Path, name: &str) -> (PathBuf, String) {
    let root = worlds_root(game_dir);
    let safe = sanitize_world_name(name);
    let mut dst = root.join(&safe);
    if dst.exists() {
        let mut n = 2u32;
        while root.join(format!("{safe}-{n}")).exists() {
            n += 1;
        }
        dst = root.join(format!("{safe}-{n}"));
    }
    let final_name = dst
        .file_name()
        .map(|s| s.to_string_lossy().to_string())
        .unwrap_or(safe);
    (dst, final_name)
}

/// Creates a new world folder under `worlds_root(game_dir)`.
/// Copies the starter world template when present; otherwise creates a fresh empty world folder with a default
/// `server.toml` ready for one-time in-game initialization (no existing single-player save required).
pub fn create_new_world(game_dir: &Path, name: &str) -> Result<WorldFolder, String> {
    if let Some(src) = starter_world_dir(game_dir) {
        let src_s = src.display().to_string();
        return copy_into_new_world(game_dir, name, Some(&src_s));
    }
    let (dst, final_name) = allocate_world_dir(game_dir, name);
    fs::create_dir_all(&dst).map_err(|e| format!("Cannot create world folder {}: {e}", dst.display()))?;
    write_server_toml(&dst, 47620, "", WORLD_MAX_PLAYERS, "", "")?;
    Ok(WorldFolder {
        name: final_name,
        path: dst.display().to_string(),
        has_save: false,
        game: None,
        album: None,
    })
}

/// Launches the interactive game (`pkp.exe`) pointed at a fresh world folder (`NXRT_FS_SAVE_DIR`) so the player
/// can complete the one-time intro (language, look, character name) without touching their single-player save.
/// Only the co-op programs' own game version may do that, and only in a folder without a world.
/// The character made there goes to the player who joins from this PC as `profile_id`.
pub fn init_new_world(state: &WorldServerState, game_dir: &Path, world_dir: &str, profile_id: Option<&str>) -> Result<(), String> {
    let trimmed = world_dir.trim();
    if trimmed.is_empty() {
        return Err("Select or create a world folder first.".into());
    }
    let dir = PathBuf::from(trimmed);
    if !dir.is_dir() {
        return Err(format!("World folder does not exist: {}", dir.display()));
    }
    if has_world_save(&dir) {
        return Err("This world is set up already. Start the server to play it.".into());
    }
    if is_running(state) {
        return Err("Stop the running world server before initializing a fresh world.".into());
    }
    let mut inner = state.0.lock().unwrap();
    if inner.opening_world().is_some() {
        return Err("The game is already open to set up a fresh world. Close it first.".into());
    }
    let exe = host::game_exe(game_dir);
    if !exe.is_file() {
        return Err(NOT_SET_UP.into());
    }
    let (solo, coop) = (world_version::solo_game(game_dir, &exe), world_version::coop_game(game_dir, &server_exe(game_dir)?));
    if solo.is_none() || solo != coop {
        let name = |g: Option<Game>| g.map_or("unknown", Game::name);
        return Err(format!(
            "The game and the co-op programs are not the same version (game: {}, co-op programs: {}), so the game cannot make this world. Run Set up again on the Set up page, or copy a save into a new world.",
            name(solo),
            name(coop)
        ));
    }
    let _ = host::sync_runtime_files(&paths::exe_dir(), game_dir);
    let player = joining_profile(game_dir, profile_id)?;
    // This world has no character yet whose ID the player could take over: the account folder named here does not exist.
    let id = world_source::joining_uuid(&player.client_save, &player.solo_save, &player.solo_key, &player.nickname, &dir.join("account").join(&player.solo_key))?;
    world_version::set_line(&dir, "import_uuid", &id).map_err(|e| format!("Cannot write server.toml in {}: {e}", dir.display()))?;

    let srv_dir = dir.join("world-server");
    fs::create_dir_all(&srv_dir).map_err(|e| format!("Cannot create {}: {e}", srv_dir.display()))?;
    let log_path = srv_dir.join("init.log");

    let mut cmd = host::command(&exe);
    cmd.current_dir(game_dir)
        .arg("--log")
        .arg(&log_path)
        .env("NXRT_FS_SAVE_DIR", dir.display().to_string())
        .env("NXRT_ALLOW_MULTIPLE", "1")
        .env_remove("NXRT_PKP_WORLD_MODE")
        .env_remove("NXRT_PKP_WORLD_CONNECT")
        .env_remove("NXRT_PKP_WORLD_RELAY")
        .env_remove("NXRT_PKP_WORLD_SERVER_ID")
        .env_remove("NXRT_PKP_WORLD_PASSWORD")
        .env_remove("NXRT_PKP_WORLD_PORT")
        .env_remove("NXRT_PKP_WORLD_MAX_PLAYERS");
    let child = cmd
        .spawn()
        .map_err(|e| format!("Could not launch game to initialize fresh world: {e}"))?;
    inner.opening = Some((child, dir));
    Ok(())
}

/// Creates a new world folder under `worlds_root(game_dir)` from `source_dir` (or the player's current single-player save when it is
/// None/empty). The character in it goes to the player who joins from this PC as `profile_id`. The original save is never touched.
pub fn create_world_from_save(
    state: &WorldServerState,
    game_dir: &Path,
    name: &str,
    source_dir: Option<&str>,
    profile_id: Option<&str>,
) -> Result<WorldFolder, String> {
    let player = joining_profile(game_dir, profile_id)?;
    let mut world = copy_into_new_world(game_dir, name, source_dir)?;
    let dst = Path::new(&world.path);
    let owner = || -> Result<(), String> {
        let key = world_source::world_account(dst, "").ok_or("The copied save has no world.")?;
        let account = dst.join("account").join(key);
        let id = world_source::joining_uuid(&player.client_save, &player.solo_save, &player.solo_key, &player.nickname, &account)?;
        world_version::set_line(dst, "import_uuid", &id).map_err(|e| format!("Cannot write server.toml in {}: {e}", dst.display()))
    };
    owner().inspect_err(|_| {
        let _ = fs::remove_dir_all(dst);
    })?;
    let outcome = copy_world_album_to_player(dst, &player, state.is_client_running(&player.profile.id));
    world.album = outcome.as_str();
    Ok(world)
}

fn copy_into_new_world(game_dir: &Path, name: &str, source_dir: Option<&str>) -> Result<WorldFolder, String> {
    let (own, own_key) = saveimport::locate(game_dir);
    let mut src = match source_dir.map(str::trim).filter(|s| !s.is_empty()) {
        Some(p) => PathBuf::from(p),
        None => own,
    };
    if !looks_like_save(&src) && looks_like_save(&src.join("save")) {
        src = src.join("save");
    }
    if !src.is_dir() || !looks_like_save(&src) {
        return Err(format!(
            "No single-player save found at {}. Play once or choose a save folder first.",
            src.display()
        ));
    }
    let program = coop_game(game_dir);
    world_version::may_copy(&src, program)?;
    let v2 = world_source::v2_group(&src);
    let account = world_source::world_account(&src, v2.as_ref().map_or(own_key.as_str(), |(_, key)| key));
    if let Some(key) = &account {
        if src.join("account").join(format!("{key}.commit")).exists() {
            return Err("The last save there was cut off. Start and close that game once, then copy it.".into());
        }
    } else if !saveimport::is_save_folder(&src) {
        return Err(format!("There is no world in the save at {}. Play once or choose another save folder.", src.display()));
    }
    let (dst, final_name) = allocate_world_dir(game_dir, name);
    let copy = || -> Result<(), String> {
        match &account {
            Some(key) => copy_account_into_world(&src, key, &dst)?,
            None => saveimport::import(&dst, &saveimport::account_key_of(saveimport::DEFAULT_UID), &src).map(|_| ())?,
        }
        mark_copy(&dst, program)?;
        if let Some(bag) = world_source::v2_bag(&src) {
            let to = dst.join("world-server");
            fs::create_dir_all(&to)
                .and_then(|_| fs::copy(&bag, to.join(V2_BAG)))
                .map_err(|e| format!("Cannot copy the bag {}: {e}", bag.display()))?;
        }
        // The other players' own copies of the same co-op save are known by its ID.
        if let Some((group, _)) = &v2 {
            // It goes into a text file as it stands, so nothing but the letters and digits it is made of.
            if group.is_empty() || !group.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-' || b == b'_') {
                eprintln!("world: the co-op save {} has no usable group ID, so {} does not keep one", src.display(), dst.display());
                return Ok(());
            }
            world_version::set_line(&dst, "v2_group", group).map_err(|e| format!("Cannot write server.toml in {}: {e}", dst.display()))?;
        }
        Ok(())
    };
    copy().inspect_err(|_| {
        let _ = fs::remove_dir_all(&dst);
    })?;
    Ok(WorldFolder {
        name: final_name,
        path: dst.display().to_string(),
        has_save: has_world_save(&dst),
        game: world_version::world_game(&dst).map(Game::name),
        album: None,
    })
}

/// The game version of the co-op programs; None before Set up has made them.
pub fn coop_game(game_dir: &Path) -> Option<Game> {
    world_version::coop_game(game_dir, &server_exe(game_dir).ok()?)
}

/// A copied save belongs to the co-op programs' version from now on: the original stays what it was.
fn mark_copy(dst: &Path, program: Option<Game>) -> Result<(), String> {
    let Some(program) = program.filter(|_| has_world_save(dst)) else {
        return Ok(());
    };
    world_version::mark(dst, program).map_err(|e| format!("Cannot write server.toml in {}: {e}", dst.display()))
}

/// Copies a world of an older game version, so that the co-op programs can go on with the copy. Nothing in the old world changes. The
/// copy has all of it: the players with their bags and money, the followers and the settings; not the backups and logs.
pub fn copy_world_for_newer_game(state: &WorldServerState, game_dir: &Path, world_dir: &str) -> Result<WorldFolder, String> {
    let src = PathBuf::from(world_dir.trim());
    if world_dir.trim().is_empty() || !has_world_save(&src) {
        return Err("Select a world folder first.".into());
    }
    let program = world_version::coop_game(game_dir, &server_exe(game_dir)?)
        .ok_or("The game version of the co-op programs cannot be told. Run Set up again on the Set up page.")?;
    world_version::may_copy(&src, Some(program))?;
    if world_version::world_game(&src) >= Some(program) {
        return Err("This world already belongs to your game version. Start the server to play it.".into());
    }
    if is_running(state) || state.0.lock().unwrap().opening_world().is_some() {
        return Err("Stop the running world server first.".into());
    }
    let unfinished = fs::read_dir(src.join("account")).into_iter().flatten().flatten().any(|e| e.file_name().to_string_lossy().ends_with(".commit"));
    if unfinished {
        return Err("The last save of this world was cut off. Start and stop it once with the older game version, then copy it.".into());
    }
    let old_name = src.file_name().map(|s| s.to_string_lossy().to_string()).unwrap_or_default();
    let (dst, name) = allocate_world_dir(game_dir, &format!("{old_name} {}", program.name().replace('.', "-")));
    copy_whole_world(&src, &dst)
        .map_err(|e| format!("Failed copying the world: {e}"))
        .and_then(|_| mark_copy(&dst, Some(program)))
        .inspect_err(|_| {
            let _ = fs::remove_dir_all(&dst);   // the half copy just made here
        })?;
    Ok(WorldFolder { name, path: dst.display().to_string(), has_save: true, game: Some(program.name()), album: None })
}

fn copy_whole_world(src: &Path, dst: &Path) -> std::io::Result<()> {
    copy_dir_filtered(src, dst, true)?;
    let records = src.join("world-server");
    if !records.is_dir() {
        return Ok(());
    }
    let to = dst.join("world-server");
    fs::create_dir_all(&to)?;
    for entry in fs::read_dir(&records)? {
        let entry = entry?;
        let name = entry.file_name().to_string_lossy().to_string();
        if name == "backups" || name.ends_with(".log") || name.ends_with(".zip") || name.ends_with(".tmp") {
            continue;
        }
        if entry.metadata()?.is_dir() {
            copy_dir_filtered(&entry.path(), &to.join(&name), false)?;
        } else {
            fs::copy(entry.path(), to.join(&name))?;
        }
    }
    Ok(())
}

fn toml_quote(s: &str) -> String {
    let mut out = String::with_capacity(s.len() + 2);
    out.push('"');
    for ch in s.chars() {
        match ch {
            '\\' => out.push_str("\\\\"),
            '"' => out.push_str("\\\""),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c => out.push(c),
        }
    }
    out.push('"');
    out
}

/// Writes or updates `<world_dir>/server.toml` atomically with `port`, `password`, `max_players`, `relay` and
/// `server_id`, preserving any other keys (world_name, autosave_minutes, backup_every, backups_kept, log_level,
/// pause_when_empty, import_uuid) and comments.
pub fn write_server_toml(
    world_dir: &Path,
    port: u16,
    password: &str,
    max_players: u8,
    relay: &str,
    server_id: &str,
) -> Result<(), String> {
    let path = world_dir.join("server.toml");
    let max_p = max_players.clamp(WORLD_MIN_PLAYERS, WORLD_MAX_PLAYERS);
    let world_name = world_dir
        .file_name()
        .map(|s| s.to_string_lossy().to_string())
        .filter(|s| !s.is_empty())
        .unwrap_or_else(|| "My World".to_string());

    let content = if let Ok(existing) = fs::read_to_string(&path) {
        let mut seen_port = false;
        let mut seen_pass = false;
        let mut seen_max = false;
        let mut seen_relay = false;
        let mut seen_sid = false;
        let mut lines: Vec<String> = existing
            .lines()
            .map(|line| {
                let trimmed = line.trim();
                if let Some((k, _)) = trimmed.split_once('=') {
                    match k.trim().to_ascii_lowercase().as_str() {
                        "port" => {
                            seen_port = true;
                            return format!("port = {port}");
                        }
                        "password" => {
                            seen_pass = true;
                            return format!("password = {}", toml_quote(password));
                        }
                        "max_players" => {
                            seen_max = true;
                            return format!("max_players = {max_p}");
                        }
                        "relay" => {
                            seen_relay = true;
                            return format!("relay = {}", toml_quote(relay));
                        }
                        "server_id" => {
                            seen_sid = true;
                            return format!("server_id = {}", toml_quote(server_id));
                        }
                        _ => {}
                    }
                }
                line.to_string()
            })
            .collect();
        if !seen_port {
            lines.push(format!("port = {port}"));
        }
        if !seen_max {
            lines.push(format!("max_players = {max_p}"));
        }
        if !seen_pass {
            lines.push(format!("password = {}", toml_quote(password)));
        }
        if !seen_relay {
            lines.push(format!("relay = {}", toml_quote(relay)));
        }
        if !seen_sid {
            lines.push(format!("server_id = {}", toml_quote(server_id)));
        }
        format!("{}\n", lines.join("\n"))
    } else {
        format!(
            "# Recompia world server configuration\n\
             # Command-line flags (--port, --password, --max-players) and NXRT_* environment variables win over this file.\n\n\
             world_name = {}\n\
             port = {port}\n\
             max_players = {max_p}\n\
             password = {}\n\
             autosave_minutes = 3\n\
             backup_every = 20\n\
             backups_kept = 10\n\
             log_level = \"info\"\n\
             relay = {}\n\
             server_id = {}\n",
            toml_quote(&world_name),
            toml_quote(password),
            toml_quote(relay),
            toml_quote(server_id),
        )
    };

    fsutil::write_atomic(&path, content.as_bytes()).map_err(|e| match e {
        fsutil::AtomicFail::Write { tmp, error } => format!("Cannot write {}: {error}", tmp.display()),
        fsutil::AtomicFail::Replace { error } => format!("Cannot update {}: {error}", path.display()),
    })
}

pub fn build_server_env(world_dir: &Path) -> Vec<(&'static str, String)> {
    vec![
        ("NXRT_ALLOW_MULTIPLE", "1".into()),
        ("NXRT_BOOT_GFX", "null".into()),
        ("NXRT_AUDIO_SINK", "null".into()),
        ("NXRT_PLAY_CAPTURE_MOUSE", "0".into()),
        ("NXRT_DIAG_WATCHDOG_SECONDS", "86400".into()),
        ("NXRT_TEST_FREEZE_EXIT", "false".into()),
        ("NXRT_FS_SAVE_DIR", world_dir.display().to_string()),
        ("NXRT_PKP_WORLD_MODE", "server".into()),
    ]
}

pub fn build_client_env(
    client_save: &Path,
    address: &str,
    port: u16,
    password: &str,
    account_uid: Option<&str>,
    account_nickname: Option<&str>,
    player_ini: Option<&str>,
    player_controls: Option<&str>,
    disable_pipeline_cache_save: bool,
) -> Vec<(&'static str, String)> {
    let connect = format_connect_address(address, port);
    let mut env = vec![
        ("NXRT_ALLOW_MULTIPLE", "1".into()),
        ("NXRT_DIAG_WATCHDOG_SECONDS", "86400".into()),
        ("NXRT_MEMORY_LAZY_COMMIT", "on".into()),
        ("NXRT_FS_SAVE_DIR", client_save.display().to_string()),
        ("NXRT_PKP_WORLD_MODE", "client".into()),
        ("NXRT_PKP_WORLD_PASSWORD", password.to_string()),
    ];
    if let Some(uid) = account_uid.map(str::trim).filter(|s| !s.is_empty()) {
        env.push(("NXRT_ACCOUNT_UID", uid.to_string()));
    }
    if let Some(nick) = account_nickname.map(str::trim).filter(|s| !s.is_empty()) {
        env.push(("NXRT_ACCOUNT_NICKNAME", nick.to_string()));
    }
    if let Some(ini) = player_ini.map(str::trim).filter(|s| !s.is_empty()) {
        env.push(("NXRT_PLAY_PLAYER_INI", ini.to_string()));
    }
    if let Some(ctrls) = player_controls.map(str::trim).filter(|s| !s.is_empty()) {
        env.push(("NXRT_PLAY_PLAYER_CONTROLS", ctrls.to_string()));
    }
    if disable_pipeline_cache_save {
        env.push(("NXRT_NVN_PIPELINE_CACHE_SAVE", "off".into()));
    }
    if !connect.is_empty() {
        env.push(("NXRT_PKP_WORLD_CONNECT", connect));
    }
    env
}

pub fn format_connect_address(address: &str, port: u16) -> String {
    let host = address.trim();
    if host.is_empty() {
        return String::new();
    }
    if host.contains(':') {
        host.to_string()
    } else {
        format!("{host}:{port}")
    }
}

pub fn log_has_ready_line(lines: &[String]) -> bool {
    lines.iter().any(|l| l.contains(READY_MARKER))
}

/// The newly written text of `path` from `*scan_pos`, with an overlap of `marker` bytes so a chunk boundary never
/// splits a marker. Prevents missing a marker when >120 lines or >64 KB of log output are written between status polls.
fn new_log_text(path: &Path, scan_pos: &mut u64, marker: usize) -> Option<String> {
    let mut file = fs::File::open(path).ok()?;
    let len = file.metadata().map(|m| m.len()).unwrap_or(0);
    if len <= *scan_pos {
        return None;
    }
    file.seek(SeekFrom::Start(scan_pos.saturating_sub(marker as u64))).ok()?;
    let mut buf = Vec::new();
    file.read_to_end(&mut buf).ok()?;
    *scan_pos = len;
    Some(String::from_utf8_lossy(&buf).into_owned())
}

fn scan_log_for_ready(path: &Path, scan_pos: &mut u64) -> bool {
    new_log_text(path, scan_pos, READY_MARKER.len()).is_some_and(|text| text.contains(READY_MARKER))
}

/// Whether the server's saves fail, by the last such line; `before` when nothing new says so.
fn scan_log_for_save_alarm(path: &Path, scan_pos: &mut u64, before: bool) -> bool {
    let Some(text) = new_log_text(path, scan_pos, SAVE_FAILS_MARKER.len()) else {
        return before;
    };
    match (text.rfind(SAVE_FAILS_MARKER), text.rfind(SAVE_WORKS_MARKER)) {
        (None, None) => before,
        (fails, works) => fails > works,
    }
}

/// The server's registration with its relay, by the last such line; `before` when nothing new says so.
fn scan_log_for_relay(path: &Path, scan_pos: &mut u64, before: &'static str) -> &'static str {
    let Some(text) = new_log_text(path, scan_pos, RELAY_OK_MARKER.len()) else {
        return before;
    };
    match (text.rfind(RELAY_OK_MARKER), text.rfind(RELAY_REJECTED_MARKER)) {
        (None, None) => before,
        (ok, rejected) if ok > rejected => "ok",
        _ => "id_in_use",
    }
}

/// What the page says about the relay: a missing or refused registration counts only after `RELAY_GRACE_SECS`.
fn shown_relay_state(state: &'static str, secs: u64) -> &'static str {
    match state {
        "waiting" if secs >= RELAY_GRACE_SECS => "unreachable",
        "id_in_use" if secs < RELAY_GRACE_SECS => "waiting",
        s => s,
    }
}

/// Reads at most the last 64 KB of `path` (seeking from EOF) and returns up to `max_lines` lines.
fn read_tail(path: &Path, max_lines: usize) -> Vec<String> {
    let Ok(mut file) = fs::File::open(path) else {
        return Vec::new();
    };
    let len = file.metadata().map(|m| m.len()).unwrap_or(0);
    let start = len.saturating_sub(LOG_TAIL_MAX_BYTES);
    if file.seek(SeekFrom::Start(start)).is_err() {
        return Vec::new();
    }
    let mut buf = Vec::new();
    if file.read_to_end(&mut buf).is_err() {
        return Vec::new();
    }
    let text = String::from_utf8_lossy(&buf);
    let mut lines: Vec<String> = text.lines().map(|l| l.trim_end_matches('\r').to_string()).collect();
    if start > 0 && !lines.is_empty() {
        lines.remove(0); // drop partial line cut by the 64 KB seek
    }
    if lines.len() > max_lines {
        lines.drain(0..(lines.len() - max_lines));
    }
    lines
}

fn build_status(inner: &mut Inner, tail_lines: usize) -> ServerStatus {
    let n = if tail_lines == 0 { DEFAULT_TAIL_LINES } else { tail_lines.min(500) };
    if let Some(srv) = inner.running.as_mut() {
        let tail = read_tail(&srv.log_path, n);
        if !srv.ready && (scan_log_for_ready(&srv.log_path, &mut srv.log_scan_pos) || log_has_ready_line(&tail)) {
            srv.ready = true;
        }
        srv.save_fails = scan_log_for_save_alarm(&srv.log_path, &mut srv.save_scan_pos, srv.save_fails);
        if !srv.relay_state.is_empty() {
            srv.relay_state = scan_log_for_relay(&srv.log_path, &mut srv.relay_scan_pos, srv.relay_state);
        }
        ServerStatus {
            running: true,
            ready: srv.ready && !srv.stopping,
            stopping: srv.stopping,
            port: srv.port,
            world_dir: srv.world_dir.display().to_string(),
            log_path: srv.log_path.display().to_string(),
            exit_code: None,
            save_fails: srv.save_fails,
            relay_state: shown_relay_state(srv.relay_state, srv.started.elapsed().as_secs()),
            log_tail: tail,
            client_exits: inner.client_exits.clone(),
            album: None,
        }
    } else {
        let tail = if inner.last_log_path.as_os_str().is_empty() {
            Vec::new()
        } else {
            read_tail(&inner.last_log_path, n)
        };
        ServerStatus {
            running: false,
            ready: false,
            stopping: false,
            port: inner.last_port,
            world_dir: inner.last_world_dir.display().to_string(),
            log_path: inner.last_log_path.display().to_string(),
            exit_code: inner.last_exit_code,
            save_fails: false,
            relay_state: "",
            log_tail: tail,
            client_exits: inner.client_exits.clone(),
            album: None,
        }
    }
}


pub fn is_running(state: &WorldServerState) -> bool {
    let mut inner = state.0.lock().unwrap();
    refresh_locked(&mut inner);
    inner.running.is_some()
}

pub fn status(state: &WorldServerState, tail_lines: Option<usize>) -> ServerStatus {
    let mut inner = state.0.lock().unwrap();
    refresh_locked(&mut inner);
    build_status(&mut inner, tail_lines.unwrap_or(DEFAULT_TAIL_LINES))
}

pub fn valid_server_id(id: &str) -> bool {
    !id.is_empty()
        && id.len() <= 32
        && id
            .bytes()
            .all(|b| b.is_ascii_alphanumeric() || b == b'-' || b == b'_')
}

/// What a start says while Set up has not made the programs it needs.
const NOT_SET_UP: &str = if cfg!(windows) {
    "Co-op is not set up yet. Press Set up co-op on the Co-op page first."
} else {
    "Co-op runs on Windows only for now."
};

/// Locates a dedicated world program (`recompia-server` or `recompia-world`) in `game_dir` first, then `paths::exe_dir()`.
/// Never falls back to solo `pkp.exe`, which has no world-server or world-client code.
fn find_world_exe(game_dir: &Path, stem: &str) -> Result<PathBuf, String> {
    let name = if host::native_game() {
        stem.to_string()
    } else {
        format!("{stem}.exe")
    };
    let in_game = game_dir.join(&name);
    if in_game.is_file() {
        return Ok(in_game);
    }
    let in_launcher = paths::exe_dir().join(&name);
    if in_launcher.is_file() {
        return Ok(in_launcher);
    }
    Err(NOT_SET_UP.into())
}

/// Both co-op programs are there.
pub fn has_programs(game_dir: &Path) -> bool {
    server_exe(game_dir).is_ok() && client_exe(game_dir).is_ok()
}

fn server_exe(game_dir: &Path) -> Result<PathBuf, String> {
    find_world_exe(game_dir, "recompia-server")
}

fn client_exe(game_dir: &Path) -> Result<PathBuf, String> {
    find_world_exe(game_dir, "recompia-world")
}

pub fn open_world_dir(game_dir: &Path, path: Option<&str>) -> Result<(), String> {
    let target = match path.map(str::trim).filter(|s| !s.is_empty()) {
        Some(p) => PathBuf::from(p),
        None => {
            let root = worlds_root(game_dir);
            fs::create_dir_all(&root).map_err(|e| format!("Cannot create {}: {e}", root.display()))?;
            root
        }
    };
    if !target.exists() {
        return Err(format!("Folder does not exist: {}", target.display()));
    }
    play::open_with_shell(&target)
}

fn dir_bytes(dir: &Path) -> u64 {
    let Ok(rd) = fs::read_dir(dir) else {
        return 0;
    };
    let mut total = 0u64;
    for entry in rd.flatten() {
        let p = entry.path();
        if let Ok(m) = entry.metadata() {
            if m.is_dir() {
                total = total.saturating_add(dir_bytes(&p));
            } else {
                total = total.saturating_add(m.len());
            }
        }
    }
    total
}

/// Lists timestamped backups under `<world_dir>/world-server/backups/`, newest first.
pub fn list_backups(world_dir: &str) -> Vec<WorldBackup> {
    let trimmed = world_dir.trim();
    if trimmed.is_empty() {
        return Vec::new();
    }
    let root = PathBuf::from(trimmed).join("world-server").join("backups");
    let Ok(rd) = fs::read_dir(&root) else {
        return Vec::new();
    };
    let mut list = Vec::new();
    for entry in rd.flatten() {
        let path = entry.path();
        if !path.is_dir() {
            continue;
        }
        let name = entry.file_name().to_string_lossy().to_string();
        list.push(WorldBackup {
            bytes: dir_bytes(&path),
            name,
            path: path.display().to_string(),
        });
    }
    list.sort_by(|a, b| b.name.cmp(&a.name));
    list
}

/// Creates a manual backup of `world_dir` under `<world_dir>/world-server/backups/<YYYYMMDD-HHMMSS>` when the server is stopped.
pub fn backup_world_now(state: &WorldServerState, world_dir: &str) -> Result<WorldBackup, String> {
    let trimmed = world_dir.trim();
    if trimmed.is_empty() {
        return Err("Select a world folder first.".into());
    }
    let src = PathBuf::from(trimmed);
    if !src.is_dir() {
        return Err(format!("World folder does not exist: {}", src.display()));
    }
    if is_running(state) {
        return Err("Server is running; use the Backup console button so it saves safely first.".into());
    }
    let backups_root = src.join("world-server").join("backups");
    fs::create_dir_all(&backups_root).map_err(|e| format!("Cannot create {}: {e}", backups_root.display()))?;
    let stamp = chrono::Local::now().format("%Y%m%d-%H%M%S").to_string();
    let mut dst = backups_root.join(&stamp);
    if dst.exists() {
        let mut n = 2u32;
        while backups_root.join(format!("{stamp}-{n}")).exists() {
            n += 1;
        }
        dst = backups_root.join(format!("{stamp}-{n}"));
    }
    copy_dir_filtered(&src, &dst, true).map_err(|e| format!("Failed creating world backup: {e}"))?;
    let name = dst
        .file_name()
        .map(|s| s.to_string_lossy().to_string())
        .unwrap_or(stamp);
    Ok(WorldBackup {
        bytes: dir_bytes(&dst),
        name,
        path: dst.display().to_string(),
    })
}

pub fn start_server(state: &WorldServerState, game_dir: &Path, opts: &StartOptions) -> Result<ServerStatus, String> {
    let mode = opts.mode.trim().to_lowercase();
    let use_relay = mode != "direct";
    let relay = opts.relay.trim();
    let server_id = opts.server_id.trim();
    if use_relay {
        if relay.is_empty() {
            return Err("Enter a relay address, or switch to Direct connect.".into());
        }
        if !valid_server_id(server_id) {
            return Err("Server ID must be 1 to 32 letters, numbers, '-' or '_'.".into());
        }
    }
    if opts.port == 0 {
        return Err("Port must be between 1 and 65535.".into());
    }
    if !(WORLD_MIN_PLAYERS..=WORLD_MAX_PLAYERS).contains(&opts.max_players) {
        return Err(format!("Max players must be between {WORLD_MIN_PLAYERS} and {WORLD_MAX_PLAYERS}."));
    }
    let world_dir = PathBuf::from(opts.world_dir.trim());
    if opts.world_dir.trim().is_empty() || !world_dir.is_dir() {
        return Err("Choose or create a world folder before starting the server.".into());
    }
    if !has_world_save(&world_dir) {
        return Err(
            "This fresh world has no save yet. Click 'Set up fresh world' to create it in-game once, then close the game and start the server."
                .into(),
        );
    }
    let exe = server_exe(game_dir)?;
    world_version::may_open(&world_dir, world_version::coop_game(game_dir, &exe))?;
    let _ = host::sync_runtime_files(&paths::exe_dir(), game_dir);

    let mut inner = state.0.lock().unwrap();
    refresh_locked(&mut inner);
    if inner.running.is_some() {
        return Err("A world server is already running.".into());
    }
    // Two games on one save would damage it.
    if inner.opening_world().is_some_and(|dir| dir == world_dir) {
        return Err("The game is still open to set up this world. Close it first, then start the server.".into());
    }
    let album_outcome = bring_existing_world_album(&world_dir, game_dir, &inner.running_clients);

    // server.toml owns port, password, max_players, relay and server_id so hand-run and launcher-run servers stay in sync.
    let (toml_relay, toml_sid) = if use_relay { (relay, server_id) } else { ("", "") };
    write_server_toml(&world_dir, opts.port, &opts.password, opts.max_players, toml_relay, toml_sid)?;

    let srv_dir = world_dir.join("world-server");
    fs::create_dir_all(&srv_dir).map_err(|e| format!("Cannot create {}: {e}", srv_dir.display()))?;
    let log_path = srv_dir.join("server.log");
    let _ = fs::remove_file(&log_path);

    let mut cmd = host::command(&exe);
    cmd.current_dir(game_dir)
        .arg("--game")
        .arg(game_dir)
        .arg("--world")
        .arg(&world_dir)
        .arg("--log")
        .arg(&log_path)
        .stdin(Stdio::piped())
        .stdout(Stdio::null())
        .stderr(Stdio::null())
        .env_remove("NXRT_PKP_WORLD_PORT")
        .env_remove("NXRT_PKP_WORLD_PASSWORD")
        .env_remove("NXRT_PKP_WORLD_MAX_PLAYERS");
    for (k, v) in build_server_env(&world_dir) {
        cmd.env(k, v);
    }
    // The game opens the save of one account: the one this world was made from, whoever plays single player on this PC now.
    let ini_uid = crate::settings::read_pkp(game_dir).get("account.uid").cloned().unwrap_or_default();
    match world_source::world_account(&world_dir, &saveimport::account_key_of(&ini_uid)).and_then(|key| saveimport::uid_key(&key)) {
        Some(uid) => cmd.env("NXRT_ACCOUNT_UID", uid),
        None => cmd.env_remove("NXRT_ACCOUNT_UID"),
    };
    if use_relay {
        cmd.env("NXRT_PKP_WORLD_RELAY", relay);
        cmd.env("NXRT_PKP_WORLD_SERVER_ID", server_id);
    } else {
        cmd.env_remove("NXRT_PKP_WORLD_RELAY");
        cmd.env_remove("NXRT_PKP_WORLD_SERVER_ID");
    }

    let mut child = cmd.spawn().map_err(|e| format!("Could not start world server: {e}"))?;
    let stdin = child.stdin.take();

    inner.last_port = opts.port;
    inner.last_world_dir = world_dir.clone();
    inner.last_log_path = log_path.clone();
    inner.last_exit_code = None;
    inner.running = Some(RunningServer {
        child,
        stdin,
        port: opts.port,
        world_dir,
        log_path,
        ready: false,
        stopping: false,
        log_scan_pos: 0,
        save_fails: false,
        save_scan_pos: 0,
        relay_state: if use_relay { "waiting" } else { "" },
        relay_scan_pos: 0,
        started: Instant::now(),
    });
    let mut out = build_status(&mut inner, DEFAULT_TAIL_LINES);
    out.album = album_outcome.as_str();
    Ok(out)
}

pub fn send_command(state: &WorldServerState, command: &str) -> Result<(), String> {
    let line = command.trim();
    if line.is_empty() {
        return Ok(());
    }
    let mut inner = state.0.lock().unwrap();
    refresh_locked(&mut inner);
    let srv = inner.running.as_mut().ok_or("No world server is running.")?;
    let stdin = srv.stdin.as_mut().ok_or("The server console input is closed.")?;
    writeln!(stdin, "{line}").map_err(|e| format!("Could not write to server console: {e}"))?;
    stdin.flush().map_err(|e| format!("Could not flush server console: {e}"))?;
    Ok(())
}

/// The player a profile joins a world as.
struct JoiningProfile {
    profile: crate::profile_store::Profile,
    /// The client's own folder.
    client_save: PathBuf,
    uid: String,
    nickname: String,
    /// The single-player save it takes its system data and look from, and the account in it.
    solo_save: PathBuf,
    solo_key: String,
}

fn joining_profile(game_dir: &Path, profile_id: Option<&str>) -> Result<JoiningProfile, String> {
    let store = crate::profiles::load(game_dir);
    let profile = match profile_id.map(str::trim).filter(|s| !s.is_empty()) {
        Some(id) => {
            if !crate::profiles::is_id(id) {
                return Err("Invalid profile id.".into());
            }
            store.get(id).ok_or_else(|| "That profile does not exist.".to_string())?.clone()
        }
        None => {
            let def = store
                .get(crate::profiles::DEFAULT_ID)
                .unwrap_or_else(|| store.active_profile());
            if !crate::profiles::is_id(&def.id) {
                return Err("Invalid profile id.".into());
            }
            def.clone()
        }
    };
    let client_save = client_save_dir_for_profile(game_dir, &profile.id)?;
    let effective_uid = if profile.uid.trim().is_empty() {
        saveimport::DEFAULT_UID
    } else {
        profile.uid.trim()
    };
    let effective_nick = if profile.nickname.trim().is_empty() {
        if profile.name.trim().is_empty() {
            crate::profiles::DEFAULT_NICKNAME
        } else {
            profile.name.trim()
        }
    } else {
        profile.nickname.trim()
    };
    let (solo_save, solo_key) = if profile.id == crate::profiles::DEFAULT_ID && !crate::profiles::exists(game_dir) {
        saveimport::locate(game_dir)
    } else {
        (paths::save_dir(game_dir), saveimport::account_key_of(effective_uid))
    };
    let (uid, nickname) = (effective_uid.to_string(), effective_nick.to_string());
    Ok(JoiningProfile { profile, client_save, uid, nickname, solo_save, solo_key })
}

fn ensure_client_system_data(player: &JoiningProfile) -> Result<(), String> {
    if !looks_like_save(&player.client_save) {
        if player.profile.id == crate::profiles::DEFAULT_ID {
            if looks_like_save(&player.solo_save) {
                copy_client_system_data(&player.solo_save, &player.client_save)?;
            } else {
                fs::create_dir_all(&player.client_save)
                    .map_err(|e| format!("Cannot create client save folder {}: {e}", player.client_save.display()))?;
            }
        } else {
            copy_client_profile_system_data(&player.solo_save, &player.solo_key, &player.client_save)?;
        }
    }
    Ok(())
}

/// Copies the photo album (`G00/SCSHDAT.BIN`) of `world_dir` into `player`'s client save folder when the world has photos,
/// the client save has none, and no client is running for `player`. Existing non-empty albums are never overwritten.
fn copy_world_album_to_player(world_dir: &Path, player: &JoiningProfile, client_running: bool) -> world_album::CopyOutcome {
    let Some(world_key) = world_source::world_account(world_dir, "") else {
        return world_album::CopyOutcome::None;
    };
    let src = world_dir.join("account").join(world_key).join("G00").join("SCSHDAT.BIN");
    if world_album::inspect(&src) != world_album::AlbumState::HasPhotos {
        return world_album::CopyOutcome::None;
    }
    if client_running {
        return world_album::CopyOutcome::GameRunning;
    }
    let player_key = saveimport::account_key_of(&player.uid);
    let dst = player.client_save.join("account").join(player_key).join("G00").join("SCSHDAT.BIN");
    if world_album::inspect(&dst) != world_album::AlbumState::Empty {
        eprintln!("world album: keeping existing non-empty album at {}", dst.display());
        return world_album::CopyOutcome::KeptExisting;
    }
    if let Err(e) = ensure_client_system_data(player) {
        eprintln!("world album: failed preparing client save folder {}: {e}", player.client_save.display());
        return world_album::CopyOutcome::Failed;
    }
    match world_album::copy_atomic(&src, &dst) {
        Ok(()) => {
            world_album::mark_copied(world_dir);
            eprintln!("world album: copied {} to {}", src.display(), dst.display());
            world_album::CopyOutcome::Copied
        }
        Err(e) => {
            eprintln!("world album: failed copying {} to {}: {e}", src.display(), dst.display());
            world_album::CopyOutcome::Failed
        }
    }
}

/// For a world imported earlier (before album copying existed): if `server.toml` names `import_uuid` and a profile on this PC
/// already joins with that exact UUID, bring its photo album over once without guessing or overwriting existing photos.
fn bring_existing_world_album(world_dir: &Path, game_dir: &Path, running_clients: &HashMap<String, u64>) -> world_album::CopyOutcome {
    if world_album::is_marked_copied(world_dir) {
        return world_album::CopyOutcome::None;
    }
    let Some(import_uuid) = world_version::get_line(world_dir, "import_uuid") else {
        return world_album::CopyOutcome::None;
    };
    let store = crate::profiles::load(game_dir);
    for p in &store.profiles {
        let Ok(jp) = joining_profile(game_dir, Some(&p.id)) else {
            continue;
        };
        let Some(uuid) = world_source::existing_joining_uuid(&jp.client_save, &jp.solo_save, &jp.solo_key) else {
            continue;
        };
        if uuid.eq_ignore_ascii_case(&import_uuid) {
            return copy_world_album_to_player(world_dir, &jp, running_clients.contains_key(&jp.profile.id));
        }
    }
    world_album::CopyOutcome::None
}

pub fn join_server(
    state: &Arc<WorldServerState>,
    game_dir: &Path,
    address: &str,
    port: u16,
    password: &str,
    relay: Option<&str>,
    server_id: Option<&str>,
    profile_id: Option<&str>,
) -> Result<(), String> {
    let relay_addr = relay.map(str::trim).unwrap_or("");
    let sid = server_id.map(str::trim).unwrap_or("");
    let via_relay = !relay_addr.is_empty() && !sid.is_empty();
    let host_addr = address.trim();
    if via_relay {
        if !valid_server_id(sid) {
            return Err("Server ID must be 1 to 32 letters, numbers, '-' or '_'.".into());
        }
    } else {
        if host_addr.is_empty() {
            return Err("Enter a server address first.".into());
        }
        if port == 0 {
            return Err("Port must be between 1 and 65535.".into());
        }
    }
    let player = joining_profile(game_dir, profile_id)?;
    let exe = client_exe(game_dir)?;
    let _ = host::sync_runtime_files(&paths::exe_dir(), game_dir);

    let has_profiles = crate::profiles::exists(game_dir);
    let (player_ini_rel, player_controls_rel) = if has_profiles {
        if !crate::player_settings::has_player_ini(game_dir, &player.profile.id) {
            let _ = crate::player_settings::migrate_first_player(game_dir, &player.profile.id);
        }
        (
            Some(crate::profile_store::rel(&player.profile.id, crate::profile_store::PLAYER_INI)),
            Some(crate::profile_store::rel(&player.profile.id, crate::profile_store::CONTROLS)),
        )
    } else {
        (None, None)
    };
    let is_non_default = player.profile.id != crate::profiles::DEFAULT_ID;
    let display_name = if player.profile.name.trim().is_empty() {
        player.profile.id.clone()
    } else {
        player.profile.name.trim().to_string()
    };
    let seq = state.reserve_client_profile(&player.profile.id, &display_name)?;
    let prep = (|| -> Result<PathBuf, String> {
        ensure_client_system_data(&player)?;
        copy_client_look_source(&player.solo_save, &player.solo_key, &player.client_save)?;
        let _ = fs::remove_file(player.client_save.join("play_time.ini"));
        Ok(player.client_save.join("client.log"))
    })();
    let log_path = match prep {
        Ok(p) => p,
        Err(e) => {
            state.release_client_profile(&player.profile.id, seq);
            return Err(e);
        }
    };
    let JoiningProfile { profile, client_save: save, uid, nickname, .. } = player;

    let mut cmd = host::command(&exe);
    cmd.current_dir(game_dir)
        .arg("--game")
        .arg(game_dir)
        .arg("--log")
        .arg(&log_path);
    let connect_host = if via_relay { "" } else { host_addr };
    for (k, v) in build_client_env(
        &save,
        connect_host,
        port,
        password,
        Some(&uid),
        Some(&nickname),
        player_ini_rel.as_deref(),
        player_controls_rel.as_deref(),
        is_non_default,
    ) {
        cmd.env(k, v);
    }
    // The old co-op had one player on a PC, or more on a split screen: its character is the first profile's, never another one's.
    if !is_non_default {
        cmd.env("NXRT_PKP_WORLD_V2_SAVES", world_source::v2_characters(game_dir));
    } else {
        cmd.env_remove("NXRT_PKP_WORLD_V2_SAVES");
    }
    if via_relay {
        cmd.env_remove("NXRT_PKP_WORLD_CONNECT");
        cmd.env("NXRT_PKP_WORLD_RELAY", relay_addr);
        cmd.env("NXRT_PKP_WORLD_SERVER_ID", sid);
    } else {
        cmd.env_remove("NXRT_PKP_WORLD_RELAY");
        cmd.env_remove("NXRT_PKP_WORLD_SERVER_ID");
    }
    let mut child = match cmd.spawn() {
        Ok(c) => c,
        Err(e) => {
            state.release_client_profile(&profile.id, seq);
            return Err(format!("Could not start game client: {e}"));
        }
    };
    eprintln!(
        "world client: started {} (pid {}) run {seq} profile {}, log {}",
        exe.display(),
        child.id(),
        profile.id,
        log_path.display()
    );
    // Nothing else watches the client: without this a client that dies before it connects leaves the player at the launcher.
    let state = Arc::clone(state);
    let running_profile_id = profile.id.clone();
    let running_profile_name = display_name.to_string();
    // This launcher's own server: whoever stops it is at this PC and needs no word about it.
    let own_server = !via_relay && host_addr == "127.0.0.1";
    let began = Instant::now();
    thread::spawn(move || {
        let code = child.wait().ok().and_then(|s| s.code());
        state.release_client_profile(&running_profile_id, seq);
        let run_secs = began.elapsed().as_secs();
        eprintln!("world client: run {seq} (profile {running_profile_id}) ended (code {code:?}) after {run_secs} s");
        let reason = client_end_reason(&read_tail(&log_path, CLIENT_REASON_TAIL_LINES));
        if own_server && reason == "server_stopped" || reason.is_empty() && !client_exit_is_failure(code, run_secs) {
            return;
        }
        if let Ok(mut f) = fs::OpenOptions::new().append(true).create(true).open(&log_path) {
            let _ = writeln!(f, "launcher: game client ended with code {code:?} after {run_secs} s");
        }
        let log_tail = read_tail(&log_path, CLIENT_EXIT_TAIL_LINES);
        let mut inner = state.0.lock().unwrap();
        // The profile may have joined again meanwhile: that run reports for itself.
        if inner.running_clients.contains_key(&running_profile_id) {
            return;
        }
        inner.client_exits.retain(|e| e.profile_id != running_profile_id);
        inner.client_exits.push(ClientExit {
            seq,
            profile_id: running_profile_id,
            profile_name: running_profile_name,
            code,
            run_secs,
            reason,
            log_path: log_path.display().to_string(),
            log_tail,
        });
    });
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn client_exit_failure_rule() {
        assert!(client_exit_is_failure(Some(1), 600));
        assert!(client_exit_is_failure(None, 600));
        assert!(client_exit_is_failure(Some(0), 1));
        assert!(!client_exit_is_failure(Some(0), CLIENT_EARLY_EXIT_SECS));
    }

    #[test]
    fn client_end_reason_from_log() {
        let why = |lines: &[&str]| client_end_reason(&lines.iter().map(|l| l.to_string()).collect::<Vec<_>>());
        assert_eq!(why(&["play: ending the process (pass): window closed"]), "");
        assert_eq!(why(&["gfx: graphics device lost in vkQueueSubmit2", "[1 I] world: something"]), "device_lost");
        assert_eq!(
            why(&[
                "terminal: refused: refused (code 0x101 runtime build): this server runs another build",
                "terminal: session ended (refused: this server runs another build); quitting",
                "play: ending the process (pass): recompia-world: no snapshot from server",
            ]),
            "other_package"
        );
        let game = |server: &str, own: &str| {
            let said = format!("this server plays game {server}, yours is {own}: all players need the same game version");
            let lines = [format!("terminal: refused: refused (code 0x102 game build): {said}"), format!("terminal: session ended (refused: {said}); quitting")];
            client_end_reason(&lines)
        };
        assert_eq!(game("3.0.0", "2.0.1a"), "server_newer_game");
        assert_eq!(game("2.0.1a", "3.0.0"), "server_older_game");
        assert_eq!(game("3.0.0", "an unknown version (12345678)"), "other_package");
        assert_eq!(why(&["terminal: refused: refused (code 0x104 password): wrong password", "terminal: session ended (refused: wrong password)"]), "password");
        assert_eq!(why(&["terminal: refused: refused (code 0x105 server full): full", "terminal: session ended (refused: full)"]), "full");
        assert_eq!(
            why(&["terminal: refused: refused (code 0x102 game build): x", "terminal: session ended (refused: the server is still starting; try again in a moment)"]),
            "starting"
        );
        assert_eq!(
            why(&["terminal: disconnected: peer closed (code 0x180 server stopping): x", "terminal: session ended (connection lost: the server is stopping)"]),
            "server_stopped"
        );
        assert_eq!(why(&["terminal: disconnected: timeout (code 0x0 ?): x", "terminal: session ended (connection lost: nothing heard)"]), "lost");
        assert_eq!(why(&["terminal: disconnected: no answer (code 0x0 ?): x", "terminal: session ended (could not join: no answer from x)"]), "no_answer");
        assert_eq!(why(&["terminal: session ended (a house did not load: the game had stopped loading); quitting"]), "house_not_loaded");
        assert_eq!(why(&["terminal: session ended (a house did not load in time); quitting"]), "house_not_loaded");
        assert_eq!(why(&["terminal: session ended (a house did not load: the game's graphics memory is full); quitting"]), "house_memory_full");
    }

    #[test]
    fn relay_state_from_log() {
        let path = std::env::temp_dir().join(format!("pkp_ws_relay_{}.log", std::process::id()));
        let mut pos = 0;
        fs::write(&path, "wlink: relay: registering server id 'a' with r every 5 s\n").unwrap();
        assert_eq!(scan_log_for_relay(&path, &mut pos, "waiting"), "waiting");
        let mut f = fs::OpenOptions::new().append(true).open(&path).unwrap();
        writeln!(f, "wlink: relay: r rejected server id 'a' (status 1)").unwrap();
        assert_eq!(scan_log_for_relay(&path, &mut pos, "waiting"), "id_in_use");
        writeln!(f, "wlink: relay: r registered server id 'a'").unwrap();
        assert_eq!(scan_log_for_relay(&path, &mut pos, "id_in_use"), "ok");
        assert_eq!(scan_log_for_relay(&path, &mut pos, "ok"), "ok");
        drop(f);
        let _ = fs::remove_file(&path);
        assert_eq!(shown_relay_state("waiting", 3), "waiting");
        assert_eq!(shown_relay_state("waiting", 15), "unreachable");
        assert_eq!(shown_relay_state("id_in_use", 3), "waiting");
        assert_eq!(shown_relay_state("ok", 60), "ok");
        assert_eq!(shown_relay_state("", 60), "");
    }

    #[test]
    fn server_env_contract() {
        let env = build_server_env(Path::new("C:/worlds/demo"));
        let get = |k: &str| env.iter().find(|(key, _)| *key == k).map(|(_, v)| v.as_str());
        assert_eq!(get("NXRT_PKP_WORLD_MODE"), Some("server"));
        assert_eq!(get("NXRT_BOOT_GFX"), Some("null"));
        assert_eq!(get("NXRT_AUDIO_SINK"), Some("null"));
        assert_eq!(get("NXRT_ALLOW_MULTIPLE"), Some("1"));
        // A world runs until it is stopped: that limit ends the process without a save.
        assert_eq!(get("NXRT_BOOT_MAX_SECONDS"), None);
        // Port/password/max_players live in server.toml, not env.
        assert_eq!(get("NXRT_PKP_WORLD_PORT"), None);
        assert_eq!(get("NXRT_PKP_WORLD_PASSWORD"), None);
        assert_eq!(get("NXRT_PKP_WORLD_MAX_PLAYERS"), None);
    }

    #[test]
    fn client_env_contract() {
        let env = build_client_env(
            Path::new("C:/client"),
            "127.0.0.1",
            47630,
            "pw",
            Some("0123456789abcdef0123456789abcdef"),
            Some("Alex"),
            Some("profiles/default/player.ini"),
            Some("profiles/default/controls.ini"),
            false,
        );
        let get = |k: &str| env.iter().find(|(key, _)| *key == k).map(|(_, v)| v.as_str());
        assert_eq!(get("NXRT_PKP_WORLD_MODE"), Some("client"));
        assert_eq!(get("NXRT_PKP_WORLD_CONNECT"), Some("127.0.0.1:47630"));
        assert_eq!(get("NXRT_PKP_WORLD_PASSWORD"), Some("pw"));
        assert_eq!(get("NXRT_MEMORY_LAZY_COMMIT"), Some("on"));
        assert_eq!(get("NXRT_ACCOUNT_UID"), Some("0123456789abcdef0123456789abcdef"));
        assert_eq!(get("NXRT_ACCOUNT_NICKNAME"), Some("Alex"));
        assert_eq!(get("NXRT_PLAY_PLAYER_INI"), Some("profiles/default/player.ini"));
        assert_eq!(get("NXRT_PLAY_PLAYER_CONTROLS"), Some("profiles/default/controls.ini"));
        assert_eq!(get("NXRT_NVN_PIPELINE_CACHE_SAVE"), None);

        // Non-default profiles disable pipeline cache saves to avoid pipeline_cache.bin.tmp races.
        let secondary = build_client_env(
            Path::new("C:/client-p2"),
            "127.0.0.1",
            47630,
            "",
            Some("fedcba9876543210fedcba9876543210"),
            Some("Player 2"),
            Some("profiles/p2/player.ini"),
            Some("profiles/p2/controls.ini"),
            true,
        );
        let get2 = |k: &str| secondary.iter().find(|(key, _)| *key == k).map(|(_, v)| v.as_str());
        assert_eq!(get2("NXRT_NVN_PIPELINE_CACHE_SAVE"), Some("off"));
        assert_eq!(get2("NXRT_PLAY_PLAYER_INI"), Some("profiles/p2/player.ini"));
        assert_eq!(get2("NXRT_PLAY_PLAYER_CONTROLS"), Some("profiles/p2/controls.ini"));

        // Relay joins pass empty address: never emit ":47620".
        assert_eq!(format_connect_address("", 47620), "");
        let relay_env = build_client_env(Path::new("C:/client"), "", 47620, "", None, None, None, None, false);
        assert!(relay_env.iter().all(|(key, _)| *key != "NXRT_PKP_WORLD_CONNECT"));
        assert!(relay_env.iter().all(|(key, _)| *key != "NXRT_ACCOUNT_UID"));
        assert!(relay_env.iter().all(|(key, _)| *key != "NXRT_ACCOUNT_NICKNAME"));
        assert!(relay_env.iter().all(|(key, _)| *key != "NXRT_PLAY_PLAYER_INI"));
        assert!(relay_env.iter().all(|(key, _)| *key != "NXRT_PLAY_PLAYER_CONTROLS"));
        assert!(relay_env.iter().all(|(key, _)| *key != "NXRT_NVN_PIPELINE_CACHE_SAVE"));
    }

    #[test]
    fn duplicate_profile_join_refused_until_release() {
        let state = WorldServerState::default();
        let seq1 = state.reserve_client_profile("default", "Player 1").unwrap();
        // Second join with the same profile must be refused cleanly while the first is running.
        let dup = state.reserve_client_profile("default", "Player 1");
        assert!(dup.is_err());
        assert!(dup.unwrap_err().contains("already running"));
        // A different profile can still join concurrently.
        let seq2 = state.reserve_client_profile("p0123abcd", "Player 2").unwrap();
        assert_ne!(seq1, seq2);
        // Releasing with a stale seq does not unlock; releasing with the matching seq unlocks.
        state.release_client_profile("default", seq1 + 99);
        assert!(state.reserve_client_profile("default", "Player 1").is_err());
        state.release_client_profile("default", seq1);
        let seq3 = state.reserve_client_profile("default", "Player 1").unwrap();
        assert!(seq3 > seq2);
        state.release_client_profile("default", seq3);
        state.release_client_profile("p0123abcd", seq2);
    }

    #[test]
    fn client_save_dir_keyed_and_validated_by_profile() {
        let base = Path::new("C:/local-data");
        assert_eq!(client_save_dir_in(base, "default").unwrap(), base.join("world-client-save"));
        assert_eq!(client_save_dir_in(base, "p0123abcd").unwrap(), base.join("world-client-save-p0123abcd"));
        assert!(client_save_dir_in(base, "").is_err());
        assert!(client_save_dir_in(base, "../evil").is_err());
        assert!(client_save_dir_in(base, "p0123abcd/x").is_err());
        assert!(client_save_dir_in(base, "P0123ABCD").is_err());
        assert!(client_save_dir_in(base, "other").is_err());
    }

    #[test]
    fn copy_client_profile_system_data_isolates_profile() {
        let base = std::env::temp_dir().join(format!("pkp_ws_prof_{}", std::process::id()));
        let src = base.join("src");
        let dst = base.join("dst");
        let _ = fs::remove_dir_all(&base);
        fs::create_dir_all(src.join("account/acc1/S00")).unwrap();
        fs::create_dir_all(src.join("account/acc2/S00")).unwrap();
        fs::create_dir_all(src.join("account/acc2/G00")).unwrap();
        fs::write(src.join("account/acc1.meta"), b"m1").unwrap();
        fs::write(src.join("account/acc2.meta"), b"m2").unwrap();
        fs::write(src.join("account/acc1/S00/SYDAT.BIN"), b"s1").unwrap();
        fs::write(src.join("account/acc2/S00/SYDAT.BIN"), b"s2").unwrap();
        fs::write(src.join("account/acc2/G00/CMNDAT.BIN"), b"g2").unwrap();

        copy_client_profile_system_data(&src, "acc2", &dst).unwrap();
        assert!(dst.join("account/acc2.meta").is_file());
        assert!(dst.join("account/acc2/S00/SYDAT.BIN").is_file());
        assert!(!dst.join("account/acc2/G00").exists());
        assert!(!dst.join("account/acc1").exists());
        assert!(!dst.join("account/acc1.meta").exists());
        let _ = fs::remove_dir_all(&base);
    }

    #[test]
    fn look_source_copied_and_cleared() {
        let base = std::env::temp_dir().join(format!("pkp_ws_look_{}", std::process::id()));
        let _ = fs::remove_dir_all(&base);
        let sp = base.join("sp");
        let g00 = sp.join("account").join("k1").join("G00");
        fs::create_dir_all(&g00).unwrap();
        fs::write(g00.join("CMNDAT.BIN"), b"cmn").unwrap();
        let client = base.join("client");
        assert!(copy_client_look_source(&sp, "k1", &client).unwrap());
        assert_eq!(fs::read(client.join(LOOK_SOURCE_DIR).join("CMNDAT.BIN")).unwrap(), b"cmn");
        assert!(!copy_client_look_source(&sp, "other", &client).unwrap());
        assert!(!client.join(LOOK_SOURCE_DIR).exists());
        let _ = fs::remove_dir_all(&base);
    }

    #[test]
    fn ready_line_detection() {
        assert!(!log_has_ready_line(&["server: starting".into()]));
        assert!(log_has_ready_line(&[
            "server: starting".into(),
            "[12.3 I t1 main] world: bodies: stage up".into()
        ]));
    }

    #[test]
    fn write_server_toml_preserves_other_keys() {
        let base = std::env::temp_dir().join(format!("pkp_ws_toml_{}", std::process::id()));
        let _ = fs::remove_dir_all(&base);
        fs::create_dir_all(&base).unwrap();
        write_server_toml(&base, 47630, "abc", 3, "relay.example:47621", "my-island").unwrap();
        let first = fs::read_to_string(base.join("server.toml")).unwrap();
        assert!(first.contains("port = 47630"));
        assert!(first.contains("max_players = 3"));
        assert!(first.contains("password = \"abc\""));
        assert!(first.contains("backup_every = 20"));
        assert!(first.contains("relay = \"relay.example:47621\""));
        assert!(first.contains("server_id = \"my-island\""));

        let custom = first.replace("autosave_minutes = 3", "autosave_minutes = 5");
        fs::write(base.join("server.toml"), custom).unwrap();
        write_server_toml(&base, 47640, "", 2, "", "").unwrap();
        let second = fs::read_to_string(base.join("server.toml")).unwrap();
        assert!(second.contains("port = 47640"));
        assert!(second.contains("max_players = 2"));
        assert!(second.contains("password = \"\""));
        assert!(second.contains("autosave_minutes = 5"));
        assert!(second.contains("relay = \"\""));
        assert!(second.contains("server_id = \"\""));

        write_server_toml(&base, 47640, "", 4, "", "").unwrap();
        let capped = fs::read_to_string(base.join("server.toml")).unwrap();
        assert!(capped.contains(&format!("max_players = {WORLD_MAX_PLAYERS}")));
        let _ = fs::remove_dir_all(&base);
    }

    #[test]
    fn a_new_world_gets_one_account_of_the_save_and_nothing_else() {
        let base = std::env::temp_dir().join(format!("pkp_ws_test_{}", std::process::id()));
        let _ = fs::remove_dir_all(&base);
        let (src, dst) = (base.join("src"), base.join("dst"));
        let files = ["account/abc/G00/CMNDAT.BIN", "account/abc.meta", "device.meta", "device/a.bin"];
        let left_out = ["account/abc/G00/a.work.1", "account/other/G00/CMNDAT.BIN", "account/other.meta", "world-server/old.txt", "coop.marker", "coop.json", "bags/b.bin", "split/c/G00/x"];
        for f in files.iter().chain(&left_out) {
            fs::create_dir_all(src.join(f).parent().unwrap()).unwrap();
            fs::write(src.join(f), b"x").unwrap();
        }
        copy_account_into_world(&src, "abc", &dst).unwrap();
        assert!(files.iter().all(|f| dst.join(f).is_file()));
        assert!(!left_out.iter().any(|f| dst.join(f).exists()));
        assert!(!["world-server", "bags", "split", "account/other"].iter().any(|d| dst.join(d).exists()));
        assert!(left_out.iter().all(|f| src.join(f).is_file()));
        let _ = fs::remove_dir_all(&base);
    }

    #[test]
    fn copy_client_system_data_skips_g00() {
        let base = std::env::temp_dir().join(format!("pkp_ws_cli_{}", std::process::id()));
        let src = base.join("src");
        let dst = base.join("dst");
        let _ = fs::remove_dir_all(&base);
        fs::create_dir_all(src.join("account/acc1/S00")).unwrap();
        fs::create_dir_all(src.join("account/acc1/G00")).unwrap();
        fs::write(src.join("account/acc1.meta"), b"meta").unwrap();
        fs::write(src.join("account/acc1/S00/SYDAT.BIN"), b"sys").unwrap();
        fs::write(src.join("account/acc1/G00/CMNDAT.BIN"), b"world").unwrap();

        copy_client_system_data(&src, &dst).unwrap();
        assert!(dst.join("account/acc1.meta").is_file());
        assert!(dst.join("account/acc1/S00/SYDAT.BIN").is_file());
        assert!(!dst.join("account/acc1/G00").exists());
        let _ = fs::remove_dir_all(&base);
    }

    #[test]
    fn starter_world_detection_and_missing_error() {
        let base = std::env::temp_dir().join(format!("pkp_ws_starter_test_{}", std::process::id()));
        let _ = fs::remove_dir_all(&base);
        fs::create_dir_all(&base).unwrap();
        // When no starter folder exists under game_dir (and assuming none in local_data_dir),
        // placing a valid save under <game_dir>/world-starter must be detected.
        let starter = base.join("world-starter");
        fs::create_dir_all(starter.join("G00")).unwrap();
        assert!(starter_world_dir(&base).is_some());
        assert!(has_starter_world(&base));
        let _ = fs::remove_dir_all(&base);
    }

    #[test]
    fn a_world_is_copied_with_its_players_and_without_its_backups() {
        let base = std::env::temp_dir().join(format!("pkp_ws_move_{}", std::process::id()));
        let _ = fs::remove_dir_all(&base);
        let (src, dst) = (base.join("old"), base.join("new"));
        let put = |file: &str| {
            fs::create_dir_all(src.join(file).parent().unwrap()).unwrap();
            fs::write(src.join(file), file).unwrap();
        };
        let kept = ["account/a/G00/CMNDAT.BIN", "account/a/G00/STGDAT01.BIN", "account/a/S00/SYDAT.BIN", "account/a.meta", "server.toml",
                    "world-server/players.txt", "world-server/player-data.txt", "world-server/followers.txt", "world-server/dream-state.bin"];
        let left = ["world-server/server.log", "world-server/world-logs-1.zip", "world-server/backups/1/account/a/G00/CMNDAT.BIN"];
        kept.iter().chain(&left).for_each(|f| put(f));
        copy_whole_world(&src, &dst).unwrap();
        for f in kept {
            assert_eq!(fs::read(dst.join(f)).unwrap(), f.as_bytes(), "{f}");
        }
        for f in left {
            assert!(!dst.join(f).exists() && src.join(f).exists(), "{f}");
        }
        let _ = fs::remove_dir_all(&base);
    }

    #[test]
    fn has_world_save_distinguishes_s00_and_g00() {
        let base = std::env::temp_dir().join(format!("pkp_ws_hws_{}", std::process::id()));
        let _ = fs::remove_dir_all(&base);
        fs::create_dir_all(&base).unwrap();
        assert!(!has_world_save(&base));

        // S00-only folder (system data, no world save yet) is not a ready world save.
        fs::create_dir_all(base.join("account/acc1/S00")).unwrap();
        assert!(looks_like_save(&base));
        assert!(!has_world_save(&base));

        // Once G00 exists under account/<key>/G00, it is an initialized world save.
        fs::create_dir_all(base.join("account/acc1/G00")).unwrap();
        assert!(has_world_save(&base));
        let _ = fs::remove_dir_all(&base);
    }

    #[test]
    fn scan_log_detects_ready_past_tail_window() {
        let base = std::env::temp_dir().join(format!("pkp_ws_scan_{}", std::process::id()));
        let _ = fs::remove_dir_all(&base);
        fs::create_dir_all(&base).unwrap();
        let log = base.join("server.log");
        let mut content = String::from("[1.0 I] world: bodies: stage up (1)\n");
        // Append >70 KB of trailing log lines so read_tail(64 KB) would miss the marker.
        for i in 0..1500 {
            content.push_str(&format!("[2.0 I] world: entity tick line {i:04} padding padding padding padding\n"));
        }
        fs::write(&log, &content).unwrap();

        let tail = read_tail(&log, 80);
        assert!(!log_has_ready_line(&tail));
        let mut pos = 0u64;
        assert!(scan_log_for_ready(&log, &mut pos));
        assert_eq!(pos, content.len() as u64);
        let _ = fs::remove_dir_all(&base);
    }

    #[test]
    fn save_alarm_follows_the_last_line() {
        let base = std::env::temp_dir().join(format!("pkp_ws_alarm_{}", std::process::id()));
        let _ = fs::remove_dir_all(&base);
        fs::create_dir_all(&base).unwrap();
        let log = base.join("server.log");
        let (mut pos, mut text) = (0u64, String::from("[1.0 I] world: up\n"));
        fs::write(&log, &text).unwrap();
        assert!(!scan_log_for_save_alarm(&log, &mut pos, false));
        text.push_str(&format!("[2.0 E] world: {SAVE_FAILS_MARKER} (a scene is stuck)\n"));
        fs::write(&log, &text).unwrap();
        assert!(scan_log_for_save_alarm(&log, &mut pos, false));
        text.push_str("[3.0 I] world: more\n");
        fs::write(&log, &text).unwrap();
        assert!(scan_log_for_save_alarm(&log, &mut pos, true));
        text.push_str(&format!("[4.0 I] world: {SAVE_WORKS_MARKER}\n"));
        fs::write(&log, &text).unwrap();
        assert!(!scan_log_for_save_alarm(&log, &mut pos, true));
        let _ = fs::remove_dir_all(&base);
    }
}
