# Co-op regression case catalog

Catalog of fixed and open co-op regression symptoms mapped to scripts in `tools/coop-test/`. Each row states the setup, player action, expected observable, verified scenario coverage from the scripts in this directory, and the remaining gap and required test layer. Uncaught or partially covered cases are explicit gaps. This file tracks tooling coverage only.

## Test layers

- **Server-side:** `recompia-server.exe` with `pkp_world_bot.exe` (`bot_probe.py`, `playtest.py`). Suitable when only server simulation, NPC behavior, or server-side triggers matter. Runs at this layer are reported as **server side only** (uncalibrated observations — never reported as passed, and no gate credit).
- **Real client:** `recompia-server.exe` with one or more real `recompia-world.exe` clients without a rendered window (`coop_run.py`, `scenarios/*.py`, `quests/scenario.py`). Suitable for visitor networking, controller input, UI state transitions, teardown, and save/rejoin persistence. Only **successful, verified cases** (passing concrete assertions with zero alarms and zero wall violations, proven sensitive to the fault) are reported as **passed without a picture**; uncalibrated observations never count as passes.
- **Visual (rendered):** Real rendered game launched normally (optionally with `companion.py` as player 2). Required for rendering, camera rays / look-at checks, animations, particle effects, world-space highlights, and visual UI inspection.

## Existing harnesses in `tools/coop-test/`

- `coop_run.py` + `scenarios/smoke_restart.py`: Baseline join, movement, one ability, bag grant, and server restart persistence.
- `scenarios/one_player.py`: Runs `scenarios/meal_move.py`, `scenarios/abilities.py`, `scenarios/quest_trace.py`, and `trip_and_leave` (`scenarios/common.py`).
- `scenarios/later_batch.py`: Two-player running-event delivery, default-color portrait log check, read-only server Center event log, `scenarios/abilities.py`, Rock Smash on grass, Water Gun on dry ground, Drifloon doll server call, trip + leave, and no-screen trip check.
- `scenarios/residents.py`: Every resident of the server exists in the player's game (#1749), and a talk neither holds the game up nor stays open (#1742, #1740). Use an area with more than 25 residents (`--area`) for #1749.
- `scenarios/own_things.py`: Two-player per-client strafe camera, legacy two-column player-data migration, and per-player meal strength restoration across restarts.
- `scenarios/travel_card.py`: Area travel while a creature card is open, return trip, and server survival after leave.
- `bot_probe.py` + `bot_walk.py` + `playtest.py`: Server-side suite and probes (`world` daytime/NPC/quest diffs, `movement` native NPC walk telemetry via `bot_walk.py`, and `quest` gate-only type-5 box-quest crossing).
- `quests/scenario.py` + `quests/cases.py`: Generic quest runner and named-case executor; requires external user-supplied quest files (`QUEST_CENSUS`, `QUEST_ROWS`, `QUEST_TABLES`, `QUEST_REQUESTS`, `QUEST_CASES`).

---

## Group A — Visitor progress and host-only checks

Every player in dedicated-server co-op is a visitor; cases where native code skips progress, notices, or permissions for visitors.

