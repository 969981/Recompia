# SPDX-License-Identifier: GPL-3.0-or-later
"""Read-only observation and bounded-poll check commands for PlayerCommands.

Mixin inherited by PlayerCommands. Every public method takes positional int arguments only,
never submits or resubmits game actions, and returns a stable JSON-safe dict.
"""
from __future__ import annotations

import math
import os
import sys
import time
from typing import Any, Callable, TypeVar

_here = os.path.dirname(os.path.abspath(__file__))
for _p in (os.path.join(_here, ".."), os.path.join(_here, "..", "scenarios")):
    if _p not in sys.path:
        sys.path.insert(0, _p)

import bot_cases    # noqa: E402
import bot_request  # noqa: E402
import common       # noqa: E402
import companion    # noqa: E402

from .errors import ActError, SetupError  # noqa: E402

_T = TypeVar("_T")

_CHECK_WAIT_S = 10.0
_AREA_WAIT_S = 30.0
_POLL_S = 0.25

_UI_FLAGS = ("menu_up", "loading", "fade_out", "fade_busy", "input_locked")

# Allowlisted CLI read/check commands: cli_name -> (CommandChecks method, arg bounds)
SPECS: dict[str, tuple[str, tuple[tuple[int, int], ...]]] = {
    "quest-why": ("quest_why", ((1, 65535),)),
    "expect-quest": ("expect_quest", ((1, 65535), (0, 4))),
    "expect-quest-met": ("expect_quest_met", ((1, 65535),)),
    "request": ("request", ((1, 65535),)),
    "expect-request": ("expect_request", ((1, 65535), (0, 10))),
    "expect-bag": ("expect_bag", ((1, 65535), (0, 999))),
    "expect-bag-at-least": ("expect_bag_at_least", ((1, 65535), (0, 999))),
    "pp": ("pp", ()),
    "block": ("block", ((0, 4095), (0, 511), (0, 4095))),
    "expect-block": ("expect_block", ((0, 4095), (0, 511), (0, 4095), (0, 65535))),
    "expect-ahead": ("expect_ahead", ((0, 65535),)),
    "ability": ("ability", ()),
    "expect-ability": ("expect_ability", ((0, 1000),)),
    "npc-location": ("npc_location", ((1, 65535),)),
    "expect-near": ("expect_near", ((1, 65535), (0, 10000))),
    "area": ("area", ()),
    "expect-area": ("expect_area", ((0, 5),)),
    "screen": ("screen", ()),
    "expect-world-screen": ("expect_world_screen", ()),
    "expect-no-talk": ("expect_no_talk", ()),
    "expect-no-walls": ("expect_no_walls", ()),
}


def _int(
    value: Any,
    name: str,
    *,
    min_value: int | None = None,
    max_value: int | None = None,
) -> int:
    if isinstance(value, bool) or not isinstance(value, int):
        raise ValueError(f"{name} must be an int, got {value!r}")
    if min_value is not None and value < min_value:
        raise ValueError(f"{name} must be >= {min_value}, got {value}")
    if max_value is not None and value > max_value:
        raise ValueError(f"{name} must be <= {max_value}, got {value}")
    return value


def _require_dict(resp: Any, what: str) -> dict[str, Any]:
    if not isinstance(resp, dict):
        raise SetupError(f"unexpected {what} response type: {type(resp).__name__}")
    return resp


def _require_int(data: dict[str, Any], key: str, what: str) -> int:
    val = data.get(key)
    if isinstance(val, bool) or not isinstance(val, int):
        raise SetupError(f"{what} missing int field {key!r}: {val!r}")
    return val


def _require_bool(data: dict[str, Any], key: str, what: str) -> bool:
    val = data.get(key)
    if not isinstance(val, bool):
        raise SetupError(f"{what} missing bool field {key!r}: {val!r}")
    return val


def _format_request(request_id: int, info: dict[str, Any] | None) -> dict[str, Any]:
    if info is None:
        return {
            "request": request_id,
            "listed": False,
            "state": None,
            "progress": None,
            "flags": None,
            "actor": None,
            "resident": None,
        }
    return {
        "request": request_id,
        "listed": True,
        "state": int(info["state"]),
        "progress": int(info["progress"]),
        "flags": str(info["flags"]),
        "actor": str(info["actor"]),
        "resident": None if info["resident"] is None else int(info["resident"]),
    }


def _format_screen(ui: dict[str, Any]) -> dict[str, Any]:
    kind = ui.get("kind")
    if not isinstance(kind, str):
        raise SetupError(f"ui.screen missing str field 'kind': {kind!r}")
    out: dict[str, Any] = {
        "kind": kind,
        "world": bool(companion.is_world_screen(ui)),
    }
    for flag in _UI_FLAGS:
        out[flag] = bool(ui.get(flag, False))
    return out


