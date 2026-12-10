// SPDX-License-Identifier: GPL-3.0-or-later
//! Co-op commands (coop.rs holds the profiles, coop_save.rs the folder and who hosts).

use serde::Serialize;
use std::path::Path;
use tauri::AppHandle;

use crate::config::game_dir;
use crate::coop::{self, Profile};
use crate::coop_save::{self, HostChoice};

/// A co-op save as the Mods page reads it: the profile, host info, and folder.
#[derive(Serialize)]
pub struct CoopView {
    pub profile: Profile,
    pub host: HostChoice,
    pub folder: String,
    /// This PC plays the creator.
    pub creator: bool,
    /// Unix seconds of this PC's copy (window 1 in split screen), 0 before it has a save.
    pub saved_at: u64,
    /// Unix seconds the save was made or joined on this PC (its marker's time); 0 when unknown.
    pub created: u64,
}

fn file_time(path: &Path) -> u64 {
    std::fs::metadata(path).and_then(|m| m.modified()).ok().and_then(|t| t.duration_since(std::time::UNIX_EPOCH).ok()).map_or(0, |d| d.as_secs())
}

fn view(root: &Path, p: Profile) -> CoopView {
    let dir = coop_save::folder_of(root, &p.id);
    let host = coop_save::host_of(root, &p);
    CoopView { folder: crate::dump::fwd(&dir), creator: p.is_creator(), saved_at: host.own.saved_at, created: file_time(&dir.join(coop_save::MARKER)), profile: p, host }
}

fn views(root: &Path) -> Vec<CoopView> {
    coop::list(root).into_iter().map(|p| view(root, p)).collect()
}

#[tauri::command]
pub fn coop_list(app: AppHandle) -> Vec<CoopView> {
    views(&coop::root_of(&game_dir(&app)))
}

/// The relay of a save whose relay is this PC's own address runs from the moment there is such a save, not from this player's Play:
/// a member who hosts first finds it (#1071). Which happened goes to setup.log. A port already taken (a relay started with --host,
/// another launcher) is not fatal: the game meets whatever relay listens there.
fn run_own_relay(app: &AppHandle, p: &Profile) -> bool {
    if p.split {
        return false;
    }
    let how = match crate::relay_cmds::ensure_own(app, &p.relay) {
        Ok(true) => "the launcher's relay runs it".to_string(),
        Ok(false) => return false,
        Err(e) => format!("the launcher's relay did not start ({}); whatever listens there serves the group", e),
    };
    crate::setuplog::SetupLog::open(&game_dir(app)).line(&format!("co-op: save {}'s relay {} is this PC's: {}", p.id, p.relay, how));
    true
}

/// At launcher start: the first co-op save on this PC's own relay gets it running (one relay per launcher; Play moves it to the save
/// played). The others in the group can then host or join while this launcher is open, whoever starts first.
pub fn start_own_relays(app: &AppHandle) {
    let root = coop::root_of(&game_dir(app));
    let _ = coop::list(&root).iter().any(|p| run_own_relay(app, p));
}

#[cfg(test)]
mod tests {
    use super::*;

    // the page (src/pages/coop.js) reads these keys and values: a rename here must be made there too
    #[test]
    fn the_view_has_the_shape_the_page_reads() {
        let root = std::env::temp_dir().join(format!("pkp-coopview-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&root);
        let p = coop::create(&root, "Island", "Ash", "192.0.2.10").unwrap();
        let v = serde_json::to_value(view(&root, p)).unwrap();
        for k in ["profile", "host", "folder", "creator", "saved_at", "created"] {
            assert!(v.get(k).is_some(), "{}", k);
        }
        for k in ["host", "role", "own", "peers_known"] {
            assert!(v["host"].get(k).is_some(), "host.{}", k);
        }
        assert_eq!(v["host"]["role"], "host");
        assert_eq!(v["creator"], true);
        assert_eq!(v["saved_at"], 0);
        for k in ["id", "name", "members", "me", "room_code", "relay", "split"] {
            assert!(v["profile"].get(k).is_some(), "profile.{}", k);
        }
        assert_eq!(v["profile"]["split"], false);
        let split = coop::create_split(&root, "Local world", &["Alpha".into(), "Beta".into()]).unwrap();
        coop_save::ensure_split_folders(&root, &split).unwrap();
        let second = &split.members[1].id;
        let copy = coop_save::split_folder_of(&root, &split.id, second);
        std::fs::write(copy.join(coop_save::STAMP), r#"{"seq":2,"saved_at":42}"#).unwrap();
        let v = serde_json::to_value(view(&root, split.clone())).unwrap();
        assert_eq!(v["profile"]["split"], true);
        assert_eq!(v["profile"]["relay"], "");
        assert_eq!(v["profile"]["members"].as_array().unwrap().len(), 2);
        assert_eq!(v["profile"]["me"], split.me.as_str());
        assert_eq!(v["host"]["host"], split.members[0].id.as_str(), "player 1 hosts a split save, a newer copy or not");
        assert_eq!(v["host"]["role"], "host");
        assert_eq!(v["creator"], true);
        let f = serde_json::to_value(crate::coop_diag::Finding { mismatch: crate::coop_diag::Mismatch::Mods, own_mods: String::new(), sites_differ: false }).unwrap();
        assert_eq!(f["mismatch"], "mods");
    }
}
