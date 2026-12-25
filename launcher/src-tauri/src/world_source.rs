// SPDX-License-Identifier: GPL-3.0-or-later
//! What a new co-op world is made from, and who its owner is: a single-player save, or a save of the first online co-op (v2, the open
//! beta up to Recompia 0.24). Everything here reads the source and never writes to it.
//!
//! A v2 save is a folder `coop-saves/<id>/` beside the single-player save, on every player's PC: a normal game save with `coop.marker`,
//! `coop.json` (name, players, its account), `stamp.json` and `peers.json` (how new this copy and the others' are) next to it. The areas
//! are the group's, the story and the character are each player's own. `coop.json` also has the room code, a secret: it is not read here.
//!
//! The server gives the character in a new world (bag, money, look, name) to one player, `import_uuid` in `server.toml`, and to nobody
//! else. That is the ID this PC's player joins with. The client takes it from the same places, in the same order (pkp_terminal_client.cpp).

use serde::{Deserialize, Serialize};
use std::collections::HashMap;
use std::fs;
use std::path::{Path, PathBuf};

use crate::saveimport;

const V2_ROOT: &str = "coop-saves";
/// Every save of the first Recompia versions got this ID. The game replaces it with a new one at its next start (pkp_save_uuid.cpp).
const SHARED_UUID: &str = "b9ae85ed20e74f6b89a19f30fcf9f0f9";
const IDENTITY: &str = "world_identity.ini";

#[derive(Deserialize)]
struct Member {
    id: String,
    name: String,
}

#[derive(Deserialize)]
struct Group {
    id: String,
    name: String,
    account_uid: String,
    members: Vec<Member>,
    me: String,
    #[serde(default)]
    split: bool,
}

#[derive(Deserialize, Clone, Copy, Default, PartialEq, Eq, PartialOrd, Ord)]
struct Stamp {
    seq: u64,
    saved_at: u64,
}

#[derive(Deserialize, Default)]
struct Peers {
    peers: HashMap<String, Stamp>,
}

/// A v2 save for the Co-op page.
#[derive(Serialize, Clone, Debug, PartialEq)]
pub struct V2Save {
    pub path: String,
    pub name: String,
    pub players: Vec<String>,
    /// The player whose copy this is.
    pub me: String,
    /// The player who hosted last, when that is another one: their copy is newer.
    pub newer: Option<String>,
    /// Unix seconds, 0 when not known.
    pub saved_at: u64,
}

fn json<T: for<'a> Deserialize<'a>>(file: &Path) -> Option<T> {
    serde_json::from_str(&fs::read_to_string(file).ok()?).ok()
}

fn group(dir: &Path) -> Option<Group> {
    dir.join("coop.marker").is_file().then(|| json(&dir.join("coop.json")))?
}

/// The group a v2 save belongs to, the same in every player's copy, and its account folder. None for any other save.
pub fn v2_group(dir: &Path) -> Option<(String, String)> {
    group(dir).map(|g| (g.id, saveimport::account_key_of(&g.account_uid)))
}

/// The bag of the player whose copy a v2 save is. That co-op kept it in this file, and the bag in the save itself can be far older.
/// None without one: that player's bag is the one in the save.
pub fn v2_bag(dir: &Path) -> Option<PathBuf> {
    let me = group(dir)?.me.to_ascii_lowercase();
    // The ID becomes a file name.
    let usable = !me.is_empty() && me.bytes().all(|b| b.is_ascii_alphanumeric());
    Some(dir.join("bags").join(format!("{me}.bin"))).filter(|f| usable && f.is_file())
}