class CommandChecks:
    """Read-only observation and bounded-poll assertion mixin for PlayerCommands."""

    def _poll(
        self,
        what: str,
        probe: Callable[[], tuple[_T | None, Any]],
        *,
        timeout_s: float = _CHECK_WAIT_S,
        poll_s: float = _POLL_S,
    ) -> _T:
        deadline = time.monotonic() + timeout_s
        last: Any = None
        while True:
            self._check_alive()
            matched, last = probe()
            if matched is not None:
                return matched
            if time.monotonic() >= deadline:
                self._check_alive()
                raise ActError(f"{what} not met within {timeout_s:g}s (last={last!r})")
            self._sleep(poll_s)

    def _nearest_npc(self, chara: int) -> tuple[dict[str, Any], float] | None:
        _, pos, _ = self._pos()
        px, py, pz = float(pos["x"]), float(pos["y"]), float(pos["z"])
        resp = _require_dict(self.server.call("npcs"), "npcs")
        raw_npcs = resp.get("npcs")
        if not isinstance(raw_npcs, list):
            raise SetupError(f"npcs response missing 'npcs' list: {resp!r}")

        best_key: tuple[float, int, float, float, float] | None = None
        best: tuple[dict[str, Any], float] | None = None
        for npc in raw_npcs:
            if not isinstance(npc, dict):
                continue
            if npc.get("chara") != chara or isinstance(npc.get("chara"), bool):
                continue
            if not all(k in npc for k in ("x", "y", "z")):
                continue
            nx, ny, nz = float(npc["x"]), float(npc["y"]), float(npc["z"])
            dist = math.dist((px, py, pz), (nx, ny, nz))
            actor_id = npc.get("actor_id")
            actor_key = actor_id if isinstance(actor_id, int) and not isinstance(actor_id, bool) else -1
            key = (dist, actor_key, nx, ny, nz)
            if best_key is None or key < best_key:
                best_key = key
                best = (npc, dist)
        return best

    def _read_area(self) -> dict[str, Any]:
        srv = _require_dict(self.server.call("status"), "server status")
        cli = _require_dict(self.player.call("status"), "client status")
        return {
            "server_area": _require_int(srv, "area", "server status"),
            "client_area": _require_int(cli, "area", "client status"),
            "server_stage_up": _require_bool(srv, "stage_up", "server status"),
            "client_stage_up": _require_bool(cli, "stage_up", "client status"),
            "placed": _require_bool(cli, "placed", "client status"),
        }

    # -- quests --

    def quest_why(self, quest_id: int) -> dict[str, Any]:
        """Read a quest's current server steps and gates via quest.why."""
        quest_id = _int(quest_id, "quest", min_value=1)
        self._check_alive()
        rec = bot_cases._read_quest_why(self.server, quest_id, "quest-why")
        gates: list[dict[str, Any]] = []
        for g in rec.get("gates") or []:
            entry: dict[str, Any] = {
                "type": g.get("type"),
                "start": bool(g.get("start", False)),
                "met": bool(g.get("met", False)),
            }
            if "raw16" in g:
                entry["raw16"] = [int(w) for w in g["raw16"]]
            gates.append(entry)
        return {
            "quest": quest_id,
            "state": int(rec["state"]),
            "steps": list(rec["steps"]) if rec.get("steps") is not None else None,
            "gates": gates,
        }

    def expect_quest(self, quest_id: int, state: int) -> dict[str, Any]:
        """Poll until a quest reaches the expected server state (0..4)."""
        quest_id = _int(quest_id, "quest", min_value=1)
        state = _int(state, "state", min_value=0, max_value=4)

        def _probe() -> tuple[dict[str, Any] | None, dict[str, Any]]:
            rec = bot_cases._read_quest_get(self.server, quest_id, "expect-quest")
            obs = {
                "quest": quest_id,
                "state": int(rec["state"]),
                "list": str(rec["list"]),
                "met": bool(rec["met"]),
            }
            return (obs if obs["state"] == state else None), obs

        return self._poll(f"quest {quest_id} state {state}", _probe)

    def expect_quest_met(self, quest_id: int) -> dict[str, Any]:
        """Poll until a quest reports met=True on the server."""
        quest_id = _int(quest_id, "quest", min_value=1)

        def _probe() -> tuple[dict[str, Any] | None, dict[str, Any]]:
            rec = bot_cases._read_quest_get(self.server, quest_id, "expect-quest-met")
            obs = {
                "quest": quest_id,
                "state": int(rec["state"]),
                "list": str(rec["list"]),
                "met": bool(rec["met"]),
            }
            return (obs if obs["met"] else None), obs

        return self._poll(f"quest {quest_id} met", _probe)

    # -- requests --

    def request(self, request_id: int) -> dict[str, Any]:
        """Read a unique request's current server listing via console `requests`."""
        request_id = _int(request_id, "request", min_value=1)
        self._check_alive()
        info, _ = bot_request._query_requests(self.server, request_id)
        return _format_request(request_id, info)

    def expect_request(self, request_id: int, state: int) -> dict[str, Any]:
        """Poll until a unique request reaches `state` (0 means unlisted/absent)."""
        request_id = _int(request_id, "request", min_value=1)
        state = _int(state, "state", min_value=0, max_value=10)

        def _probe() -> tuple[dict[str, Any] | None, dict[str, Any]]:
            info, _ = bot_request._query_requests(self.server, request_id)
            obs = _format_request(request_id, info)
            ok = (not obs["listed"]) if state == 0 else (obs["listed"] and obs["state"] == state)
            return (obs if ok else None), obs

        want = "unlisted" if state == 0 else f"state {state}"
        return self._poll(f"unique request {request_id} {want}", _probe)

    # -- bag and PP --

    def expect_bag(self, item: int, count: int) -> dict[str, Any]:
        """Poll until the player's server bag count for `item` equals `count`."""
        item = _int(item, "item", min_value=1)
        count = _int(count, "count", min_value=0)
        slot = self._slot()

        def _probe() -> tuple[dict[str, Any] | None, int]:
            actual = int(common.bag_count(self.run, slot, item))
            return ({"slot": slot, "item": item, "count": actual} if actual == count else None), actual

        return self._poll(f"bag item {item} count == {count}", _probe)

    def expect_bag_at_least(self, item: int, minimum: int) -> dict[str, Any]:
        """Poll until the player's server bag count for `item` is at least `minimum`."""
        item = _int(item, "item", min_value=1)
        minimum = _int(minimum, "minimum", min_value=0)
        slot = self._slot()

        def _probe() -> tuple[dict[str, Any] | None, int]:
            actual = int(common.bag_count(self.run, slot, item))
            obs = {"slot": slot, "item": item, "minimum": minimum, "count": actual}
            return (obs if actual >= minimum else None), actual

        return self._poll(f"bag item {item} count >= {minimum}", _probe)

    def pp(self) -> dict[str, Any]:
        """Read the player's current server-side PP."""
        slot = self._slot()
        rec = _require_dict(self.server.call("player", slot=slot), "player")
        return {"slot": slot, "pp": _require_int(rec, "pp", "player")}

    # -- blocks --

    def block(self, x: int, y: int, z: int) -> dict[str, Any]:
        """Read the server block ID at cell (x, y, z)."""
        x = _int(x, "x", min_value=0, max_value=4095)
        y = _int(y, "y", min_value=0, max_value=511)
        z = _int(z, "z", min_value=0, max_value=4095)
        self._check_alive()
        blk = int(common.block(self.run, x, y, z))
        return {"cell": [x, y, z], "block": blk}

    def expect_block(self, x: int, y: int, z: int, block_id: int) -> dict[str, Any]:
        """Poll until server cell (x, y, z) holds `block_id` (0 for air)."""
        x = _int(x, "x", min_value=0, max_value=4095)
        y = _int(y, "y", min_value=0, max_value=511)
        z = _int(z, "z", min_value=0, max_value=4095)
        block_id = _int(block_id, "block", min_value=0)

        def _probe() -> tuple[dict[str, Any] | None, int]:
            blk = int(common.block(self.run, x, y, z))
            return ({"cell": [x, y, z], "block": blk} if blk == block_id else None), blk

        return self._poll(f"cell {[x, y, z]} block {block_id}", _probe)

    def expect_ahead(self, block_id: int) -> dict[str, Any]:
        """Poll until the server cell ahead of the player holds `block_id`."""
        block_id = _int(block_id, "block", min_value=0)

        def _probe() -> tuple[dict[str, Any] | None, dict[str, Any]]:
            _, _, cell = self._pos()
            target = self._ahead(cell)
            blk = int(common.block(self.run, *target))
            obs = {"cell": list(target), "block": blk}
            return (obs if blk == block_id else None), obs

        return self._poll(f"cell ahead block {block_id}", _probe)

    # -- abilities --

    def ability(self) -> dict[str, Any]:
        """Read the client's currently selected ability ID."""
        self._check_alive()
        rec = _require_dict(self.player.call("ability"), "ability")
        return {"ability": _require_int(rec, "current", "ability")}

    def expect_ability(self, ability_id: int) -> dict[str, Any]:
        """Poll until the client's currently selected ability equals `ability_id`."""
        ability_id = _int(ability_id, "ability", min_value=0)

        def _probe() -> tuple[dict[str, Any] | None, int]:
            rec = _require_dict(self.player.call("ability"), "ability")
            cur = _require_int(rec, "current", "ability")
            return ({"ability": cur} if cur == ability_id else None), cur

        return self._poll(f"ability {ability_id}", _probe)

    # -- NPCs --

    def npc_location(self, chara: int) -> dict[str, Any]:
        """Read the server location and cell of the nearest live NPC matching `chara`."""
        chara = _int(chara, "chara", min_value=1)
        found = self._nearest_npc(chara)
        if found is None:
            raise SetupError(f"creature {chara} is not in this area")
        npc, dist = found
        nx, ny, nz = float(npc["x"]), float(npc["y"]), float(npc["z"])
        out: dict[str, Any] = {
            "chara": chara,
            "cell": list(common.cell_of(npc)),
            "distance": round(dist, 2),
            "x": nx,
            "y": ny,
            "z": nz,
        }
        actor_id = npc.get("actor_id")
        if isinstance(actor_id, int) and not isinstance(actor_id, bool):
            out["actor_id"] = actor_id
        return out

    def expect_near(self, chara: int, radius: int) -> dict[str, Any]:
        """Poll until a live NPC matching `chara` is within `radius` world units of the player."""
        chara = _int(chara, "chara", min_value=1)
        radius = _int(radius, "radius", min_value=0)

        def _probe() -> tuple[dict[str, Any] | None, Any]:
            found = self._nearest_npc(chara)
            if found is None:
                return None, "not in area"
            npc, dist = found
            rounded = round(dist, 2)
            out: dict[str, Any] = {
                "chara": chara,
                "radius": radius,
                "distance": rounded,
                "cell": list(common.cell_of(npc)),
            }
            actor_id = npc.get("actor_id")
            if isinstance(actor_id, int) and not isinstance(actor_id, bool):
                out["actor_id"] = actor_id
            return (out if dist <= radius else None), rounded

        return self._poll(f"creature {chara} within {radius}", _probe)

    # -- area and stage --

    def area(self) -> dict[str, Any]:
        """Read server and client area and stage readiness."""
        self._check_alive()
        return self._read_area()

    def expect_area(self, area_id: int) -> dict[str, Any]:
        """Poll until server and client agree on `area_id` with stage up and player placed."""
        area_id = _int(area_id, "area", min_value=0, max_value=5)

        def _probe() -> tuple[dict[str, Any] | None, Any]:
            try:
                obs = self._read_area()
            except (companion.BridgeError, OSError) as exc:
                return None, f"bridge unavailable: {exc}"
            ready = (
                obs["server_area"] == area_id
                and obs["client_area"] == area_id
                and obs["server_stage_up"]
                and obs["client_stage_up"]
                and obs["placed"]
            )
            return (obs if ready else None), obs

        return self._poll(f"area {area_id} ready", _probe, timeout_s=_AREA_WAIT_S)

    # -- screen, talks, and walls --

    def screen(self) -> dict[str, Any]:
        """Read the client's current UI screen state."""
        self._check_alive()
        ui = _require_dict(self.player.call("ui.screen"), "ui.screen")
        return _format_screen(ui)

    def expect_world_screen(self) -> dict[str, Any]:
        """Poll until the client is back on the clear world screen (no menu, fade, or lock)."""
        def _probe() -> tuple[dict[str, Any] | None, dict[str, Any]]:
            ui = _require_dict(self.player.call("ui.screen"), "ui.screen")
            obs = _format_screen(ui)
            return (obs if obs["world"] else None), obs

        return self._poll("clear world screen", _probe)

    def expect_no_talk(self) -> dict[str, Any]:
        """Poll until no server talks remain active."""
        def _probe() -> tuple[dict[str, Any] | None, list[int]]:
            active = self._active_talks()
            return ({"active_talks": []} if not active else None), active

        return self._poll("all server talks ended", _probe)

    def expect_no_walls(self) -> dict[str, Any]:
        """Check that the client reports zero write/logic wall violations."""
        self._check_alive()
        resp = _require_dict(self.player.call("wall.violations"), "wall.violations")
        total = resp.get("total")
        if isinstance(total, bool) or not isinstance(total, int):
            raise SetupError(f"wall.violations missing int 'total': {total!r}")
        if total != 0:
            raise ActError(f"client reported {total} wall violation(s)")
        return {"violations": 0}
