# Co-op tests

## A whole run in one command

`coop_run.py` copies a seed world, starts the real server on the copy and the real co-op client without a picture for each player, runs a scenario, closes everything the way a player and an operator do, keeps the logs and deletes the copy. The seed is only read. It needs a developer build of the two runtime DLLs (`NXRT_TESTTOOLS`, `PKP_RT_DLL`) and an installation with co-op set up. Such a run earns no gate credit.

```powershell
$env:COOP_TEST_GAME = '<game folder>'; $env:COOP_TEST_SEED = '<world folder>'
python tools\coop-test\coop_run.py --runtimes <build folder>
python tools\coop-test\coop_run.py --players 2 --console "status" --scenario my_test.py
```

| Option | What it does |
|---|---|
| `--runtimes` | Puts the build folder's two runtime DLLs into the game folder first when they differ |
| `--players` | 1 by default. The players are ones the seed already knows by name. About 5 GiB of RAM for the server and 4.5 for each player |
| `--scenario` | A Python file with `run(run)`. Without it: every player joins, walks and uses an ability, and the server must see it |
| `--console` | A console command before the scenario; repeat it for more |
| `--area` | The area the world goes to before anybody joins (the numbers of the console's `travel`) |
| `--quick` | Ends the server without its last save. Not for a test of saving or of a clean end |
| `--out`, `--keep` | Where the logs and `result.json` go (`work/coop-run`); keep the copied world |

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
