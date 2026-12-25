// SPDX-License-Identifier: GPL-3.0-or-later
//! Which game version a co-op world and a game program are. A newer game takes over an older world and saves it in its own layout, which
//! the older game cannot read back. So a world is only opened by its own game version, and an older one goes on in a newer game only as a
//! copy the player asked for. Such a copy says so in its `server.toml` (`game_version`), because its files are still the old ones until
//! the newer game saves them.

use sha2::{Digest, Sha256};
use std::collections::HashMap;
use std::fs;
use std::io::{ErrorKind, Read};
use std::path::{Path, PathBuf};
use std::sync::Mutex;
use std::time::SystemTime;

use crate::home_count::MAGIC;

#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum Game {
    V2_0_1,
    V3_0_0,
    /// Newer than every version this launcher knows.
    Newer,
}

struct Known {
    game: Game,
    name: &'static str,
    build_id: &'static str,
    /// The layout words of the save files it writes: CMNDAT (the world's common file) and STGDAT (one per area).
    common: u32,
    area: u32,
}

const KNOWN: [Known; 2] = [
    Known { game: Game::V2_0_1, name: "2.0.1a", build_id: "76a489f3bd3642fa5e18bd83d32c98bacc5f7d0e", common: crate::home_count::LAYOUT_2_0_1, area: 0x0300_018B },
    Known { game: Game::V3_0_0, name: "3.0.0", build_id: "24b7f2793553d9d274609fdd0db4b90f032c50db", common: 0x0200_0258, area: 0x0300_025D },
];
/// The low half of a layout word rises with the game version; the high half is the kind of file.
const VERSION: u32 = 0xffff;
/// The key in a world's `server.toml`. The server reads it too (pkp_world_server_config.cpp).
const MARK: &str = "game_version";

impl Game {
    pub fn name(self) -> &'static str {
        KNOWN.iter().find(|k| k.game == self).map_or("newer", |k| k.name)
    }

    fn from_name(name: &str) -> Game {
        KNOWN.iter().find(|k| k.name == name).map_or(Game::Newer, |k| k.game)
    }

    fn from_build_id(id: &str) -> Option<Game> {
        KNOWN.iter().find(|k| id.to_lowercase().starts_with(k.build_id)).map(|k| k.game)
    }

    /// The oldest version that writes this layout. An older layout counts as 2.0.1a: every version brings it up to date.
    fn from_layout(word: u32) -> Option<Game> {
        let of = |k: &Known| if word >> 24 == k.common >> 24 { Some(k.common) } else if word >> 24 == k.area >> 24 { Some(k.area) } else { None };
        of(&KNOWN[0])?;
        Some(KNOWN.iter().find(|k| of(k).is_some_and(|l| word & VERSION <= l & VERSION)).map_or(Game::Newer, |k| k.game))
    }
}

/// The layout word of a save file; None when the file is missing or not one.
fn layout_of(file: &Path) -> Option<u32> {
    let mut head = [0u8; 8];
    fs::File::open(file).ok()?.read_exact(&mut head).ok()?;
    let word = |at: usize| u32::from_le_bytes([head[at], head[at + 1], head[at + 2], head[at + 3]]);
    (word(0) == MAGIC).then(|| word(4))
}

/// The world saves in `dir`: `G00` itself and `account/<key>/G00`.
fn world_saves(dir: &Path) -> Vec<PathBuf> {
    let accounts = fs::read_dir(dir.join("account")).into_iter().flatten().flatten().map(|e| e.path().join("G00"));
    std::iter::once(dir.join("G00")).chain(accounts).filter(|p| p.is_dir()).collect()
}

/// The newest game that wrote one of the world files in `dir`. None without a world file it can read.
fn saved_by(dir: &Path) -> Option<Game> {
    world_saves(dir)
        .iter()
        .flat_map(|g| fs::read_dir(g).into_iter().flatten().flatten())
        .filter(|e| {
            let name = e.file_name().to_string_lossy().to_uppercase();
            name.ends_with(".BIN") && (name.starts_with("CMNDAT") || name.starts_with("STGDAT"))
        })
        .filter_map(|e| layout_of(&e.path()).and_then(Game::from_layout))
        .max()
}