| ID | Symptom | Issues | Setup, action, and expected observable | Existing scenario | Gap & required layer |
|---|---|---|---|---|---|
| A1 | Meal-taught move (stronger Leafage) never learned for the world; Scorbunny salad quest stalls | #1605, #1613 (Scorbunny) | **Setup:** World without stronger Leafage learned; waiting quest open; player holds salad meal. **Action:** Select and eat meal from bag via controller input; leave and rejoin. **Expect:** Server logs learned move and lists it in `abilities show`; waiting quest condition reads true (`why`); move persists after rejoin. | `scenarios/meal_move.py` (`learned`, `rejoin`); bundled in `scenarios/one_player.py` | **Real client** (gap for full Scorbunny dialogue/quest completion beyond the learned-move condition; needs a seed at that step or `quests/scenario.py` with external tables). |
| A2 | Leafage cast fails to count uses, spend PP once, or post story notices | — | **Setup:** Clear cell ahead on flat open ground; player selects Leafage. **Action:** Cast Leafage on empty cell, then cast again on the planted cell. **Expect:** First cast changes one cell, spends PP once, awards one server ability credit, and client logs use count; second cast changes nothing, spends no PP, and awards no credit. | `scenarios/abilities.py` (`leafage`); also in `scenarios/one_player.py`, `scenarios/later_batch.py` | **Real client** (covered for block/PP/credit/use-count; story-notice linkage is only checked generically in `scenarios/quest_trace.py`). Observer-side animation parity requires **Visual (rendered)**. |
| A3 | Meal power-up strength lost on rejoin or server restart, or leaks across players | — | **Setup:** Two players on a world; one has active meal strength and one does not (also test upgrading an older two-column `player-data.txt`). **Action:** Restart server and rejoin both players. **Expect:** Meal strength restores only to the player who earned it and survives another restart; non-eating player receives none. | `scenarios/own_things.py` (`older_file`, `kept_meal`) *(partial)* | **Real client** (gap: `kept_meal` stages meal bytes in `player-data.txt` instead of eating a meal through native controller input before restarting). |
| A4 | Dug-out buried find does not notify quests/story | — | **Setup:** Area with a buried find placed via `buried.put` and a quest waiting on a dug-out find. **Action:** Player digs out the buried find via controller input. **Expect:** Server receives the dug-out notice and advances the waiting quest condition. | None | **Real client** (gap: `buried.put` / `buried.list` exist on the bridge, but no scenario digs a buried find and asserts quest progress). |
| A5 | Cooking and shop-stand trades do not advance world quests (Alcremie shop quest; Greedent cooking) | #1612 (quest), #1613 (Greedent) | **Setup:** World with a quest waiting on a stand trade or cooked dish; player holds needed currency or ingredients near the stand/cooking spot. **Action:** Complete the stand trade or cook a dish via native UI and controller input. **Expect:** Server counts the trade/cook and advances the quest in co-op. | None | **Real client** (gap: no scenario or quest driver navigates shop-stand trade or cooking UI menus). |
| A6 | Host-only checks block visitors from recipes, Dream Island building kits/placement, or material machine progress | #1634 | **Setup:** Co-op world (and Dream Island via `dream.start`) with visiting player(s) attempting host-gated actions. **Action:** Visiting player crafts pre-unlock recipes, uses Dream Island building kits/placement, or checks material machine progress via controller input. **Expect:** Every visiting player has host permissions for these actions and resulting world state persists on the server. | None | **Real client** (gap: needs native UI scripts and staged worlds for each host-gated category). |

---

## Group B — Host events and story settings not reaching players

Cases where world events, decorations, home/comfort state, gestures, or story settings stay on the server without reaching clients.

| ID | Symptom | Issues | Setup, action, and expected observable | Existing scenario | Gap & required layer |
|---|---|---|---|---|---|
| B1 | Active event Pokémon Center decoration does not appear for players | #1609 (decoration) | **Setup:** World with an active event; two players join, and one leaves and rejoins late. **Action:** Join, rejoin late, and inspect the Pokémon Center. **Expect:** Running-event state reaches both players once (and late joiners) with zero dropped state events; Pokémon Center renders event decoration on clients. | `scenarios/later_batch.py` (`events`, `late`, `events_server`, `center`) *(partial)* | **Visual (rendered)** + **Real client** (gap: `later_batch.py` checks running-event log delivery and only reads the server's Center event log; it does not stage an active event or verify rendered Center decoration). |
| B2 | Delibird stands at event counter but does not trade or sell | #1609 (Delibird) | **Setup:** World with an active event and Delibird standing at the Pokémon Center counter. **Action:** Player approaches Delibird, talks via controller input, and attempts an event trade/purchase. **Expect:** Delibird opens its event trade/shop menu and completes the trade. | None | **Real client** (gap: needs an event-active seed with Delibird present and scripted dialogue/trade interaction). |
| B3 | Players still listed as having no home after placing the Ditto flag | #1624 | **Setup:** Co-op world with an available house and a Ditto flag in a player's bag. **Action:** Place the Ditto flag at the house, then open the area resident/home list (also check a second player and rejoin). **Expect:** Area list shows the player assigned to that house rather than homeless. | None | **Real client** + **Visual (rendered)** for UI list verification (gap: no bridge readout or scenario places a Ditto flag and checks the resident home list). |
| B4 | Fed Pokémon shows no food in its hand and no friendship heart on favorite food | #1627 | **Setup:** Co-op world with a resident Pokémon and its favorite food in the player's bag. **Action:** Talk to the Pokémon and feed it its favorite food via controller input. **Expect:** Food appears in the Pokémon's hand during the eating animation and the friendship heart appears above its head on the client. | None | **Visual (rendered)** (gap: held food meshes and friendship heart effects require a rendered client). |
| B5 | Strength opens Rocky Ridges Pokémon Center PC menu instead of grabbing the heavy PC | #1632 | **Setup:** Rocky Ridges world at the power-restoration story step; player has Strength unlocked. **Action:** Approach the Pokémon Center PC and use Strength via controller input. **Expect:** Strength grabs and moves the PC instead of opening the PC interface. | None | **Real client** (gap: needs a Rocky Ridges seed at the power-restoration step plus scripted Strength use and PC-menu/grab assertion). |
| B6 | Sleeping Pokémon render with open eyes for co-op players | #1640 | **Setup:** Co-op world at a time or state where resident Pokémon are sleeping. **Action:** Player approaches sleeping Pokémon and inspects their facial expression on a rendered client. **Expect:** Sleeping Pokémon show closed eyes matching server state and single-player rather than open eyes. | None | **Visual (rendered)** (gap: creature eye/facial expression state while sleeping requires a rendered client). |

