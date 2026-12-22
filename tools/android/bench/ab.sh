#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# A/B performance run of two APKs on one Android phone over adb (README.md in this folder says how to read it).
#   ab.sh <A.apk> <B.apk> <out dir> [section.key=value | controls:section.key=value ...]
# Each leg, in ORDER: installs the leg's APK (skipped when it is already installed), sets the keys (default: frame cap and dynamic
# resolution off, so the frame rate is not held at the cap), starts the game, enters the save's world, warps to WARP if set, heat
# soaks, keeps MEAS s of the runtime's perf lines and stops the game. Writes <out>/legs.txt (one line per leg) and prints the summary.
# The phone's pkp.ini and controls.ini are put back as they were when the run ends.
# Environment (and common.sh's):
#   ORDER        legs, default ABBABAAB (each pair of legs holds one A and one B, so drift over the run cancels out)
#   WARP         "x y z heading": the place to measure at; turns [pkp] dev_teleport on for the run (both builds need the option); unset:
#                where the save starts
#   PAD_AFTER    pad sequence after the warp, the same every leg (e.g. "stick R 0 1 wait 600 stick R 0 0" to tilt the camera)
#   WARMS        seconds at the spot before the heat soak check starts (default 40)
#   SOAK         at most this many minutes of heat soak (default 8): a leg starts measuring once the battery gains 0.3 C or less in a minute
#   MEAS         seconds of perf lines kept per leg (default 60: six 10 s lines)
#   FORCE=1      start even when the game is already running (it is stopped)
# Both APKs need the installed app's signing key and versionCode (install -r refuses a lower one); the last leg's APK stays installed.
set -uo pipefail
here=$(cd "$(dirname "$0")" && pwd); . "$here/common.sh"
[ $# -ge 3 ] || { sed -n '3,18p' "$0"; exit 1; }
A=$1 B=$2 O=$3; shift 3; keys=("$@"); [ $# -gt 0 ] || keys=(controls:display.fps_limit=0 controls:display.dynamic_resolution=0)
[ -z "${WARP:-}" ] || keys+=(pkp.dev_teleport=1)
ORDER=${ORDER:-ABBABAAB} WARMS=${WARMS:-40} SOAK=${SOAK:-8} MEAS=${MEAS:-60}
[[ $ORDER =~ ^[AB]+$ ]] || die "ORDER must be letters A and B"
[ -f "$A" ] && [ -f "$B" ] || die "APK not found"
[ -z "$(game_pid)" ] || [ "${FORCE:-0}" = 1 ] || die "the game is running on the phone (FORCE=1 stops it)"
mkdir -p "$O"; : > "$O/legs.txt"
ini_backup; trap 'pad_stop; adb_ shell am force-stop $PKG; ini_restore' EXIT
i=0
for leg in $(grep -o . <<<"$ORDER"); do i=$((i + 1))
    stop() { say "leg $i $leg: $1"; shot "$O/fail$i.png"; adb_ shell cat "$LOG" > "$O/pkp$i.log"; pad_stop; adb_ shell am force-stop "$PKG"; }
    apk=$A; [ "$leg" = B ] && apk=$B
    install_apk "$apk" || { say "leg $i: install failed"; break; }
    pad_start
    ( launch "${keys[@]}" ) || { stop "launch failed"; continue; }
    if [ -n "${WARP:-}" ]; then
        stand_up || { stop "still seated (no testpos lines: does the build have [pkp] dev_teleport?)"; continue; }
        warp "$WARP" || { stop "no warp"; continue; }
        sleep 2
    fi
    [ -n "${PAD_AFTER:-}" ] && pad $PAD_AFTER
    sleep 1; shot "$O/spot$i.png"   # the pad stays plugged in: without one the game shows its full touch controls
    sleep "$WARMS"; p=$(batt); k=0
    while [ $k -lt "$SOAK" ]; do sleep 60; k=$((k + 1)); q=$(batt); [ $((q - p)) -le 3 ] && break; p=$q; done
    t=$(batt); n0=$(log_count "$PERF_RE"); n0=${n0:-0}
    sleep "$MEAS"
    sh_ "grep -a '$PERF_RE' $LOG" | tail -n +$((n0 + 1)) > "$O/perf$i.txt"
    adb_ shell cat "$LOG" > "$O/pkp$i.log"; pad_stop; adb_ shell am force-stop "$PKG"; sleep 3
    echo "$i $leg $(python3 -I "$here/perflog.py" "$O/perf$i.txt") batt=$t soak=${k}min" | tee -a "$O/legs.txt"
done
python3 -I "$here/perflog.py" --sum "$O/legs.txt"
