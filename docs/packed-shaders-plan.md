# Plan: packed shader caches only

Draft. Nothing here is built yet. This file is the plan; it is removed when the work lands.

## Goal

Every shader cache is stored packed (the shader archive, `launcher/src-tauri/src/shader_archive.rs`). The option to keep a cache as loose
`.spv` files goes away. One exception stays on purpose (owner decision, 2026-12-04): shaders translated **while the game runs** are kept as a
small set of loose files beside the archive, and folded into it later.

PROJECT.md 6.5 is binding throughout: a player's valid cache never forces a rebuild. Existing loose caches are converted, never thrown away;
`TRANSLATOR_REV`, the prepare key, `[nvn] spirv_salt` and what a finished cache is checked against do not change.

## Where things stand

| Path | Today |
|---|---|
| Windows and Proton setup | packs by default (`setup_job.rs`, `setup_run.rs`: `compact = !cfg.loose_shaders`) |
| Native Linux and macOS setup | the translator writes loose `.spv` files straight into `shader_cache/spirv` (`host.rs`, `native_set_up`); nothing packs them |
| Android | already writes packed segments |
| Shaders translated during play | the runtime opens the archive once at start and writes new shaders as loose files |
| A game started without the launcher | reads loose files it finds |
| Converter | `shader_archive::compact` exists and is crash-safe |
| Settings | `loose_shaders` in `config.rs` (launcher.json), the "unpack" action, `[nvn] shader_archive`, `shaders::storage_of`'s loose case |

## The end state

- Setup on every platform writes the archive.
- The runtime reads the archive first, then a **loose overlay**: the few `.spv` files translated during play (`shader_cache/spirv/`).
  It never writes into the archive while running.
- The launcher folds the overlay into the archive when the game is not running (after play, or before the next start) with
  `shader_archive::compact(..., only = the overlay)`, then deletes the folded loose files. A crash in between loses nothing: the loose file
  stays until the archive holds it.
- A loose cache from before (a whole cache of `.spv` files) is converted once by the same job, with a progress bar.
- No setting chooses loose storage any more.

## Steps

- [ ] 1. **Native setup writes packed.** Linux and macOS `native_set_up` translate into the archive (the same path Windows uses), not
      into `shader_cache/spirv`.
- [ ] 2. **Runtime: archive plus loose overlay.** The archive is read first and loose files only as the overlay. Shaders translated during
      play keep going to loose files. Log how many overlay files were found and used at start (PROJECT.md 6.8).
- [ ] 3. **Fold job in the launcher.** After the game exits (and at start if it was not run), fold the overlay into the archive.
      Owned by the module that owns cache maintenance today (`shaders.rs` / `shader_archive.rs`); cancellable, crash-safe, with progress
      for big jobs.
- [ ] 4. **One-time conversion of old loose caches.** A cache with no archive and many loose files is packed by the same job once, with a
      progress bar and a line in the log. Disk space is checked first (the preflight already estimates packed size).
- [ ] 5. **Remove loose storage.** `loose_shaders` (`config.rs`, with an old launcher.json still loading: the key is ignored), the unpack
      action, `storage_of`'s loose case and `[nvn] shader_archive` go. Launcher texts in every language updated.
- [ ] 6. CHANGELOG line: shader caches are packed once, nothing is rebuilt. This file removed.

## Open questions

- Fold right after the game exits, or at the next start? After exit is invisible to the player but needs the launcher to stay open.
- How big may the overlay grow before the launcher folds it during a long session (between plays only, or also on the title screen)?

## Not changing

Shader translation itself, the archive format, the prepare key, `TRANSLATOR_REV`, `spirv_salt`, and the cache folders' names.