---

## Group C — Co-op filters or cuts blocking native steps

Cases where a client-side filter or blocked native branch stops an ability, block edit, or screen from running in co-op.

| ID | Symptom | Issues | Setup, action, and expected observable | Existing scenario | Gap & required layer |
|---|---|---|---|---|---|
| C1 | Water Gun does nothing on a block holding a buried relic | #1606 | **Setup:** Area with a buried relic staged via `buried.put(..., relic=True)` and loosened with one Rock Smash hit; player selects Water Gun. **Action:** Spray the loosened relic block with Water Gun via controller input. **Expect:** Block breaks on the server, relic is uncovered as in single-player, and wall violations stay zero. | None | **Real client** (gap: bridge supports `buried.put(..., relic=True)` and abilities, but no scenario combines relic staging, Rock Smash loosening, and Water Gun break). |
| C2 | Cave walls around Onix cannot be broken during rain/rescue goal | #1607 | **Setup:** World staged at the Onix rescue quest with rain active (`weather`) and intact cave walls; player selects Rock Smash. **Action:** Strike cave-wall blocks with Rock Smash via controller input. **Expect:** Hits reach the server, walls crack and break, and Onix can be freed. | None | **Real client** (gap: `scenarios/abilities.py` checks generic open-ground breakable blocks, not Onix cave-wall quest blocks; needs a seed at the Onix rescue step). |
| C3 | Water Gun fails to water dried ground | #1610 | **Setup:** Dried ground cells ahead of the player on open ground; player selects Water Gun. **Action:** Spray Water Gun across dried ground via controller input. **Expect:** Server transitions dried cells to watered state, requests each cell at most once, and uses the normal cast path. | `scenarios/later_batch.py` (`water`) | **Real client** (covered for cell transitions, cast path, and dedup). Spray and watered-ground visuals require **Visual (rendered)**. |
| C4 | Rock Smash or Cut fails on grass/objects or misclassifies block vs object hits | — | **Setup:** Grass planted ahead of the player on open ground; also fresh two-hit breakable block ahead. **Action:** Swing Cut and Rock Smash at grass; hit breakable block twice quickly, and again with a crack-fade pause between hits. **Expect:** Grass removes via object removal with server credit and no scratch/online stop; breakable block breaks on hit 2 (or hit 3 after crack fade) with one credit per hit and zero wall violations. | `scenarios/later_batch.py` (`grass`), `scenarios/abilities.py` (`cut`, `rock`, `crack_fades`, `walls`) | **Real client** (covered for block/object state, crack timing, credits, and walls). Animation/crack visuals require **Visual (rendered)**. |
| C5 | Piplup-bubbled mud does not wash away with Water Gun | #1618 | **Setup:** Area with mud and Piplup following the player; Piplup covers mud with bubbles; player selects Water Gun. **Action:** Spray Water Gun on the bubbled mud via controller input. **Expect:** Bubbled mud clears on the server and updates for all players. | None | **Real client** (gap: needs a seed with mud and Piplup present, scripted follow/bubble timing, and Water Gun verification). |
| C6 | Palette Town map is blank and co-op movement is not recorded on the world map | #1619 | **Setup:** Co-op world in Palette Town (or an area with unexplored tiles). **Action:** Player walks across unexplored ground, then opens the map screen via controller input. **Expect:** Map screen draws the Palette Town map instead of blank space, and ground walked over by co-op players is recorded on the world map. | None | **Visual (rendered)** + **Real client** (gap: map drawing requires a rendered client; no bridge readout exposes explored map tiles). |
| C7 | Story hand-in screen refuses office desks and blocks progression | #1638 | **Setup:** Co-op world staged at the story step asking for office desks; player holds the required office desks in bag. **Action:** Open the story hand-in screen and submit the office desks via controller input. **Expect:** Hand-in screen accepts the office desks, consumes them on the server, and advances the story step. | None | **Real client** (gap: no scenario opens the story hand-in screen with office desks or checks item acceptance). |

