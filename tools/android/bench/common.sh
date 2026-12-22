# SPDX-License-Identifier: GPL-3.0-or-later
# Shared helpers of the Android bench scripts (sourced by ab.sh and soak.sh). No root needed: everything goes through adb shell.
# Environment:
#   ANDROID_SERIAL   the phone to use (adb's own variable; needed when more than one is attached)
#   ADB              the adb binary (default: adb on PATH)
#   PKG              the app package (default org.recompia.pkp); the game runs in its ":game" process
#   DATA             the app's data folder on the phone (default /sdcard/Recompia)
#   TITLE_MARK       log text that says the title screen is up (default "title quit: prompt text set")
#   TITLE_WAIT       seconds from TITLE_MARK to the first A press (default 2: the title starts reading the pad about 1 s after it)
#   WORLD_MARK, WORLD_FADES   log text of a fade-in and how many of them mean the save's world is shown (default "solo fade in", 3)
ADB=${ADB:-adb}; PKG=${PKG:-org.recompia.pkp}; DATA=${DATA:-/sdcard/Recompia}; LOG=$DATA/logs/pkp.log
TITLE_MARK=${TITLE_MARK:-title quit: prompt text set}; WORLD_MARK=${WORLD_MARK:-solo fade in}; WORLD_FADES=${WORLD_FADES:-3}
PERF_RE='perf: [0-9.]* s: [0-9]* free frames'
PAD=$(mktemp -d)

say() { echo "[$(date +%T)] $*" >&2; }
die() { say "FAIL: $*"; exit 1; }
adb_() { "$ADB" ${ANDROID_SERIAL:+-s "$ANDROID_SERIAL"} "$@" </dev/null 3>&-; }   # 3>&-: an adb server it starts must not hold the pad's pipe
sha() { { sha256sum "$1" 2>/dev/null || shasum -a 256 "$1"; } | cut -c1-64; }
sh_() { adb_ shell "$@" | tr -d '\r'; }
game_pid() { sh_ pidof "$PKG:game"; }
batt() { sh_ dumpsys battery | sed -n 's/^  temperature: *//p'; }   # battery temperature in tenths of a degree C
shot() { adb_ exec-out screencap -p > "$1"; }
log_count() { sh_ "grep -a -c '$1' $LOG 2>/dev/null"; }
# wait_count <text> <at least> <seconds>: until the runtime log has that many lines with <text>
wait_count() { adb_ shell "i=0; while [ \$i -lt $3 ]; do c=\$(grep -a -c '$1' $LOG 2>/dev/null); [ \"\${c:-0}\" -ge $2 ] && exit 0; sleep 1; i=\$((i+1)); done; exit 1"; }
installed_sha() { local p; p=$(sh_ pm path "$PKG" | sed -n '1s/^package://p'); [ -n "$p" ] && sh_ sha256sum "$p" | cut -c1-64; }
# install_apk <apk>: installs unless the same APK is already on the phone, then checks the result
install_apk() {
    local want; want=$(sha "$1")
    [ "$(installed_sha)" = "$want" ] && return 0
    adb_ install -r "$1" 2>&1 | tail -1; [ "$(installed_sha)" = "$want" ]
}

# ini_set <section> <key> <value> [file]: one key of pkp.ini (or controls.ini) on the phone. ini_backup / ini_restore keep the two
# files as they were before the run (ab.sh and soak.sh restore them on exit).
ini_set() {
    local tmp; tmp=$(mktemp)
    adb_ pull "$DATA/${4:-pkp.ini}" "$tmp" >/dev/null 2>&1 || { rm -f "$tmp"; die "pull ${4:-pkp.ini}"; }
    python3 -I - "$tmp" "$1" "$2" "$3" <<'PY'
import re, sys
path, sec, key, val = sys.argv[1:5]
out, cur, done = [], None, False
for l in open(path, encoding="utf-8").read().splitlines():
    m = re.match(r"\s*\[([^\]]+)\]", l)
    if m:
        if cur == sec and not done:
            out.append(f"{key} = {val}"); done = True
        cur = m.group(1)
    elif cur == sec and re.match(rf"\s*{re.escape(key)}\s*=", l):
        if not done: out.append(f"{key} = {val}"); done = True
        continue
    out.append(l)
if not done:
    if cur != sec: out += ["", f"[{sec}]"]
    out.append(f"{key} = {val}")
open(path, "w", encoding="utf-8").write("\n".join(out) + "\n")
PY
    adb_ push "$tmp" "$DATA/${4:-pkp.ini}" >/dev/null 2>&1; local rc=$?; rm -f "$tmp"; [ $rc = 0 ] || die "push ${4:-pkp.ini}"
}
# A *.bench-bak left by a run that was killed holds the settings from before it: never overwrite it.
ini_backup() {
    local f; for f in pkp.ini controls.ini; do
        [ -z "$(sh_ "ls $DATA/$f.bench-bak 2>/dev/null")" ] || die "$DATA/$f.bench-bak exists: an earlier run did not finish. It holds the settings from before that run: put it back with  adb shell mv $DATA/$f.bench-bak $DATA/$f  (or delete it), then start again"
    done
    for f in pkp.ini controls.ini; do sh_ "[ ! -f $DATA/$f ] || cp $DATA/$f $DATA/$f.bench-bak"; done
}
ini_restore() { for f in pkp.ini controls.ini; do sh_ "[ ! -f $DATA/$f.bench-bak ] || mv $DATA/$f.bench-bak $DATA/$f"; done; }
# set_keys [section.key=value | controls:section.key=value ...]
set_keys() {
    local kv f k
    for kv in "$@"; do f=pkp.ini; case $kv in controls:*) kv=${kv#controls:}; f=controls.ini;; esac; k=${kv%%=*}
        ini_set "${k%%.*}" "${k#*.}" "${kv#*=}" $f; done
}