/// This PC's v2 saves with their player's own character, for the co-op client ([pkp] world_v2_saves, pkp_terminal_carry.cpp): a line each
/// with the group, the player, their bag file (or nothing) and their account folder, separated by tabs. The client reads the files where
/// they are, and only when the world it joins was made from that group. In a split screen save this is player 1.
pub fn v2_characters(game_dir: &Path) -> String {
    let line = |save: V2Save| {
        let dir = Path::new(&save.path);
        let g = group(dir)?;
        let account = dir.join("account").join(world_account(dir, &saveimport::account_key_of(&g.account_uid))?);
        let bag = v2_bag(dir).map(|b| b.display().to_string()).unwrap_or_default();
        let fields = [g.id, g.me.to_ascii_lowercase(), bag, account.display().to_string()];
        (!fields.iter().any(|f| f.contains(['\t', '\n', '\r']))).then(|| fields.join("\t"))
    };
    own_v2_saves(game_dir).into_iter().filter_map(line).collect::<Vec<_>>().join("\n")
}

fn v2_save(dir: &Path) -> Option<V2Save> {
    let g = group(dir)?;
    world_account(dir, &saveimport::account_key_of(&g.account_uid))?;   // a player who never joined has the folder without a save
    let own: Stamp = json(&dir.join("stamp.json")).unwrap_or_default();
    let peers: Peers = json(&dir.join("peers.json")).unwrap_or_default();
    let name_of = |id: &str| g.members.iter().find(|m| m.id == id).map(|m| m.name.clone());
    let newest = peers.peers.iter().filter(|(id, s)| !g.split && **id != g.me && **s > own).max_by_key(|(_, s)| **s);
    Some(V2Save {
        path: dir.display().to_string(),
        me: name_of(&g.me).unwrap_or_default(),
        newer: newest.and_then(|(id, _)| name_of(id)),
        players: g.members.iter().map(|m| m.name.clone()).collect(),
        name: g.name,
        saved_at: own.saved_at,
    })
}

/// The v2 saves in `dir`: itself, a folder of them, or a Recompia folder. The one played last comes first.
pub fn v2_saves(dir: &Path) -> Vec<V2Save> {
    let inside = |d: PathBuf| fs::read_dir(d).into_iter().flatten().flatten().map(|e| e.path());
    let mut found: Vec<V2Save> =
        std::iter::once(dir.to_path_buf()).chain(inside(dir.to_path_buf())).chain(inside(dir.join(V2_ROOT))).filter_map(|d| v2_save(&d)).collect();
    found.sort_by(|a, b| b.saved_at.cmp(&a.saved_at).then(a.name.cmp(&b.name)));
    found
}

/// The v2 saves of this Recompia folder.
pub fn own_v2_saves(game_dir: &Path) -> Vec<V2Save> {
    saveimport::locate(game_dir).0.parent().map(|p| v2_saves(&p.join(V2_ROOT))).unwrap_or_default()
}

/// The account folder that holds the world in a save or world folder: `preferred` when it has one, else the one saved last.
pub fn world_account(dir: &Path, preferred: &str) -> Option<String> {
    let world = |key: &str| dir.join("account").join(key).join("G00").join("CMNDAT.BIN");
    if world(preferred).is_file() {
        return Some(preferred.to_string());
    }
    let keys = fs::read_dir(dir.join("account")).ok()?.flatten().map(|e| e.file_name().to_string_lossy().to_string());
    keys.filter_map(|k| Some((fs::metadata(world(&k)).ok()?.modified().ok()?, k))).max().map(|(_, k)| k)
}

/// The ID of the character in an account folder; None without one. It has the same place in every version of the file, 3.0.0 included.
fn uuid_in(account: &Path) -> Option<String> {
    let file = fs::read(account.join("S00").join("SYDAT.BIN")).ok()?;
    let id = file.get(0x61..0x71)?;
    id.iter().any(|b| *b != 0).then(|| id.iter().map(|b| format!("{b:02x}")).collect())
}

fn is_uuid(s: &str) -> bool {
    s.len() == 32 && s.bytes().all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b))
}