---

## Group D — Split server/client talk and event ownership

Cases where a talk, bubble, menu, or follow-up event runs partly on the server and partly on the client without clean handoff or completion sync.

| ID | Symptom | Issues | Setup, action, and expected observable | Existing scenario | Gap & required layer |
|---|---|---|---|---|---|
| D1 | Stale text bubbles stay permanently over Pokémon (e.g. Tangrowth in every area) | #1625 (talk bubbles) | **Setup:** Co-op world with Tangrowth or another NPC showing talk bubbles. **Action:** Talk to the NPC, finish the talk, and move away or travel areas. **Expect:** Finished or outdated bubbles clear instead of staying permanently. | None | **Visual (rendered)** + **Real client** (gap: overhead bubble state is not exposed on the test bridge and must be checked visually or via a new bridge readout). |
| D2 | Stale bubbles remain stuck at a building site | #1625 (building site) | **Setup:** Co-op world with a building site finishing construction and builder Pokémon present. **Action:** Let construction finish and talk to the builder Pokémon. **Expect:** Finished-building bubble appears and clears cleanly once resolved without lingering alongside other bubbles. | None | **Visual (rendered)** + **Real client** (gap: needs a seed staged near construction completion plus overhead-bubble inspection). |
| D3 | Searching for a Pokémon shows generic NPC dialogue (including after area travel) | #1628 | **Setup:** Co-op world where a player activates Pokémon search. **Action:** Select a Pokémon to search for, talk to an NPC in the current area, travel to another area, and talk to an NPC there. **Expect:** NPC offers search dialogue instead of generic dialogue, and the search target carries across area travel. | None | **Real client** (gap: no scenario opens the search UI, sets a search target, or inspects talk choice labels). |
| D4 | Client crashes right after handing in building-kit materials as construction starts | #1629 | **Setup:** Co-op world with a placed building kit ready for final material hand-in. **Action:** Hand in materials to start the construction scene while follow-up events trigger. **Expect:** Client stays alive with no crash and zero wall violations. | None | **Real client** (gap: needs a seed with a building kit ready for material hand-in and scripted submission). |
| D5 | Talking to Rotom about its CDs freezes the talk and never opens the CD menu | #1633 | **Setup:** Co-op world with Rotom available for conversation. **Action:** Talk to Rotom and pick the dialogue option about its CDs. **Expect:** Client opens Rotom's CD menu promptly instead of hanging until talk timeout. | None | **Real client** + **Visual (rendered)** for menu layout (gap: needs a seed with Rotom and scripted dialogue choice plus `ui.screen` check). |
| D6 | Building-kit preview closes immediately after loading screen | #1635 | **Setup:** Co-op world with a player holding a building kit. **Action:** Place the building kit and pick the preview option ("see how it would look"). **Expect:** Preview stays open after loading until the player exits it. | None | **Visual (rendered)** + **Real client** (gap: needs scripted kit placement and dialogue choice plus visual/UI verification that preview mode stays active). |
| D7 | Placing food on a plate for a creature request does not complete in co-op | — | **Setup:** Co-op world with a plate object and a creature request asking for food on a plate; player holds the food. **Action:** Place the food onto the plate via controller input. **Expect:** Food lands on the plate on the server and satisfies the creature request. | None | **Real client** (gap: `quests/drivers/request.py` only drives give/show/make/bunch item requests; no driver or scenario places food on a plate). |

