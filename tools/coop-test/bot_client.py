#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Helper for launching, commanding, and cleanly stopping pkp_world_bot.exe."""
from __future__ import annotations

import ctypes
import math
import os
import re
import subprocess
import sys
from ctypes import wintypes as W
from typing import Any, Sequence

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from companion import Failure, PerfInfo, wait_for  # noqa: E402
from coop_run import REPO  # noqa: E402
from companion import program  # noqa: E402
if os.name != "nt":
    import machine_posix  # noqa: E402

MIN_PHYS_GIB = 8.0
TH32CS_SNAPPROCESS = 0x00000002
ERROR_NO_MORE_FILES = 18
INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value
GAME_EXES = frozenset({
    "recompia-server.exe", "recompia-world.exe", "recompia-launcher.exe", "pkp.exe", "pkp_world_bot.exe",
})
_RE_JOINED = re.compile(r"joined session [0-9a-fA-F]+ as slot (\d+)\b")
_RE_FIRST_POS = re.compile(r"first position -?[0-9.]+ -?[0-9.]+ -?[0-9.]+")
_RE_ERR = re.compile(r"(?:cannot connect to \S+:.*|connection over:.*|no build line in .*|welcome does not parse:.*)")


class PROCESSENTRY32W(ctypes.Structure):
    _fields_ = [
        ("dwSize", W.DWORD), ("cntUsage", W.DWORD), ("th32ProcessID", W.DWORD),
        ("th32DefaultHeapID", ctypes.c_size_t), ("th32ModuleID", W.DWORD), ("cntThreads", W.DWORD),
        ("th32ParentProcessID", W.DWORD), ("pcPriClassBase", W.LONG), ("dwFlags", W.DWORD), ("szExeFile", W.WCHAR * 260),
    ]


