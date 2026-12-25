// SPDX-License-Identifier: GPL-3.0-or-later
//! Play and the game's state.

use serde::Serialize;
use tauri::{AppHandle, Emitter};

use crate::states::{PlayArg, States};
use crate::config::load_config;
use crate::guard::{ensure_idle, Need};
use crate::paths::game_dir_of;
use crate::{play, play_run, readiness};

/// `without_mods`: this one start runs without mods (the runtime's [mods] off, passed in the game's environment only).
#[tauri::command]
pub fn play(app: AppHandle, without_mods: Option<bool>) -> Result<(), String> {
    // an update may be preparing: Play waits only for its swap, and holds it off until this game has started (play::start)
    let updates = app.updates();
    let _swap = updates.hold_swap();
    let (dir, cfg) = prepare(&app)?;
    play_run::prepare_singleplayer(&dir)?;
    play::start(&app, &dir, &cfg, without_mods.unwrap_or(false))
}

/// A one-off message for the player's toast (store.js `launcher-notice`).
#[derive(Serialize, Clone)]
struct Notice {
    message: String,
}

/// What a singleplayer start needs before the game runs: nothing busy, setup finished, the game's paths in
/// pkp.ini. The caller holds `hold_swap` (see `play`) until its game has started. Returns the game folder and the launcher's config.
pub fn prepare(app: &AppHandle) -> Result<(std::path::PathBuf, crate::config::Config), String> {
    ensure_idle(app, &[Need::Swap, Need::Storage])?;
    let cfg = load_config(app);
    let dir = game_dir_of(&cfg);
    play_run::prepare(&dir, &cfg, |message| tell(app, message))?;
    Ok((dir, cfg))
}

fn tell(app: &AppHandle, message: String) {
    let _ = app.emit("launcher-notice", Notice { message });
}

/// What a co-op start needs (server, client, new world): the game's paths in pkp.ini as singleplayer Play writes them, the add-on
/// folder among them. Without that folder the add-on's area stays shut and its creatures are missing. The co-op programs check their
/// own files, so an unfinished singleplayer setup stops nothing here. Game files of 2.0.1a are refused: co-op is made for 3.0.0 only.
/// Returns the game folder.
pub fn prepare_coop(app: &AppHandle) -> Result<std::path::PathBuf, String> {
    let cfg = load_config(app);
    let dir = game_dir_of(&cfg);
    if let Some((paths, build)) = readiness::game_paths(&cfg) {
        if build == "201" {
            return Err("Co-op needs game version 3.0.0, and your game files are 2.0.1a. Choose game files of version 3.0.0 first, then run Set up again.".into());
        }
        play_run::apply_paths(&dir, &paths, |message| tell(app, message))?;
    }
    Ok(dir)
}

#[tauri::command]
pub fn game_status(state: PlayArg) -> play::Status {
    state.0.lock().unwrap().clone()
}