---

## Group E — Teardown while still in use

Cases where unloading an area or removing a player destroys state before the game's own stop/close step finishes.

| ID | Symptom | Issues | Setup, action, and expected observable | Existing scenario | Gap & required layer |
|---|---|---|---|---|---|
| E1 | Client crashes on area travel when a creature's card or look editor is open | #1617 | **Setup:** Co-op world where a creature's card is open during a talk (or the look editor is open) on a client. **Action:** Server triggers area travel while the card/editor is on screen, then travels back; also travel with no screen open. **Expect:** Client closes the card figure / look editor before unloading, arrives without crash or wall violations, and closes nothing extra when no screen is open. | `scenarios/travel_card.py` (`with_card`, `way home`); `scenarios/later_batch.py` (`no_screen_trips`) | **Real client** (creature-card travel is covered in `travel_card.py`; gap: area travel while the look editor itself is open is not scripted). |
| E2 | Server crashes when a player leaves while creature path searches use their body | #1631 | **Setup:** Co-op server with joined player(s) and active roaming/following NPCs (including after area travel). **Action:** Player leaves cleanly across repeated join/travel/leave cycles while NPCs pathfind. **Expect:** Server never crashes or traps on leave and remaining players stay connected. | `scenarios/common.py` (`trip_and_leave`, used by `scenarios/one_player.py`, `scenarios/later_batch.py`) and `scenarios/travel_card.py` (`leaving`) *(partial)* | **Server-side** or **Real client** (gap: existing scenarios test only a single leave; reproducing or ruling out the race needs a repeated join/leave stress loop with active NPC pathing). |

---

## Group F — Server checking its own body or camera instead of players

Cases where the server queries slot 0 (its own unmoving body or static camera) instead of connected players.

| ID | Symptom | Issues | Setup, action, and expected observable | Existing scenario | Gap & required layer |
|---|---|---|---|---|---|
| F1 | Story box triggers, warps, and proximity creature requests never complete for visiting players | — | **Setup:** Co-op world with an unstarted type-5 box quest, a story warp, or a proximity creature request. **Action:** Player (or bot) starts outside the box/radius and walks into it via movement input. **Expect:** Box quest finishes, visiting player is warped to destination, or proximity request completes. | `bot_probe.py` (`--quest`), `playtest.py` (`quest`); `quests/drivers/box.py`, `quests/drivers/near.py` *(partial)* | **Server-side** (`bot_probe.py` / `playtest.py` are server-side only, uncalibrated observations covering gate-only type-5 box quests when the seed has an unstarted one). Gap: story warps and proximity requests have no standalone scenario without external `QUEST_CENSUS` / `QUEST_TABLES` files. |
| F2 | Story look-at condition never triggers in co-op | — | **Setup:** Co-op world with a story step waiting for the player to look at a target. **Action:** Rendered client aims its camera toward the target (`camera.set` or stick). **Expect:** Client sends its camera ray and server evaluates look-at per player, satisfying the condition. | None | **Visual (rendered)** (gap: clients without a picture send no camera ray per `tools/coop-test/README.md`). |

---

## Individual fixes and open-cause reports

Distinct symptoms outside Groups A–F, including reports whose cause is still open.

