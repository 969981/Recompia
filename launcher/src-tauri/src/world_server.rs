// SPDX-License-Identifier: GPL-3.0-or-later
//! Co-op v3 (World Server): spawning and stopping a local world server, piping stdin commands, tailing server.log,
//! copying a single-player save into a new world folder, and launching a client against a world server.
//!
//! Everything goes through the game's environment for that one process (nothing is written to pkp.ini, so single-player
//! and co-op v2 stay untouched):
//!
//! Server process (`pkp.exe --log <world>/world-server/server.log`, stdin piped):
//!   NXRT_PKP_WORLD_MODE=server
//!   NXRT_PKP_WORLD_PORT=<port>             default 47620
//!   NXRT_PKP_WORLD_PASSWORD=<text>         optional (empty = no password)
//!   NXRT_PKP_WORLD_MAX_PLAYERS=<1..4>      default 4
//!   NXRT_FS_SAVE_DIR=<world folder>        single-player save layout owned by the server
//!   NXRT_BOOT_GFX=null                     no window, no GPU
//!   NXRT_AUDIO_SINK=null                   no audio device
//!   NXRT_ALLOW_MULTIPLE=1                  server and local client can run side by side
//!   NXRT_PLAY_CAPTURE_MOUSE=0
//!   NXRT_DIAG_WATCHDOG_SECONDS=86400
//!   NXRT_TEST_FREEZE_EXIT=false
//!   NXRT_BOOT_MAX_SECONDS=14400
//!
//! Client process (`pkp.exe --log <client-dir>/client.log`):
//!   NXRT_PKP_WORLD_MODE=client
//!   NXRT_PKP_WORLD_CONNECT=<host:port>
//!   NXRT_PKP_WORLD_PASSWORD=<text>         optional
//!   NXRT_FS_SAVE_DIR=<client save folder>  under the launcher's data folder; holds S00 system data only
//!   NXRT_MEMORY_LAZY_COMMIT=on             required while running server + client on one PC
//!   NXRT_ALLOW_MULTIPLE=1
//!   NXRT_DIAG_WATCHDOG_SECONDS=86400

use serde::{Deserialize, Serialize};
use std::fs;
use std::io::{BufRead, BufReader, Write};
use std::path::{Path, PathBuf};
use std::process::{Child, ChildStdin, Stdio};
use std::sync::Mutex;
use std::thread;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use crate::{host, paths, saveimport};

pub const READY_MARKER: &str = "bodies: stage up";
// Must exceed the server's kStopSaveSeconds (60 s) so we never kill it mid-save on stop.
const STOP_TIMEOUT: Duration = Duration::from_secs(65);
const DEFAULT_TAIL_LINES: usize = 80;

#[derive(Serialize, Clone, Debug)]
pub struct WorldFolder {
    pub name: String,
    pub path: String,
    pub has_save: bool,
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
}

#[derive(Serialize, Clone, Default, Debug)]
#[serde(rename_all = "camelCase")]
pub struct ServerStatus {
    pub running: bool,
    pub ready: bool,
    pub port: u16,
    pub world_dir: String,
    pub log_path: String,
    pub exit_code: Option<i32>,
    pub log_tail: Vec<String>,
}

struct RunningServer {
    child: Child,
    stdin: Option<ChildStdin>,
    port: u16,
    world_dir: PathBuf,
    log_path: PathBuf,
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
}

#[derive(Default)]
pub struct WorldServerState(Mutex<Inner>);

/// Where the launcher stores created world server folders.
pub fn worlds_root(game_dir: &Path) -> PathBuf {
    paths::local_data_dir()
        .unwrap_or_else(|| game_dir.to_path_buf())
        .join("world-servers")
}

/// Where the launcher keeps the client save folder used when joining a world server.
pub fn client_save_dir(game_dir: &Path) -> PathBuf {
    paths::local_data_dir()
        .unwrap_or_else(|| game_dir.to_path_buf())
        .join("world-client-save")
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
            has_save: looks_like_save(&path),
            path: path.display().to_string(),
        });
    }
    list.sort_by(|a, b| a.name.to_lowercase().cmp(&b.name.to_lowercase()));
    list
}

/// Copies a save folder recursively, skipping `*.work.*` temp files and any existing `world-server/` directory.
/// The source folder is only read and never modified.
pub fn copy_save_into_world(src: &Path, dst: &Path) -> Result<(), String> {
    if !src.is_dir() {
        return Err(format!("Source save folder does not exist: {}", src.display()));
    }
    fs::create_dir_all(dst).map_err(|e| format!("Cannot create world folder {}: {e}", dst.display()))?;
    copy_dir_filtered(src, dst, true).map_err(|e| format!("Failed copying save into world folder: {e}"))
}

