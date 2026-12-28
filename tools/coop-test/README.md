# Co-op tests

> [Agent quickstart](agent-guide.md) shows how to plan, record, replay and diagnose a test.

See [regressions.md](regressions.md) for the regression case catalog (symptom-to-script mapping, test layers, and rules for adding checks).

Run `python tools/coop-test/regression_coverage.py` from the checkout root to list scripted, partial and missing cases without launching the game. Add `--fixes PATH` to check an issue table for missing entries. These counts describe the scripts available, regardless of whether anyone has run them.

## Quickstart: server-side playtest suite (`playtest.py`)

`playtest.py` runs a one-command, server-side regression suite using `CoopRun` (`players=0, join=False`) and `pkp_world_bot.exe` bots without starting a game client. It copies the seed world into a temporary folder (the seed is never modified), never touches the game installation (`runtimes=None`), and writes outputs only to fresh folders.

```powershell
$env:COOP_TEST_GAME = '<game folder>'
$env:COOP_TEST_SEED = '<world folder>'
# Optional: $env:COOP_TEST_BOT = '<path to pkp_world_bot.exe>'

# Default suite: world + movement in the seed's current area (area 0), then quest 214 in area 2
python tools\coop-test\playtest.py

# Single gate-only type-5 box quest in a specific area (omitting --area uses area 0, the seed's current area)
python tools\coop-test\playtest.py --quest 214 --area 2

# World + movement probes in one area
python tools\coop-test\playtest.py --area 2

# Derive gate-only type-5 box-quest crossing candidates on demand from user-provided census/rows (candidate-only, verified live)
$env:QUEST_CENSUS = '<quest census reader .py or saved output>'
$env:QUEST_ROWS = '<quest rows reader .py or saved CSV>'
python tools\coop-test\playtest.py --crossings
python tools\coop-test\playtest.py --crossings --area 2 --census <census path> --rows <rows path>

# Maximum parallel bots per area wave (1..3 supported by default; the default suite only runs up to 2 at once)
python tools\coop-test\playtest.py --players 2
python tools\coop-test\playtest.py --players 3

# Experimental 4-bot wave (opt-in tested with read-only checks; requires 4 compatible cases or a full trip — default suite never uses 4)
python tools\coop-test\playtest.py --players 4 --experimental-four-players --cases '[{"name":"w1","kind":"world","area":0},{"name":"m1","kind":"movement","area":0},{"name":"w2","kind":"world","area":0},{"name":"m2","kind":"movement","area":0}]'

# Preview the offline server/wave/bot plan without starting a server (no --game or --seed needed)
python tools\coop-test\playtest.py --plan --players 2

# Standalone round-trip travel case (uses --area and --players; advanced options via --cases)
python tools\coop-test\playtest.py --trip --area 2 --players 2

# Save logs, report.txt, and result.json to a fresh subfolder and emit machine JSON only
python tools\coop-test\playtest.py --out work\playtest --json

# Custom case list (inline JSON or path to a JSON file; cannot be combined with --quest, --area, --crossings, or --trip)
python tools\coop-test\playtest.py --cases '[{"name":"world","kind":"world","area":0},{"name":"movement","kind":"movement","area":0},{"name":"quest-214","kind":"quest","area":2,"quest":214,"resources":["quest"]}]'
# Pick one destination area (target) or a positive item number (doll). Omit both for a direct dream trip.
python tools\coop-test\playtest.py --cases '[{"name":"trip","kind":"trip","area":1,"target":2,"leg_timeout_s":180}]'
# Illustrative synthetic IDs only for request cases:
python tools\coop-test\playtest.py --cases '[{"name":"req-example","kind":"request","area":0,"request":1,"open_quests":[10]}]'
```

