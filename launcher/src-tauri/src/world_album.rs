// SPDX-License-Identifier: GPL-3.0-or-later
//! The player's photo album (`G00/SCSHDAT.BIN`) on this PC: inspecting whether an album holds any photos (2.0.1a and 3.0.0) and
//! copying it atomically into the co-op client save folder without ever overwriting existing photos.

use flate2::read::ZlibDecoder;
use std::fs;
use std::io::{self, ErrorKind, Read, Write};
use std::path::Path;

use crate::fsutil;
use crate::home_count::MAGIC;

const HEADER_SIZE: usize = 0x40;
const VERSION_2_0_1: u32 = 0x0400_0006;
const VERSION_3_0_0: u32 = 0x0400_0202;
const SIZE_SLOTS: usize = 187;
const ENTRY_COUNT_2_0_1: usize = 187;
const ENTRY_STRIDE_2_0_1: usize = 26;
const ENTRY_COUNT_3_0_0: usize = 324;
const ENTRY_STRIDE_3_0_0: usize = 234;
const COPIED_MARKER: &str = "album-copied";

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum AlbumState {
    /// No file on disk, or a valid album file with zero photos.
    Empty,
    /// A valid album file that holds at least one photo.
    HasPhotos,
    /// Missing/unreadable/unknown version/truncated: treated as non-empty so photos are never lost.
    Unknown,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum CopyOutcome {
    None,
    Copied,
    KeptExisting,
    GameRunning,
    Failed,
}

impl CopyOutcome {
    pub fn as_str(self) -> Option<&'static str> {
        match self {
            CopyOutcome::None => None,
            CopyOutcome::Copied => Some("copied"),
            CopyOutcome::KeptExisting => Some("kept_existing"),
            CopyOutcome::GameRunning => Some("game_running"),
            CopyOutcome::Failed => Some("failed"),
        }
    }
}

/// Reads the header and metadata table of `G00/SCSHDAT.BIN` (2.0.1a or 3.0.0) without decompressing the image pool.
/// Returns `Empty` only when the file does not exist or is proven to contain zero photos; any error returns `Unknown`.
pub fn inspect(path: &Path) -> AlbumState {
    let mut file = match fs::File::open(path) {
        Ok(f) => f,
        Err(e) if e.kind() == ErrorKind::NotFound => return AlbumState::Empty,
        Err(_) => return AlbumState::Unknown,
    };
    let mut head = [0u8; HEADER_SIZE];
    if file.read_exact(&mut head).is_err() {
        return AlbumState::Unknown;
    }
    let word = |at: usize| u32::from_le_bytes([head[at], head[at + 1], head[at + 2], head[at + 3]]);
    if word(0) != MAGIC {
        return AlbumState::Unknown;
    }
    let (entry_count, entry_stride) = match word(4) {
        VERSION_2_0_1 => (ENTRY_COUNT_2_0_1, ENTRY_STRIDE_2_0_1),
        VERSION_3_0_0 => (ENTRY_COUNT_3_0_0, ENTRY_STRIDE_3_0_0),
        _ => return AlbumState::Unknown,
    };
    let meta_off = SIZE_SLOTS * 4;
    let need = meta_off + entry_count * entry_stride;
    let mut buf = vec![0u8; need];
    let compressed = (head[10] & 0x04) != 0;
    let read_res = if compressed {
        ZlibDecoder::new(file).read_exact(&mut buf)
    } else {
        file.read_exact(&mut buf)
    };
    if read_res.is_err() {
        return AlbumState::Unknown;
    }
    for i in 0..SIZE_SLOTS {
        let off = i * 4;
        let w = u32::from_le_bytes([buf[off], buf[off + 1], buf[off + 2], buf[off + 3]]);
        if (w & 0x0FFF_FFFF) != 0 {
            return AlbumState::HasPhotos;
        }
    }
    for i in 0..entry_count {
        let off = meta_off + i * entry_stride;
        let slot = u64::from_le_bytes([
            buf[off],
            buf[off + 1],
            buf[off + 2],
            buf[off + 3],
            buf[off + 4],
            buf[off + 5],
            buf[off + 6],
            buf[off + 7],
        ]);
        if slot != u64::MAX {
            return AlbumState::HasPhotos;
        }
    }
    AlbumState::Empty
}

/// Copies `src` to `dst` completely or not at all (streaming into a temporary file beside `dst`, then renaming).
/// `src` is only read.
pub fn copy_atomic(src: &Path, dst: &Path) -> io::Result<()> {
    if let Some(parent) = dst.parent() {
        fs::create_dir_all(parent)?;
    }
    let tmp = fsutil::temp_beside(dst);
    let write = (|| -> io::Result<()> {
        let mut reader = fs::File::open(src)?;
        let mut writer = fs::File::create(&tmp)?;
        io::copy(&mut reader, &mut writer)?;
        writer.flush()?;
        writer.sync_all()?;
        Ok(())
    })();
    if let Err(e) = write {
        let _ = fs::remove_file(&tmp);
        return Err(e);
    }
    fs::rename(&tmp, dst).inspect_err(|_| {
        let _ = fs::remove_file(&tmp);
    })
}

