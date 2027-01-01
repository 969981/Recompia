# Run a co-op test from an agent

**The first rule: test with these tools, always.** Whatever needs a test in the game is tested with `playtest.py`, `play_commands.py` or
`coop_run.py`. Only when none of them can do it is it tested in the real game, and then the same task teaches the tools to do it next time.

Use the [command library](commands.md) for syntax, argument ranges and example sequences.

Run these PowerShell examples from the repository root. Pick the smallest test that can answer your question.

| Question | Tool | What you can report |
|---|---|---|
| Does the clock advance, a creature walk, or a supported box quest progress? | `playtest.py` with bots | **Server side only**. An `observed` result still needs calibration. |
| Can a player collect items, choose dialogue or finish a request? | `play_commands.py` with one real client | **Passed without a picture** for the outcomes you checked. |
| Do several real players agree? | [CoopRun scenarios](README.md) | Check each player and the server. |
| Does it look right? | Rendered game | Inspect the actual screen. |

## Try it offline

```powershell
$player = 'tools/coop-test/play_commands.py'
python -B $player --list
python -B $player --plan --area 1 --do settle --do position --do "expect-area 1" --do expect-no-walls
python -B tools/coop-test/playtest.py --plan --players 2
```

The first plan checks the command syntax for a simple arrival test. The second shows how the server groups work. Neither launches the game or verifies gameplay.

## Record one run

Use a free machine with at least 12 GiB of free memory for the client or 8 GiB for bots. Wait for existing games, servers and builds to finish. Set `COOP_TEST_GAME` to the installed game folder and `COOP_TEST_SEED` to a prepared test world folder. Both runners work on temporary copies of the world. Bots also need `pkp_world_bot.exe` (set `COOP_TEST_BOT` if discovery fails).

Choose a **new** file in a private directory. Keep the build, seed and starting area alongside the recording in your notes. Area 0 uses the seed's current area.

```powershell
$case = Join-Path $env:TEMP ("coop-" + [guid]::NewGuid() + ".txt")
python -B $player --area 1 --do settle --interactive --ask-choices --record $case
```

Read stdout one line at a time. When `ready` is true, send one line on stdin and flush. For the arrival test send these lines in order, waiting for each prompt.

```text
position
expect-area 1
expect-no-walls
/quit
```

- If a normal command is `rejected`, wait for the next `ready` before sending the corrected command.
- On `choice_prompt`, send a zero-based option index right away. If the choice is `rejected`, send a corrected index immediately without waiting for another prompt. The game's dialogue timer keeps running.
- For a moving resident, send `follow-npc CHARA` with its local ID. Use `talk CHARA` and check the outcome. Send `follow-npc off` before leaving. This uses setup teleports between commands and while waiting at `ready`. If you see `follow_error`, send `/quit` to finish the failed run.
- For a quest, inspect `quest`, `request`, `nearby` and `bag` first. Use local IDs with `accept`, then `hand-in` or `show-item`. Check the resulting quest state with `expect-quest` and check the bag separately. After hand-in, check an unlisted request with `expect-request REQUEST 0` and verify quest completion separately with `expect-quest QUEST 4` if expected.
- Only a successful run writes the file. It includes the choices made, by index. Review them when menu order changes. Keep useful scripts privately and remove temporary ones after replay.

## Replay unattended

After a successful recording, validate the file. If the plan succeeds, replay twice from a fresh seed each time.

```powershell
python -B $player --area 1 --file $case --plan
if ($LASTEXITCODE -eq 0) { python -B $player --area 1 --file $case --repeat 2 }
```

A plain file replay fails on unexpected dialogue choices. `--repeat` compares selected observations to the first successful run. The same inputs can still produce different results. Inside a script, `repeat 2 position` runs one command twice in the same world.

## Diagnose and report

1. Check the exit code and summary. A rejected plan, busy machine or missing executable means the test did not run. Fix the setup first.
2. For a failed step or `DIFF`, save the first differing command, expected and actual values, build, seed and area privately. Rerun once alone. Stop on alarms or bad exits and investigate before retrying.
3. Separate setup from play. Teleporting proves no walking. `setup-item` supplies items for hand-in. To test collection, use `mark` before collecting, wait for `pickup` or a bag check, then use `gained`. Never force a quest result or edit a save.
4. Report only checked outcomes on clean runs. A sent input alone proves no result. Flag unreachable prerequisites and tool faults separately from game failures. Keep logs, recordings and game data out of public reports.

See [regression cases](regressions.md) for existing checks and [quest runner notes](quests/README.md) for custom scenarios.