| ID | Symptom | Issues | Setup, action, and expected observable | Existing scenario | Gap & required layer |
|---|---|---|---|---|---|
| I1 | Strafe camera toggle changes every player's camera instead of staying per player | #1608 | **Setup:** Two players joined to the same world, both starting with default camera. **Action:** Player 1 enables `strafe_camera=1` locally and rejoins while Player 2 keeps default. **Expect:** Only Player 1 has strafe camera enabled; Player 2 and server stay on default. | `scenarios/own_things.py` (`camera`) | **Real client** (state isolation covered). Camera feel in live motion requires **Visual (rendered)**. |
| I2 | Player profile pictures in pause menu stay default / do not match player look | #1611 | **Setup:** Two-player session where a player joins with default skin/hair look values (or updates look). **Action:** Player joins/rejoins and players open the pause menu. **Expect:** Default look colors pack with valid portrait values and pause-menu portraits match each player's appearance. | `scenarios/later_batch.py` (`portrait`) *(partial)* | **Visual (rendered)** (gap: `later_batch.py` checks only the client log line for packing default colors; rendered pause-menu portraits and live look updates require a rendered client). |
| I3 | Palette Town naming prompt displays blank `""` with no text field | #1616 | **Setup:** Co-op world at the Palette Town naming prompt/dialogue. **Action:** Enter a town name at the prompt and continue into dialogue that prints the town name. **Expect:** Text input is shown and dialogue displays the chosen town name instead of `""`. | None | **Real client** + **Visual (rendered)** for on-screen text-field prompt (gap: needs a seed staged at the Palette Town naming step). |
| I4 | Drifloon doll says "unable to talk right now" and blocks Dream Island trips | #1614 | **Setup:** Co-op world; player holds a Drifloon doll on open ground (including when Drifloon is away). **Action:** Equip/place and inspect the doll via controller input; talk to Drifloon and start a Dream Island trip. **Expect:** Server handles the doll call (`talks: doll`), Drifloon responds normally, and Dream Island travel starts. | `scenarios/later_batch.py` (`doll`) *(partial)* | **Real client** (gap: `later_batch.py` checks only that the doll logs `talks: doll` on the server; it does not complete Drifloon's conversation, test when Drifloon is away, or verify Dream Island arrival). |
| I5 | Piplup respawns from Hydrated Water habitat on every server restart | #1620 | **Setup:** Co-op world with Bleak Beach story complete and a Hydrated Water habitat present; friend emerges from shaking grass. **Action:** Settle the friend, save, restart server, and rejoin. **Expect:** Friend is settled into its home and does not spawn again from the Hydrated Water habitat after restart. | None | **Server-side** or **Real client** (gap: needs a seed with Bleak Beach completed and a Hydrated Water habitat, plus restart and NPC spawn assertions). |
| I6 | Refusal message when another player is talking gives wrong reason | #1621 | **Setup:** Two players joined to the same world near NPCs. **Action:** Player 1 holds an active Pokémon talk while Player 2 tries to talk to a Pokémon. **Expect:** Refusal text tells Player 2 that another player is busy rather than saying to wait for the Pokémon to finish. | None | **Real client** + **Visual (rendered)** for localized UI text (gap: needs a two-player concurrent-talk scenario and dialogue-text/log capture). |
| I7 | Noticeable delay when buying in the PC shop or crafting | #1622 | **Setup:** Co-op world on localhost; player has currency and crafting materials. **Action:** Buy an item in the PC shop and craft an item via controller input while measuring request-to-reply latency. **Expect:** Purchase and crafting requests complete promptly without multi-hundred-ms delay; inventory and currency update. | None | **Real client** (gap: needs scripted PC-shop purchase and crafting flows with response-time assertions). |
| I8 | Available houses are not highlighted in the world when asking a Pokémon to move in | #1623 | **Setup:** Co-op world with an eligible Pokémon and multiple available houses. **Action:** Ask the Pokémon to move in and move selection across houses in the list. **Expect:** World-space highlight frame marks the house matching the currently selected list option. | None | **Visual (rendered)** (gap: world-space selection framing requires a rendered client). |
| I9 | Accessory appears on Pokémon before the smoke-cloud equip animation | #1626 | **Setup:** Co-op world with a Pokémon and an equippable accessory in bag. **Action:** Give/equip the accessory on the Pokémon via controller input. **Expect:** Accessory appears on the Pokémon during the smoke-cloud animation, not beforehand. | None | **Visual (rendered)** (gap: visual timing relative to the smoke-cloud animation requires a rendered client). |
| I10 | Populated areas cap spawned Pokémon near 25 instead of ~40–50 after travel | #1630 | **Setup:** Co-op world with a destination area containing more than 25 resident Pokémon. **Action:** Travel to the populated area and query active NPC spawns on server and client. **Expect:** Destination area spawns up to the full ~40–50 resident cap instead of stalling near 25. | None | **Server-side** (`npcs` bridge call after travel) + **Real client** for remote visibility (gap: needs a populated seed with >25 residents). |
| I11 | Rocky Ridges: Tangrowth circles Pokémon Center instead of reaching Chef Dente (open cause) | #1601 | **Setup:** Rocky Ridges world following the normal Pokémon Center rebuild chain, with Tangrowth escorting toward Chef Dente. **Action:** Complete the rebuild step and follow Tangrowth (one and two players). **Expect:** Tangrowth reaches Chef Dente and starts the rescue cutscene instead of circling indefinitely. | None | **Server-side** + **Real client** (gap: `bot_probe.py` / `bot_walk.py` only observe generic NPC walk telemetry; reproducing #1601 needs a seed right before the rebuild on the affected terrain plus rescue-cutscene checks). |
| I12 | Alcremie accessory shop quest missing custom handbag (open cause) | #1612 (handbag) | **Setup:** Co-op world in Dazzling Decorations DLC at Alcremie's accessory shop quest. **Action:** Inspect Alcremie and shop stand goods before and after the quest trade/steps. **Expect:** Alcremie/stand has the expected custom handbag rather than remaining missing/unchanged. | None | **Visual (rendered)** + **Real client** (gap: needs a DLC seed at Alcremie's shop quest and inspection of stand goods and creature accessories). |
| I13 | Graveler and Machoke main quest progression stalls in co-op (open cause) | #1613 (Graveler, Machoke) | **Setup:** Co-op world staged at the Graveler / Machoke main quest steps. **Action:** Visiting player completes the required quest actions via controller input. **Expect:** Quest progresses cleanly in co-op without moving the save to single-player. | None | **Real client** (gap: cause still open; needs a seed at the Graveler / Machoke steps to reproduce and capture server/client logs). |
| I14 | First talk answer has the last answer's text drawn over it | #1639 | **Setup:** Co-op world with an NPC offering a multi-option talk; check both with the Instant Text mod enabled and disabled, and compare against single-player. **Action:** Start the talk and inspect the choice labels when the answer menu opens. **Expect:** The first answer displays only its own text without the last answer's text overlapping it. | None | **Visual (rendered)** (gap: overlapping choice text in dialogue UI requires a rendered client, comparing Instant Text on vs off and single-player). |
| I15 | Buying from a stand seller (Alcremie) freezes in the middle of the talk | #1705 | **Setup:** Co-op world with a stand seller; the player holds the currency. **Action:** Talk, pick an item and answer Yes via controller input. **Expect:** Each text box opens at once, the purchase completes and the player can walk (`expect-no-talk`). | None | **Real client** |
| I16 | Pokédex marks other Pokémon than the befriended ones | #1709, #1701 | **Setup:** World whose creatures include some with a species number that differs from their place in the list. **Action:** Start the server and join; repeat on a world last saved by 0.28.9. **Expect:** Only befriended species have the mark, each with "seen"; the log names the marks that were cleared, and a second start clears none. | None | **Server** for the marks |
| I17 | Eevee's quest does not end after its last friend is found | #1713 | **Setup:** World with Eevee and its eight friends befriended by a player, the last talk still open; also one saved after 0.28.9 lost the last step. **Action:** Talk to Eevee twice, then travel and return. **Expect:** The end of the quest runs once and does not come back. | None | **Server** with a prepared world, then **real client** |
| I18 | Magnet Rise neither breaks nor picks up blocks | #1704 | **Setup:** Two-high blocks in front of the player, Magnet Rise chosen. **Action:** Transform, then press and hold the action button. **Expect:** A press breaks, a hold puts the block in the bag; other players see both. | None | **Real client**; a scenario is drafted in `scenarios/magnet_rise.py` |
| I19 | A follower from a Dream Island leaves the player after the return | #1707 | **Setup:** Dream Island trip with a creature that follows the player; the player returns far from the area's start. **Action:** Return, wait 30 s, travel once more. **Expect:** The creature stands next to the player and still follows. | None | **Server + bot** |
| I20 | First-meeting bubble is gone after 20 s; creatures play no gestures in talks; emotes are not copied; eyes wrong | #1710, #1706, #1700, #1712, #1714 | **Setup:** New creature near the player, and one that sleeps. **Action:** Wait 25 s, talk, then play an emote in front of a creature. **Expect:** The bubble stays until the talk, gestures play, the creature copies the emote, only sleeping creatures have closed eyes. | None | **Visual (rendered)** |

