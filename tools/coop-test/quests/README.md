# Quest runner

Plays the logic of quests on the real co-op server with one joined player and reports which ones cannot go on. Runs as a
scenario of `coop_run.py` (developer builds only). It earns no gate credit: there is no picture.

```powershell
$env:QUEST_CENSUS = '<quest reader .py, or its saved output>'   # reads your own game dump; not part of this repository
$env:QUEST_IDS = '15,75,330-340'                                 # or all
python tools\coop-test\coop_run.py --quick --scenario tools\coop-test\quests\scenario.py
python -m unittest discover -s tools\coop-test\quests -t tools\coop-test   # without a game
```

| Variable | Meaning |
|---|---|
| `QUEST_CENSUS` | Needed. Condition widths, records and commands of every quest (`--map --records`) |
| `QUEST_IDS` | `all` (default), numbers and ranges |
| `QUEST_OUT` | Results folder (`work/quest-run`): `results.json`, `table.txt`, `journal.jsonl` |
| `QUEST_FRESH=1` | Starts over; the last results become `previous.json` and the run ends with what changed |
| `QUEST_BUDGET` | Seconds of quests per start (1650): none starts that could not finish inside it. Run again to go on |
| `QUEST_AREA` | Only the quests of one area (the row's area byte; needs `QUEST_ROWS`) |
| `QUEST_SECONDS`, `QUEST_STEP_SECONDS` | Most per quest (300); without movement after an act (25; 8 when nothing could be done) |
| `QUEST_TABLES` | Own JSON: `meals` {move: item}, `spots` {object kind: [x,y,z,yaw]}, `mirror` [{name,offset,count}] |
| `QUEST_CASES`, `QUEST_CASE` | Own JSON of named checks (`cases.py`) instead of the quests; one by name |
| `QUEST_REQUESTS` | JSON of your own: request number -> `{"kind", "charas", "item", "count"}`. Without it no request is driven |
| `QUEST_ROWS` | CSV of the quest rows: their conditions and area (`report.py coverage`, `QUEST_AREA`) |

Verdicts: `finished`, `stuck` (a player did what was asked and the game did not take it), `no driver`, `staging failed`,
`waits for a timer`, `already done`, `crashed the run`. A condition without a driver is never passed and the save is never written to get on.
`quest.start` skips a quest's start condition, so what a quest expects to exist may be missing.

A port for the single-player developer build needs the methods of `port.py`. Missing there today: the `quest.why` trace and the
`player` call (server only) and the console commands `tpnpc` and `endtalk`.