/// Reads one text value from a world's `server.toml`.
pub fn get_line(dir: &Path, key: &str) -> Option<String> {
    let text = fs::read_to_string(dir.join("server.toml")).ok()?;
    text.lines().find_map(|l| {
        let (k, value) = l.split_once('=')?;
        let value = value.split('#').next()?.trim().trim_matches(['"', '\'']);
        (k.trim() == key && !value.is_empty()).then(|| value.to_string())
    })
}

/// The version a copied world was given, from its `server.toml`.
fn marked(dir: &Path) -> Option<Game> {
    get_line(dir, MARK).map(|v| Game::from_name(&v))
}

/// The version a world belongs to. None when it has no world yet.
pub fn world_game(dir: &Path) -> Option<Game> {
    saved_by(dir).max(marked(dir))
}

/// Writes into the `server.toml` of a copy that it belongs to `game` from now on.
pub fn mark(dir: &Path, game: Game) -> std::io::Result<()> {
    set_line(dir, MARK, game.name())
}

/// Sets one text line of a world's `server.toml`. Other lines stay.
pub fn set_line(dir: &Path, key: &str, value: &str) -> std::io::Result<()> {
    let path = dir.join("server.toml");
    let old = fs::read_to_string(&path).unwrap_or_default();
    let mut lines: Vec<&str> = old.lines().filter(|l| l.split_once('=').is_none_or(|(k, _)| k.trim() != key)).collect();
    let line = format!("{key} = \"{value}\"");
    lines.push(&line);
    fs::write(path, lines.join("\n") + "\n")
}

/// Whether co-op programs of `program` may open the world in `dir`. The error says what to do.
pub fn may_open(dir: &Path, program: Option<Game>) -> Result<(), String> {
    let Some(program) = program else {
        return Err("The game version of the co-op programs cannot be told. Run Set up again on the Set up page.".into());
    };
    match world_game(dir) {
        Some(world) if world > program => Err(newer_save(program)),
        Some(world) if world < program => Err(format!(
            "This world was made with game {}, and your co-op programs are game {}. Choose the world on the Co-op page and copy it for the newer game first.",
            world.name(),
            program.name()
        )),
        _ => Ok(()),
    }
}

/// Whether a save may be copied into a new world for `program`: anything that is not newer. Unknown programs: checked at the start.
pub fn may_copy(dir: &Path, program: Option<Game>) -> Result<(), String> {
    match (saved_by(dir), program) {
        (Some(save), Some(program)) if save > program => Err(newer_save(program)),
        _ => Ok(()),
    }
}

fn newer_save(program: Game) -> String {
    format!(
        "This save was made by a newer game version. Your co-op programs are game {0}, which cannot read it. Choose a save or world made with {0}.",
        program.name()
    )
}

/// SHA-256 of a program, and which known layout words stand in it (per version: common, area).
fn read_program(exe: &Path) -> std::io::Result<(String, [[bool; 2]; 2])> {
    let words = KNOWN.map(|k| [k.common.to_le_bytes(), k.area.to_le_bytes()]);
    let mut file = fs::File::open(exe)?;
    let mut hash = Sha256::new();
    let mut buf = vec![0u8; 1 << 20];
    let (mut kept, mut has) = (0usize, [[false; 2]; 2]);   // the last bytes of a piece stay: a word may cross into the next
    loop {
        let n = match file.read(&mut buf[kept..]) {
            Ok(0) => break,
            Ok(n) => n,
            Err(e) if e.kind() == ErrorKind::Interrupted => continue,
            Err(e) => return Err(e),
        };
        hash.update(&buf[kept..kept + n]);
        let end = kept + n;
        for w in buf[..end].windows(4) {
            for (h, k) in has.iter_mut().zip(&words) {
                h[0] |= w == k[0];
                h[1] |= w == k[1];
            }
        }
        let from = end.saturating_sub(3);
        buf.copy_within(from..end, 0);
        kept = end - from;
    }
    Ok((hash.finalize().iter().map(|b| format!("{b:02x}")).collect(), has))
}