def _configure_toolhelp(k32: Any) -> None:
    k32.CreateToolhelp32Snapshot.argtypes = [W.DWORD, W.DWORD]
    k32.CreateToolhelp32Snapshot.restype = W.HANDLE
    k32.Process32FirstW.argtypes = [W.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
    k32.Process32FirstW.restype = W.BOOL
    k32.Process32NextW.argtypes = [W.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
    k32.Process32NextW.restype = W.BOOL
    k32.CloseHandle.argtypes = [W.HANDLE]
    k32.CloseHandle.restype = W.BOOL


K32 = ctypes.WinDLL("kernel32", use_last_error=True) if os.name == "nt" else None
if K32 is not None:
    _configure_toolhelp(K32)


class SlotMixupError(Failure):
    """Raised when server pos reports conflicting slot and member indices."""


def avail_phys_gib() -> float:
    if os.name != "nt":
        return machine_posix.available_gib()
    info = PerfInfo(cb=ctypes.sizeof(PerfInfo))
    if not ctypes.WinDLL("psapi").GetPerformanceInfo(ctypes.byref(info), info.cb):
        raise Failure("could not query available physical RAM")
    return info.avail * info.page / 2**30


def _win32_error_detail(err: int) -> str:
    if not err:
        return "Win32 error 0 (no error code set)"
    msg = ctypes.FormatError(err).strip() if hasattr(ctypes, "FormatError") else ""
    return f"Win32 error {err} ({msg})" if msg else f"Win32 error {err}"


def running_game_exes() -> list[str]:
    if os.name != "nt":
        return machine_posix.running(GAME_EXES)
    if K32 is None:
        raise Failure(
            "preflight failed: kernel32 is unavailable; cannot verify running game/server processes"
        )

    ctypes.set_last_error(0)
    snap = K32.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
    if not snap or snap == INVALID_HANDLE_VALUE:
        err = ctypes.get_last_error()
        raise Failure(
            f"preflight failed: CreateToolhelp32Snapshot failed ({_win32_error_detail(err)}); "
            "cannot verify running game/server processes — check permissions or retry"
        )
    found: set[str] = set()
    try:
        e = PROCESSENTRY32W(dwSize=ctypes.sizeof(PROCESSENTRY32W))
        ctypes.set_last_error(0)
        if not K32.Process32FirstW(snap, ctypes.byref(e)):
            err = ctypes.get_last_error()
            if err != ERROR_NO_MORE_FILES:
                raise Failure(
                    f"preflight failed: Process32FirstW failed ({_win32_error_detail(err)}); "
                    "cannot verify running game/server processes — check permissions or retry"
                )
            return []
        my_pid = os.getpid()
        while True:
            exe = e.szExeFile.lower()
            if e.th32ProcessID != my_pid and exe in GAME_EXES:
                found.add(exe)
            ctypes.set_last_error(0)
            if not K32.Process32NextW(snap, ctypes.byref(e)):
                err = ctypes.get_last_error()
                if err != ERROR_NO_MORE_FILES:
                    raise Failure(
                        f"preflight failed: Process32NextW failed ({_win32_error_detail(err)}); "
                        "cannot verify running game/server processes — check permissions or retry"
                    )
                break
    finally:
        K32.CloseHandle(snap)
    return sorted(found)


def preflight(min_phys_gib: float = MIN_PHYS_GIB) -> float:
    busy = running_game_exes()
    if busy:
        raise Failure("game/server process already running: " + ", ".join(busy))
    need, avail = max(MIN_PHYS_GIB, float(min_phys_gib)), avail_phys_gib()
    if avail < need:
        raise Failure(f"physical RAM guard: {avail:.2f} GiB available; need >= {need:.2f} GiB")
    return avail


def find_bot(explicit: str | None = None, game: str | None = None) -> str:
    paths = [p for p in (explicit, os.environ.get("COOP_TEST_BOT")) if p] + [
        os.path.join(REPO, "game-build", "build", "coop300", "runtime", "games", "pkp", program("pkp_world_bot.exe")),
        os.path.join(REPO, "game-build", "build", "coop300", program("pkp_world_bot.exe")),
    ] + ([os.path.join(os.path.abspath(game), program("pkp_world_bot.exe"))] if game else [])
    for p in paths:
        if os.path.isfile(os.path.abspath(p)):
            return os.path.abspath(p)
    raise Failure("pkp_world_bot.exe not found (pass --bot or set COOP_TEST_BOT)")


def _finite_number(val: Any) -> bool:
    return not isinstance(val, bool) and isinstance(val, (int, float)) and math.isfinite(val)


def extract_player_pos(pos_resp: dict[str, Any], slot: int) -> dict[str, Any] | None:
    """Return the validated player entry for `slot` from a server `pos` response, or None if absent.

    Raises SlotMixupError if slot and member disagree or collide across entries, and Failure if
    the response or matched entry has missing/non-finite coordinates.
    """
    if isinstance(slot, bool) or not isinstance(slot, int) or slot < 0:
        raise Failure(f"invalid player slot: {slot!r}")
    if not isinstance(pos_resp, dict):
        raise Failure(f"unexpected pos response type: {type(pos_resp).__name__}")
    players = pos_resp.get("players")
    if not isinstance(players, list):
        raise Failure("pos response missing players list")

    by_slot = [p for p in players if isinstance(p, dict) and p.get("slot") == slot]
    by_member = [p for p in players if isinstance(p, dict) and p.get("member") == slot]
    if len(by_slot) > 1:
        raise SlotMixupError(f"duplicate player entries for slot {slot}")
    if not by_slot:
        if by_member:
            raise SlotMixupError(
                f"slot/member mixup: slot {slot} absent, but slot {by_member[0].get('slot')} reports member={slot}"
            )
        return None

    entry = by_slot[0]
    member = entry.get("member")
    if member is not None and member != 0xFF and member != slot:
        raise SlotMixupError(f"slot/member mixup for slot {slot}: entry reports member={member}")
    other_member = [p for p in by_member if p is not entry and p.get("slot") != slot]
    if other_member:
        raise SlotMixupError(
            f"slot/member mixup: slot {slot} also claimed as member by slot {other_member[0].get('slot')}"
        )
    for axis in ("x", "y", "z"):
        if not _finite_number(entry.get(axis)):
            raise Failure(f"player position for slot {slot} has missing or non-finite {axis}: {entry.get(axis)!r}")
    return entry


def player_pos(server: Any, slot: int) -> dict[str, Any] | None:
    return extract_player_pos(server.call("pos"), slot)


class BotProcess:
    """One pkp_world_bot.exe process controlled by appending lines to bot.cmds."""

    def __init__(self, bot_exe: str, server_addr: str, builds_log: str, work_dir: str,
                 name: str = "ProbeBot", path: str = "circle", radius: float = 200.0,
                 speed: float = 300.0, init_cmds: Sequence[str] = ()) -> None:
        self.name = name
        self.path = path
        self.radius = float(radius)
        self.speed = float(speed)
        self.slot: int | None = None
        self.work_dir = os.path.abspath(work_dir)
        os.makedirs(self.work_dir, exist_ok=True)
        self.cmds_path = os.path.join(self.work_dir, "bot.cmds")
        self.log_path = os.path.join(self.work_dir, "bot.log")
        with open(self.cmds_path, "w", encoding="utf-8", newline="\n") as f:
            for c in init_cmds:
                f.write(c.rstrip("\r\n") + "\n")
        cmd = [os.path.abspath(bot_exe), "--server", server_addr, "--name", name, "--builds", builds_log,
               "--cmds", self.cmds_path, "--log", self.log_path, "--path", path, "--radius", f"{self.radius:.1f}",
               "--speed", f"{self.speed:.1f}"]
        self.proc = subprocess.Popen(cmd, cwd=self.work_dir, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def __enter__(self) -> "BotProcess":
        return self

    def __exit__(self, *_: Any) -> bool:
        self.stop()
        return False

    def alive(self) -> bool:
        return self.proc.poll() is None

    def returncode(self) -> int | None:
        return self.proc.poll()

    def send(self, command: str) -> None:
        with open(self.cmds_path, "a", encoding="utf-8", newline="\n") as f:
            f.write(command.rstrip("\r\n") + "\n")
            f.flush()

    def still(self) -> None:
        self.send("still")

    def walk(self) -> None:
        self.send("walk")

    def read_log(self) -> str:
        try:
            with open(self.log_path, encoding="utf-8", errors="replace") as f:
                return f.read()
        except OSError:
            return ""

    def wait_ready(self, server: Any, timeout_s: float = 45.0) -> tuple[int, dict[str, Any]]:
        def check() -> tuple[int, dict[str, Any]] | None:
            if not server.alive():
                raise Failure("server exited while waiting for bot join")
            text = self.read_log()
            if err := _RE_ERR.search(text):
                raise Failure(f"bot connection failed: {err.group(0)[:200]}")
            if not self.alive():
                raise Failure(f"bot exited before joining (exit code {self.proc.returncode})")
            matches = list(_RE_JOINED.finditer(text))
            if matches and _RE_FIRST_POS.search(text):
                slot = int(matches[-1].group(1))
                if (pos := player_pos(server, slot)) is not None:
                    self.slot = slot
                    return slot, pos
            return None
        return wait_for("bot join slot and server pos", timeout_s, check, step=0.2)

    def stop(self, timeout_s: float = 15.0) -> int | None:
        if not self.alive():
            return self.proc.returncode
        try:
            self.send("quit")
        except OSError:
            pass
        try:
            return self.proc.wait(timeout=timeout_s)
        except subprocess.TimeoutExpired:
            self.proc.terminate()
            try:
                return self.proc.wait(timeout=5.0)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                return self.proc.wait(timeout=5.0)