# Virtual pad: Android's /system/bin/uinput (the shell user may use it) registers an Xbox 360 USB pad, which Android and SDL treat as a
# real controller. `input keyevent` does not work for this: injected events carry device id -1 and SDL takes them as keyboard keys.
# pad_start registers it, pad_stop unplugs it; pad runs a sequence:
#   pad press A [ms] (held ms, default 400) | down A | up A | stick L|R x y (-1..1, y up) | wait ms     Buttons by Switch position: A east, B south,
#   X, Y, L, R, ZL, ZR, PLUS, MINUS, LS, RS, UP, DOWN, LEFT, RIGHT.
# The runtime reads the pad once per frame (every 33 to 50 ms on phones), so a press must be held longer than a few frames. uinput's
# own "delay" command does not hold it (the press reaches the kernel as a ~12 ms tap and most are lost): press is down, a host sleep, up.
# The shell holds the pipe's write end on fd 3 from pad_start to pad_stop.
pad_send() {
    kill -0 "$(cat "$PAD/reader" 2>/dev/null)" 2>/dev/null || { cat "$PAD/out" >&2 2>/dev/null; die "the virtual pad is gone (pad_start first)"; }
    echo "$1" >&3
}
pad_ev() { pad_send "{\"id\":1,\"command\":\"inject\",\"events\":[$1,0,0,0]}"; }   # appends SYN_REPORT
pad_start() {
    local i n0; n0=$(pads); [ "${n0:-0}" = 0 ] || say "pad_start: $n0 virtual pad(s) of these ids already listed"
    mkdir -p "$PAD"; mkfifo "$PAD/fifo"
    "$ADB" ${ANDROID_SERIAL:+-s "$ANDROID_SERIAL"} shell uinput - < "$PAD/fifo" > "$PAD/out" 2>&1 & echo $! > "$PAD/reader"
    exec 3>"$PAD/fifo"
    local a='{"code":%d,"info":{"value":0,"minimum":%d,"maximum":%d,"fuzz":%d,"flat":%d,"resolution":0}}' abs
    abs=$(printf "$a,$a,$a,$a,$a,$a,$a,$a" 0 -32768 32767 16 128 1 -32768 32767 16 128 3 -32768 32767 16 128 \
        4 -32768 32767 16 128 2 0 255 0 0 5 0 255 0 0 16 -1 1 0 0 17 -1 1 0 0)
    # UI_SET_EVBIT 100: EV_KEY, EV_ABS, EV_FF; UI_SET_KEYBIT 101; UI_SET_ABSBIT 103; UI_SET_FFBIT 107: FF_RUMBLE
    pad_send "{\"id\":1,\"command\":\"register\",\"name\":\"Microsoft X-Box 360 pad\",\"vid\":1118,\"pid\":654,\"bus\":\"usb\",\"configuration\":[{\"type\":100,\"data\":[1,3,21]},{\"type\":101,\"data\":[304,305,307,308,310,311,314,315,316,317,318]},{\"type\":103,\"data\":[0,1,2,3,4,5,16,17]},{\"type\":107,\"data\":[80]}],\"ff_effects_max\":1,\"abs_info\":[$abs]}"
    for i in 1 2 3 4 5 6 7 8 9 10; do   # adb start-up and Android's input scan take a few seconds on a busy phone
        sleep 1; [ "$(pads)" -gt "${n0:-0}" ] && return 0; done
    cat "$PAD/out" >&2; pad_stop; die "the virtual pad did not register"
}
# pad_stop closes the pipe first: uinput on the phone reads the end of its input, unregisters the pad and exits. Killing the adb client
# alone can leave it running on the phone, and the next pad_start then gets no pad.
pad_stop() {
    local i r; r=$(cat "$PAD/reader" 2>/dev/null)
    exec 3>&-
    for i in 1 2 3 4 5 6 7 8 9 10; do [ -n "$r" ] && kill -0 "$r" 2>/dev/null || break; sleep 0.5; done
    [ -n "$r" ] && kill "$r" 2>/dev/null; rm -rf "$PAD"
}
pads() { sh_ dumpsys input | grep -c 'Location: uinput:1:1118:654'; }
pad() {
    local c b v a
    s16() { awk -v v="$1" -v k="${2:-1}" 'BEGIN { v *= k; v = v > 1 ? 1 : v < -1 ? -1 : v; printf "%d", v * 32767 }'; }
    while [ $# -gt 0 ]; do c=$1; shift
        case $c in
            wait) sleep "$(awk -v m="$1" 'BEGIN { print m / 1000 }')"; shift ;;
            stick) a=0; [ "$1" = R ] && a=3; pad_ev "3,$a,$(s16 "$2"),3,$((a + 1)),$(s16 "$3" -1)"; shift 3 ;;   # evdev y grows down
            press|down|up) b=$1; shift; v=400; [ $c = press ] && [[ "${1:-}" =~ ^[0-9]+$ ]] && { v=$1; shift; }
                case $b in   # axis events: d-pad hat 16/17, triggers 2/5; keys: Switch A (east) = BTN_B 305, Switch B (south) = BTN_A 304
                    UP) a="3,17,-1" ;; DOWN) a="3,17,1" ;; LEFT) a="3,16,-1" ;; RIGHT) a="3,16,1" ;; ZL) a="3,2,255" ;; ZR) a="3,5,255" ;;
                    A) a="1,305,1" ;; B) a="1,304,1" ;; X) a="1,308,1" ;; Y) a="1,307,1" ;; L) a="1,310,1" ;; R) a="1,311,1" ;;
                    MINUS) a="1,314,1" ;; PLUS) a="1,315,1" ;; LS) a="1,317,1" ;; RS) a="1,318,1" ;; *) die "unknown button $b" ;;
                esac
                [ $c = up ] || pad_ev "$a"
                [ $c = press ] && sleep "$(awk -v m="$v" 'BEGIN { print m / 1000 }')"
                [ $c = down ] || pad_ev "${a%,*},0" ;;
            *) die "unknown pad command $c" ;;
        esac
    done
}