/// The version by the words alone. 3.0.0 holds those of 2.0.1a too, because it reads its saves. Both of its own are asked for: a single
/// word can stand in a big program by chance.
fn by_words(has: [[bool; 2]; 2]) -> Option<Game> {
    if has[1] == [true, true] {
        Some(Game::V3_0_0)
    } else {
        has[0][0].then_some(Game::V2_0_1)
    }
}

fn json(path: PathBuf) -> Option<serde_json::Value> {
    fs::read(path).ok().and_then(|b| serde_json::from_slice(&b).ok())
}

type Seen = (u64, Option<SystemTime>, String, Option<Game>);
static SEEN: Mutex<Option<HashMap<PathBuf, Seen>>> = Mutex::new(None);

/// `read_program`, once per file: it takes about a second. The words' verdict and the checksum.
fn read_once(exe: &Path) -> Option<(String, Option<Game>)> {
    let meta = fs::metadata(exe).ok()?;
    let (len, time) = (meta.len(), meta.modified().ok());
    let mut seen = SEEN.lock().unwrap();
    let seen = seen.get_or_insert_with(HashMap::new);
    if let Some((l, t, sha, game)) = seen.get(exe) {
        if (*l, *t) == (len, time) {
            return Some((sha.clone(), *game));
        }
    }
    let (sha, has) = read_program(exe).ok()?;
    let game = by_words(has);
    seen.insert(exe.to_path_buf(), (len, time, sha.clone(), game));
    Some((sha, game))
}

/// The version of the solo game `exe`. Set up's record of the build says so when it belongs to this very file. Without such a record the
/// save layouts the program knows tell. None: neither can name it.
pub fn solo_game(game_dir: &Path, exe: &Path) -> Option<Game> {
    let (sha, words) = read_once(exe)?;
    match json(game_dir.join("build").join("done.json")) {
        Some(d) if d["exe_sha256"].as_str() == Some(sha.as_str()) => d["main_build_id"].as_str().and_then(Game::from_build_id),
        _ => words,
    }
}

