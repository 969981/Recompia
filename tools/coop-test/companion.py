#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The second player of a two-player co-op test: the real co-op client without a picture (tools/coop-test/README.md).

It drives the client over the test bridge with controller input only, so the server and player 1 see an ordinary player. Developer
builds only (NXRT_TESTTOOLS). Each command connects, acts, prints one JSON line and ends; `start` leaves the client running.
"""
from __future__ import annotations

import argparse
import ctypes
import json
import math
import os
import re
import shutil
import subprocess
import sys
import time
from ctypes import wintypes as W
from typing import Any, Callable

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "world-diff"))
from bridge import BridgeClient, BridgeError  # noqa: E402

# free commit kept at all times (COOP_TEST_FLOOR_GIB: less on a PC nobody uses, never under 2); what one client without a picture takes
FLOOR_GIB, CLIENT_GIB = max(2.0, float(os.environ.get("COOP_TEST_FLOOR_GIB") or 4.0)), 4.8
TAP = 6                            # frames of a button tap at 30 fps
SEATED = 4                         # status "mode" while sitting
BAG_GRID_SLOTS = 120               # main bag grid slots 0..119 (core/pkp_layout.h kBagSlots)
BAG_PAGE_SLOTS = 30                # 3 rows of 10 per bag page (kBagPageSlots)
BAG_COLS = 10                      # selector 0 columns on the bag screen (kHandySlots)
HANDY_SLOT0 = 120                  # handy bag row slots 120..129 (kHandySlot0 = 0x78)
HANDY_SLOTS = 10                   # handy bag row slots (kHandySlots)
BAG_WHOLE_SLOTS = HANDY_SLOT0 + HANDY_SLOTS
_BAG_CURSOR_INTS = ("index", "page", "grid_first", "grid_last", "handy_first", "handy_last")
_BAG_CURSOR_BOOLS = ("browsing", "input_off")
_WORLD_CLEAR_FLAGS = ("menu_up", "loading", "fade_out", "fade_busy", "input_locked")
K32 = ctypes.WinDLL("kernel32", use_last_error=True) if os.name == "nt" else None


class Failure(RuntimeError):
    pass


# ---- the machine and the process ----

class PerfInfo(ctypes.Structure):
    _fields_ = [("cb", W.DWORD)] + [(n, ctypes.c_size_t) for n in (
        "commit", "limit", "peak", "phys", "avail", "cache", "k", "kp", "kn", "page")] + [(n, W.DWORD) for n in ("h", "p", "t")]


def free_commit() -> float:
    info = PerfInfo(cb=ctypes.sizeof(PerfInfo))
    ctypes.WinDLL("psapi").GetPerformanceInfo(ctypes.byref(info), info.cb)
    return (info.limit - info.commit) * info.page / 2**30


class Process:
    """A process by ID and creation time: a reused ID is never touched."""

    def __init__(self, pid: int, created: int | None = None) -> None:
        self.pid = pid
        K32.OpenProcess.restype = W.HANDLE
        self.handle = K32.OpenProcess(0x1 | 0x1000 | 0x100000, False, pid)   # terminate, query, wait
        self.created = self._creation() if self.handle else 0
        if created is not None and self.created != created:
            self.handle = None

    @classmethod
    def of(cls, child: "subprocess.Popen[Any]") -> "Process":
        return cls(child.pid)

    def _creation(self) -> int:
        t = [W.FILETIME() for _ in range(4)]
        K32.GetProcessTimes(W.HANDLE(self.handle), *[ctypes.byref(x) for x in t])
        return t[0].dwHighDateTime << 32 | t[0].dwLowDateTime

    def alive(self) -> bool:
        return bool(self.handle) and K32.WaitForSingleObject(W.HANDLE(self.handle), 0) == 0x102

    def code(self) -> int | None:
        c = W.DWORD()
        return c.value if self.handle and K32.GetExitCodeProcess(W.HANDLE(self.handle), ctypes.byref(c)) else None

    def kill(self) -> None:
        K32.TerminateProcess(W.HANDLE(self.handle), 1)


def program(name: str) -> str:
    """A program's or runtime's file name on this system, from the Windows one."""
    return name


if os.name != "nt":
    from machine_posix import Process, available_gib as free_commit, program  # noqa: E402,F811


def wait_for(what: str, seconds: float, test: Callable[[], Any], step: float = 0.1) -> Any:
    end = time.time() + seconds
    while True:
        value = test()
        if value:
            return value
        if time.time() > end:
            raise Failure(f"gave up after {seconds:.0f} s waiting for {what}")
        time.sleep(step)


def _is_int(v: Any) -> bool:
    return isinstance(v, int) and not isinstance(v, bool)


def is_world_screen(ui: Any) -> bool:
    return (
        isinstance(ui, dict)
        and ui.get("kind") == "none"
        and all(ui.get(k) is False for k in _WORLD_CLEAR_FLAGS)
    )


def _bag_row_col(index: int, bc: dict[str, Any]) -> tuple[int, int]:
    """Row and column of selector 0 `index` on the Bag screen (10 columns; handy row sits below the grid)."""
    hf, hl = bc["handy_first"], bc["handy_last"]
    gf, gl = bc["grid_first"], bc["grid_last"]
    if hf >= 0 and hf <= index <= hl:
        grid_rows = ((gl - gf) // BAG_COLS + 1) if (gf >= 0 and gl >= gf) else 0
        base_row = (gf // BAG_COLS) if gf >= 0 else 0
        return base_row + grid_rows, index - hf
    return index // BAG_COLS, index % BAG_COLS


def _bag_target_index(slot: int, bc: dict[str, Any]) -> int:
    """Map bag slot 0..129 to live selector 0 index on the open Bag screen (pkp_touch_map_entries.cpp)."""
    if slot >= HANDY_SLOT0:
        hf, hl = bc["handy_first"], bc["handy_last"]
        if hf < 0 or hl < hf:
            raise Failure(f"bag has no handy row for slot {slot}: {bc}")
        want = hf + (slot - HANDY_SLOT0)
        if want > hl:
            raise Failure(f"handy slot {slot} maps to index {want} outside [{hf}..{hl}]: {bc}")
        return want
    gf, gl = bc["grid_first"], bc["grid_last"]
    if gf < 0 or gl < gf:
        raise Failure(f"bag has no grid range for slot {slot}: {bc}")
    offset = slot % BAG_PAGE_SLOTS
    want = gf + offset
    if want > gl:
        raise Failure(
            f"bag slot {slot} (page {slot // BAG_PAGE_SLOTS}, offset {offset}) maps to index {want} "
            f"outside grid [{gf}..{gl}]: {bc}"
        )
    return want


# ---- the companion ----

class Companion:
    def __init__(self, home: str) -> None:
        self.home = os.path.abspath(home)
        self.state_path = os.path.join(self.home, "companion.json")
        self.state: dict[str, Any] = {}
        if os.path.isfile(self.state_path):
            with open(self.state_path, encoding="utf-8") as f:
                self.state = json.load(f)
        self.proc = Process(self.state["pid"], self.state["created"]) if self.state.get("pid") else None
        self.b: BridgeClient | None = None

    @property
    def log(self) -> str:
        return os.path.join(self.home, "client.log")

    def running(self) -> bool:
        return self.proc is not None and self.proc.alive()

    def bridge(self) -> BridgeClient:
        if not self.running():
            raise Failure("the companion is not running (start it first)")
        if self.b is None:
            self.b = BridgeClient("companion", self.state["bridge"])
            self.b.connect(30, self.running)
        return self.b

    def call(self, method: str, **params: Any) -> dict[str, Any]:
        return self.bridge().call(method, **params)

    # -- start and end --

    def start(self, args: argparse.Namespace) -> dict[str, Any]:
        if self.running():
            raise Failure(f"the companion already runs (process {self.proc.pid})")
        free = free_commit()
        if free < FLOOR_GIB + CLIENT_GIB:
            raise Failure(f"only {free:.1f} GiB of commit is free; starting needs {FLOOR_GIB + CLIENT_GIB:.1f}")
        game = os.path.abspath(args.game or self.state.get("game", ""))
        exe = os.path.join(game, program("recompia-world.exe"))
        if not os.path.isfile(exe):
            raise Failure(f"no {os.path.basename(exe)} in '{game}' (--game: the installed game folder)")
        os.makedirs(self.home, exist_ok=True)
        self._identity(args.identity, getattr(args, "player", None))
        self._settings(game)
        name = args.name or self.state.get("name") or "Companion"
        uid = args.uid or self.state.get("uid") or os.urandom(16).hex()
        connect = args.connect or self.state.get("connect") or "127.0.0.1:47620"
        for i in (2, 1):   # the last three logs
            old = self.log + ("" if i == 1 else ".1")
            if os.path.exists(old):
                os.replace(old, f"{self.log}.{i}")
        env = {k: v for k, v in os.environ.items() if not k.upper().startswith(("NXRT_", "PKP_", "RECOMPIA_"))}
        ini = os.path.join(self.home, "controls.ini")
        env.update({
            # as the launcher starts a second player
            "NXRT_ALLOW_MULTIPLE": "1", "NXRT_MEMORY_LAZY_COMMIT": "on", "NXRT_FS_SAVE_DIR": self.home, "NXRT_PKP_WORLD_MODE": "client",
            "NXRT_PKP_WORLD_PASSWORD": args.password, "NXRT_PKP_WORLD_CONNECT": connect, "NXRT_ACCOUNT_UID": uid,
            "NXRT_ACCOUNT_NICKNAME": name, "NXRT_NVN_PIPELINE_CACHE_SAVE": "off",
            "NXRT_PLAY_PLAYER_INI": os.path.join(self.home, "player.ini"), "NXRT_PLAY_PLAYER_CONTROLS": ini,
            # no picture, no sound, and the test bridge
            "NXRT_PLAY_CONTROLS": ini, "NXRT_BOOT_GFX": "null", "NXRT_AUDIO_SINK": "null", "NXRT_PLAY_CAPTURE_MOUSE": "0",
            "NXRT_PKP_EVENT_HOLD": "0",   # uncapped while it loads (30 fps after that, where the hold has nothing to do)
            "NXRT_MODS_OFF": "1",   # the person's own mods are not part of a test
            "NXRT_WORLD_WALL": "detect", "NXRT_TEST_BRIDGE_PORT": str(args.bridge), "NXRT_DIAG_WATCHDOG_SECONDS": "90",
            "NXRT_TEST_FREEZE_EXIT": "false", "NXRT_BOOT_MAX_SECONDS": str(args.max_seconds),
        })
        flags = 0x00000008 if os.name == "nt" else 0   # not tied to this console
        p = subprocess.Popen([exe, "--game", game, "--log", self.log], cwd=game, env=env, stdin=subprocess.DEVNULL,
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, creationflags=flags,
                             start_new_session=os.name != "nt")
        self.proc = Process.of(p)
        self.state = {"pid": p.pid, "created": self.proc.created, "bridge": args.bridge, "game": game, "name": name, "uid": uid, "connect": connect}
        with open(self.state_path, "w", encoding="utf-8") as f:
            json.dump(self.state, f, indent=1)
        try:
            return self.wait_placed(args.timeout)
        except (Failure, BridgeError):
            if self.running():
                self.proc.kill()
            raise

    def _identity(self, source: str | None, player: dict[str, str] | None = None) -> None:
        """player: a player the server's world already knows (uuid, name, look); the client makes the rest of its files itself."""
        have = os.path.isdir(os.path.join(self.home, "account"))
        if player:
            path = os.path.join(self.home, "world_identity.ini")
            keys = ("uuid", "name", "look")
            kept = []   # what the client wrote there for itself stays, over a rejoin
            if os.path.isfile(path):
                with open(path, encoding="utf-8") as f:
                    kept = [line for line in f.read().splitlines() if line.split("=")[0] not in keys]
            with open(path, "w", encoding="utf-8", newline="\n") as f:
                f.write("".join([f"{k}={player[k]}\n" for k in keys] + [line + "\n" for line in kept]))
            return
        if source is None:
            if not have:
                raise Failure("first start: --identity must name a co-op client save folder to copy the player from")
            return
        if have:
            raise Failure(f"{self.home} already has a player; use another --home for another one")
        shutil.copytree(os.path.join(source, "account"), os.path.join(self.home, "account"), ignore=shutil.ignore_patterns("*.work.*"))
        for name in ("device.meta", "world_identity.ini"):
            if os.path.isfile(os.path.join(source, name)):
                shutil.copy2(os.path.join(source, name), self.home)

    def _settings(self, game: str) -> None:
        text = ""
        if os.path.isfile(os.path.join(game, "controls.ini")):
            with open(os.path.join(game, "controls.ini"), encoding="utf-8", errors="replace") as f:
                text = f.read()
        text, n = re.subn(r"(?m)^fps_limit *=.*", "fps_limit = 0", text)
        with open(os.path.join(self.home, "controls.ini"), "w", encoding="utf-8") as f:
            f.write(text if n else text + "\n[display]\nfps_limit = 0\n")

    def wait_placed(self, seconds: float) -> dict[str, Any]:
        """In the world, at the place the server gave this player, with no fade or loading screen left."""
        t0, self.b, last = time.time(), None, "nothing yet"

        def ready() -> dict[str, Any] | None:
            nonlocal last
            if not self.running():
                raise Failure(f"the client ended by itself (exit code {self.proc.code()}); see {self.log}")
            if free_commit() < FLOOR_GIB:
                self.proc.kill()
                raise Failure(f"stopped: less than {FLOOR_GIB:.0f} GiB of commit left")
            try:
                s, u = self.call("status"), self.call("ui.screen")
            except (BridgeError, OSError) as e:   # for some seconds of the start the game thread does not run yet
                last = str(e)
                if self.b:
                    self.b.close()
                self.b = None
                return None
            last = f"stage_up={s['stage_up']} placed={s['placed']} loading={u['loading']} fade={u['fade_out'] or u['fade_busy']} screen={u['kind']}"
            return s if s["stage_up"] and s["placed"] and not (u["loading"] or u["fade_out"] or u["fade_busy"]) else None

        try:
            wait_for("the companion to stand at its place in the world", seconds, ready, 0.4)
        except Failure as e:
            raise Failure(f"{e} (last seen: {last})") from None
        self.call("fps", limit=30)   # loading ran uncapped; a client without a picture needs no more than this
        return {"seconds": round(time.time() - t0, 1), **self.status()}

    def leave(self, seconds: float = 20) -> dict[str, Any]:
        t0 = time.time()
        try:
            self.call("leave")
        except (BridgeError, OSError):   # it may be gone before it answers
            if self.running() and self.b is None:
                raise
        wait_for("the client to end after leaving", seconds, lambda: not self.running())
        said = "terminal: goodbye sent to the server" in self.read_log()
        if self.proc.code() != 0 or not said:
            raise Failure(f"it ended with exit code {self.proc.code()}, goodbye {'sent' if said else 'not sent'}")
        return {"left": True, "seconds": round(time.time() - t0, 1)}

    def kill(self) -> dict[str, Any]:
        if not self.running():
            raise Failure("the companion is not running")
        self.proc.kill()
        wait_for("the killed client to be gone", 10, lambda: not self.running())
        return {"killed": True}

    def read_log(self) -> str:
        with open(self.log, encoding="utf-8", errors="replace") as f:
            return f.read()

    # -- looking --

    def status(self) -> dict[str, Any]:
        s, p, u = self.call("status"), self.call("pos"), self.call("ui.screen")
        return {"member": s["member"], "stage_up": s["stage_up"], "placed": s["placed"], "area": s["area"], "x": p["x"], "y": p["y"], "z": p["z"],
                "yaw": p["yaw"], "action": p["action"], "mode": s["mode"], "hand": s["hand"], "ability": self.call("ability")["current"],
                "screen": u["kind"], "violations": s["write_violations"] + s["logic_violations"], "free_commit_gib": round(free_commit(), 2),
                "players": [{k: q[k] for k in ("slot", "member", "x", "y", "z", "yaw")} for q in p["players"]]}

    def here(self) -> tuple[float, float]:
        p = self.call("pos")
        return p["x"], p["z"]

    def screen(self) -> str:
        return self.call("ui.screen")["kind"]

    # -- acting --

    def press(self, button: str, frames: int = TAP, settle: float = 0.0) -> None:
        self.call("pad.press", button=button, frames=frames)
        wait_for(f"the {button} press to end", frames / 15 + 5, lambda: not self.call("pad.state")["active"], 0.03)
        if settle:
            time.sleep(settle)

    def walk(self, tx: float, tz: float, near: float, seconds: float, *,
             target: Callable[[], tuple[float, float, float]] | None = None,
             speed: int = 100) -> dict[str, Any]:
        """By stick, straight there: no way round obstacles. The camera angle is learned from the way moved so far."""
        camera, stick, end = None, 0.0, time.time() + seconds
        x, z = self.here()
        try:
            while True:
                if target is None:
                    left = math.hypot(tx - x, tz - z)
                else:
                    tx, ty, tz = target()
                    pos = self.call("pos")
                    x, z = pos["x"], pos["z"]
                    left = math.dist((tx, ty, tz), (x, pos["y"], z))
                if left <= near:
                    return {"arrived": True, "distance": round(left, 1), "x": x, "z": z}
                if time.time() > end:
                    raise Failure(f"gave up after {seconds:.0f} s walking to ({tx:.0f}, {tz:.0f}); still {left:.0f} away at ({x:.0f}, {z:.0f})")
                if camera is not None:
                    stick = camera - math.atan2(tx - x, tz - z)
                push = min(320 * speed, 32000 if left > 250 else 17000)
                self.call("pad.stick", lx=int(push * math.sin(stick)), ly=int(push * math.cos(stick)), frames=30)
                time.sleep(0.2)
                nx, nz = self.here()
                if math.hypot(nx - x, nz - z) > 8:
                    camera = math.atan2(nx - x, nz - z) + stick
                x, z = nx, nz
        finally:
            self.call("pad.clear")

    def player1(self) -> dict[str, Any]:
        others = [p for p in self.call("pos")["players"] if p["slot"] != 0]
        if not others:
            raise Failure("no other player is in this client's world")
        return others[0]

    def bag(self, up: bool, seconds: float = 6) -> dict[str, Any]:
        if (self.screen() == "bag") != up:
            self.press("X" if up else "B")
            wait_for("the bag to " + ("open" if up else "close"), seconds, lambda: (self.screen() == "bag") == up)
            time.sleep(0.4)
        return {"screen": self.screen()}

    def _bag_cursor(self) -> dict[str, Any]:
        ui = self.call("ui.screen")
        if ui.get("kind") != "bag":
            raise Failure(f"bag is not open (screen={ui.get('kind')!r})")
        bc = ui.get("bag_cursor")
        if not isinstance(bc, dict):
            raise Failure(f"ui.screen reply has no bag_cursor object: {ui!r}")
        bad = [k for k in _BAG_CURSOR_INTS if not _is_int(bc.get(k))] + [k for k in _BAG_CURSOR_BOOLS if not isinstance(bc.get(k), bool)]
        if bad:
            raise Failure(f"ui.screen bag_cursor missing/invalid fields {bad}: {bc!r}")
        if bc["page"] < 0:
            raise Failure(f"ui.screen bag_cursor has negative page: {bc!r}")
        return bc

    def _wait_bag_cursor(self, seconds: float = 4.0) -> dict[str, Any]:
        last: dict[str, Any] = {}

        def ready() -> dict[str, Any] | None:
            nonlocal last
            last = self._bag_cursor()
            return last if last["browsing"] and not last["input_off"] else None

        try:
            return wait_for("the bag cursor to accept input", seconds, ready)
        except Failure as e:
            if "gave up after" in str(e):
                raise Failure(f"bag cursor not ready after {seconds:.1f} s: {last}") from None
            raise

    def _find_bag_slot(self, item: int, slot: int | None = None) -> tuple[int, dict[str, Any]]:
        bag = self.call("bag")
        if bag.get("readable") is False:
            raise Failure("bag is not readable")
        slots = bag.get("slots", [])
        if slot is not None:
            entry = next((s for s in slots if s.get("slot") == slot), None)
            if entry is None or entry.get("id") != item or entry.get("count", 1) <= 0:
                raise Failure(f"bag slot {slot} does not hold item {item} (found={entry!r})")
            target = slot
        else:
            matches = [s for s in slots if s.get("id") == item and s.get("count", 1) > 0]
            if not matches:
                raise Failure(f"item {item} is missing from bag (used={len(slots)})")
            if len(matches) > 1:
                raise Failure(f"item {item} is ambiguous in bag: slots {[m.get('slot') for m in matches]}")
            entry = matches[0]
            target = entry.get("slot")
        if not _is_int(target) or not (0 <= target < BAG_WHOLE_SLOTS):
            raise Failure(f"bag slot {target!r} for item {item} is outside 0..{BAG_WHOLE_SLOTS - 1}")
        return target, entry

    def select_bag_item(
        self,
        item: int,
        slot: int | None = None,
        *,
        max_page_steps: int = 8,
        max_cursor_steps: int = 24,
        ready_timeout: float = 4.0,
    ) -> dict[str, Any]:
        """Move the live Bag screen cursor (ui.screen.bag_cursor) onto `item` using real pad input and confirm it."""
        bc = self._wait_bag_cursor(ready_timeout)
        target_slot, _ = self._find_bag_slot(item, slot)
        is_handy = target_slot >= HANDY_SLOT0
        want_page = None if is_handy else target_slot // BAG_PAGE_SLOTS
        page_steps, cursor_steps = 0, 0

        if want_page is not None and bc["page"] != want_page:
            # If a container panel sits above the bag (grid_first > 0), move into the bag grid so L/R pages the bag.
            if bc["grid_first"] > 0 and 0 <= bc["index"] < bc["grid_first"]:
                stalled = 0
                while bc["index"] < bc["grid_first"]:
                    if cursor_steps >= max_cursor_steps:
                        raise Failure(f"bag cursor did not leave container panel before paging for item {item} (slot {target_slot}): {bc}")
                    at = bc["index"]
                    self.press("DOWN", 4, 0.25)
                    cursor_steps += 1
                    bc = self._wait_bag_cursor(ready_timeout)
                    stalled = stalled + 1 if bc["index"] == at else 0
                    if stalled >= 2:
                        raise Failure(f"bag cursor stalled at index {at} pressing DOWN into bag grid: {bc}")

            stalled = 0
            visited_pages = {bc["page"]}
            while bc["page"] != want_page:
                if page_steps >= max_page_steps:
                    raise Failure(f"bag did not reach page {want_page} for item {item} (slot {target_slot}) in {max_page_steps} L/R steps: {bc}")
                prev_page = bc["page"]
                btn = "R" if want_page > prev_page else "L"
                self.press(btn, 4, 0.25)
                page_steps += 1
                bc = self._wait_bag_cursor(ready_timeout)
                if bc["page"] == prev_page:
                    stalled += 1
                    if stalled >= 2:
                        raise Failure(f"bag page stalled at {prev_page} pressing {btn} toward page {want_page} for item {item} (slot {target_slot}): {bc}")
                else:
                    if bc["page"] in visited_pages:
                        raise Failure(f"bag page wrapped from {prev_page} to {bc['page']} without reaching page {want_page} for item {item} (slot {target_slot}): {bc}")
                    visited_pages.add(bc["page"])
                    stalled = 0

        want_index = _bag_target_index(target_slot, bc)
        stalled = 0
        while bc["index"] != want_index:
            at = bc["index"]
            if at < 0:
                raise Failure(f"bag cursor index is unreadable ({at}) for item {item} (slot {target_slot}): {bc}")
            if cursor_steps >= max_cursor_steps:
                raise Failure(f"bag cursor did not reach index {want_index} for item {item} (slot {target_slot}) in {max_cursor_steps} steps: {bc}")
            cur_r, cur_c = _bag_row_col(at, bc)
            dst_r, dst_c = _bag_row_col(want_index, bc)
            btn = ("DOWN" if dst_r > cur_r else "UP") if dst_r != cur_r else ("RIGHT" if dst_c > cur_c else "LEFT")
            self.press(btn, 4, 0.25)
            cursor_steps += 1
            bc = self._wait_bag_cursor(ready_timeout)
            if want_page is not None and bc["page"] != want_page:
                raise Failure(f"bag page drifted from {want_page} to {bc['page']} while selecting item {item} (slot {target_slot}): {bc}")
            want_index = _bag_target_index(target_slot, bc)
            stalled = stalled + 1 if bc["index"] == at else 0
            if stalled >= 2:
                raise Failure(f"bag cursor stalled at index {at} pressing {btn} toward {want_index} for item {item} (slot {target_slot}): {bc}")

        try:
            _, entry = self._find_bag_slot(item, target_slot)
        except Failure as e:
            raise Failure(f"item {item} changed in bag slot {target_slot} before confirmation: {e}") from None
        bc = self._bag_cursor()
        if not bc["browsing"] or bc["input_off"]:
            raise Failure(f"bag cursor became unavailable before confirmation for item {item} (slot {target_slot}): {bc}")
        if want_page is not None and bc["page"] != want_page:
            raise Failure(f"bag page changed from {want_page} to {bc['page']} before confirmation for item {item} (slot {target_slot}): {bc}")
        if bc["index"] != _bag_target_index(target_slot, bc):
            raise Failure(f"bag cursor moved from {want_index} to {bc['index']} before confirmation for item {item} (slot {target_slot}): {bc}")
        return {
            "item": item,
            "slot": target_slot,
            "region": "handy" if is_handy else "grid",
            "page": bc["page"],
            "index": bc["index"],
            "count": entry.get("count", 0),
            "page_steps": page_steps,
            "cursor_steps": cursor_steps,
        }

    def confirm_held_item(
        self,
        item: int,
        picked: dict[str, Any],
        *,
        close_timeout: float = 6.0,
        hold_timeout: float = 2.5,
    ) -> dict[str, Any]:
        """Confirm bag closed to world screen and live item_out holds the picked/selected nonempty bag slot for `item`."""
        if not _is_int(item) or item <= 0:
            raise Failure(f"invalid item id {item!r} for confirm_held_item (picked={picked!r})")
        want_slot = picked.get("slot") if isinstance(picked, dict) else None
        if not _is_int(want_slot) or not (0 <= want_slot < BAG_WHOLE_SLOTS):
            raise Failure(f"select_bag_item did not return a valid slot for item {item} (picked={picked!r})")

        last_ui: Any = None

        def world_ready() -> dict[str, Any] | None:
            nonlocal last_ui
            last_ui = self.call("ui.screen")
            return last_ui if is_world_screen(last_ui) else None

        try:
            ui = wait_for(f"bag to close to world screen after taking item {item}", close_timeout, world_ready)
        except Failure:
            raise Failure(f"bag to close to world screen after taking item {item} failed (last ui.screen={last_ui})") from None

        last_state: dict[str, Any] = {}

        def hand_ready() -> dict[str, Any] | None:
            nonlocal last_state
            bag = self.call("bag")
            st = self.call("status")
            readable = isinstance(bag, dict) and bag.get("readable") is True
            slots = bag.get("slots") if isinstance(bag, dict) and isinstance(bag.get("slots"), list) else None
            sel = bag.get("selected_slot") if isinstance(bag, dict) else None
            item_out = st.get("item_out") if isinstance(st, dict) else None
            item_out_slot = st.get("item_out_slot") if isinstance(st, dict) else None
            item_out_id = st.get("item_out_id") if isinstance(st, dict) else None
            item_out_count = st.get("item_out_count") if isinstance(st, dict) else None
            entry = (
                next((x for x in slots if isinstance(x, dict) and x.get("slot") == item_out_slot), None)
                if slots is not None and _is_int(item_out_slot)
                else None
            )
            last_state = {
                "readable": readable,
                "selected_slot": sel,
                "expected_slot": want_slot,
                "slot_entry": entry,
                "item_out": item_out,
                "item_out_slot": item_out_slot,
                "item_out_id": item_out_id,
                "item_out_count": item_out_count,
                "status": st,
            }
            if not readable or slots is None:
                return None
            if not _is_int(sel) or sel != want_slot:
                return None
            if item_out is not True:
                return None
            if not _is_int(item_out_slot) or item_out_slot != want_slot:
                return None
            if not _is_int(item_out_id) or item_out_id != item:
                return None
            if not _is_int(item_out_count) or item_out_count <= 0:
                return None
            if (
                entry is None
                or not _is_int(entry.get("id"))
                or entry["id"] != item
                or not _is_int(entry.get("count"))
                or entry["count"] <= 0
            ):
                return None
            return last_state

        try:
            held = wait_for(f"held item {item} to settle in world", hold_timeout, hand_ready)
        except Failure:
            raise Failure(
                f"item {item} was not confirmed in hand after bag closed (picked={picked}, state={last_state}, ui={ui})"
            ) from None

        return {
            "ui": ui,
            "status": held["status"],
            "selected_slot": held["selected_slot"],
            "item_out": held["item_out"],
            "item_out_slot": held["item_out_slot"],
            "item_out_id": held["item_out_id"],
            "item_out_count": held["item_out_count"],
        }

    def open_box(self, seconds: float = 6) -> dict[str, Any]:
        t = self.call("target")
        if not t["object"]:
            raise Failure("no object is in reach of A")
        self.press("A")
        wait_for(f"the box (object {t['object']}) to open", seconds, lambda: self.call("box")["open"])
        time.sleep(0.6)
        return self.call("box")

    def close(self, seconds: float = 8) -> dict[str, Any]:
        for _ in range(4):
            if self.screen() == "none":
                return {"screen": "none"}
            self.press("B", settle=0.8)
        wait_for("the screens to close", seconds, lambda: self.screen() == "none")
        return {"screen": "none"}

    def take(self, slot: int) -> dict[str, Any]:
        """On an open storage box (two rows of ten): the stack in box slot `slot` into the bag."""
        return self._move(slot % 10, 2 - slot // 10)

    def put(self, slot: int) -> dict[str, Any]:
        """The stack in bag slot `slot` (three rows of ten) into the open storage box."""
        return self._move(slot, 0)

    def _box_slots(self) -> dict[int, Any]:
        box = self.call("box")
        if not box["open"]:
            raise Failure("no box is open")
        return {s["slot"]: s for s in box["slots"]}

    def _move(self, bag_slot: int, rows_up: int) -> dict[str, Any]:
        # The game reports the cursor only while it is on the bag, so the way into the box starts at a known bag slot.
        before = self._box_slots()
        self._cursor(bag_slot)
        for _ in range(rows_up):
            self.press("UP", 4, 0.25)
        self.press("Y", 4, 0.4)
        moved = self._box_slots()
        for _ in range(rows_up):
            self.press("DOWN", 4, 0.25)
        if moved == before:
            raise Failure("nothing moved")
        return self.call("box")

    def _cursor(self, slot: int) -> None:
        for _ in range(40):
            at = self.call("box")["cursor"]
            if at == slot:
                return
            if at // 10 != slot // 10:
                button = "DOWN" if slot // 10 > at // 10 else "UP"
            else:
                button = "RIGHT" if slot % 10 > at % 10 else "LEFT"
            self.press(button, 4, 0.25)
        raise Failure(f"the cursor did not reach slot {slot} in 40 presses (it is at {self.call('box')['cursor']})")


# ---- the command line ----

BUTTONS = ("A", "B", "X", "Y", "L", "R", "ZL", "ZR", "PLUS", "MINUS", "UP", "DOWN", "LEFT", "RIGHT", "LS", "RS")


def server_tp(args: argparse.Namespace, me: Companion) -> dict[str, Any]:
    server = BridgeClient("server", args.server_bridge)
    server.connect(5)
    member = me.call("status")["member"]
    server.call("tp", slot=member, x=args.x, y=args.y, z=args.z, yaw=args.yaw)
    wait_for("the companion to stand at the new place", 15, lambda: math.dist(me.here(), (args.x, args.z)) < 60 and me.call("status")["placed"])
    return {"setup_shortcut": "moved by the server, not walked", **me.status()}


def main() -> None:
    parser = argparse.ArgumentParser(description="A second co-op player without a picture, for two-player tests.")
    parser.add_argument("--home", default=os.path.join(os.environ.get("LOCALAPPDATA", "."), "recompia-coop-companion"),
                        help="the companion's own folder: identity, settings, log")
    sub = parser.add_subparsers(dest="command", required=True)
    s = sub.add_parser("start", help="start or rejoin, and wait until the companion stands in the world")
    s.add_argument("--game", help="the installed game folder with recompia-world.exe")
    s.add_argument("--connect", help="address:port of the server (default 127.0.0.1:47620)")
    s.add_argument("--password", default="")
    s.add_argument("--identity", help="first start only: the co-op client save folder to copy the player from")
    s.add_argument("--name", help="the profile name it joins with")
    s.add_argument("--uid", help="account ID, 32 hex digits (default: made once and kept)")
    s.add_argument("--bridge", type=int, default=47652)
    s.add_argument("--max-seconds", type=int, default=7200)
    s.add_argument("--timeout", type=float, default=150)
    for name, text in (("status", "where it is and what it does"), ("leave", "close the game like a player"), ("kill", "end it without a goodbye"),
                       ("box", "the open box"), ("open-box", "press A at a box and wait for it"), ("close", "close every open screen"),
                       ("bag-open", ""), ("bag-close", ""), ("target", "what A would act on"), ("bag", "its bag"), ("violations", "write guard reports")):
        sub.add_parser(name, help=text)
    s = sub.add_parser("goto", help="walk to a point, or to player 1")
    s.add_argument("where", nargs="+", help="'player1', or X Z")
    s.add_argument("--near", type=float, default=150)
    s.add_argument("--timeout", type=float, default=30)
    s = sub.add_parser("tp", help="setup only: the server moves it (needs the server's test bridge)")
    for a in ("x", "y", "z"):
        s.add_argument(a, type=float)
    s.add_argument("--yaw", type=float, default=0.0)
    s.add_argument("--server-bridge", type=int, default=47651)
    s = sub.add_parser("press", help="press or hold buttons: A, ZR:2000 (milliseconds), A+R")
    s.add_argument("buttons", nargs="+")
    s.add_argument("--at", type=float, default=0, help="wait for this clock time (seconds since 1970) first, to act together with player 1")
    s = sub.add_parser("stick", help="push the left stick: X Y from -1 to 1")
    s.add_argument("x", type=float)
    s.add_argument("y", type=float)
    s.add_argument("--ms", type=int, default=500)
    s.add_argument("--at", type=float, default=0)
    s = sub.add_parser("ability", help="choose an ability by its number and use it (d-pad right, then ZR)")
    s.add_argument("number", type=int)
    s.add_argument("--ms", type=int, default=200, help="0: only choose it")
    s.add_argument("--at", type=float, default=0)
    s = sub.add_parser("take", help="open box: this box slot's stack into the bag")
    s.add_argument("slot", type=int)
    s = sub.add_parser("put", help="open box: this bag slot's stack into the box")
    s.add_argument("slot", type=int)
    s = sub.add_parser("call", help="any other bridge call: METHOD [key=value ...]")
    s.add_argument("method")
    s.add_argument("fields", nargs="*")
    args = parser.parse_args()
    me = Companion(args.home)

    def at() -> None:
        if args.at:
            time.sleep(max(0.0, args.at - time.time()))

    try:
        c = args.command
        if c == "start":
            out = me.start(args)
        elif c in ("status", "leave", "kill", "close"):
            out = getattr(me, c)()
        elif c in ("box", "target", "bag"):
            out = me.call(c)
        elif c == "violations":
            out = me.call("wall.violations")
        elif c == "open-box":
            out = me.open_box()
        elif c in ("bag-open", "bag-close"):
            out = me.bag(c == "bag-open")
        elif c == "goto":
            if args.where == ["player1"]:
                p = me.player1()
                x, z = p["x"], p["z"]
            elif len(args.where) == 2:
                x, z = float(args.where[0]), float(args.where[1])
            else:
                raise Failure("goto takes 'player1' or X Z")
            out = me.walk(x, z, args.near, args.timeout)
        elif c == "tp":
            out = server_tp(args, me)
        elif c == "press":
            me.bridge()
            at()
            for item in args.buttons:
                names, _, ms = item.partition(":")
                if any(n not in BUTTONS for n in names.split("+")):
                    raise Failure(f"unknown button in '{item}' ({', '.join(BUTTONS)})")
                me.press(names.replace("+", ","), max(2, round(int(ms) * 30 / 1000)) if ms else TAP, 0.15)
            out = me.status()
        elif c == "stick":
            me.bridge()
            at()
            me.call("pad.stick", lx=int(args.x * 32000), ly=int(args.y * 32000), frames=max(2, round(args.ms * 30 / 1000)))
            time.sleep(args.ms / 1000 + 0.2)
            out = me.status()
        elif c == "ability":
            for _ in range(60):
                if me.call("ability")["current"] == args.number:
                    break
                me.press("RIGHT", 4, 0.3)
            else:
                raise Failure(f"ability {args.number} did not come up in 60 presses")
            at()
            if args.ms:
                me.press("ZR", max(2, round(args.ms * 30 / 1000)))
            out = me.status()
        elif c in ("take", "put"):
            out = getattr(me, c)(args.slot)
        else:
            fields = {}
            for f in args.fields:
                k, _, v = f.partition("=")
                try:
                    fields[k] = json.loads(v)
                except ValueError:
                    fields[k] = v
            out = me.call(args.method, **fields)
        print(json.dumps({"ok": True, "t": round(time.time(), 2), **out}))
    except (Failure, BridgeError, OSError) as e:
        print(json.dumps({"ok": False, "command": args.command, "error": str(e)}))
        sys.exit(1)


if __name__ == "__main__":
    main()
