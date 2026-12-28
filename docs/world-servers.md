# World Servers guide

Run a shared world server so players can build, explore and play through the story together on one persistent world, even when the player who set it up is not playing.

Co-op is a beta. It runs on Windows and Linux (the Steam Deck too), with game version 3.0.0. Nobody hosts from inside the game: a separate server program holds the one world and its one save, and every player joins as an equal visitor, also on the PC the server runs on.

**On this page**

- [What you need](#what-you-need)
- [Host a server from the launcher](#host-a-server-from-the-launcher)
- [Join a server from the launcher](#join-a-server-from-the-launcher)
- [Older co-op saves and worlds](#older-co-op-saves-and-worlds)
- [Mods in co-op](#mods-in-co-op)
- [Relay vs direct connect (port forwarding)](#relay-vs-direct-connect-port-forwarding)
- [World configuration (`server.toml`)](#world-configuration-servertoml)
- [Console commands](#console-commands)
- [Autosaves and backups](#autosaves-and-backups)
- [Developer and testing tools](#developer-and-testing-tools)
- [Troubleshooting](#troubleshooting)

## What you need

- **The same release on the server and every player's PC.** The server checks the build version when a player joins and refuses mismatched builds with a clear message.
- **Co-op set up.** Switch to **Co-op** on Recompia's page and press **Set up co-op** once. It builds the two co-op programs from your own game files, after the single-player game, and later updates keep them up to date.
- **Game files of version 3.0.0.** Solo still plays 2.0.1a; co-op does not.
- **Up to 3 players by default.** Hosts can enable a fourth player experimentally. Use a disposable world because items or progress may be lost. The fourth player uses the server’s character slot without gaining host privileges. Each player has their own bag, money, look, ability points and position, all kept on the server. All progress is shared: quests, requests, challenges, friendship with creatures, recipes, the stamp card and unlocks have one record for the whole world, and someone who joins later gets it too.
- **Language and settings per player.** Each player can pick their own **Game language** in the launcher (**Settings > Files > Game language**, or the **Game language** button on the **Co-op** page); menus, conversations, choices and overhead speech bubbles appear in that player's own language. A few lines may still appear in the server's language. Recompia's **Settings** tabs are also available in-game during co-op (tabs and options that only apply to single player or the server stay hidden).
- **Dream Islands (experimental):** Inspect a Drifloon doll. It works in every area. If you moved Drifloon to another area, use the doll there. Accepting the trip takes everyone along without a separate vote. Finish joining before departure. Anyone who disconnects must wait until the group returns before rejoining. If a player cannot land, the server asks the group to return home. Cloud Islands remain unavailable.

## Host a server from the launcher

1. Open Recompia in the launcher and switch from **Solo** to **Co-op**, next to **Play**. Your worlds are listed on the **Overview**.
2. Press **New world**, give it a name and pick how it starts: **Fresh new world**, **Copy my single-player save**, **Choose another save folder…** or **Saves from the first online co-op**. Your single-player save is never changed.
3. Press **Play** next to the world. The launcher starts the server, waits until it is ready and takes you in.
4. To let friends in, press **Open** next to the world, then **Copy invite**, and send them the text. They paste it under **Join a world**.

On the world's page you can also:

- choose how friends connect under **Connection mode**:
  - **Relay (Recommended):** no port forwarding. Friends join with the invite, or with the **Server ID** (and the **Password**, if you set one).
  - **Direct connect:** the server listens on a UDP port (default `47620`). Give friends your IP address, the port and the password.
- set a **Password** and **Max players** (`1` to `3`). Changes apply the next time the server starts.
- press **Start server** to run the world without playing yourself, and **Stop server** when you are finished, so the world saves cleanly.
- use the **Server console** while the server runs: commands, players, saving and the live log.
- make and restore **World backups**. Stop the server before you restore one.

## Join a server from the launcher

1. Open Recompia in the launcher, switch to **Co-op** and press **Join a world**.
2. Press **Paste invite** if the host sent you one: it fills in everything. Otherwise pick the **Connection type** and type:
   - **Relay (Server ID):** the host's **Server ID**.
   - **Direct connect (IP & Port):** the host's address and port (default `47620`).
   - **Password (optional):** if the host set one.
3. Press **Join**. **Add world** only puts it in your list, and you press **Join** there later. Your single-player save is never overwritten.

## Older co-op saves and worlds

- **Saves from the first online co-op** (the `coop-saves` folder) are listed when you create a world. **Make a world from it** copies the islands, houses, creatures and story progress of one save, with the character, bag and coins of the player whose copy it is. If players got differently far, use the copy of the player who is furthest: the others' own progress is not carried over. The old save is not changed.
  - **The other players keep their own character.** They join as usual, with the first profile, from the PC that has their copy of that save. The first time, they get their name, look, items and coins from it, and a message says so. A single-player save is not used for this.
  - **Somebody who plays in that world already** gets their old items and coins on top of what they have, up to 999,999 coins, and keeps the name and look chosen there. The items come over all together or not at all: if the bag has no room, put things into a box, leave and join again.
  - **The owner of a world made with 0.26.0** started with an outdated bag. At the next join, they get the items that were missing.
  - If an old copy cannot be read, the player joins without it and is told. It is tried again at each join.
  - Players 2 to 4 of a **split screen** save start with a new character.
- **Photo album on save import:** importing a single-player save or a save from the first online co-op into a co-op world brings its photo album along. Worlds imported earlier get their album once, the next time you start that world on the PC that imported it. An album that already has photos on this PC is never replaced; close the co-op game first.
- **A world made with game 2.0.1a** goes on as a copy for 3.0.0, with everybody's bags and money. The old world is not changed. Once the copy was played on 3.0.0, 2.0.1a cannot open it any more.

## Mods in co-op

Use the **same Recompia build** on the server and every player's computer. Update the launcher on each computer and select your Solo profile. Co-op uses the mods enabled in that profile. Personal changes to pictures, sound, text and menus can differ between players.

For shared mods, the host and every player need the same mods enabled with matching versions and settings. If you cannot join or rejoin, compare these settings first.

| Mod | Settings to match |
| --- | --- |
| Bigger Stacks (`bigger_stacks`) | Stack size (`size`) |
| Run Speed (`run_speed`) | Walking and running speeds (`walk`, `run`) |
| Gathering Boost (`gathering_boost`) | Multiplier (`factor`) |

For **Play as Pokémon** (`play_as_pokemon`), the host and every player must enable and trust version **1.9.11**. It runs only on player clients. Each player chooses their own Pokémon. Whether guests can shake fruit from trees with Headbutt is still unverified.

To change mods, close the game and stop the server first. After changing your profile, follow any **Set up again** or **Update co-op** prompt on each computer before restarting the server and joining. Mods such as camera mods may need new hook points. If a mod still stays off, check `setup.log` for hook details and `client.log` for each mod's status.

Other shared changes such as weather and day length stay off in co-op. Community Achievements stays off because it would count everyone's actions as yours. Recompia Events gifts remain exclusive to Solo saves. The startup message lists mods held back in co-op. Your Solo switches stay unchanged.

## Relay vs direct connect (port forwarding)

| Mode | Best for | Setup needed |
|---|---|---|
| **Relay** | Playing with friends over the internet | None. Both host and players connect out to the relay using the same **Server ID**. |
| **Direct connect** | Same home network (LAN), VPNs, or self-hosted servers with a public IP | On LAN, share your local IP and UDP port (`47620`). Over the internet, forward UDP port `47620` (or your chosen `port`) on your router to the host PC and allow the executable through your firewall. |

## World configuration (`server.toml`)

Each world folder has a `server.toml` file created automatically on first start. Command-line flags and environment variables override `server.toml` when set.

| Key | Default | What it does |
|---|---|---|
| `world_name` | `"My World"` | Display name of the world. |
| `port` | `47620` | UDP port for direct connections. |
| `max_players` | `3` | Maximum simultaneous players (`1` to `3`, or `4` with the experiment enabled). |
| `experimental_four_players` | `false` | Set to `true` and set `max_players` to `4` to allow a fourth player. Restart the server after editing. All players need the same game build. |
| `password` | `""` | Optional password required to join (empty = open). |
| `autosave_minutes` | `3` | How often the server saves the world automatically while someone plays (`0` disables timed autosave). |
| `backup_every` | `20` | Create a timestamped backup folder every N autosaves (`0` disables automatic backups). |
| `backups_kept` | `10` | Number of recent backups to keep before pruning the oldest ones. |
| `pause_when_empty` | `false` | When `true`, freezes the world clock and AI while 0 players are connected. When someone joins after more than 10 minutes or across midnight / 05:00, the world catches up to today's date. |
| `log_level` | `"info"` | Log verbosity (`error`, `warn`, `info`, `debug`). |
| `relay` | `""` | Relay server address (`host:port`) when hosting via relay. |
| `server_id` | `""` | Unique ID (`1`–`32` letters, numbers, `-` or `_`) used to find this server on the relay. |
| `import_uuid` | `""` | Optional player UUID for one-time single-player save import on first boot. |

## Console commands

Type commands in the **Server console** on the world's page in the launcher or into standard input when running a headless server from a terminal:

| Command | What it does |
|---|---|
| `help` | Lists all available console commands. |
| `list` | Shows currently connected players and their slots. |
| `status` | Shows server uptime, current area, player count and save status. |
| `kick <name or UUID>` | Disconnects a player by name or UUID prefix. |
| `save` | Saves the world immediately. |
| `backup` | Takes a timestamped backup of the world folder right away. |
| `gather-logs` | Collects the logs of the server and of every connected player into one zip for a bug report: `world-logs-<date>-<time>.zip` in `<world>/world-server/`. Players are asked over the connection and have up to 60 seconds to answer; IP addresses are hidden. |
| `import [uuid]` | Requests a one-time single-player save import into the server world. |
| `give <slot> <item> <count>` | Adds `count` (`1`–`255`) of item `item` (`1`–`0x1fff`) to player slot `0`–`3`'s authoritative bag and syncs their bag record. |
| `putaside <list> <item> <count>` | For test worlds: puts `count` (`1`–`99`) of item `item` into the PC's Get Items page. List `0` holds orders, list `1` things put aside. |
| `setblock <x> <y> <z> <block>` | Sets the cell at `(x, y, z)` to block ID `block` (`0`–`0x7ff`) and streams the change to all connected clients. |
| `tp <slot> <x> <y> <z> <heading>` | Teleports player slot `0`–`3` to `(x, y, z)` facing `heading` (radians). |
| `endtalk` | Forces the running talk to its end and lets its player go. What the talk had not recorded yet is lost. |
| `tpnpc <chara> <slot>` | Teleports resident `chara` in front of player slot `0`–`3`. |
| `travel <stage>` | Moves the world to the given area stage number (`1`–`31`). |
| `weather <id> [lock]` | Sets the weather (`1`–`4`); pass `1` as the second argument to lock it. |
| `follow <chara> <slot>` | Assigns resident `chara` to follow player slot `0`–`3`. Use `unfollow <chara>` to release, or `followers` to list active followers. |
| `requests` | Lists currently active town requests. |
| `say <text>` | Logs an operator message to the server console (logged only; in-game chat broadcast is not yet implemented). |
| `stop` | Saves the world and shuts the server down cleanly. |

## Autosaves and backups

- The server writes the world save, with all shared progress, to `<world>/account/`, and each player's own record (bag, money, position, ability points) to `<world>/world-server/`.
- Timed autosaves run every `autosave_minutes` (default 3 minutes) while someone plays, and a clean `stop` always saves before exiting.
- Every `backup_every` autosaves (or whenever you run `backup`), the server copies the world into `<world>/world-server/backups/<YYYYMMDD-HHMMSS>/`, skipping temporary and log files, and keeps the newest `backups_kept` copies.
- **Restoring a backup:** stop the server, back up the current world folder just in case, copy the files from the chosen timestamped folder in `world-server/backups/` back into the world folder, and start the server again.
- **After an unexpected shutdown:** restart the server on the same world folder. The world resumes from the last completed save; only changes made since that save are lost.

## Developer and testing tools

These tools are intended for contributors and QA testing and are disabled or compiled out in release builds.

### Client write-wall mode (`[world] wall`)

The clean-room world client enforces that all authoritative world and save mutations happen on the server. The write-wall mode can be configured under `[world]`:

- `hard`: intercepts and flags every unauthorized client write or cut gameplay-logic path.
- `detect` (default): logs violations without hard-failing.
- `census`: logs a summary of write-wall activity for diagnostics.

### Loopback JSON-RPC dev bridge (`NXRT_TEST_BRIDGE_PORT`)

In builds compiled with `NXRT_TESTTOOLS=1`, setting the environment variable `NXRT_TEST_BRIDGE_PORT=<port>` (or `[test] bridge_port` in config) opens a local TCP JSON-lines bridge on `127.0.0.1:<port>` across `pkp`, `recompia-world`, and `recompia-server`.

- **Read-only probes (all roles):** `ping`, `status`, `stores`, `pos`, `bag`, `ui.screen`, `talk.text`, `npcs`, `target`, `ability`, `r_digest`, `wall.violations`, `log`.
- **Renderer & virtual pad controls (solo and `recompia-world`):** `shot`, `camera.set`, `pad.set`, `pad.press`, `pad.release`, `pad.stick`, `pad.clear`, `pad.state`.
- **World-mutation controls (solo and `recompia-server` only — refused and logged as a logic violation on `recompia-world`):** `tp`, `time.freeze`, `weather`, `npc.hold`, `bag.give`.

### Differential & reconnect test harness (`tools/world-diff/run_diff.py`)

This developer harness compares solo play (`pkp`) against `recompia-server` + `recompia-world` on the same save copy:

- `--mode diff --scenarios 1,2,3,4,5,6,7,8,9,10`: runs all 10 core gameplay scenarios (break, pickup, place, native Bag open, drop, pickup drop, walk & NPC replication, native talk/choices, quest/MainMenu, PC center), verifies save-domain parity and zero write/logic wall violations, and writes an HTML report.
- `--mode reconnect`: verifies persistent client UUID, player seating, and zero wall violations across 3 consecutive cold reconnects.

## Troubleshooting

- **Build mismatch when joining:** make sure the host and all players are on the exact same release and have completed **Set up** in the launcher, and **Set up co-op** or **Update co-op** on the Co-op page if it shows.
- **Cannot connect via direct connect:** check that the world's page says **Server ready**, the UDP port matches on both sides, and your firewall/router allows UDP traffic on that port.
- **Cannot connect via relay:** confirm both host and players use the same **Server ID**, and the same **Custom relay address** under **Advanced network settings** if you set one.
- **World folder has no save yet:** create a world with **New world** on the launcher's **Co-op** page so the folder is initialized properly.