/// The version of the co-op programs, by their server: Set up's record of the pair (pkp_coop.py writes it last) when it belongs to this
/// very file, else as for the solo game. A record without checksums is from an older release and is believed.
pub fn coop_game(game_dir: &Path, server_exe: &Path) -> Option<Game> {
    let (sha, words) = read_once(server_exe)?;
    let name = server_exe.file_name()?.to_string_lossy();
    match json(game_dir.join("build").join("coop.json")) {
        Some(r) if r["programs"][name.as_ref()].as_str().is_none_or(|s| s == sha) => match r["modules"]["main"]["main_build_id"].as_str() {
            Some(id) => Game::from_build_id(id),
            None => words,
        },
        _ => words,
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn temp(name: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("pkp_world_version_{name}_{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        dir
    }

    fn save(file: &Path, layout: u32) {
        fs::create_dir_all(file.parent().unwrap()).unwrap();
        fs::write(file, [MAGIC.to_le_bytes(), layout.to_le_bytes()].concat()).unwrap();
    }

    #[test]
    fn a_world_is_as_new_as_its_newest_file() {
        let dir = temp("save");
        let g = dir.join("account/a/G00");
        assert_eq!(world_game(&dir), None);
        save(&g.join("CMNDAT.BIN"), KNOWN[0].common);
        save(&g.join("STGDAT01.BIN"), KNOWN[0].area - 1);
        assert_eq!(world_game(&dir), Some(Game::V2_0_1));
        save(&g.join("STGDAT02.BIN"), KNOWN[1].area);
        assert_eq!(world_game(&dir), Some(Game::V3_0_0));
        save(&g.join("CMNDAT.BIN"), KNOWN[1].common + 1);
        assert_eq!(world_game(&dir), Some(Game::Newer));
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn only_its_own_version_opens_a_world() {
        let (old, new) = (Some(Game::V2_0_1), Some(Game::V3_0_0));
        let dir = temp("open");
        assert!(may_open(&dir, old).is_ok(), "no world yet");
        save(&dir.join("account/a/G00/CMNDAT.BIN"), KNOWN[0].common);
        assert!(may_open(&dir, old).is_ok());
        assert!(may_open(&dir, new).is_err(), "never moved without being asked");
        assert!(may_open(&dir, None).is_err());
        assert!(may_copy(&dir, new).is_ok());

        // the copy for the newer game, before that game has saved it
        fs::write(dir.join("server.toml"), "port = 47620\n# game_version = \"9\"\n").unwrap();
        mark(&dir, Game::V3_0_0).unwrap();
        mark(&dir, Game::V3_0_0).unwrap();
        let toml = fs::read_to_string(dir.join("server.toml")).unwrap();
        assert_eq!(toml, "port = 47620\n# game_version = \"9\"\ngame_version = \"3.0.0\"\n");
        assert!(may_open(&dir, new).is_ok());
        assert!(may_open(&dir, old).is_err(), "the older game no longer opens it");

        fs::remove_file(dir.join("server.toml")).unwrap();
        save(&dir.join("account/a/G00/CMNDAT.BIN"), KNOWN[1].common);
        assert!(may_open(&dir, new).is_ok());
        assert!(may_open(&dir, old).is_err());
        assert!(may_copy(&dir, old).is_err());
        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn a_program_is_named_by_its_record_or_its_layout_words() {
        let dir = temp("program");
        // the first word crosses the end of the first piece read
        let with = |words: &[u32]| {
            let mut b = vec![0u8; (1 << 20) - 2];
            words.iter().for_each(|w| b.extend_from_slice(&w.to_le_bytes()));
            b
        };
        let program = |name: &str, bytes: &[u8]| {
            let exe = dir.join(name);
            fs::write(&exe, bytes).unwrap();
            exe
        };
        let old = program("old.exe", &with(&[KNOWN[0].common, KNOWN[0].area, KNOWN[1].area]));
        let new = program("new.exe", &with(&[KNOWN[1].common, KNOWN[0].common, KNOWN[1].area]));
        let none = program("none.exe", b"nothing known");
        assert_eq!(solo_game(&dir, &dir.join("missing.exe")), None);
        for game in [solo_game, coop_game] {
            assert_eq!(game(&dir, &old), Some(Game::V2_0_1), "one word of the newer game may be chance");
            assert_eq!(game(&dir, &new), Some(Game::V3_0_0));
            assert_eq!(game(&dir, &none), None);
        }

        // the solo record counts only for the file it was written for
        fs::create_dir_all(dir.join("build")).unwrap();
        let sha = read_program(&none).unwrap().0;
        assert_eq!(sha, format!("{:x}", Sha256::digest(b"nothing known")));
        fs::write(dir.join("build/done.json"), format!(r#"{{"exe_sha256":"{sha}","main_build_id":"{}"}}"#, KNOWN[0].build_id)).unwrap();
        assert_eq!(solo_game(&dir, &none), Some(Game::V2_0_1));
        assert_eq!(solo_game(&dir, &new), Some(Game::V3_0_0));
        fs::write(dir.join("build/coop.json"), r#"{"modules":{"main":{"main_build_id":"24B7F2793553D9D274609FDD0DB4B90F032C50DB"}}}"#).unwrap();
        assert_eq!(coop_game(&dir, &none), Some(Game::V3_0_0), "a record without checksums");
        let id = KNOWN[1].build_id;
        let record = format!(r#"{{"programs":{{"none.exe":"{sha}","old.exe":"{sha}"}},"modules":{{"main":{{"main_build_id":"{id}"}}}}}}"#);
        fs::write(dir.join("build/coop.json"), record).unwrap();
        assert_eq!(coop_game(&dir, &none), Some(Game::V3_0_0));
        assert_eq!(coop_game(&dir, &old), Some(Game::V2_0_1), "a record of another file");
        assert_eq!(coop_game(&dir, &dir.join("missing.exe")), None);
        let _ = fs::remove_dir_all(&dir);
    }
}
