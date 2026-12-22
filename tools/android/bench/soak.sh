#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Soak run: plays the installed build for ROUNDS rounds (default 50, about 12 minutes) of walking, turning the camera and button presses,
# and checks after every round that the game still runs (the same game process) and still presents frames (a perf line
# in the last 30 s).
#   soak.sh <out dir> [section.key=value | controls:section.key=value ...]
# With WARP="x y z heading" ([pkp] dev_teleport, turned on for the run) every round starts with a warp back to that spot, so the walk
# never drifts far from it, and A is pressed there (talk, pick up, use) followed by B twice, which closes whatever A opened. Pick a
# spot with nothing next to it that opens a menu (a shop or a terminal): A there would leave the rest of the run in that menu.
# Without WARP there is no A press at all, only B: the walk would sooner or later reach a menu.
# Writes <out>/soak.txt (one line per round), a picture every 10 rounds and <out>/pkp.log. Exit 0 when every round passed.
# The phone's pkp.ini and controls.ini are put back as they were when the run ends. FORCE=1 starts even when the game runs.
set -uo pipefail
here=$(cd "$(dirname "$0")" && pwd); . "$here/common.sh"
[ $# -ge 1 ] || { sed -n '3,12p' "$0"; exit 1; }
O=$1; shift; mkdir -p "$O"; : > "$O/soak.txt"
[ -z "$(game_pid)" ] || [ "${FORCE:-0}" = 1 ] || die "the game is running on the phone (FORCE=1 stops it)"
ini_backup; trap 'adb_ shell cat $LOG > "$O/pkp.log"; pad_stop; adb_ shell am force-stop $PKG; ini_restore' EXIT
pad_start; launch "$@" ${WARP:+pkp.dev_teleport=1}
if [ -n "${WARP:-}" ]; then stand_up || die "still seated (no testpos lines: does the build have [pkp] dev_teleport?)"; fi
pid=$(game_pid); n=$(log_count "$PERF_RE"); last=$SECONDS; rc=0
for k in $(seq 1 "${ROUNDS:-50}"); do
    if [ -n "${WARP:-}" ]; then
        warp "$WARP" || { say "round $k: no warp"; rc=1; break; }
        sleep 1; pad press A 400 wait 1500 press B 400 wait 800 press B 400 wait 800
    fi
    pad stick L 0.7 0.7 wait 2000 stick L -0.7 0.7 wait 2000 stick L 0 0 stick R 0.6 0 wait 2000 stick R 0 0 press B 400 wait 600
    [ $((k % 10)) = 0 ] && shot "$O/round$k.png"
    [ "$(game_pid)" = "$pid" ] || { echo "round $k: GAME GONE (pid $pid, now '$(game_pid)')" | tee -a "$O/soak.txt"; rc=1; break; }
    # a perf line every 10 s while frames are presented: none for 30 s means the picture froze
    m=$(log_count "$PERF_RE"); [ "${m:-0}" -gt "${n:-0}" ] && { n=$m; last=$SECONDS; }
    [ $((SECONDS - last)) -le 30 ] || { echo "round $k: no perf line for 30 s: frames stopped" | tee -a "$O/soak.txt"; rc=1; break; }
    echo "round $k: $(sh_ "grep -a '$PERF_RE' $LOG | tail -1" | sed -E 's/.*(perf: )/\1/' | cut -c1-160)" | tee -a "$O/soak.txt"
done
[ $rc = 0 ] && echo "PASS: ${ROUNDS:-50} rounds" || echo "FAIL"
exit $rc
