# Plan: Quick start, play while the rest of the shaders translate

Draft. Nothing here is built yet. This file is the plan; it is removed when the work lands.

## Goal

Today Set up translates every shader before the first Play, which takes one to two hours on many PCs. Some players would rather start
sooner. Quick start lets them choose: translate a first set of shaders (minutes), play, and let the rest translate in the background while
they play.

- **Full setup stays the default.** It is the smoothest way to play and nothing changes for players who keep it.
- **Quick start is opt-in**, at the start of Set up and in the launcher's settings. The player is told plainly what it costs: short hitches
  the first time a new place or effect appears, until the background translation is done.

## What exists already

- The runtime can already use shaders translated while the game runs ("live shaders": `program_retry_missing` in
  `runtime/src/gfx/nvn/api_cmd_state.cpp`), and logs a missing shader once per hash (`api_program.cpp`).
- The warm-up run collects the run-time blocks the opening asks for (`launcher/src-tauri/src/shaders.rs`, about 3 to 25 s after start).
- The shader preload pack (#34) and its reflection catalogue already name a set of shaders the game needs early.
- Native translation already adapts to the PC's resources (#617).

## The design

1. **A first set, in order of need.** The shaders the game asks for first: the preload pack, the warm-up run's blocks, the title screen,
   the first areas. Translated before Play, like today, but only these (target: under 10 minutes on a typical PC).
2. **Background translation while playing.** The launcher keeps translating the rest at low priority while the game runs (fewer threads,
   below-normal priority, paused when the game's frame time suffers), and between sessions. It writes them where the game picks up
   shaders translated during play (see the packed-shaders plan, #1175: the loose overlay, folded into the archive later).
3. **A missing shader during play.** The game asks the translator for it at once, ahead of the background queue, and uses it as soon as it
   is ready. The first version accepts the short hitch this causes; an option to skip the draw until it is ready (a brief pop-in instead of
   a hitch) is a later step if testers prefer it.
4. **Progress the player can see.** The launcher shows "Shaders: 34% ready, the rest translates while you play" and the remaining time;
   when it reaches 100 % the cache is the same as a full setup's.
5. **Logs** (PROJECT.md 6.8): every shader translated on demand during play, how long the game waited for it, and the background queue's
   progress, so testers' logs show how much Quick start costs.

## Rules it keeps

- PROJECT.md 6.5: no cache is rebuilt; a finished cache is identical to one from a full setup. Prepare key, `TRANSLATOR_REV` and
  `spirv_salt` unchanged.
- PROJECT.md 6.6: players who keep full setup keep exactly the code path they have today.
- The player's own setting wins: Quick start is never switched on for them.

## Steps

- [ ] 1. Measure, on a PC and the Steam Deck: how many shaders the first set needs and how long it takes; how often a fresh Quick start
      install hitches in the first hour.
- [ ] 2. Translator: a priority queue (on-demand first, then the first set, then the rest) and a background mode with low priority.
- [ ] 3. Runtime: send a missing shader to the translator right away, and pick it up as soon as it is written.
- [ ] 4. Launcher: the Quick start choice in Set up and settings, the background job while the game runs and between sessions, and the
      progress line. Texts in every language.
- [ ] 5. Optional: skip a draw until its shader is ready, behind a setting, if testers prefer pop-in to hitches.
- [ ] 6. CHANGELOG line; this file removed.

## Open questions

- Which first set gives the fewest hitches for the time it costs: preload pack only, or also the first story areas?
- Does background translation during play cost the Steam Deck frames? If it does, translate only between sessions there.
- Should the launcher stay open (in the tray) while the game runs, to keep translating?
