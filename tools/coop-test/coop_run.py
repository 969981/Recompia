#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""One co-op test run from start to end, with nothing left behind (tools/coop-test/README.md).

Copies a seed world, starts the real server on the copy and the real co-op client without a picture for each player, runs a scenario,
closes everything the way a player and an operator do, keeps the logs and deletes the copy. The seed is only read. Developer builds
only (NXRT_TESTTOOLS): the console and the test bridge do the staging, the game's own code does the rest.

  python tools/coop-test/coop_run.py --game <game folder> --seed <world folder> [--players 2] [--scenario file.py] [--console "status"]

A scenario is a Python file with run(run), which gets the CoopRun below. Without one the smoke test runs: join, walk, use an ability.
"""
from __future__ import annotations

import argparse
import ctypes
import filecmp
import importlib.util
import json
import math
import os
import re
import shutil
import socket
import stat
import subprocess
import sys
import tempfile
import threading
import time
import traceback
from concurrent.futures import ThreadPoolExecutor
from ctypes import wintypes as W
from typing import Any, Callable

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from companion import CLIENT_GIB, FLOOR_GIB, BridgeClient, BridgeError, Companion, Failure, Process, free_commit, program, wait_for  # noqa: E402

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
RUNTIMES = (program("recompia_server_rt.dll"), program("recompia_world_rt.dll"))
SERVER_GIB = 4.5
STUCK = 75   # the server's exit code for a scene that is stuck with nobody connected
K32 = ctypes.WinDLL("kernel32", use_last_error=True) if os.name == "nt" else None


# ---- the machine ----

class Job:
    """One process-lifetime Windows job so every child ends with this script, however it ends.

    Shared across sequential CoopRun invocations in the same process: joining the calling process
    to a new KILL_ON_JOB_CLOSE job per run would nest jobs and leak handles (closing a job handle
    that contains the current process would terminate this process).
    """

    _lock = threading.Lock()
    _shared: "Job | None" = None
    handle: W.HANDLE

    def __new__(cls) -> "Job":
        return cls.shared()

    @classmethod
    def shared(cls) -> "Job":
        with cls._lock:
            if cls._shared is None:
                cls._shared = cls._create()
            return cls._shared

    @classmethod
    def _create(cls) -> "Job":
        class Basic(ctypes.Structure):
            _fields_ = [("a", ctypes.c_int64), ("b", ctypes.c_int64), ("flags", W.DWORD), ("c", ctypes.c_size_t), ("d", ctypes.c_size_t),
                        ("e", W.DWORD), ("f", ctypes.c_size_t), ("g", W.DWORD), ("h", W.DWORD)]

        class Extended(ctypes.Structure):
            _fields_ = [("basic", Basic), ("io", ctypes.c_uint64 * 6), ("memory", ctypes.c_size_t * 4)]

        K32.CreateJobObjectW.argtypes = [W.LPVOID, W.LPCWSTR]
        K32.CreateJobObjectW.restype = W.HANDLE
        K32.SetInformationJobObject.argtypes = [W.HANDLE, ctypes.c_int, W.LPVOID, W.DWORD]
        K32.SetInformationJobObject.restype = W.BOOL
        K32.AssignProcessToJobObject.argtypes = [W.HANDLE, W.HANDLE]
        K32.AssignProcessToJobObject.restype = W.BOOL
        K32.GetCurrentProcess.argtypes = []
        K32.GetCurrentProcess.restype = W.HANDLE
        K32.CloseHandle.argtypes = [W.HANDLE]
        K32.CloseHandle.restype = W.BOOL

        raw = K32.CreateJobObjectW(None, None)
        if not raw:
            raise Failure(f"no job object for the run's programs (error {ctypes.get_last_error()})")
        handle = W.HANDLE(raw)
        try:
            info = Extended()
            info.basic.flags = 0x2000   # JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE
            if not K32.SetInformationJobObject(handle, 9, ctypes.byref(info), ctypes.sizeof(info)):
                raise Failure(f"no job object for the run's programs (error {ctypes.get_last_error()})")
            # this process too: a child is in the job from its first moment
            if not K32.AssignProcessToJobObject(handle, K32.GetCurrentProcess()):
                raise Failure(f"this process cannot join the job (error {ctypes.get_last_error()})")
        except BaseException:
            K32.CloseHandle(handle)
            raise
        job = super().__new__(cls)
        job.handle = handle
        return job


def _is_link(path: str) -> bool:
    """True when path is a symlink or (on Windows) a junction / reparse point."""
    if os.path.islink(path):
        return True
    if hasattr(os.path, "isjunction") and os.path.isjunction(path):
        return True
    try:
        st = os.lstat(path)
    except OSError:
        return False
    return bool(getattr(st, "st_file_attributes", 0) & getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x400))


def _nearest_existing(path: str) -> str | None:
    cur = path
    while True:
        if os.path.lexists(cur):
            return cur
        parent = os.path.dirname(cur)
        if not parent or parent == cur:
            return None
        cur = parent


def _reserve_out_dir(path: str) -> str:
    """Reserve a fresh real directory for one run: exact path if absent/empty, else a new run- subdir."""
    for _ in range(2):
        if os.path.lexists(path):
            if _is_link(path):
                raise Failure(f"output folder '{path}' is a symlink or junction")
            if not os.path.isdir(path):
                raise Failure(f"output path '{path}' exists and is not a folder")
            try:
                entries = os.listdir(path)
            except OSError as e:
                raise Failure(f"cannot inspect output folder '{path}': {e}") from e
            if not entries:
                return path
            try:
                target = tempfile.mkdtemp(prefix="run-", dir=path)
            except OSError as e:
                raise Failure(f"cannot create run folder inside '{path}': {e}") from e
            if _is_link(target) or not os.path.isdir(target):
                raise Failure(f"output folder '{target}' is not a usable folder")
            return target

        ancestor = _nearest_existing(path)
        if ancestor is not None:
            if _is_link(ancestor):
                raise Failure(f"output folder '{path}' is inside a symlink or junction")
            if not os.path.isdir(ancestor):
                raise Failure(f"output path '{path}' has a non-folder ancestor '{ancestor}'")
        try:
            os.makedirs(path, exist_ok=False)
        except FileExistsError:
            continue
        except OSError as e:
            raise Failure(f"cannot create output folder '{path}': {e}") from e
        if _is_link(path) or not os.path.isdir(path):
            raise Failure(f"output folder '{path}' is not a usable folder")
        return path
    raise Failure(f"cannot reserve output folder '{path}'")


def _copy_exclusive(source: str, dest: str) -> None:
    """Copy a regular file to a new file at dest; never overwrite or follow a symlink."""
    try:
        with open(source, "rb") as rf, open(dest, "xb") as wf:
            shutil.copyfileobj(rf, wf)
    except FileExistsError as e:
        raise Failure(f"refusing to overwrite existing output '{dest}'") from e


def peak_gib(pid: int) -> float:
    """The most RAM a running process has had. (A job's own count leaves out the game's memory: it is a shared section.)"""
    class Counters(ctypes.Structure):
        _fields_ = [("cb", W.DWORD), ("faults", W.DWORD)] + [(n, ctypes.c_size_t) for n in ("peak", "now", "a", "b", "c", "d", "e", "f")]
    c, h = Counters(cb=ctypes.sizeof(Counters)), Process(pid).handle
    ok = h and K32.K32GetProcessMemoryInfo(W.HANDLE(h), ctypes.byref(c), c.cb)
    if h:
        K32.CloseHandle(W.HANDLE(h))
    return round(c.peak / 2**30, 1) if ok else 0.0


if os.name != "nt":
    from machine_posix import Job, peak_gib  # noqa: E402,F811


_LOOPBACK = socket.inet_ntoa(socket.INADDR_LOOPBACK.to_bytes(4, "big"))


def local_endpoint(port: int) -> str:
    return f"{_LOOPBACK}:{port}"


def free_port(kind: int = socket.SOCK_STREAM) -> int:
    with socket.socket(socket.AF_INET, kind) as s:
        s.bind((_LOOPBACK, 0))
        return s.getsockname()[1]


def world_players(world: str) -> list[dict[str, str]]:
    """The players the world has a named record of, those with a place in it first."""
    out = []
    path = os.path.join(world, "world-server", "players.txt")
    if os.path.isfile(path):
        with open(path, encoding="utf-8") as f:
            for line in f.read().splitlines()[1:]:
                v = line.split("\t")
                if len(v) >= 9 and v[-1]:
                    out.append({"uuid": v[0], "name": v[-1], "look": v[6], "placed": v[2:5] != ["0.000"] * 3})
    return sorted(out, key=lambda p: not p["placed"])


def world_account(world: str) -> str:
    """The account the world is saved under, not the one of the game folder's settings."""
    saves = os.path.join(world, "account")
    for uid in os.listdir(saves) if os.path.isdir(saves) else ():
        if os.path.isfile(os.path.join(saves, uid, "G00", "CMNDAT.BIN")):
            raw = bytes.fromhex(uid)   # the folder has each half's bytes the other way round
            return (raw[7::-1] + raw[:7:-1]).hex()
    raise Failure(f"no saved world in '{saves}'")


