// SPDX-License-Identifier: GPL-3.0-or-later
//! Linux and macOS: what the game writes to stderr, kept in a file beside pkp.log. The dynamic loader reports a library it cannot use
//! there (exit code 127), before the game has a log of its own (#1428). The file starts with the loader's variables as the game got them
//! and ends with how the game ended. While the game runs it is cut back to its end, so warnings in a loop cannot fill the disk.
//! On Windows the game has no stderr to keep.

use std::collections::BTreeMap;
use std::ffi::{OsStr, OsString};
use std::fs::{File, OpenOptions};
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};

pub const FILE: &str = "pkp_stderr.txt";
/// The end of the game's output that is kept; the file is cut back once it holds twice this.
const KEEP: u64 = 64 << 10;
const LEFT_OUT: &[u8] = b"[earlier lines left out]\n";

pub struct GameStderr {
    path: PathBuf,
    /// Bytes at the start that a cut keeps: the variables.
    header: u64,
}

impl GameStderr {
    /// Points `cmd`'s stderr at a new file in `dir`; call it once `cmd`'s environment is complete. None: the file could not be made,
    /// and stderr stays as `cmd` had it.
    pub fn attach(cmd: &mut Command, dir: &Path) -> Option<Self> {
        let path = dir.join(FILE);
        let mut text = String::from("[launcher] library variables the game got:\n");
        let vars = library_vars(std::env::vars_os(), cmd.get_envs());
        if vars.is_empty() {
            text.push_str("[launcher]   none\n");
        }
        for (name, value) in vars {
            text.push_str(&format!("[launcher]   {name}={value}\n"));
        }
        File::create(&path).and_then(|mut f| f.write_all(text.as_bytes())).ok()?;
        // append: the game writes at the end of the file, wherever a cut has left it
        let file = OpenOptions::new().append(true).open(&path).ok()?;
        cmd.stderr(Stdio::from(file));
        Some(Self { path, header: text.len() as u64 })
    }

    /// Cuts the game's output back to its last `KEEP` bytes once there are twice as many.
    pub fn trim(&self) {
        let _ = self.cut(2 * KEEP);
    }

    /// The game has ended: `how`, after the last of its output.
    pub fn finish(&self, how: &str) {
        let _ = self.cut(KEEP);
        if let Ok(mut f) = OpenOptions::new().append(true).open(&self.path) {
            let _ = writeln!(f, "[launcher] the game ended: {how}");
        }
    }

    fn cut(&self, over: u64) -> std::io::Result<()> {
        let mut f = OpenOptions::new().read(true).write(true).open(&self.path)?;
        let len = f.metadata()?.len();
        if len <= self.header + over {
            return Ok(());
        }
        f.seek(SeekFrom::Start(len - KEEP))?;
        let mut end = Vec::new();
        f.read_to_end(&mut end)?;
        f.set_len(self.header)?;
        f.seek(SeekFrom::Start(self.header))?;
        f.write_all(LEFT_OUT)?;
        f.write_all(&end)
    }
}

/// The dynamic loader's variables (`LD_*`, `DYLD_*`) the game gets: the launcher's own with `changes` (the command's) applied.
/// Nothing else of the environment: the file goes into a public bug report.
fn library_vars<'a>(
    own: impl Iterator<Item = (OsString, OsString)>,
    changes: impl Iterator<Item = (&'a OsStr, Option<&'a OsStr>)>,
) -> BTreeMap<String, String> {
    let name_of = |name: &OsStr| name.to_str().filter(|n| n.starts_with("LD_") || n.starts_with("DYLD_")).map(str::to_owned);
    let mut vars: BTreeMap<String, String> =
        own.filter_map(|(name, value)| Some((name_of(&name)?, value.to_string_lossy().into_owned()))).collect();
    for (name, value) in changes {
        let Some(name) = name_of(name) else { continue };
        match value {
            Some(value) => vars.insert(name, value.to_string_lossy().into_owned()),
            None => vars.remove(&name),
        };
    }
    vars
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn only_the_loader_variables_the_game_gets_are_listed() {
        let own = [("LD_PRELOAD", "overlay.so"), ("LD_LIBRARY_PATH", "/app"), ("HOME", "/home/x"), ("DYLD_LIBRARY_PATH", "/d")];
        let changes = [("LD_LIBRARY_PATH", None), ("LD_AUDIT", Some("a.so")), ("NXRT_MODS_OFF", Some("1"))];
        let vars = library_vars(
            own.iter().map(|(n, v)| (OsString::from(n), OsString::from(v))),
            changes.iter().map(|(n, v)| (OsStr::new(*n), v.map(OsStr::new))),
        );
        let listed: Vec<(&str, &str)> = vars.iter().map(|(n, v)| (n.as_str(), v.as_str())).collect();
        assert_eq!(listed, [("DYLD_LIBRARY_PATH", "/d"), ("LD_AUDIT", "a.so"), ("LD_PRELOAD", "overlay.so")]);
    }

    #[test]
    fn a_long_output_keeps_the_header_and_its_end() {
        let dir = std::env::temp_dir().join(format!("pkp-stderr-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let mut cmd = Command::new("pkp-test");
        let log = GameStderr::attach(&mut cmd, &dir).unwrap();
        let header = std::fs::read(&log.path).unwrap();
        let mut f = OpenOptions::new().append(true).open(&log.path).unwrap();
        f.write_all("warning\n".repeat(20_000).as_bytes()).unwrap();
        f.write_all(b"the last line\n").unwrap();
        log.finish("exit status: 127");
        let text = std::fs::read_to_string(&log.path).unwrap();
        assert!(text.as_bytes().starts_with(&header));
        assert!(text.contains("[earlier lines left out]\n"));
        assert!(text.ends_with("the last line\n[launcher] the game ended: exit status: 127\n"));
        assert!((text.len() as u64) < KEEP + 1024);
        let _ = std::fs::remove_dir_all(&dir);
    }
}