fn copy_dir_filtered(src: &Path, dst: &Path, top_level: bool) -> std::io::Result<()> {
    fs::create_dir_all(dst)?;
    for entry in fs::read_dir(src)? {
        let entry = entry?;
        let name = entry.file_name().to_string_lossy().to_string();
        if top_level && name == "world-server" {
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

/// Where a bundled or user-provided post-intro starter world template lives (H5 / R10-NEW-WORLD.md).
/// Checks `<local_data_dir>/world-starter` first, then `<game_dir>/world-starter`.
pub fn starter_world_dir(game_dir: &Path) -> Option<PathBuf> {
    let mut candidates = Vec::new();
    if let Some(local) = paths::local_data_dir() {
        candidates.push(local.join("world-starter"));
    }
    candidates.push(game_dir.join("world-starter"));
    candidates
        .into_iter()
        .find(|p| p.is_dir() && looks_like_save(p))
}

/// True when a valid starter world template is available for "New world".
pub fn has_starter_world(game_dir: &Path) -> bool {
    starter_world_dir(game_dir).is_some()
}

/// Creates a new world folder under `worlds_root(game_dir)` from the starter world template.
pub fn create_new_world(game_dir: &Path, name: &str) -> Result<WorldFolder, String> {
    let Some(src) = starter_world_dir(game_dir) else {
        let hint = paths::local_data_dir()
            .unwrap_or_else(|| game_dir.to_path_buf())
            .join("world-starter");
        return Err(format!(
            "No starter world template found at {}. Copy a single-player save instead or place a post-intro save there.",
            hint.display()
        ));
    };
    let src_s = src.display().to_string();
    create_world_from_save(game_dir, name, Some(&src_s))
}

/// Creates a new world folder under `worlds_root(game_dir)` by copying `source_dir` (or the player's current
/// single-player save when `source_dir` is None/empty). The original save is never touched.
pub fn create_world_from_save(game_dir: &Path, name: &str, source_dir: Option<&str>) -> Result<WorldFolder, String> {
    let src = match source_dir.map(str::trim).filter(|s| !s.is_empty()) {
        Some(p) => PathBuf::from(p),
        None => saveimport::locate(game_dir).0,
    };
    if !src.is_dir() || !looks_like_save(&src) {
        return Err(format!(
            "No single-player save found at {}. Play once or choose a save folder first.",
            src.display()
        ));
    }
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
    copy_save_into_world(&src, &dst)?;
    let final_name = dst
        .file_name()
        .map(|s| s.to_string_lossy().to_string())
        .unwrap_or(safe);
    Ok(WorldFolder {
        name: final_name,
        path: dst.display().to_string(),
        has_save: looks_like_save(&dst),
    })
}

pub fn build_server_env(world_dir: &Path, port: u16, password: &str, max_players: u8) -> Vec<(&'static str, String)> {
    vec![
        ("NXRT_ALLOW_MULTIPLE", "1".into()),
        ("NXRT_BOOT_GFX", "null".into()),
        ("NXRT_AUDIO_SINK", "null".into()),
        ("NXRT_PLAY_CAPTURE_MOUSE", "0".into()),
        ("NXRT_DIAG_WATCHDOG_SECONDS", "86400".into()),
        ("NXRT_TEST_FREEZE_EXIT", "false".into()),
        ("NXRT_BOOT_MAX_SECONDS", "14400".into()),
        ("NXRT_FS_SAVE_DIR", world_dir.display().to_string()),
        ("NXRT_PKP_WORLD_MODE", "server".into()),
        ("NXRT_PKP_WORLD_PORT", port.to_string()),
        ("NXRT_PKP_WORLD_PASSWORD", password.to_string()),
        ("NXRT_PKP_WORLD_MAX_PLAYERS", max_players.clamp(1, 4).to_string()),
    ]
}

pub fn build_client_env(client_save: &Path, address: &str, port: u16, password: &str) -> Vec<(&'static str, String)> {
    let connect = format_connect_address(address, port);
    vec![
        ("NXRT_ALLOW_MULTIPLE", "1".into()),
        ("NXRT_DIAG_WATCHDOG_SECONDS", "86400".into()),
        ("NXRT_MEMORY_LAZY_COMMIT", "on".into()),
        ("NXRT_FS_SAVE_DIR", client_save.display().to_string()),
        ("NXRT_PKP_WORLD_MODE", "client".into()),
        ("NXRT_PKP_WORLD_CONNECT", connect),
        ("NXRT_PKP_WORLD_PASSWORD", password.to_string()),
    ]
}

pub fn format_connect_address(address: &str, port: u16) -> String {
    let host = address.trim();
    if host.contains(':') {
        host.to_string()
    } else {
        format!("{host}:{port}")
    }
}

pub fn log_has_ready_line(lines: &[String]) -> bool {
    lines.iter().any(|l| l.contains(READY_MARKER))
}

fn read_tail(path: &Path, max_lines: usize) -> Vec<String> {
    let Ok(file) = fs::File::open(path) else {
        return Vec::new();
    };
    let reader = BufReader::new(file);
    let mut ring: std::collections::VecDeque<String> = std::collections::VecDeque::with_capacity(max_lines + 1);
    for line in reader.lines().map_while(Result::ok) {
        if ring.len() == max_lines {
            ring.pop_front();
        }
        ring.push_back(line);
    }
    ring.into_iter().collect()
}

fn check_ready(path: &Path) -> bool {
    let Ok(file) = fs::File::open(path) else {
        return false;
    };
    BufReader::new(file)
        .lines()
        .map_while(Result::ok)
        .any(|l| l.contains(READY_MARKER))
}

fn refresh_locked(inner: &mut Inner) {
    if let Some(srv) = inner.running.as_mut() {
        if let Ok(Some(exit)) = srv.child.try_wait() {
            inner.last_exit_code = exit.code();
            inner.running = None;
        }
    }
}

fn build_status(inner: &Inner, tail_lines: usize) -> ServerStatus {
    let n = if tail_lines == 0 { DEFAULT_TAIL_LINES } else { tail_lines.min(500) };
    if let Some(srv) = inner.running.as_ref() {
        let tail = read_tail(&srv.log_path, n);
        let ready = log_has_ready_line(&tail) || check_ready(&srv.log_path);
        ServerStatus {
            running: true,
            ready,
            port: srv.port,
            world_dir: srv.world_dir.display().to_string(),
            log_path: srv.log_path.display().to_string(),
            exit_code: None,
            log_tail: tail,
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
            port: inner.last_port,
            world_dir: inner.last_world_dir.display().to_string(),
            log_path: inner.last_log_path.display().to_string(),
            exit_code: inner.last_exit_code,
            log_tail: tail,
        }
    }
}

pub fn status(state: &WorldServerState, tail_lines: Option<usize>) -> ServerStatus {
    let mut inner = state.0.lock().unwrap();
    refresh_locked(&mut inner);
    build_status(&inner, tail_lines.unwrap_or(DEFAULT_TAIL_LINES))
}

pub fn start_server(state: &WorldServerState, game_dir: &Path, opts: &StartOptions) -> Result<ServerStatus, String> {
    let mode = opts.mode.trim().to_lowercase();
    if mode != "direct" {
        return Err("Relay is coming soon. Use Direct connect under Advanced for now.".into());
    }
    if opts.port == 0 {
        return Err("Port must be between 1 and 65535.".into());
    }
    if !(1..=4).contains(&opts.max_players) {
        return Err("Max players must be between 1 and 4.".into());
    }
    let world_dir = PathBuf::from(opts.world_dir.trim());
    if opts.world_dir.trim().is_empty() || !world_dir.is_dir() {
        return Err("Choose or create a world folder before starting the server.".into());
    }
    let exe = host::game_exe(game_dir);
    if !exe.is_file() {
        return Err(format!("Game executable not found at {}. Run Set up first.", exe.display()));
    }

    let mut inner = state.0.lock().unwrap();
    refresh_locked(&mut inner);
    if inner.running.is_some() {
        return Err("A world server is already running.".into());
    }

    let srv_dir = world_dir.join("world-server");
    fs::create_dir_all(&srv_dir).map_err(|e| format!("Cannot create {}: {e}", srv_dir.display()))?;
    let log_path = srv_dir.join("server.log");
    let _ = fs::remove_file(&log_path);

    let mut cmd = host::command(&exe);
    cmd.current_dir(game_dir)
        .arg("--log")
        .arg(&log_path)
        .stdin(Stdio::piped())
        .stdout(Stdio::null())
        .stderr(Stdio::null());
    for (k, v) in build_server_env(&world_dir, opts.port, &opts.password, opts.max_players) {
        cmd.env(k, v);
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
    });
    Ok(build_status(&inner, DEFAULT_TAIL_LINES))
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

pub fn stop_server(state: &WorldServerState) -> Result<ServerStatus, String> {
    let mut srv = {
        let mut inner = state.0.lock().unwrap();
        refresh_locked(&mut inner);
        match inner.running.take() {
            Some(s) => s,
            None => return Ok(build_status(&inner, DEFAULT_TAIL_LINES)),
        }
    };

    if let Some(mut stdin) = srv.stdin.take() {
        let _ = writeln!(stdin, "stop");
        let _ = stdin.flush();
    }

    let deadline = Instant::now() + STOP_TIMEOUT;
    let mut exit_code = None;
    loop {
        match srv.child.try_wait() {
            Ok(Some(status)) => {
                exit_code = status.code();
                break;
            }
            Ok(None) => {
                if Instant::now() >= deadline {
                    let _ = srv.child.kill();
                    if let Ok(status) = srv.child.wait() {
                        exit_code = status.code();
                    }
                    break;
                }
                thread::sleep(Duration::from_millis(150));
            }
            Err(_) => break,
        }
    }

    let mut inner = state.0.lock().unwrap();
    inner.last_exit_code = exit_code;
    Ok(build_status(&inner, DEFAULT_TAIL_LINES))
}

pub fn join_server(game_dir: &Path, address: &str, port: u16, password: &str) -> Result<(), String> {
    let host_addr = address.trim();
    if host_addr.is_empty() {
        return Err("Enter a server address first.".into());
    }
    if port == 0 {
        return Err("Port must be between 1 and 65535.".into());
    }
    let exe = host::game_exe(game_dir);
    if !exe.is_file() {
        return Err(format!("Game executable not found at {}. Run Set up first.", exe.display()));
    }

    let save = client_save_dir(game_dir);
    if !looks_like_save(&save) {
        let (sp_save, _) = saveimport::locate(game_dir);
        if looks_like_save(&sp_save) {
            copy_save_into_world(&sp_save, &save)?;
        } else {
            fs::create_dir_all(&save).map_err(|e| format!("Cannot create client save folder {}: {e}", save.display()))?;
        }
    }
    let _ = fs::remove_file(save.join("play_time.ini"));
    let log_path = save.join("client.log");

    let mut cmd = host::command(&exe);
    cmd.current_dir(game_dir).arg("--log").arg(&log_path);
    for (k, v) in build_client_env(&save, host_addr, port, password) {
        cmd.env(k, v);
    }
    cmd.spawn().map_err(|e| format!("Could not start game client: {e}"))?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn server_env_contract() {
        let env = build_server_env(Path::new("C:/worlds/demo"), 47630, "secret", 4);
        let get = |k: &str| env.iter().find(|(key, _)| *key == k).map(|(_, v)| v.as_str());
        assert_eq!(get("NXRT_PKP_WORLD_MODE"), Some("server"));
        assert_eq!(get("NXRT_PKP_WORLD_PORT"), Some("47630"));
        assert_eq!(get("NXRT_PKP_WORLD_PASSWORD"), Some("secret"));
        assert_eq!(get("NXRT_PKP_WORLD_MAX_PLAYERS"), Some("4"));
        assert_eq!(get("NXRT_BOOT_GFX"), Some("null"));
        assert_eq!(get("NXRT_AUDIO_SINK"), Some("null"));
        assert_eq!(get("NXRT_ALLOW_MULTIPLE"), Some("1"));
    }

    #[test]
    fn client_env_contract() {
        let env = build_client_env(Path::new("C:/client"), "127.0.0.1", 47630, "pw");
        let get = |k: &str| env.iter().find(|(key, _)| *key == k).map(|(_, v)| v.as_str());
        assert_eq!(get("NXRT_PKP_WORLD_MODE"), Some("client"));
        assert_eq!(get("NXRT_PKP_WORLD_CONNECT"), Some("127.0.0.1:47630"));
        assert_eq!(get("NXRT_PKP_WORLD_PASSWORD"), Some("pw"));
        assert_eq!(get("NXRT_MEMORY_LAZY_COMMIT"), Some("on"));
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
    fn copy_save_skips_work_and_world_server() {
        let base = std::env::temp_dir().join(format!("pkp_ws_test_{}", std::process::id()));
        let src = base.join("src");
        let dst = base.join("dst");
        let _ = fs::remove_dir_all(&base);
        fs::create_dir_all(src.join("account/abc")).unwrap();
        fs::create_dir_all(src.join("world-server")).unwrap();
        fs::write(src.join("account/abc/save.dat"), b"hello").unwrap();
        fs::write(src.join("account/temp.work.1"), b"skip").unwrap();
        fs::write(src.join("world-server/old.txt"), b"skip").unwrap();

        copy_save_into_world(&src, &dst).unwrap();
        assert!(dst.join("account/abc/save.dat").is_file());
        assert!(!dst.join("account/temp.work.1").exists());
        assert!(!dst.join("world-server/old.txt").exists());
        // Original untouched
        assert!(src.join("account/temp.work.1").is_file());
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
}