/// The ID this profile already joins with (without creating `world_identity.ini`): `world_identity.ini`, else the save's `SYDAT.BIN`.
pub fn existing_joining_uuid(client: &Path, solo: &Path, key: &str) -> Option<String> {
    if let Ok(text) = fs::read_to_string(client.join(IDENTITY)) {
        if let Some(id) = text.lines().find_map(|l| l.strip_prefix("uuid=")).filter(|id| is_uuid(id)) {
            return Some(id.to_string());
        }
    }
    let joined = client.join("account").is_dir() || client.join("G00").is_dir();
    uuid_in(&if joined { client } else { solo }.join("account").join(key)).filter(|id| id != SHARED_UUID)
}

/// The ID the player with the client folder `client` joins with. `solo` is the save the client gets its system data from at its first
/// join, `key` the account it plays. A player without one (a new folder) gets one here: the ID of the character in `world`.
pub fn joining_uuid(client: &Path, solo: &Path, key: &str, nickname: &str, world: &Path) -> Result<String, String> {
    if let Some(id) = existing_joining_uuid(client, solo, key) {
        return Ok(id);
    }
    let id = match uuid_in(world).filter(|id| id != SHARED_UUID) {
        Some(id) => id,
        None => crate::profiles::new_uid(&[])?,
    };
    let name: String = nickname.chars().filter(|c| !c.is_control()).collect();
    fs::create_dir_all(client)
        .and_then(|_| fs::write(client.join(IDENTITY), format!("uuid={id}\nname={name}\n")))
        .map_err(|e| format!("Cannot write {}: {e}", client.join(IDENTITY).display()))?;
    Ok(id)
}

#[cfg(test)]
mod tests {
    use super::*;

    const UID: &str = "0123456789abcdeffedcba9876543210";

