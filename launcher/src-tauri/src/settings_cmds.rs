// SPDX-License-Identifier: GPL-3.0-or-later
//! Reading and writing the runtime's ini settings (settings.rs holds the logic).

use tauri::AppHandle;

use crate::config::game_dir;
use crate::profiles;
use crate::prompts;
use crate::settings;

/// `profile`: whose player keys, a profile's id (the one that joins co-op worlds, on co-op's Mods page). None: the active player's.
#[tauri::command]
pub fn read_settings(app: AppHandle, profile: Option<String>) -> Result<settings::SettingsDump, String> {
    let dir = game_dir(&app);
    Ok(settings::read_with(&dir, &profiles::settings_files(&dir, profile.as_deref())?))
}

#[tauri::command]
pub fn write_settings(app: AppHandle, edits: Vec<settings::Edit>, profile: Option<String>) -> Result<(), String> {
    let dir = game_dir(&app);
    settings::apply_with(&dir, &profiles::settings_files(&dir, profile.as_deref())?, &edits)
}

/// The button icon pack's bytes, for the Button icons preview (an ArrayBuffer on the page).
#[tauri::command]
pub fn prompt_icon_pack(app: AppHandle) -> Result<tauri::ipc::Response, String> {
    prompts::read_pack(&game_dir(&app)).map(tauri::ipc::Response::new)
}