| Option | What it does |
|---|---|
| `--game`, `--seed`, `--bot` | Installed game folder, seed world folder (copied, never edited), and optional `pkp_world_bot.exe` path (or set `COOP_TEST_GAME`, `COOP_TEST_SEED`, `COOP_TEST_BOT`); not required with `--plan` |
| `--players` | Maximum parallel bots per area wave (`1` by default; `1..3` supported, `4` requires `--experimental-four-players`). Only as many bots as an area's widest wave (or a `trip` case) needs are started, so the default suite never uses four |
| `--experimental-four-players` | Opt in to the experimental 4th visitor slot when `--players 4` runs 4 compatible cases or a full `trip` (tested with read-only checks, stays off for smaller waves and solo retries) |
| `--quest`, `--area` | Run one quest ID (`--quest`) or `world` + `movement` in one area (`--area`). Area `0` means the seed's current area without traveling. With `--crossings`, `--area` filters candidates to that single area instead of `1..5`; with `--trip`, `--area` sets the starting area |
| `--crossings` | Derive gate-only type-5 box-quest crossing **candidates** on demand via `quests.census.load` using `--census`/`--rows` (or `QUEST_CENSUS`/`QUEST_ROWS`), filtering to areas `1..5` (or `--area`), close gate type `5`, and records with empty `('and', [])` conditions (including quests with no records). Mutually exclusive with `--cases`, `--quest`, and `--trip`. Reuses one server start per area, runs quest cases serially (default settle for the first case per area, `2` s for subsequent cases in the same area), keeps all live checks intact, and reports `not reachable` / `failed` / `tool fault` honestly |
| `--trip` | Run a standalone `trip` case using `--area` (default `0`) and `--players`. Mutually exclusive with `--cases`, `--quest`, and `--crossings`; use `--cases` for optional `target`, `doll`, or `leg_timeout_s` |
| `--census`, `--rows` | User-provided quest census reader `.py` (or saved `--map --records` output) and quest rows reader `.py` (or saved CSV) for `--crossings` (falls back to `QUEST_CENSUS` and `QUEST_ROWS`) |
| `--cases` | Non-empty JSON list (or path to one) of case objects; cannot be combined with `--quest`, `--area`, `--crossings`, or `--trip`. Allowed `kind` values are `world`, `movement`, `quest`, `trip` (optional `target`, `doll`, `leg_timeout_s`), and `request` (illustrative synthetic IDs only in examples; unknown kinds are rejected) |
| `--plan` | Print the offline server/wave/bot plan (text or `--json`) and exit without running any tests |
| `--out`, `--json`, `--quick` | Save logs, `report.txt`, and `result.json` to a fresh subfolder; print only JSON to stdout; end servers without a final save |
| `--min-phys-gib`, `--join-timeout`, `--max-seconds` | Preflight free-RAM floor (default `8.0` GiB), bot join timeout (`45` s), and per-server limit (`600` s) |

### Compare two saved runs

Use the same build, seed and case list for both runs. Save one with `--players 1` and another with `--players 2`, each in a fresh output folder. Compare the files offline from the checkout root.

```powershell
python tools/coop-test/compare_playtests.py work/solo/result.json work/shared/result.json
```

The report shows time, throughput and peak server memory. It withholds differences when the cases or timing settings differ, a case was retried or a result is incomplete. Matching results alone cannot prove both runs used the same starting world. A single player can run multiple cases in sequence on one server, so this comparison measures overlap when both runs use one area.

### Prerequisites