---

## How developers add a regression

Every fixed co-op bug should gain a regression check in `tools/coop-test/` wherever the tools can reach it, and its catalog row here should be updated in the same PR.

### Rules for regression checks

1. **Game's own code first, never a simulator.** Always run the real `recompia-server.exe` (and `recompia-world.exe` when client code is involved). Never reimplement quest logic, ability math, or world state rules in Python.
2. **Native setup only; never fake results.** Bring a world to the starting point using only the game's own functions via bridge calls (`quest.start`, `tp`, `bag.give`, `buried.put`, `time.freeze`, `weather`, `story.about`, `dream.start`) or server console commands (`travel`, `abilities`, `setblock`, `tpnpc`). Never use `quest.state` or save-file edits to write an outcome and call it played.
3. **Act like a player.** Trigger the behavior through controller input (`p.press`, `p.walk`, `p.bag`, `p.open_box`, `common.choose`, or `companion.py` input commands) and verify concrete observables: server/client state, save/rejoin persistence, zero `wall.violations`, no alarm lines, and clean process exit.
4. **Use the smallest layer that exercises the fault and report honestly:**
   - Pure server behavior (clock, NPCs, server-side box triggers, repeated bot leaves): extend `bot_probe.py` or add a probe using `bot_client.py`. Report runs as **server side only** (uncalibrated observations, never a pass).
   - Client/visitor networking, input, UI state, teardown, or two-player sync: add a check under `tools/coop-test/scenarios/` for `coop_run.py`. Report only successful, verified cases as **passed without a picture**; never report uncalibrated observations or failed runs as passed.
   - Rendering, camera rays / look-at, animations, particle effects, or on-screen layout: verify in the real rendered game (optionally using `companion.py` as player 2) and keep the **Visual (rendered)** requirement noted in the catalog.
