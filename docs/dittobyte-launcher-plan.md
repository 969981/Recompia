# Plan: the Dittobyte launcher (its own repository)

**State (December 2026):** steps 1, 4, 5 and 6 are done. The launcher lives in
[Dittobyte/launcher](https://github.com/Dittobyte/launcher) with its own versions from 1.0.0 on, its own releases and its own updates; how that
works is in `docs/UPDATES.md` there. One thing differs from step 6: Recompia's release still carries a launcher, the newest one
released, so that a new player downloads one file. Open: step 3 (the settings schemas are still copies in the launcher). The rest
is the plan as it was written.

## Why

The launcher in `launcher/` began as Recompia's own launcher. It now hosts Zonith and Crest too, with one rail entry, Home,
pages, art and settings per game (`launcher/src/games.js`). It ships inside Recompia's release, takes Recompia's version
numbers and lives in Recompia's repository. Zonith and Crest players get it only by installing Recompia's launcher.

Once it is a launcher for several games, it should live in its own repository, **Dittobyte/launcher** ("the Dittobyte
launcher"), with its own releases. Each game stays in its own repository and keeps its own small launcher or setup for
players who install that game alone.

## What moves, what stays

| Part | Goes to Dittobyte/launcher | Stays with the game |
|---|---|---|
| Launcher shell: rail, top bar, themes, account, updates of the launcher itself, i18n, gamepad navigation | yes | |
| Recompia pages and Rust modules (setup, shaders, mods, co-op, Link Play, saves, achievements, Steam art) | yes, as the `recompia` game module | `pkp_build.py`, the runtime, the settings table and its generated schema (published as a release asset the launcher reads) |
| Zonith hosting (`zonith*.rs`, `zonith-model.js`, pages) | yes, as the `zonith` game module | TotK-Setup and its headless host interface |
| Crest hosting | yes, as the `crest` game module | Crest-launcher and its headless host interface |
| `release.yml` launcher jobs | moved to the new repository's own workflow | Recompia's release keeps the runtime and game build only |

## Steps

1. **Finish the multi-game split inside this repository first** (the current launcher pass: per-game tabs, settings, art,
   themes, Crest). Every game-specific piece sits behind `games.js` and a per-game module. That way the move is a move and
   not a rewrite.
2. **One game-module interface.** Each game supplies: status (installed, built, current, update), set up, update, play,
   settings description, folders. Recompia's is the existing code. Zonith and Crest use their host interfaces (headless
   setup with JSON-lines progress, a machine-readable settings description, an install marker). The interface lives in
   Rust (a trait over the game id) and in `games.js`.
3. **Settings schemas come from the games.** Recompia's generated `pkp_ini_schema.json` and the other games' settings
   descriptions are read from the installed game (or its release), not compiled into the launcher. The launcher then
   updates on its own schedule.
4. **Create Dittobyte/launcher** with history (`git filter-repo --path launcher/`), its own CI (the current
   `launcher-checks.yml` jobs plus a release job), CODEOWNERS and the same owner rules.
5. **Keep players' data.** The Tauri `identifier` (`org.pkp-recomp.launcher`) decides the app data folder (launcher.json,
   the Zonith folder, themes, profiles). The new launcher keeps it, or copies the folder over once on first start before
   it changes. The rename of the program file follows `release_names.rs` (a starter left under the old name keeps
   shortcuts and Steam entries working).
6. **Hand-over release.** One last Recompia release whose launcher updates itself to the first Dittobyte launcher
   release. From then on Recompia's release carries no launcher, and the Dittobyte launcher finds Recompia's releases as
   it finds Zonith's and Crest's.
7. **Third-party launchers.** Crest's `recomplauncher.json` (for RecompLauncher users) keeps working. It is not the
   Dittobyte launcher's interface.

## Open questions for the owner

- Repository name: `Dittobyte/launcher` or `Dittobyte/Dittobyte-Launcher`.
- Version numbers: start at 1.0.0, or carry on from Recompia's launcher.
- Whether Recompia's own release keeps a launcher-less "portable" package.
