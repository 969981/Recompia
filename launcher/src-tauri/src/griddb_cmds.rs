// SPDX-License-Identifier: GPL-3.0-or-later
//! Hero pictures from SteamGridDB (griddb.rs holds the logic).

/// The hero picture at `url` (a SteamGridDB CDN address), downloaded into the cache when it is not there yet. Returns its file name,
/// which the window loads through the `griddb-data` protocol.
#[tauri::command]
pub async fn griddb_hero(url: String) -> Result<String, String> {
    tauri::async_runtime::spawn_blocking(move || crate::griddb::fetch(&url)).await.map_err(|e| e.to_string())?
}
