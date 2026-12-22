# Android bench tools

Scripts that measure and soak-test the Android build on a phone over adb, from a Linux or macOS shell. They need `adb`, `python3` and a phone with USB or wireless debugging on. No root: the game is driven through a virtual gamepad that the
`shell` user may create (`/system/bin/uinput`), the same way a real controller reaches it.

| File | What it does |
|---|---|
| `ab.sh` | A/B performance run of two APKs: alternating legs, heat soak, the runtime's own perf lines, a summary |
| `soak.sh` | plays the installed build for about 12 minutes and checks that it keeps running and presenting frames |
| `perflog.py` | means of the runtime's perf lines for one leg, and the A/B summary with a paired comparison |
| `common.sh` | shared helpers: adb, ini keys, the virtual pad, starting the game, the teleport |

Button presses are held for 400 ms (`pad press A [ms]`): the runtime reads the pad once per frame, and a press shorter than a few
frames is often lost. Scripts that add their own pad sequences should keep presses at least that long.

Every script prints its usage when run without arguments. The phone is the one adb picks; with more than one attached set
`ANDROID_SERIAL`. `ADB`, `PKG` and `DATA` (the app's folder on the phone, default `/sdcard/Recompia`) can be set too.

Both scripts change `pkp.ini` and `controls.ini` on the phone for the run (the originals wait as `pkp.ini.bench-bak` and
`controls.ini.bench-bak` next to them) and put them back when it ends. They do not copy or restore the save, and the game keeps what
the run does: use a test save or copy it first. They refuse to start while the game is running (`FORCE=1` stops it).

If a run was killed before it could clean up:

- the settings: the next run refuses to start while a `*.bench-bak` is there. Put the originals back with
  `adb shell mv /sdcard/Recompia/pkp.ini.bench-bak /sdcard/Recompia/pkp.ini` (the same for `controls.ini`), or delete the backups.
- the virtual pad: a pad left registered shows in `adb shell dumpsys input` as `uinput:1:1118:654`. Find its process with
  `adb shell ps -A | grep uinput` and end it with `adb shell kill <that PID>`.

## The teleport developer option

`WARP="x y z heading"` makes both scripts move the player to a fixed spot. It uses the game's developer option `[pkp] dev_teleport`
(off by default; see [Teleport for tests](../../../runtime/docs/CONFIG.md#teleport-for-tests-pkp-dev_teleport)), which every measured
build must have. With `WARP` set the scripts write `dev_teleport = 1` into `pkp.ini` for the run and put the file back after. With it
the game logs `testpos: session bits .., stage N at x y z heading h` every 2 s and moves the player when `warp.txt` in its data folder
changes, then logs `testpos: WARPED to ...`. To find a spot, turn the option on, stand there in the game and copy the four numbers
after `at` from the last `testpos:` line of `logs/pkp.log`. The scripts first walk the player out of a seat (a seat takes them back
after a warp), then write `warp.txt`, wait for `WARPED` and delete the file.

Without `WARP` an A/B leg measures wherever the save starts, which is fine as long as every leg starts at the same place.

## Running an A/B

    WARP="<x y z heading>" tools/android/bench/ab.sh old.apk new.apk runs/my-change

Both APKs must be signed with the same key as the app on the phone and have the same versionCode (`adb install -r` refuses a
lower one), and the APK of the last leg stays installed. Each leg installs its APK (only when it is not installed already), turns the frame cap and the game's dynamic resolution off (any
`section.key=value` or `controls:section.key=value` arguments replace those two), starts the game from the launcher's Play button,
enters the save's world, warps, waits for the heat soak and keeps `MEAS` seconds (default 60) of perf lines. The default order is
`ABBABAAB`. Per leg it keeps `perfN.txt` (the measured lines), `pkpN.log` and `spotN.png` (the picture at the spot: check that
every leg looks at the same thing). The virtual pad stays plugged in until the measurement ends: without a pad the game shows its
full touch controls, which change what is drawn.

### Heat soak

A phone runs at the clocks its temperature allows. A cold phone is fast for the first minutes and slows as it warms, so a leg that
starts cold measures the phone's temperature, not the build. Each leg waits `WARMS` seconds (default 40) at the spot, then checks the
battery temperature every minute and starts measuring once it rose by 0.3 C or less in a minute (at most `SOAK` minutes, default 8).
`legs.txt` notes the battery temperature and the minutes of soak of each leg. Keep the phone where it is for the whole run (no case
change, no charger plugged in or out, the same screen brightness).

### How many legs

Phones are noisy: two legs of the same APK often differ by 5 to 10 % in fps. Use at least 8 legs (4 pairs), and 16 for changes
under about 5 %. The order matters: in `ABBABAAB` every pair of legs (1+2, 3+4, ...) has one A and one B, so a slow drift over the run
(the room warming, the battery draining) hits both builds the same.

### Reading the output

One line per leg, then the summary:

    1 A 33.77 270.50 7.90 11.83 14.13 6 batt=355 soak=1min
    A: 4 legs: fps 34.35, GPU MHz 257.33, GPU Mcyc/f 7.38, render ms 11.24, game ms 11.65
    B: 4 legs: fps 38.69, GPU MHz 278.46, GPU Mcyc/f 7.04, render ms 8.31, game ms 8.30
    B vs A: fps +12.6 %, GPU Mcyc/f -4.6 %, render ms -26.1 %, game ms -28.7 %
    paired (4 pairs, mean change of B against A and its 95 % interval):
      fps         +14.5 %  [-35.1, +64.1]
      ...

- `fps`: every presented frame of the period. With the cap off this is what the phone can do at that spot.
- `GPU MHz`: the GPU clock the kernel reported (`nan` where the GPU driver exposes no load, as on some Mali phones: then read the
  thread times). If one build ran at a higher clock, its fps gain may be the clock and not the code.
- `GPU Mcyc/f`: GPU busy share x clock / fps, the GPU work per frame in millions of cycles. It does not move with the clock the
  governor picks, so it is the number to read for a GPU change.
- `render ms` and `game ms`: CPU time per free frame of the render thread and the game thread (see `[diag] perf_report` in
  `runtime/docs/CONFIG.md`). Read these for a CPU change.
- The paired lines compare each pair's B with its own A. When the 95 % interval does not contain 0 the line ends in `real`: that
  run can tell the change apart from noise. When it does contain 0 the run cannot, however large the mean looks (the example above:
  +14.5 % on average, but two pairs went the other way, -7 % and -14 %). Run more legs, or a second run in the opposite order (`ORDER=BAABABBA`), and
  sum both `legs.txt` files together (`cat a/legs.txt b/legs.txt > all.txt; perflog.py --sum all.txt`).

`perflog.py <log>` also reads a whole `pkp.log` (all of its perf lines) for a quick look at one session.

## Soak test

    WARP="<x y z heading>" tools/android/bench/soak.sh runs/soak

`ROUNDS` rounds (default 50, about 12 minutes) of walking, turning the camera and pressing buttons. After every round it checks that
the game process is the one that started and that a perf line came in the last 30 s (the picture still moves). `soak.txt` has one
line per round, with a picture every 10 rounds. Exit 0 and `PASS` when every round passed.

With `WARP` every round starts at that spot again and presses A there, then B twice to close whatever A opened. Choose a spot with
nothing that opens a menu next to it (no shop, terminal or character to talk to), an open building site or a field: an A press next
to a terminal would spend the rest of the run in its menu. Without `WARP` the soak never presses A, only B, since a walk with no
anchor sooner or later reaches something that opens a menu.