5. **Prove sensitivity.** Confirm the new check fails when the fix is absent (or on the affected build) and passes with the fix applied before treating it as regression coverage.
6. **Keep public files clean.** Never include private reverse-engineering notes, memory addresses, offsets, raw game data tables, personal names, hostnames, LAN IPs, model names, chat links, or test-status disclaimers in `tools/coop-test/` or this catalog.

### Adding a scenario check (`coop_run.py`)

Starting the server and clients dominates run time, so group checks that share a seed and player count into an existing scenario when practical, or add a new `tools/coop-test/scenarios/<name>.py` file with `run(run)`:

```python
from common import check, settle, slot_of


def run(run):
    p = run.players[0]
    check(run, "talks at join", lambda: settle(p))
    slot = slot_of(p)

    def my_regression():
        # 1. Native setup via run.server.call(...) or run.server.console(...)
        # 2. Player action via p.press(...), p.walk(...), p.bag(...), p.open_box(...)
        # 3. Assert concrete server/client observable and persistence if relevant
        assert p.call("wall.violations")["total"] == 0
        return {"slot": slot}

    check(run, "<short symptom name>", my_regression)
    return {}
```

Run it locally against a developer build (`NXRT_TESTTOOLS`, `PKP_RT_DLL`):

```powershell
python tools\coop-test\coop_run.py --game "<game folder>" --seed "<world folder>" --scenario "tools\coop-test\scenarios\<name>.py"
```

For quest-table-driven checks that depend on external game census data, add an entry to a local `QUEST_CASES` JSON file for `quests/cases.py` rather than committing game tables to this repository.

### Updating this catalog

When adding a fix or a new regression check:
- Add a row under the matching group (or **Individual fixes and open-cause reports**) if the symptom is distinct, with issue number(s), setup/action/expected observable, verified scenario name (only once written in `tools/coop-test/`), and remaining gap/layer.
- When a new scenario closes a gap, update that row's **Existing scenario** and **Gap & required layer** columns in the same PR.