- **Game installation & dev runtimes:** An installation with co-op set up (`recompia-server.exe`, `recompia-world.exe`) and developer runtime DLLs built with `NXRT_TESTTOOLS=ON`, `PKP_RT_DLL=ON`, and `PKP_RELEASE=OFF` (install updated DLLs into `--game` via `coop_run.py --runtimes <build folder>` when needed).
- **Existing bot target (`pkp_world_bot`):** Built on request from `game-build/world` (`EXCLUDE_FROM_ALL` in `runtime/games/pkp/CMakeLists.txt`). `playtest.py` and `bot_probe.py` auto-discover `pkp_world_bot.exe` under `game-build\build\coop300\runtime\games\pkp\`, `game-build\build\coop300\`, or `--game` (or use `--bot` / `COOP_TEST_BOT`):

```powershell
cmake -S game-build\world -B game-build\build\coop300 -G Ninja -DPKP_RT_DLL=ON -DNXRT_TESTTOOLS=ON -DPKP_RELEASE=OFF
cmake --build game-build\build\coop300 --target recompia_server_rt recompia_world_rt pkp_world_bot
```

- **Host environment:** Windows or Linux, Python 3, at least 8 GiB of available physical RAM (`--min-phys-gib`), and no other game, server, launcher, or bot process running.

- **Linux:** The same tools with the programs' names there (`recompia-server`, `librecompia_server_rt.so`, ...; `machine_posix.py`). Build the two runtime libraries as the release workflow does, with `-DNXRT_TESTTOOLS=ON` and without `PKP_RELEASE`. Start a run with `systemd-run --user`: there is no Windows job that ends the game's programs with it. `coop_programs.py` still needs Windows.

### Measurements vs. passes and current verification

- **Server side only, uncalibrated evidence:** `playtest.py` and `bot_probe.py` never render a client, earn no gate credit, and never report a pass.
- **Statuses:** Each case reports `observed`, `failed`, `not reachable`, or `tool fault`. `observed` means the server-side measurement completed without log alarms or bad exits — it is **not** a pass. Exit code `0` means every case was `observed` with zero alarms, problems, or bad exits.
- **Verified scope.** The one-command quest 214 test in area 2 detected a real visitor crossing regression. On the same starting world, the quest completed with visitor detection enabled, stayed open after verified entry with that fix removed, and completed again after restoration. This establishes sensitivity for that crossing only. The report retains the conservative `observed` label for successful measurements. Two, three and four bots shared one server in read-only trials. Creatures moved, but the trials did not verify arrival at a destination. Direct dream trips were observed with two, three and four bots (server side only). The server confirmed all arrivals and returns. Client placement and doll inspection are separate checks.
- **Request scope.** Both the bot and a real client accepted an offered request with no default answers. This verifies acceptance only. The bot has no renderer, so it acknowledges selected camera and pose commands and one verified information card. Use the real client scenario below for interactive screens.
- **Follower scope.** A real client invited a resident and walked away. The same resident closed the gap and stayed assigned to that player. This passed without a picture.
- **When a result counts as passed:** Only verified real-client scenarios under `coop_run.py` with concrete assertions, zero alarms, and zero write/logic wall violations are reported as **passed without a picture**; visual/rendering checks still require the real rendered game.

### Shared areas, resource conflicts, and isolated retries

- **Shared areas:** Cases are grouped by `area` (`0` = the seed's current area without traveling), preserving first-seen area and case order so compatible cases share one server startup per area. Each `trip` or `request` case is isolated in its own server group.
- **Waves and resource conflicts:** Within an area, read-only `world` and `movement` cases may run in parallel across up to `--players` bots when their `resources` lists do not overlap. Sharing a resource name serializes only against other cases that name the same resource; unrelated compatible cases can still run alongside either wave. Unknown `kind` values are rejected before any server starts, and any `quest`, `trip`, `request`, or `read_only: false` case runs alone in its own wave (`trip` uses all `--players` bots together).
- **Isolated retry preservation:** If a case reports `failed` inside a shared multi-case area run, `playtest.py` automatically retries that single case alone on a fresh 1-bot server. Both outcomes are preserved: the row keeps its original `status` and attaches the isolated retry under `retry` (and in the report's `Retry` column) so shared-run interference is never hidden.

### Limitations and real-client fallback

- **Limitations:** No rendered client, camera ray, visitor UI/input, or gate credit. `world` reports only clock progression (`pos.daytime`), horizontal NPC displacement, and `quest.list(all=True)` state diffs (never quest destination or completion). `movement` observes native NPC walk telemetry (`bot_walk.py`). `quest` handles only unstarted, gate-only `type=5` box quests with no steps (already-finished quests report `not reachable`), staged natively via `quest.start` (never `quest.state` or save edits). `--crossings` builds a static candidate list only; each candidate still depends on the seed's live state and box-crossing checks.
- **Offline tests:** Run `python -B -m unittest tools/coop-test/test_crossing_batch.py` (and `test_playtest.py`, `test_playtest_cli.py`, `test_playtest_failures.py`, `test_playtest_schedule.py`, `test_playtest_report.py`) to verify candidate discovery, CLI validation, scheduling, and reporting without launching the game.
- **Real-client fallback:** Use `coop_run.py` (below) whenever a regression touches visitor networking, controller input, UI screens, save/rejoin persistence, or write/logic walls. Use the real rendered game (optionally with `companion.py` as player 2) whenever visuals, camera rays/look-at, animations, or rendered UI matter. See [regressions.md](regressions.md) for which layer each case requires.

## Direct single probe (`bot_probe.py`)

For a single server-side probe without suite scheduling or retries, run `bot_probe.py` directly (uses the same env vars, prerequisites, preflight guards, and server-side-only scope as `playtest.py`):

```powershell
python tools\coop-test\bot_probe.py                              # default world probe in area 0
python tools\coop-test\bot_probe.py --movement --area 0          # native NPC walk telemetry (default 45 s)
python tools\coop-test\bot_probe.py --quest 214 --area 2         # gate-only type-5 box-quest crossing
```

Useful flags: `--bot`, `--area`, `--quest`, `--movement` (`--movement-seconds`), `--out` (fresh subfolder; never overwrites), `--json`, and `--quick`.

## Real-client runs without a picture (`coop_run.py`)

`coop_run.py` copies a seed world, starts the real server on the copy and the real co-op client without a picture for each player, runs a scenario, closes everything the way a player and an operator do, keeps the logs and deletes the copy. The seed is only read. It needs a developer build of the two runtime DLLs (`NXRT_TESTTOOLS`, `PKP_RT_DLL`) and an installation with co-op set up. Such a run earns no gate credit.

```powershell
$env:COOP_TEST_GAME = '<game folder>'; $env:COOP_TEST_SEED = '<world folder>'
python tools\coop-test\coop_run.py --runtimes <build folder>
python tools\coop-test\coop_run.py --players 2 --console "status" --scenario my_test.py
python tools\coop-test\coop_run.py --scenario tools\coop-test\scenarios\follower_walk.py
# Updated developer runtimes (--runtimes) are required for meal_move live-held item checks and quest.why move-learned observations.
python tools\coop-test\coop_run.py --runtimes <build folder> --scenario tools\coop-test\scenarios\meal_move.py
# Use one request object with your own IDs to exercise real controller input.
$env:COOP_TEST_REQUEST = '{"kind":"request","area":1,"request":1,"open_quests":[10]}'
python tools\coop-test\coop_run.py --scenario tools\coop-test\scenarios\request_talk.py
```

| Option | What it does |
|---|---|
| `--runtimes` | Puts the build folder's two runtime DLLs into the game folder first when they differ |
| `--players` | 1 by default. The players are ones the seed already knows by name. About 5 GiB of RAM for the server and 4.5 for each player |
| `--scenario` | A Python file with `run(run)`. Without it: every player joins, walks and uses an ability, and the server must see it |
| `--console` | A console command before the scenario; repeat it for more |
| `--area` | The area the world goes to before anybody joins (the numbers of the console's `travel`) |
| `--quick` | Ends the server without its last save. Not for a test of saving or of a clean end |
| `--out`, `--keep` | Where logs and `result.json` go (default `work/coop-run`): uses the folder when absent or empty, or a fresh `run-*` subfolder when non-empty (never overwrites existing files); `--keep` keeps the copied world |

The exit code is 0 only when the scenario passed, every program ended with 0 and the logs have no alarm line. Starting takes most of a run, so put many checks into one scenario:

```python
def run(run):
    run.server.console("give 1 1 5")                     # any console command; returns its answer
    me = run.players[0]                                  # a Companion (below): call, press, status, ...
    me.press("A")
    line = run.server.wait_log(r"talk .* slot=1", 10)    # the first matching line of the server's log, or a Failure
    return {"saw": line}                                 # goes into result.json