# ---- the server ----

class Server:
    def __init__(self, game: str, world: str, port: int, bridge_port: int, max_seconds: int) -> None:
        self.log = os.path.join(world, "world-server", "server.log")
        self.port, self.bridge_port = port, bridge_port
        env = {k: v for k, v in os.environ.items() if not k.upper().startswith(("NXRT_", "PKP_", "RECOMPIA_"))}
        env.update({   # as the launcher starts it, and the test bridge
            "NXRT_ALLOW_MULTIPLE": "1", "NXRT_BOOT_GFX": "null", "NXRT_AUDIO_SINK": "null", "NXRT_PLAY_CAPTURE_MOUSE": "0",
            "NXRT_DIAG_WATCHDOG_SECONDS": "86400", "NXRT_TEST_FREEZE_EXIT": "false", "NXRT_BOOT_MAX_SECONDS": str(max_seconds),
            "NXRT_FS_SAVE_DIR": world, "NXRT_PKP_WORLD_MODE": "server", "NXRT_MODS_OFF": "1", "NXRT_TEST_BRIDGE_PORT": str(bridge_port),
            "NXRT_ACCOUNT_UID": world_account(world), "NXRT_NET_CLOUD_SERVER": "",
        })
        self.out: list[str] = []
        self.p = subprocess.Popen([os.path.join(game, program("recompia-server.exe")), "--game", game, "--world", world, "--log", self.log],
                                  cwd=game, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                                  encoding="utf-8", errors="replace", bufsize=1)
        threading.Thread(target=self._read, daemon=True).start()
        self.b: BridgeClient | None = None

    def _read(self) -> None:
        for line in self.p.stdout:
            self.out.append(line.rstrip("\n"))

    def alive(self) -> bool:
        return self.p.poll() is None

    def wait_up(self, seconds: float) -> None:
        def up() -> bool:
            if not self.alive():
                raise Failure(f"the server ended by itself (exit code {self.p.returncode}); see server.log")
            return "bodies: stage up" in self.read_log()
        wait_for("the server's world to come up", seconds, up)

    def call(self, method: str, **params: Any) -> dict[str, Any]:
        """A test bridge call to the server."""
        if self.b is None:
            self.b = BridgeClient("server", self.bridge_port)
            self.b.connect(10, self.alive)
        return self.b.call(method, **params)

    def console(self, command: str, answer: str = "", seconds: float = 10) -> list[str]:
        """One console command. Returns what the console says from it on; answer: wait for a line that has this in it."""
        at = len(self.out)
        self.p.stdin.write(command + "\n")
        self.p.stdin.flush()
        wait_for(f"the console's answer to '{command}'", seconds, lambda: any(answer in line for line in self.out[at:]), 0.03)
        time.sleep(0.05)   # the rest of a longer answer
        return self.out[at:]

    def read_log(self) -> str:
        try:
            with open(self.log, encoding="utf-8", errors="replace") as f:
                return f.read()
        except OSError:
            return ""

    def wait_log(self, pattern: str, seconds: float = 10, since: int = 0) -> str:
        """The first log line after character `since` that the pattern is found in."""
        def look() -> str | None:
            m = re.search(rf"(?m)^.*(?:{pattern}).*$", self.read_log()[since:])
            return m.group(0) if m else None
        return wait_for(f"'{pattern}' in the server's log", seconds, look)

    def stop(self, seconds: float = 40) -> int:
        """The console's stop: saves the world and ends. Returns the exit code."""
        if self.alive():
            self.p.stdin.write("stop\n")
            self.p.stdin.flush()
        try:
            return self.p.wait(seconds)
        except subprocess.TimeoutExpired:
            raise Failure(f"the server did not end within {seconds:.0f} s after 'stop'") from None


