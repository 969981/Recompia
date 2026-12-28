# SPDX-License-Identifier: GPL-3.0-or-later
"""What the co-op test tools need from the machine on Linux: the same names companion.py and coop_run.py have for Windows."""
from __future__ import annotations

import os
import signal
import subprocess
import sys
from typing import Any


def program(name: str) -> str:
    """The name a program or runtime has here: recompia-server.exe -> recompia-server, x_rt.dll -> libx_rt.so."""
    base, ext = os.path.splitext(name)
    return base if ext == ".exe" else f"lib{base}.so" if ext == ".dll" else name


def _field(path: str, name: str) -> int:
    with open(path, encoding="ascii", errors="replace") as f:
        for line in f:
            if line.startswith(name + ":"):
                return int(line.split()[1])
    return 0


def available_gib() -> float:
    return _field("/proc/meminfo", "MemAvailable") / 2**20


def peak_gib(pid: int) -> float:
    try:
        return round(_field(f"/proc/{pid}/status", "VmHWM") / 2**20, 1)
    except OSError:
        return 0.0


def _stat(pid: int) -> tuple[str, int] | None:
    """State letter and start time."""
    try:
        with open(f"/proc/{pid}/stat", encoding="ascii", errors="replace") as f:
            v = f.read().rpartition(")")[2].split()
        return v[0], int(v[19])
    except (OSError, IndexError, ValueError):
        return None


def running(names: frozenset[str]) -> list[str]:
    """Which of these programs run now."""
    want, found = {program(n)[:15]: program(n) for n in names}, set()   # comm holds 15 characters
    for pid in filter(str.isdigit, os.listdir("/proc")):
        try:
            with open(f"/proc/{pid}/comm", encoding="utf-8", errors="replace") as f:
                name = f.read().strip()
        except OSError:
            continue
        s = _stat(int(pid))
        if name in want and s and s[0] != "Z":
            found.add(want[name])
    return sorted(found)


class Process:
    """A process by ID and start time: a reused ID is never touched."""

    def __init__(self, pid: int, created: int | None = None, child: "subprocess.Popen[Any] | None" = None) -> None:
        self.pid, self.child = pid, child
        s = _stat(pid)
        self.created = s[1] if s else 0
        self.gone = s is None or (created is not None and self.created != created)

    @classmethod
    def of(cls, child: "subprocess.Popen[Any]") -> "Process":
        return cls(child.pid, child=child)

    def alive(self) -> bool:
        if self.child is not None:
            return self.child.poll() is None
        s = None if self.gone else _stat(self.pid)
        return s is not None and s[1] == self.created and s[0] != "Z"

    def code(self) -> int | None:
        return self.child.poll() if self.child is not None else None

    def kill(self) -> None:
        if self.alive():
            os.kill(self.pid, signal.SIGKILL)


class Job:
    """A stopped run cleans up after itself: SIGTERM ends it like an error does. Start long runs with systemd-run, which ends the rest."""
    _shared: "Job | None" = None

    @classmethod
    def shared(cls) -> "Job":
        if cls._shared is None:
            cls._shared = cls()
            signal.signal(signal.SIGTERM, lambda *_: sys.exit(143))
        return cls._shared
