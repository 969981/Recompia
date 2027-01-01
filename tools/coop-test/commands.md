# Scripted player command library

Use these 67 commands with [play_commands.py](play_commands.py). For setup, recording and replay, start with the [agent quickstart](agent-guide.md). See [runner options](README.md#scripted-player-commands-play_commandspy) for flags.

[Move](#move-and-travel) · [NPCs](#find-and-follow-residents) · [Quests](#quests-and-dialogue) · [Abilities](#abilities-and-blocks) · [Inventory](#inventory-and-collection) · [Controller](#controller-and-screens) · [Examples](#recipes)

Use one command per line. Replace uppercase arguments with integers unless a name is allowed. Ranges include both ends. Get resident, quest, request, item and ability IDs from the world or private case notes. They are different kinds of IDs. Use `#` for comments and `repeat 3 position` to repeat one instruction in the same world. Repeats allow 1–100 copies without nesting, up to 1,000 expanded steps.

Run from the repository root. Both examples below work offline. A plan validates syntax only.

```powershell
python -B tools/coop-test/play_commands.py --list
python -B tools/coop-test/play_commands.py --plan --do settle --do position --do expect-no-walls
```

Setup commands prepare a situation through the game. Check the outcome after each important action. For example, verify collection through an increase in the server bag count. A button press alone proves only that input was sent.

## Move and travel

One cell spans 100 world units. Cell X and Z start at world coordinate -102400. Use `position` to read both systems. With `WALK=0`, setup teleports the player and ignores speed. With `WALK=1`, speed caps the stick push on a direct walk across open ground. There is no obstacle avoidance.

| Command | Arguments in order | Effect or check |
|---|---|---|
| `position` | — | Read the server position in world units and cells. |
| `area` | — | Read the area, stage and placement flags on both sides. |
| `travel AREA` | `1..5` | Travel to the area and wait for the server and client to finish placement. |
| `stand X Y Z` | `0..4095`, `0..511`, `0..4095` | Teleport the player to the cell facing +Z and confirm arrival. |
| `move-to SPEED X Y Z RADIUS WALK` | `1..100`, `-102400..102400`, `-102400..102400`, `-102400..102400`, `1..10000`, `0..1` | Move within RADIUS world units of the destination. |
| `at X Y Z TOLERANCE` | `-102400..102400`, `-102400..102400`, `-102400..102400`, `0..10000` | Server position is within `TOLERANCE` world units of `(X, Y, Z)` |
| `expect-area AREA` | `0..5` | Server and client agree on `AREA` with `stage_up` and `placed` |

## Find and follow residents

`CHARA` is the resident ID. Each movement command here moves the player only. Use `approach-npc` once to start a conversation or `follow-npc` to keep the same actor selected. Both use setup teleports.

| Command | Arguments in order | Effect or check |
|---|---|---|
| `nearby RADIUS` | `1..10000` | List server residents within the given world radius. |
| `npc-location CHARA` | `1..65535` | Read the nearest matching resident’s server position, cell and distance. |
| `move-npc SPEED CHARA RADIUS WALK` | `1..100`, `1..65535`, `1..10000`, `0..1` | Move within RADIUS world units of the live resident. Teleport mode faces +Z. |
| `approach-npc CHARA` | `1..65535` | Try up to four sides at 85 world units from the client position. Verify actor identity and selection. |
| `follow-npc CHARA` | `1..65535` or `off` | Pin a resident and reposition the player when selection is lost. Use `follow-npc off` to stop. |
| `expect-near CHARA RADIUS` | `1..65535`, `0..10000` | Nearest live `CHARA` is within `RADIUS` world units of player |
| `target` | — | Inspect the client target, including the selected actor ID. |

Follow checks selection before subsequent actions and every half second while waiting at the interactive prompt. It pauses during commands, conversations and choice input. It skips movement while the controller is busy or a screen is open. A new `follow-npc CHARA` switches targets. Send **`follow-npc off`** before leaving, travelling or interacting with another resident. The run ending also stops follow. If the runner emits `follow_error`, send `/quit` or EOF to finish the failed run. Recordings save the toggles and omit idle time and individual corrections.

## Quests and dialogue

A quest can depend on a separate request. Check both. Dialogue commands can bring the resident into range for setup when no actor is pinned and the intended target is missing. Each conversation must finish with answers, no defaults and the expected choices. A queued choice applies to the next dialogue command in order.

| Command | Arguments in order | Effect or check |
|---|---|---|
| `quest QUEST` | `1..65535` | Read the server quest state, list and condition. |
| `quest-why QUEST` | `1..65535` | Inspect the quest steps and conditions on the server. |
| `quest-start QUEST` | `1..65535` | Open a quest for setup. An active quest stays open. A completed quest stops the script. |
| `request REQUEST` | `1..65535` | Read the unique request listing on the server. |
| `dialog` | — | Read the client dialogue text. |
| `choice INDEX` | `0..255` | Queue a zero-based option for the next dialogue. Unused choices fail the run. |
| `talk CHARA` | `1..65535` | Speak to the resident and verify the conversation and choices on the server. |
| `accept REQUEST` | `1..65535` | Talk to the bound resident and verify the request moves from 2 to 3. |
| `hand-in REQUEST CHARA ITEM COUNT` | `1..65535`, `1..65535`, `1..65535`, `1..999` | Wait for state `4`, target the NPC, talk, verify `4 -> 5` and check that the bag lost exactly `COUNT` items. |
| `hand-in-all REQUEST CHARA ITEM` | `1..65535`, `1..65535`, `1..65535` | Require the exchange to consume the entire bag quantity of this item. Full run unverified. |
| `show-item REQUEST CHARA ITEM` | `1..65535`, `1..65535`, `1..65535` | Require the request to advance from 4 to 5 while retaining the item. Full run unverified. |
| `expect-request REQUEST STATE` | `1..65535`, `0..10` | Server unique request reaches `STATE` (`0` = unlisted) |
| `expect-quest QUEST STATE` | `1..65535`, `0..4` | Wait for the server quest to reach STATE. |
| `expect-quest-met QUEST` | `1..65535` | Wait for the server quest to report `met=true`. |
| `expect-no-talk` | — | Wait until all server conversations have ended. |

After a completed exchange, the request can disappear from the list. Use `expect-request REQUEST 0` to check absence. That alone cannot establish completion. Verify the exchange and use `expect-quest QUEST 4` if the quest should end.

## Abilities and blocks

Ahead means the cell at `(X, Y, Z + 1)`. Start with `stand` to face that direction. Block checks use cell coordinates. A block ID of zero means air.

| Command | Arguments in order | Effect or check |
|---|---|---|
| `ability` | — | Read the selected ability ID on the client. |
| `pp` | — | Read the player’s server PP. |
| `choose ABILITY` | `0..1000` | Cycle wheel to select `ABILITY` via controller input |
| `use ABILITY FRAMES` | `0..1000`, `1..600` | Select `ABILITY`, then hold `ZR` for `FRAMES` |
| `expect-ability ABILITY` | `0..1000` | Client selected ability equals `ABILITY` |
| `scan RADIUS` | `1..4` | List non-empty server blocks within the radius in cells. |
| `block X Y Z` | `0..4095`, `0..511`, `0..4095` | Read the server block ID at the given cell. |
| `stage BLOCK` | `1..65535` | Place a block in the empty cell ahead through server setup. |
| `clear ABILITY` | `0..1000` | If `+Z` cell ahead `(cx, cy, cz + 1)` is non-empty, select `ABILITY` and strike (`ZR`) up to 3 times until empty |
| `break BLOCK ABILITY MAX_HITS` | `1..65535`, `0..1000`, `1..50` | Check `+Z` cell ahead holds `BLOCK`, select `ABILITY`, and strike up to `MAX_HITS` times until broken |
| `break-at X Y Z BLOCK ABILITY MAX_HITS` | `0..4095`, `0..511`, `1..4095`, `1..65535`, `0..1000`, `1..50` | Stand one cell behind the target for setup and break the specified block. |
| `expect-ahead BLOCK` | `0..65535` | Wait for the server cell ahead to contain BLOCK. |
| `expect-block X Y Z BLOCK` | `0..4095`, `0..511`, `0..4095`, `0..65535` | Wait for the given server cell to contain BLOCK. |

## Inventory and collection

`mark` and `gained` each read the bag once. Wait for the change with `pickup` or an `expect-bag` check before using `gained`. Setup grants increase the baseline and cannot count as collection.

| Command | Arguments in order | Effect or check |
|---|---|---|
| `bag ITEM` | `1..65535` | Read the server bag count for the item. |
| `bag-list` | — | Read the client bag slots. |
| `find-item ITEM` | `1..65535` | List matching server bag stacks and their combined count. |
| `setup-item ITEM COUNT` | `1..65535`, `1..99` | Supply items for setup through `bag.give`. Verify the exact gain and exclude it from existing collection checks. |
| `mark ITEM` | `1..65535` | Save the current server bag count for a later `gained` check. |
| `pickup ITEM COUNT` | `1..65535`, `1..999` | Hold `Y` (`100` frames) and assert server bag gains exactly `COUNT` of `ITEM` |
| `gained ITEM EXPECTED` | `1..65535`, `0..999` | Require the exact increase since the last `mark` for this item. |
| `expect-bag ITEM COUNT` | `1..65535`, `0..999` | Wait for the server bag count to equal COUNT. |
| `expect-bag-at-least ITEM MIN` | `1..65535`, `0..999` | Wait for the server bag to hold at least MIN items of this type. |
| `eat ITEM` | `1..65535` | Eat one item through the client and verify the server count falls by one. |
| `open-bag` | — | Open the bag with controller input. |
| `select-item ITEM` | `1..65535` | Move bag cursor to `ITEM` via controller input |
| `close-bag` | — | Close the bag with controller input. |
| `open-box` | — | Open a reachable storage box. |
| `box` | — | Inspect the client storage box. |
| `take SLOT` | `0..19` | Move the stack from this open box slot into the bag. |
| `put SLOT` | `0..29` | Move the stack from this bag slot into the open box. |

## Controller and screens

Button names are case-insensitive. In index order from 0 to 15 they are `A B X Y L R ZL ZR PLUS MINUS UP DOWN LEFT RIGHT LS RS`.

| Command | Arguments in order | Effect or check |
|---|---|---|
| `settle` | — | Press through open talks/cards until clear world gameplay |
| `screen` | — | Read the client screen kind, world status and lock or fade flags. |
| `pad` | — | Read client controller state, including whether input is active. |
| `press BUTTON FRAMES` | button name or `0..15`, `1..600` | Hold one controller button for `FRAMES` |
| `stick LX LY FRAMES` | `-32767..32767`, `-32767..32767`, `1..600` | Hold raw left-stick axes for the given frames and report position before and after. |
| `close` | — | Close the open screen to return to the world. |
| `expect-world-screen` | — | Wait for a clear client world screen. |
| `expect-no-walls` | — | Immediately check for zero client write and logic violations. |

## Recipes

These examples use synthetic IDs and coordinates. Adapt the values and prerequisites to a prepared world. Save a block to a private text file and validate it with `python -B tools/coop-test/play_commands.py --plan --file PATH` before running it.

### Follow through an offer

Check the offer before targeting. Talk immediately after targeting, then check that the request became active.

```text
settle
expect-request 2 2
follow-npc 3
talk 3
follow-npc off
expect-request 2 3
```

### Break a block and collect the drop

Use a known block that drops one item of the expected type. The first line places the player for setup.

```text
stand 100 20 100
expect-ahead 4
mark 5
break 4 6 3
pickup 5 1
gained 5 1
```

### Hand in the item and verify completion

This assumes the request needs one item, presents one choice and finishes the quest. Supply `choice` only when the conversation calls for it.

```text
expect-bag-at-least 5 1
approach-npc 3
choice 0
hand-in 2 3 5 1
expect-request 2 0
expect-quest 1 4
expect-no-walls
```