pub fn is_marked_copied(world_dir: &Path) -> bool {
    world_dir.join("world-server").join(COPIED_MARKER).is_file()
}

pub fn mark_copied(world_dir: &Path) {
    let dir = world_dir.join("world-server");
    if fs::create_dir_all(&dir).is_ok() {
        let _ = fsutil::write_atomic(&dir.join(COPIED_MARKER), b"1\n");
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use flate2::write::ZlibEncoder;
    use flate2::Compression;
    use std::path::PathBuf;

    fn temp(name: &str) -> PathBuf {
        let dir = std::env::temp_dir().join(format!("pkp_world_album_{name}_{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        dir
    }

    fn make_album(version: u32, entry_count: usize, entry_stride: usize, with_photo: bool) -> Vec<u8> {
        let meta_off = SIZE_SLOTS * 4;
        let mut raw = vec![0u8; meta_off + entry_count * entry_stride];
        for i in 0..entry_count {
            let off = meta_off + i * entry_stride;
            raw[off..off + 8].copy_from_slice(&u64::MAX.to_le_bytes());
        }
        if with_photo {
            raw[0..4].copy_from_slice(&1234u32.to_le_bytes());
            raw[meta_off..meta_off + 8].copy_from_slice(&0u64.to_le_bytes());
        }
        let mut enc = ZlibEncoder::new(Vec::new(), Compression::fast());
        enc.write_all(&raw).unwrap();
        let body = enc.finish().unwrap();
        let mut out = vec![0u8; HEADER_SIZE];
        out[0..4].copy_from_slice(&MAGIC.to_le_bytes());
        out[4..8].copy_from_slice(&version.to_le_bytes());
        out[8..12].copy_from_slice(&0x0004_0001u32.to_le_bytes());
        out[16..20].copy_from_slice(&((HEADER_SIZE + body.len()) as u32).to_le_bytes());
        out.extend_from_slice(&body);
        out
    }

    #[test]
    fn inspects_empty_nonempty_and_unknown_albums() {
        let dir = temp("inspect");
        assert_eq!(inspect(&dir.join("missing.bin")), AlbumState::Empty);

        let e201 = dir.join("e201.bin");
        fs::write(&e201, make_album(VERSION_2_0_1, ENTRY_COUNT_2_0_1, ENTRY_STRIDE_2_0_1, false)).unwrap();
        assert_eq!(inspect(&e201), AlbumState::Empty);

        let p201 = dir.join("p201.bin");
        fs::write(&p201, make_album(VERSION_2_0_1, ENTRY_COUNT_2_0_1, ENTRY_STRIDE_2_0_1, true)).unwrap();
        assert_eq!(inspect(&p201), AlbumState::HasPhotos);

        let e300 = dir.join("e300.bin");
        fs::write(&e300, make_album(VERSION_3_0_0, ENTRY_COUNT_3_0_0, ENTRY_STRIDE_3_0_0, false)).unwrap();
        assert_eq!(inspect(&e300), AlbumState::Empty);

        let p300 = dir.join("p300.bin");
        fs::write(&p300, make_album(VERSION_3_0_0, ENTRY_COUNT_3_0_0, ENTRY_STRIDE_3_0_0, true)).unwrap();
        assert_eq!(inspect(&p300), AlbumState::HasPhotos);

        let bad = dir.join("bad.bin");
        fs::write(&bad, b"not a valid album").unwrap();
        assert_eq!(inspect(&bad), AlbumState::Unknown);

        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn copy_atomic_writes_whole_file_without_touching_source() {
        let dir = temp("copy");
        let src = dir.join("src/G00/SCSHDAT.BIN");
        let dst = dir.join("dst/G00/SCSHDAT.BIN");
        fs::create_dir_all(src.parent().unwrap()).unwrap();
        let bytes = make_album(VERSION_2_0_1, ENTRY_COUNT_2_0_1, ENTRY_STRIDE_2_0_1, true);
        fs::write(&src, &bytes).unwrap();
        copy_atomic(&src, &dst).unwrap();
        assert_eq!(fs::read(&dst).unwrap(), bytes);
        assert_eq!(fs::read(&src).unwrap(), bytes);
        let leftovers: Vec<_> = fs::read_dir(dst.parent().unwrap())
            .unwrap()
            .flatten()
            .filter(|e| e.file_name().to_string_lossy().ends_with(".tmp"))
            .collect();
        assert!(leftovers.is_empty());
        let _ = fs::remove_dir_all(&dir);
    }
}