# ---- the run ----

class CoopRun:
    """with CoopRun(game, seed) as run: run.server and run.players are up; the end is clean or a Failure."""

    def __init__(self, game: str, seed: str, players: int = 1, out: str | None = None, runtimes: str | None = None, max_seconds: int = 1800,
                 join: bool = True, keep: bool = False, quick: bool = False, area: int = 0,
                 experimental_four_players: bool = False) -> None:
        if not isinstance(experimental_four_players, bool):
            raise ValueError("experimental_four_players must be a bool")
        self.game, self.seed, self.wanted, self.join_now, self.keep = os.path.abspath(game), os.path.abspath(seed), players, join, keep
        self.out = os.path.abspath(out or os.path.join(REPO, "work", "coop-run"))
        self.runtimes, self.max_seconds, self.quick, self.area = runtimes, max_seconds, quick, area
        self.experimental_four_players = experimental_four_players
        self.memory: dict[str, float] = {}
        self.players: list[Companion] = []
        self.items: dict[str, Any] = {}     # a scenario's own results, kept in result.json however the run ends
        self._starts: list[argparse.Namespace] = []
        self._restarts = 0
        self.server: Server | None = None
        self.seconds: dict[str, float] = {}
        self.exit_codes: dict[str, int | None] = {}
        self.problems: list[str] = []
        self._collected: list[str] = []
        self._did_collect = False
        self._out_reserved = False
        self.folder = ""
        self.lock = threading.Lock()

    def _reserve_out(self) -> str:
        if self._out_reserved:
            if _is_link(self.out) or not os.path.isdir(self.out):
                raise Failure(f"output folder '{self.out}' is not a usable folder")
            return self.out
        self.out = _reserve_out_dir(self.out)
        self._out_reserved = True
        return self.out

    def _timed(self, name: str, act: Callable[[], Any]) -> Any:
        t = time.time()
        try:
            return act()
        finally:
            self.seconds[name] = round(time.time() - t, 1)

    def _check(self) -> None:
        self._reserve_out()
        if not os.path.isfile(os.path.join(self.seed, "server.toml")):
            raise Failure(f"no world in '{self.seed}' (--seed: the folder with server.toml)")
        for f in (program("recompia-server.exe"), program("recompia-world.exe"), *RUNTIMES):
            if not os.path.isfile(os.path.join(self.game, f)):
                raise Failure(f"no {f} in '{self.game}' (--game: an installation with co-op set up)")
        for f in RUNTIMES if self.runtimes else ():   # an update or the launcher may have put the release's own back
            new, there = os.path.join(self.runtimes, f), os.path.join(self.game, f)
            if not filecmp.cmp(new, there, shallow=False):
                shutil.copyfile(new, there)
                print(f"installed {f} from the build folder", flush=True)
        need = FLOOR_GIB + SERVER_GIB + CLIENT_GIB * self.wanted
        if free_commit() < need:
            raise Failure(f"only {free_commit():.1f} GiB of commit is free; this run needs {need:.1f}")

    def __enter__(self) -> "CoopRun":
        self._check()
        self.job = Job.shared()
        self.folder = tempfile.mkdtemp(prefix="coop-run-")
        try:
            self._start()
        except BaseException:
            self._end(False)
            raise
        return self

    def _start(self) -> None:
        world = os.path.join(self.folder, "world")
        shutil.copytree(self.seed, world, ignore=shutil.ignore_patterns("*.work.*", "*.log", "*.log.*", "backups"))
        os.makedirs(os.path.join(world, "world-server"), exist_ok=True)
        # Its own port, and never the seed's relay entry: that names a world other people may join.
        port = free_port(socket.SOCK_DGRAM)
        own = {"world_name": '"Test run"', "port": port, "relay": '""', "server_id": '""', "password": '""', "autosave_minutes": 0,
               "experimental_four_players": "true" if self.experimental_four_players else "false",
               "max_players": max(4 if self.experimental_four_players else 3, self.wanted)}
        toml = os.path.join(world, "server.toml")
        with open(toml, encoding="utf-8") as f:
            rest = [line for line in f.read().splitlines() if line.split("=")[0].strip().lower() not in own]
        with open(toml, "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join([f"{k} = {v}" for k, v in own.items()] + rest) + "\n")
        self.known = world_players(world)
        self.server = Server(self.game, world, port, free_port(), self.max_seconds)
        self._timed("server up", lambda: self.server.wait_up(120))
        if self.area:   # with nobody in the world yet
            self.server.console(f"travel {self.area}", "travel")
            self._timed("area", lambda: wait_for(f"area {self.area} to come up", 60, self._in_area))
        if self.join_now:
            self._timed("players in", lambda: self.join_all(self.wanted))

    def _in_area(self) -> bool:
        s = self.server.call("status")
        return s["stage_up"] and s["area"] == self.area

    def join_all(self, count: int) -> None:
        """Together: each start is mostly waiting."""
        with ThreadPoolExecutor(count) as pool:
            for started in [pool.submit(self.join) for _ in range(count)]:
                started.result()

    def join(self) -> Companion:
        """One more player: the next one the world knows."""
        with self.lock:
            n = len(self.players)
            if n >= len(self.known):
                raise Failure(f"the seed world knows only {len(self.known)} named players; play it with another one first")
            who = self.known[n]
            me = Companion(os.path.join(self.folder, f"player{n + 1}"))
            self.players.append(me)
            self._starts.append(argparse.Namespace(
                game=self.game, identity=None, player=who, name=who["name"], uid=who["uuid"], connect=local_endpoint(self.server.port),
                password="", bridge=free_port(), max_seconds=self.max_seconds, timeout=150))
        me.start(self._starts[n])
        return me

    def rejoin(self, i: int = 0) -> Companion:
        """The same player again, after it left."""
        me, args = self.players[i], self._starts[i]
        args.bridge, args.connect = free_port(), local_endpoint(self.server.port)
        me.start(args)
        return me

    def restart(self, edit: Callable[[str], None] | None = None) -> None:
        """Every player leaves, the server stops with its save and starts again on the same world. edit(world): changes between the two."""
        for p in self.players:
            if p.running():
                p.leave()
        port, code = self.server.port, self.server.stop()
        if code:
            raise Failure(f"the server ended with exit code {code} at the restart")
        if self.server.b:
            self.server.b.close()
        self._restarts += 1
        world = os.path.join(self.folder, "world")
        os.replace(self.server.log, os.path.join(self.folder, f"server.before-restart{self._restarts}.log"))   # the new one must not show old lines
        if edit:
            edit(world)
        self.server = Server(self.game, world, port, free_port(), self.max_seconds)
        self.server.wait_up(120)

    def __exit__(self, kind: Any, value: Any, tb: Any) -> bool:
        self._end(kind is None)
        return False

    def _end(self, clean: bool) -> None:
        """Clean: the players leave and the server stops; a problem there is a Failure. Otherwise as much of it as works."""
        problems = self.problems
        t = time.time()
        pids = {f"player{i}": p.proc.pid for i, p in enumerate(self.players, 1) if p.running()}
        if self.server and self.server.alive():
            pids["server"] = self.server.p.pid
        self.memory = {name: peak_gib(pid) for name, pid in pids.items()}
        for i, p in enumerate(self.players, 1):
            try:
                if p.running():
                    p.leave()
            except (Failure, BridgeError, OSError) as e:
                problems.append(f"player {i}: {e}")
                if p.running():
                    p.kill()
            self.exit_codes[f"player{i}"] = p.proc.code() if p.proc else None
        if self.server:
            try:
                if self.quick and clean and self.server.alive():
                    self.server.p.kill()
                    self.server.p.wait(10)
                code = 0 if self.quick and clean else self.server.stop()
                if code:
                    problems.append(f"the server ended with exit code {code}" + (" (a scene is stuck)" if code == STUCK else ""))
            except (Failure, OSError) as e:
                problems.append(str(e))
                self.server.p.kill()
                self.server.p.wait(10)
            self.exit_codes["server"] = None if self.quick and clean else self.server.p.returncode
            if self.server.b:
                self.server.b.close()
        self.seconds["close"] = round(time.time() - t, 1)
        try:
            self._collect()
        finally:
            if self.keep:
                print(f"kept {self.folder}", flush=True)
            elif self.folder:
                wait_for("the run's folder to be deleted", 10, self._delete)
        if clean and problems:
            raise Failure("; ".join(problems))

    def _delete(self) -> bool:
        shutil.rmtree(self.folder, ignore_errors=True)
        return not os.path.exists(self.folder)

    def _collect(self) -> None:
        """Copy this run's logs into its fresh output directory using exclusive file creation."""
        out_dir = self._reserve_out()
        self._collected = []
        self._did_collect = True
        logs = [(self.server.log, "server.log")] * bool(self.server) + [(p.log, f"player{i}.log") for i, p in enumerate(self.players, 1)]
        logs += [(os.path.join(self.folder, f"server.before-restart{n}.log"), f"server.before-restart{n}.log") for n in range(1, self._restarts + 1)]
        logs += [(f"{p.log}.{n}", f"player{i}.earlier{n}.log") for i, p in enumerate(self.players, 1) for n in (1, 2)]
        for source, name in logs:
            if not _is_link(source) and os.path.isfile(source):
                _copy_exclusive(source, os.path.join(out_dir, name))
                self._collected.append(name)

    def alarms(self) -> list[str]:
        """The lines of this run's collected logs that a good run does not have."""
        bad = re.compile(r"GUEST BREAK|HOST EXCEPTION|a hook point is missing|write-wall VIOLATION|logic-wall VIOLATION|"
                         r"STATE ALARM|state alarm|state-alarm (?:slot=|\(client\))")
        if not self._did_collect or not self._out_reserved or _is_link(self.out) or not os.path.isdir(self.out):
            return []
        try:
            entries = os.listdir(self.out)
        except OSError:
            return []
        names = set(self._collected) | {n for n in entries if n == "bot.log" or (n.startswith("bot-") and n.endswith(".log"))}
        out = []
        for name in sorted(names):
            path = os.path.join(self.out, name)
            if _is_link(path) or not os.path.isfile(path):
                continue
            with open(path, encoding="utf-8", errors="replace") as f:
                out += [f"{name}: {line.strip()[:200]}" for line in f if bad.search(line)]
        return out


# ---- the smoke test ----

def smoke(run: CoopRun) -> dict[str, Any]:
    """Every player is seen by the server, walks a little and uses one ability, and the server sees both."""
    server, seen = run.server, {}
    server.call("status")
    for i, p in enumerate(run.players, 1):
        slot = p.status()["member"]

        def place() -> tuple[float, float]:   # as the server has it
            q = next((q for q in server.call("pos")["players"] if q["slot"] == slot), None)
            if q is None:
                raise Failure(f"the server has no player in slot {slot}")
            return q["x"], q["z"]
        before = place()
        for x, y in ((0, 1), (1, 0), (0, -1), (-1, 0)):   # one of them is not a wall
            p.call("pad.stick", lx=x * 32000, ly=y * 32000, frames=30)
            time.sleep(1.2)
            if math.dist(before, place()) > 50:
                break
        moved = math.dist(before, place())
        if moved <= 50:
            raise Failure(f"player {i} did not move for the server ({moved:.0f})")
        since = len(server.read_log())
        ability = p.call("ability")["current"]
        p.press("ZR", 15)
        line = server.wait_log(rf"activity .*slot={slot} side=server AbilityCredit .*move={ability}\b", 8, since)
        seen[f"player{i}"] = {"slot": slot, "moved": round(moved), "ability": ability, "server": line[:200]}
    return seen


def main() -> None:
    ap = argparse.ArgumentParser(description="One co-op test run with the real server and real clients without a picture.")
    ap.add_argument("--game", default=os.environ.get("COOP_TEST_GAME"), help="the installed game folder (or COOP_TEST_GAME)")
    ap.add_argument("--seed", default=os.environ.get("COOP_TEST_SEED"), help="the world folder to copy (or COOP_TEST_SEED); never written to")
    ap.add_argument("--players", type=int, default=1)
    ap.add_argument("--runtimes", help="build folder with the two runtime DLLs: put into --game first when they differ")
    ap.add_argument("--scenario", help="a Python file with run(run); default: the smoke test")
    ap.add_argument("--console", action="append", default=[], help="a console command before the scenario (more than one: repeat)")
    ap.add_argument("--out", help="folder for this run's logs and result.json (default: work/coop-run); uses a fresh run- subfolder when non-empty")
    ap.add_argument("--area", type=int, default=0, help="the area the world goes to before anybody joins (the numbers of the console's travel)")
    ap.add_argument("--quick", action="store_true", help="end the server without its last save (the world is thrown away anyway); says nothing about a clean end")
    ap.add_argument("--keep", action="store_true", help="keep the copied world")
    a = ap.parse_args()
    if not a.game or not a.seed:
        ap.error("--game and --seed are needed")
    act = smoke
    if a.scenario:
        sys.path.insert(0, os.path.dirname(os.path.abspath(a.scenario)))   # what scenarios share
        spec = importlib.util.spec_from_file_location("scenario", a.scenario)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        act = module.run
    t0, result = time.time(), {"ok": False}
    run = CoopRun(a.game, a.seed, a.players, a.out, a.runtimes, keep=a.keep, quick=a.quick, area=a.area)
    try:
        with run:
            for command in a.console:
                print("\n".join(run.server.console(command)), flush=True)
            result["result"] = run._timed("scenario", lambda: act(run))
        result["ok"] = not any(i.get("result") == "failed" for i in run.items.values())
    except (Failure, BridgeError, OSError) as e:
        result["error"] = str(e)
    except Exception:   # a fault of the scenario itself
        result["error"] = traceback.format_exc()
    if run._out_reserved and os.path.isdir(run.out) and not _is_link(run.out):   # also after a failure
        result["alarms"] = run.alarms()
        result["ok"] = result["ok"] and not result["alarms"]
    result.update(items=run.items, problems=run.problems, exit_codes=run.exit_codes, seconds={**run.seconds, "all": round(time.time() - t0, 1)},
                  peak_ram_gib=run.memory, logs=run.out)
    try:
        out_dir = run._reserve_out()
        result["logs"] = out_dir
        result_path = os.path.join(out_dir, "result.json")
        with open(result_path, "x", encoding="utf-8") as f:
            json.dump(result, f, indent=1)
    except (Failure, OSError) as e:
        result["ok"] = False
        result.setdefault("error", str(e))
    print(json.dumps(result, indent=1), flush=True)
    sys.exit(0 if result["ok"] else 1)


if __name__ == "__main__":
    main()