# launch [keys...]: sets the keys, starts the app from the launcher, taps Play and presses A on the title until the save's world is shown.
# Release builds do not export GameActivity, so the app is started the way a player does it.
ui_find() {   # centre "x y" of the first view whose text is $1
    adb_ exec-out uiautomator dump /dev/tty 2>/dev/null | python3 -I -c '
import re, sys, xml.etree.ElementTree as ET
m = re.search(r"<hierarchy.*</hierarchy>", sys.stdin.read(), re.S)
for n in ET.fromstring(m.group(0)).iter("node") if m else []:
    if sys.argv[1] in (n.get("text"), n.get("content-desc")):
        a, b, c, d = map(int, re.findall(r"\d+", n.get("bounds"))); print((a + c) // 2, (b + d) // 2); break' "$1"
}
launch() {
    local i xy
    adb_ shell am force-stop "$PKG"; set_keys "$@"
    adb_ shell input keyevent HOME; sleep 1; adb_ shell monkey -p "$PKG" -c android.intent.category.LAUNCHER 1 >/dev/null 2>&1
    for i in $(seq 1 20); do sleep 1; xy=$(ui_find Play); [ -n "$xy" ] && break; done
    [ -n "$xy" ] || die "no Play button"
    sh_ "rm -f $LOG $DATA/warp.txt"; adb_ shell input tap $xy   # a warp.txt left over would move the player at the first check
    for i in $(seq 1 30); do sleep 1; [ -n "$(game_pid)" ] && break; done
    [ -n "$(game_pid)" ] || die "the game did not start"
    wait_count "$TITLE_MARK" 1 120 || die "no title screen"; sleep "${TITLE_WAIT:-2}"
    for i in 1 2 3 4 5 6 7 8; do pad press A; wait_count "$WORLD_MARK" "$WORLD_FADES" 5 && break; done
    wait_count "$WORLD_MARK" "$WORLD_FADES" 60 || die "the world did not show"
    say "in the world, game pid $(game_pid)"
}

# Teleport ([pkp] dev_teleport = 1, runtime/docs/CONFIG.md "Teleport for tests"): the game logs "testpos: session bits .., stage N at
# x y z heading h" every 2 s and moves the player when $DATA/warp.txt changes ("x y z heading"), then logs "testpos: WARPED to ...".
pos() { sh_ "grep -a 'testpos: session' $LOG | tail -1" | grep -o ' at [-0-9. ]*'; }
stand_up() {   # a seat holds the player and takes them back after a warp: walk back until the logged position changes
    local p0 k; wait_count 'testpos: session' 1 10 || return 1; p0=$(pos)
    for k in 1 2 3 4 5; do pad stick L 0 -1 wait 1200 stick L 0 0; sleep 3; [ "$(pos)" != "$p0" ] && return 0; done
    return 1
}
warp() {   # warp "x y z heading"
    local n; n=$(log_count 'testpos: WARPED')
    sh_ "echo '$1' > $DATA/warp.txt"; wait_count 'testpos: WARPED' $((n + 1)) 30; local rc=$?; sh_ "rm -f $DATA/warp.txt"; return $rc
}