    fn temp(name: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("pkp_world_source_{name}_{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        dir
    }

    fn put(file: PathBuf, bytes: &[u8]) {
        fs::create_dir_all(file.parent().unwrap()).unwrap();
        fs::write(file, bytes).unwrap();
    }

    fn character(account: &Path, id: u8) -> String {
        put(account.join("S00/SYDAT.BIN"), &[vec![0u8; 0x61], vec![id; 16], vec![0u8; 9]].concat());
        format!("{id:02x}").repeat(16)
    }

    fn v2(dir: &Path, name: &str, me: &str, stamp: &str) {
        put(dir.join("coop.marker"), b"{}");
        let members = r#"[{"id":"a1","name":"Ann"},{"id":"b2","name":"Ben"}]"#;
        put(dir.join("coop.json"), format!(r#"{{"version":1,"id":"77","name":"{name}","account_uid":"{UID}","room_code":"SECRET","relay":"","members":{members},"me":"{me}"}}"#).as_bytes());
        put(dir.join("stamp.json"), stamp.as_bytes());
        put(dir.join("account").join(saveimport::account_key_of(UID)).join("G00/CMNDAT.BIN"), b"x");
    }

    #[test]
    fn v2_saves_are_found_by_name_and_say_whose_copy_is_newer() {
        let dir = temp("v2");
        v2(&dir.join("coop-saves/1"), "Old", "a1", r#"{"seq":3,"saved_at":100,"by":"a1"}"#);
        v2(&dir.join("coop-saves/2"), "New", "b2", r#"{"seq":4,"saved_at":200,"by":"a1"}"#);
        put(dir.join("coop-saves/2/peers.json"), br#"{"peers":{"a1":{"seq":5,"saved_at":150}}}"#);
        put(dir.join("coop-saves/3/coop.marker"), b"{}");
        put(dir.join("save/account/x/G00/CMNDAT.BIN"), b"x");
        let found = v2_saves(&dir);
        assert_eq!(found.iter().map(|s| (s.name.as_str(), s.me.as_str(), s.newer.as_deref())).collect::<Vec<_>>(), [("New", "Ben", Some("Ann")), ("Old", "Ann", None)]);
        assert_eq!(v2_saves(&dir.join("coop-saves")), found);
        assert_eq!(v2_saves(&dir.join("coop-saves").join("1")), found[1..]);
        assert!(!serde_json::to_string(&found).unwrap().contains("SECRET"));
        assert_eq!(v2_group(&dir.join("coop-saves/1")), Some(("77".into(), saveimport::account_key_of(UID))));
        assert!(v2_saves(&dir.join("save")).is_empty() && v2_group(&dir.join("save")).is_none());
        // Each copy has the bags of all players the host met: only its own player's counts.
        put(dir.join("coop-saves/1/bags/b2.bin"), b"x");
        assert_eq!(v2_bag(&dir.join("coop-saves/1")), None);
        put(dir.join("coop-saves/1/bags/a1.bin"), b"x");
        assert_eq!(v2_bag(&dir.join("coop-saves/1")), Some(dir.join("coop-saves/1/bags/a1.bin")));
        // The co-op client gets the player's own files of every copy, the one played last first, and never the room code.
        let account = |n: &str| dir.join("coop-saves").join(n).join("account").join(saveimport::account_key_of(UID)).display().to_string();
        let bag = dir.join("coop-saves").join("1").join("bags").join("a1.bin").display().to_string();
        fs::create_dir_all(dir.join("save/account/k/G00")).unwrap();
        let list = v2_characters(&dir);
        assert_eq!(list, format!("77\tb2\t\t{}\n77\ta1\t{bag}\t{}", account("2"), account("1")));
        assert!(!list.contains("SECRET"));
        v2(&dir.join("coop-saves/4"), "Bad", "../a1", "{}");
        put(dir.join("coop-saves/4/a1.bin"), b"x");
        assert_eq!(v2_bag(&dir.join("coop-saves/4")), None);
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn the_server_opens_the_account_that_has_the_world() {
        let dir = temp("account");
        assert_eq!(world_account(&dir, "k"), None);
        put(dir.join("account/system/S00/SYDAT.BIN"), b"x");
        put(dir.join("account/v2/G00/CMNDAT.BIN"), b"x");
        assert_eq!(world_account(&dir, "system").as_deref(), Some("v2"));
        put(dir.join("account/k/G00/CMNDAT.BIN"), b"x");
        assert_eq!(world_account(&dir, "k").as_deref(), Some("k"));
        // the name of the folder turns back into the uid it was made from
        assert_eq!(saveimport::uid_key(&saveimport::account_key_of(UID)).as_deref(), Some(UID));
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn the_character_goes_to_the_player_of_this_pc() {
        let dir = temp("uuid");
        let (client, solo, world) = (dir.join("client"), dir.join("solo"), dir.join("world"));
        let of_world = character(&world, 9);
        // nobody played here before: the player becomes the character of the world, and stays it
        assert_eq!(joining_uuid(&client, &solo, "k", "Ann\n", &world).unwrap(), of_world);
        assert_eq!(fs::read_to_string(client.join(IDENTITY)).unwrap(), format!("uuid={of_world}\nname=Ann\n"));
        assert_eq!(joining_uuid(&client, &solo, "k", "Ann", &dir).unwrap(), of_world);
        // the client has not joined yet: it will get the ID of the single-player save
        fs::remove_dir_all(&client).unwrap();
        let of_solo = character(&solo.join("account/k"), 5);
        assert_eq!(joining_uuid(&client, &solo, "k", "", &world).unwrap(), of_solo);
        assert!(!client.exists());
        // it joined with another character before
        let of_client = character(&client.join("account/k"), 6);
        assert_eq!(joining_uuid(&client, &solo, "k", "", &world).unwrap(), of_client);
        // the shared ID is replaced when the game starts, so it is replaced here first
        let shared: Vec<u8> = (0..16).map(|i| u8::from_str_radix(&SHARED_UUID[2 * i..2 * i + 2], 16).unwrap()).collect();
        put(client.join("account/k/S00/SYDAT.BIN"), &[vec![0u8; 0x61], shared].concat());
        assert_eq!(joining_uuid(&client, &solo, "k", "", &world).unwrap(), of_world);
        let _ = fs::remove_dir_all(&dir);
    }
}