```

Bringing the world to a situation, with `run.server.call(method, ...)`. The server does it with the game's own functions:

| Call | What it does |
|---|---|
| `quest.list`, `all=True` | The quests that wait to start, for their time, or to end; with `all` the state of every quest past its first (2 timed, 3 open, 4 done) |
| `quest.get`, `quest=15` | One quest: state, met, and the list it waits in |
| `quest.met`, `quest=15` | Its condition holds. The game moves it on within a moment, with effects and follow-ups |
| `quest.start`, `quest=26, state=3` | Opens a quest that no list has (2: as a timed one) |
| `quest.state`, `quest=29, state=4` | Writes the record alone: no effects, and the lists keep what they had |
| `save.read`, `offset=0, count=16` | Bytes of the live save, as hex |
| `tp`, `slot=1, x=, y=, z=` | Moves a player |
| `bag.give`, `slot=1, item=, count=` | Puts an item in a player's bag |
| `time.freeze`, `hour=6.5`; `weather`, `id=1` | Time of day; weather |
| `story.about`, `slot=1` | The story's next scene, item or warp is this player's. Call it, then `quest.start` |
| `story.scene`, `slot=1, scene=`; `story.event`, `slot=1, event=, callback=` | Queues a scene, or an event with the callback number the game's own call passes. Refused while a talk runs |
| `story.point`, `group=, point=` | The cell of a point a record names |
| `buried.list`; `buried.put`, `x=, y=, z=, relic=True` | The buried finds of the area; puts one into a natural block. Digging it out is the player's part, and one Rock Smash hit loosens a relic. `abilities set 15` when `open` is false |
| `recipe.learn`, `slot=1, recipe=` | The world learns a recipe |
| `dream.start`, `seed=1, theme=0` | Everybody travels to a Dream Island. The talk and the vote before it are left out |

`quest.list`, `quest.get`, `save.read` and `buried.list` also work on a player (`run.players[0].call`): compare `state` and `met` to see what a player was not told (give a change two seconds to arrive; a player's lists are not kept up). A player's slot is `status()["member"]`; slot 0 is the server's own body. Areas, abilities and the calendar are console commands: `travel`, `abilities`, `clock` (`help` lists all).

On a player with a picture, `camera.get` says where the camera stands and looks, and `camera.set` (`yaw`, `pitch`, `dist`) turns it. A player without a picture sends no camera ray, so what the story asks about looking needs a picture.

## Scripted player commands (`play_commands.py`)

`play_commands.py` runs an allowlist of **66** typed commands against fresh 1-player `CoopRun` sessions without a picture (results report `passed without a picture` and earn no gate credit; no arbitrary code is executed).

- **CLI modes & composition:**
  - `--file PATH` and `--do CMD` are repeatable and run in exact CLI order. Lines ignore `#` comments, strip an optional leading `/`, and support `repeat N CMD [ARGS...]` (`1..100`, no nesting, `1000` expanded steps max per session).
  - `--list`: print all 66 allowlisted commands and allowed argument ranges (`BUTTON` for `press` arg 1) and exit without launching.
  - `--plan`: validate and print expanded steps without launching (`--game` and `--seed` not required).
  - `--repeat N` (`1..100`, default `1`): run `N` fresh seed copies; the first passing run becomes the baseline and later passing runs compare normalized per-step observations against it, failing with a `DIFF` summary on mismatch.
  - `--interactive`: after any preset `--file`/`--do` steps, emit `{"ready": true, "step": N}` and read one command per line from stdin until `/quit` or EOF (`{"rejected": ...}` on invalid input). Requires a single live run (incompatible with `--plan` or `--repeat != 1`).
  - `--ask-choices`: opt in to prompting on stdout/stdin whenever a dialogue (`talk`, `accept`, `hand-in`, `hand-in-all`, `show-item`) hits an unqueued choice with the client prompt ready. Emits flushed JSON (`{"choice_prompt": true, ..., "options": [{"index": 0, "label": ...}, ...]}`) from `parsed_choices`, accepts a 0-based index or `/choice N` on stdin (rejecting invalid/out-of-range replies and failing on EOF instead of silently picking option `0`), and runs the same controller selection, server confirmation, and `--record` replay capture. Queued `choice` commands still run first without prompting. Reads synchronously on the main thread — the game's own talk/choice timeout still applies while waiting for input. Requires a single live run (incompatible with `--plan` or `--repeat != 1`).
  - `--record PATH`: write executed commands from a successful single live run to a **new** file `PATH` (refuses if `PATH` exists; incompatible with `--plan` or `--repeat != 1`). For dialogue commands (`talk`, `accept`, `hand-in`, `hand-in-all`, `show-item`), records explicit `choice INDEX` lines for every actual choice made (including implicit `0` picks) so replay validates matching choices and rejects unused choices.
  - `--area` (`0..5`, default `0`), `--game` (`COOP_TEST_GAME`), `--seed` (`COOP_TEST_SEED`).

- **Units, facing, movement, and button names:**
  - **World units vs. cells:** `at`, `move-to`, `move-npc`, `nearby`, and `expect-near` take **world units** (`X Y Z` in `-102400..102400`, radius/tolerance in `0..10000` or `1..10000`; a cell is 100 world units, with `x` and `z` starting at `-102400`). `stand`, `block`, `expect-block`, `break-at`, and `scan` take **cell** coordinates (`X 0..4095`, `Y 0..511`, `Z 0..4095`, `break-at` `Z 1..4095`, `scan` radius `1..4`).
  - **Facing `+Z` (`+z` ahead):** `stand` (and `move-npc ... 0`) faces `+Z`. `clear`, `stage`, `break`, and `expect-ahead` always target the `+Z` cell `(cx, cy, cz + 1)`; `break-at X Y Z ...` stands at `(X, Y, Z - 1)` facing `+Z`.
  - **Setup vs. NPC movement & direct walk:** `talk`, `accept`, `hand-in`, `hand-in-all`, and `show-item` keep the intended live actor selected. Otherwise they bring the resident with `tpnpc` and wait for the correct target before controller input. When the client sees the resident elsewhere, run `approach-npc CHARA` first. `move-npc` **leaves the NPC alone** and moves only the player (`WALK=0` teleports the player behind the NPC along `-Z` facing `+Z`; `WALK=1` walks toward the NPC's live coordinates). Walk mode (`WALK=1` on `move-to` and `move-npc`) walks straight by left stick with **no obstacle avoidance** (open ground only), where `SPEED` (`1..100`) scales stick push magnitude.
  - **Fixed axes vs. speed:** `stick LX LY FRAMES` holds fixed raw left-stick axes (`-32767..32767`) for `FRAMES` (`1..600`), not a speed percentage or world heading.
  - **Button names:** `press BUTTON FRAMES` accepts a case-insensitive button name (`A`, `B`, `X`, `Y`, `L`, `R`, `ZL`, `ZR`, `PLUS`, `MINUS`, `UP`, `DOWN`, `LEFT`, `RIGHT`, `LS`, `RS`) or its index `0..15`, held for `FRAMES` (`1..600`).

- **Inputs vs. proof and verification scope:**
  - Raw controller/UI commands (`press`, `stick`, `choose`, `use`, `open-bag`, `close-bag`, `open-box`, `close`, `take`, `put`, `select-item`, `settle`) only deliver client input; pair them with observation/assertion commands (`expect-*`, `at`, `mark`/`gained`) to prove server or client outcomes.
  - Native setup commands (`stand`, `stage`, `setup-item`, `quest-start`, `travel`, `approach-npc`, `move-to`/`move-npc` with `WALK=0`, `break-at` positioning, and NPC bringing inside `talk`/`accept`/`hand-in`/`hand-in-all`/`show-item`) prepare state natively (never `quest.state`) and are not gameplay proof on their own. `setup-item` uses native server `bag.give` with exact delta verification, marks its evidence `setup_only: true`, advances active `mark` baselines so setup grants are never counted as gameplay gains, and adds a setup-only note to the run summary.
  - A normal `--file` replay stops on an unexpected choice. Use `--ask-choices` to guide a new conversation and `--record` to save the verified picks. A recording stores option indices, so review it when the game's menu order changes.
  - A single-player `hand-in` with supplied items passed without a picture. This tests the exchange and quest completion. Growing or gathering the items requires separate evidence.

### Command reference (66 commands)

**Setup & positioning (7)**

| Command | Args / bounds | What it does |
|---|---|---|
| `stand X Y Z` | `0..4095`, `0..511`, `0..4095` (cells) | Setup (`tp`, facing `+Z`): place player in cell `(X, Y, Z)` and confirm |
| `stage BLOCK` | `1..65535` | Setup (`setblock`): place `BLOCK` in empty `+Z` cell ahead `(cx, cy, cz + 1)` and wait for settle |
| `setup-item ITEM COUNT` | `1..65535`, `1..99` | Supply items for setup through `bag.give`. Verify the exact gain and exclude it from existing collection checks. |
| `quest-start QUEST` | `1..65535` | Open a quest for setup. An active quest stays open. A completed quest stops the script. |
| `travel AREA` | `1..5` | Setup (server `travel`): move world to `AREA` and wait until server and client are placed |
| `move-to SPEED X Y Z RADIUS WALK` | `1..100`, `-102400..102400` ×3, `1..10000` (world), `0\|1` | Move player within `RADIUS` of `(X, Y, Z)`: `WALK=0` setup `tp` (`SPEED` unused); `WALK=1` direct stick walk (`SPEED` caps push) |
| `approach-npc CHARA` | `1..65535` | Setup only. Teleport the player facing the resident 85 world units away, trying up to four sides (+Z, -Z, +X, -X) at fresh client positions. Requires matching client and server actor IDs and client selection of that actor. Sends no input and never moves the NPC. |
| `move-npc SPEED CHARA RADIUS WALK` | `1..100`, `1..65535`, `1..10000` (world), `0\|1` | Move **only the player** within `RADIUS` of live `CHARA` (leaves NPC alone); `WALK=0` `tp` at `z - min(100, RADIUS/2)` facing `+Z`, `WALK=1` direct stick walk |

**Raw controller, ability & UI inputs (13 — inputs only; pair with checks for proof)**

| Command | Args / bounds | What it does |
|---|---|---|
| `settle` | — | Press through open talks/cards until clear world gameplay |
| `choice INDEX` | `0..255` | Queue an explicit 0-based dialogue choice for the next `talk`, `accept`, `hand-in`, `hand-in-all`, or `show-item`; replay validates matching server picks and rejects unused choices |
| `press BUTTON FRAMES` | button name or `0..15`, `1..600` | Hold one controller button for `FRAMES` |
| `stick LX LY FRAMES` | `-32767..32767` ×2, `1..600` | Hold fixed raw left-stick axes `(LX, LY)` for `FRAMES`; reports before/after position |
| `choose ABILITY` | `0..1000` | Cycle wheel to select `ABILITY` via controller input |
| `use ABILITY FRAMES` | `0..1000`, `1..600` | Select `ABILITY`, then hold `ZR` for `FRAMES` |
| `open-bag`, `close-bag` | — | Open or close the bag screen via controller input |
| `open-box`, `close` | — | Open a reachable storage box; close any open screen back to world |
| `take SLOT`, `put SLOT` | `0..19` (box), `0..29` (bag) | Move a stack from open box `SLOT` to bag, or from bag `SLOT` to open box |
| `select-item ITEM` | `1..65535` | Move bag cursor to `ITEM` via controller input |

**Gameplay actions with server verification (10)**

| Command | Args / bounds | What it does |
|---|---|---|
| `clear ABILITY` | `0..1000` | If `+Z` cell ahead `(cx, cy, cz + 1)` is non-empty, select `ABILITY` and strike (`ZR`) up to 3 times until empty |
| `break BLOCK ABILITY MAX_HITS` | `1..65535`, `0..1000`, `1..50` | Check `+Z` cell ahead holds `BLOCK`, select `ABILITY`, and strike up to `MAX_HITS` times until broken |
| `break-at X Y Z BLOCK ABILITY MAX_HITS` | `0..4095`, `0..511`, `1..4095` (cells), `1..65535`, `0..1000`, `1..50` | Setup (`stand X Y Z-1`, facing `+Z`), then `break BLOCK ABILITY MAX_HITS` on `(X, Y, Z)` |
| `pickup ITEM COUNT` | `1..65535`, `1..999` | Hold `Y` (`100` frames) and assert server bag gains exactly `COUNT` of `ITEM` |
| `eat ITEM` | `1..65535` | Eat `ITEM` via native client input and assert server bag count decreases |
| `talk CHARA` | `1..65535` | Setup + play: targets `CHARA`, drives dialogue and queued `choice` picks via controller input, verifies clean server talk (`>0` answers, `0` defaults) and matching choices |
| `accept REQUEST` | `1..65535` | Setup + play: targets the bound resident, drives dialogue and queued `choice` picks via controller input, verifies unique request `2 -> 3` cleanly (`0` defaults) and matching choices |
| `hand-in REQUEST CHARA ITEM COUNT` | `1..65535` ×3, `1..999` | Wait for state `4`, target the NPC, talk, verify `4 -> 5` and check that the bag lost exactly `COUNT` items. |
| `hand-in-all REQUEST CHARA ITEM` | `1..65535` ×3 | Setup + play *(full end-to-end unverified)*: runs `hand-in` requiring the entire current bag count of `ITEM` to be consumed |
| `show-item REQUEST CHARA ITEM` | `1..65535` ×3 | Setup + play *(full end-to-end unverified)*: waits for state `4`, checks `>= 1` of `ITEM` before, runs `talk CHARA` (preserves `choice` replay), verifies `4 -> 5` (unlisted) and `ITEM` count unchanged after |

**Read-only observations (19)**

| Command | Args / bounds | What it reads |
|---|---|---|
| `position`, `area` | — | Server player coordinates/cell; server and client area, `stage_up`, and `placed` flags |
| `scan RADIUS`, `block X Y Z` | `1..4` (cells); `0..4095`, `0..511`, `0..4095` (cells) | Non-empty server blocks within `RADIUS` cells; server block ID at `(X, Y, Z)` |
| `bag ITEM`, `find-item ITEM`, `pp` | `1..65535`; `1..65535`; — | Server bag count for `ITEM`; server bag total and matching stacks; server player PP |
| `nearby RADIUS`, `npc-location CHARA` | `1..10000` (world); `1..65535` | Live server NPCs within `RADIUS` world units; nearest live `CHARA` coordinates, cell, and distance |
| `quest QUEST`, `quest-why QUEST`, `request REQUEST` | `1..65535` | Server quest record (`state`, `list`, `met`); quest steps and gates (`quest.why`); unique request listing |
| `ability`, `screen` | — | Client selected ability ID; client `ui.screen` kind, `world`, and lock/fade flags |
| `target`, `pad`, `bag-list`, `box`, `dialog` | — | Raw client bridge reads: `target`, `pad.state`, `bag`, `box`, `talk.text` |

**Assertions & checks (16 — bounded poll up to 10 s; `expect-area` 30 s; `expect-no-walls` immediate)**

| Command | Args / bounds | What it checks |
|---|---|---|
| `at X Y Z TOLERANCE` | `-102400..102400` ×3, `0..10000` (world) | Server position is within `TOLERANCE` world units of `(X, Y, Z)` |
| `mark ITEM`, `gained ITEM EXPECTED` | `1..65535`; `1..65535`, `0..999` | Record server bag baseline for `ITEM` (must precede `gained`); assert exact delta `EXPECTED` since `mark` |
| `expect-bag ITEM COUNT`, `expect-bag-at-least ITEM MIN` | `1..65535`, `0..999` | Server bag count for `ITEM` equals `COUNT`, or is `>= MIN` |
| `expect-block X Y Z BLOCK`, `expect-ahead BLOCK` | `0..4095`, `0..511`, `0..4095` (cells), `0..65535`; `0..65535` | Server cell `(X, Y, Z)` or `+Z` cell ahead `(cx, cy, cz + 1)` holds `BLOCK` (`0` = air) |
| `expect-ability ABILITY` | `0..1000` | Client selected ability equals `ABILITY` |
| `expect-near CHARA RADIUS` | `1..65535`, `0..10000` (world) | Nearest live `CHARA` is within `RADIUS` world units of player |
| `expect-area AREA` | `0..5` | Server and client agree on `AREA` with `stage_up` and `placed` |
| `expect-quest QUEST STATE`, `expect-quest-met QUEST` | `1..65535`, `0..4`; `1..65535` | Server quest reaches `STATE`, or reports `met=true` |
| `expect-request REQUEST STATE` | `1..65535`, `0..10` | Server unique request reaches `STATE` (`0` = unlisted) |
| `expect-world-screen`, `expect-no-talk`, `expect-no-walls` | — | Client on clear world screen; zero active server talks; zero client write/logic wall violations |

- **Example (illustrative synthetic coordinates and IDs):**

```powershell
# List all 66 commands and bounds, or preview expanded steps without launching:
python tools\coop-test\play_commands.py --list
python tools\coop-test\play_commands.py --plan `
  --do "settle" `
  --file prep.txt `
  --do "mark 1" `
  --do "repeat 2 press A 6" `
  --do "stick 0 32767 30" `
  --do "gained 1 2" `
  --do "expect-no-walls"

# Run 3 fresh copies of the seed world and compare observations against the first passing run:
python tools\coop-test\play_commands.py --repeat 3 --area 0 --file prep.txt --file cycle.txt

# Interactive session that records a successful run to a new script file:
python tools\coop-test\play_commands.py --area 0 --interactive --record work\recorded.txt
```

Compared to `playtest.py` (server-side bots only) and `coop_run.py --scenario` (custom Python scenarios), `play_commands.py` drives one real client without a picture through a fixed, non-code command allowlist.

## Quest journal verdicts (`quests/report.py`)

`quests/report.py` classifies a saved quest journal (`results.json`) offline without starting a game:

```powershell
# Run from the checkout root. Use the same output folder as the quest run.
$folder = if ($env:QUEST_OUT) { $env:QUEST_OUT } else { 'work\quest-run' }
$results = Join-Path $folder 'results.json'
python tools\coop-test\quests\report.py verdict $results

# Scope to specific quest IDs/ranges and emit machine-readable JSON
python tools\coop-test\quests\report.py verdict $results --ids '15,75,330-340' --json

# Compare only if a previous journal exists
python tools\coop-test\quests\report.py table $results --ids '15,75'
$previous = Join-Path $folder 'previous.json'
if (Test-Path -LiteralPath $previous) {
    python tools\coop-test\quests\report.py compare $previous $results --ids '15,75'
}
```

- **Statuses (worst wins: `failed` > `tool_fault` > `unreachable` > `observed`):**
  - `failed`: log alarms, crashes, stuck quests, or state updates the player was not told (`untold`).
  - `tool_fault`: malformed or incomplete journal fields, runner errors, or missing per-record action proof.
  - `unreachable`: quest or record did not run, was blocked/skipped, or completed without a qualifying player action.
  - `observed`: finished with zero alarms, zero untold updates, and at least one verified player action (`walk`, `press`, `eat`, `talk`, `follow`).
- **Fresh vs. resumed results:** `--ids` scopes the verdict to the requested quests and ignores other rows in the journal (`ignored_journal`). During a run, if every requested quest was already in the journal (`0` played in the current invocation), the summary reports `unreachable` rather than green; set `QUEST_FRESH=1` to re-run them fresh.
- **Per-record evidence and no false credit:** Per-record checks require matching `completed_acts` with a player action op for that record. Finishing via staging/setup ops alone — including a final setup item grant (`give`) with no player action — gets no credit (`unreachable`, flagged as limited bag-condition evidence only). Legacy journal rows missing `completed_acts` fail closed (`tool_fault`) rather than receiving credit.
- **Evidence.** An `observed` journal entry records a measured outcome without a picture. A regression check must catch the original fault before the team can rely on it. Visual checks require a rendered client.
- **Rebuild note for live checks:** Walking telemetry and live-held checks for meals and dolls require rebuilding the test-enabled server and client runtime DLLs (`NXRT_TESTTOOLS=ON`, `PKP_RT_DLL=ON`, `PKP_RELEASE=OFF`) and installing them into the game folder (`coop_run.py --runtimes <build folder>`).

## Edits of the game's code

`coop_programs.py` brings the checkout's edit scripts (`recomp/games/pkp/server_*.py`, `client_*.py`, `visitor_*.py`, and their list in `pkp_coop.py`) into the installation and builds its two co-op programs with the installation's own builder. When an edit calls a new function of the runtime, add its name to `game-build/src/recompia_*_rt.exports`, build the DLLs and give their folder with `--runtimes`. A changed hook list (`main.sites`) changes `pkp.exe` too and takes a whole set up.

```powershell
python tools\coop-test\coop_programs.py --runtimes <build folder>   # uses COOP_TEST_GAME
python tools\coop-test\coop_programs.py --drop-lift   # gives back the space of the lifted sources it keeps
```

## Second player for co-op tests

`companion.py` starts the real co-op client without a picture and plays it through the test bridge, with controller input only. The server and player 1 see an ordinary player. Two rendered games do not fit in memory; one of them and this do (about 4.7 GiB). Windows, Python 3 and a developer build (`NXRT_TESTTOOLS`) only. Player 1 is always on screen, and a run with the companion earns no gate credit.

Start the server and player 1 from the launcher, then:

```powershell
python tools\coop-test\companion.py start --game <game folder> --identity <co-op client save folder> --name Tester2
python tools\coop-test\companion.py goto player1
python tools\coop-test\companion.py ability 4 --ms 1500
python tools\coop-test\companion.py leave
```

`--game` and `--identity` are for the first start. The companion keeps its own copy of the player, settings and logs in `%LOCALAPPDATA%\recompia-coop-companion` (`--home` for another one). A later `start` joins again as the same player.

Each command prints one JSON line. On a failure `ok` is false, `error` says what it waited for, and the exit code is 1.

| Command | What it does |
|---|---|
| `start` | Start, and wait until it stands at its place in the world. Refused below 8.8 GiB of free commit |
| `status`, `bag`, `target`, `box`, `violations` | Position, bag, what A would act on, the open box, write guard reports |
| `goto player1`, `goto X Z` | Walk there by stick in a straight line. Open ground only |
| `press A`, `press ZR:2000`, `press A+R` | Tap or hold (milliseconds) |
| `stick X Y --ms 800` | Push the left stick, -1 to 1 |
| `ability N --ms 1500` | Choose ability number N and use it. `--ms 0` only chooses it |
| `bag-open`, `bag-close`, `close` | The bag; every open screen |
| `open-box`, `take SLOT`, `put SLOT` | Open the box in reach; move a stack from the box (slots 0 to 19) to the bag, or from the bag (0 to 29) to the box |
| `leave` | Close the game as a closed window does, with the goodbye |
| `kill` | End it without a goodbye, like a crash |
| `tp X Y Z` | Setup only: the server moves it. Say so in the report |
| `call METHOD key=value` | Any other bridge call |

`press`, `stick` and `ability` take `--at SECONDS` (clock time) to act in the same moment as player 1.

`tp` and reading the server's own state need the server's bridge: set `NXRT_TEST_BRIDGE_PORT=47651` in the shell that starts the launcher.

**Not the same as a player with a picture:** it sends no camera ray, and it cannot show what a player would see. Judge pictures on player 1's screen.
