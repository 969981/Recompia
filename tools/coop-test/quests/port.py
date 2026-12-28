# SPDX-License-Identifier: GPL-3.0-or-later
"""The only place that knows it is co-op: reads and acts through the server's bridge and console and one joined player.

Every act is written down as a step ([op, args...]). A port for the single-player developer build has to offer the same
methods and can then run the same steps (README.md says what is missing there)."""
from __future__ import annotations

import math
import os
import sys
import time

_here = os.path.dirname(os.path.abspath(__file__))
for _p in (os.path.join(_here, ".."), os.path.join(_here, "..", "scenarios"), os.path.join(_here, "..", "..", "world-diff")):
    sys.path.insert(0, _p)

import common      # noqa: E402  (scenarios/common.py)
import meal_move   # noqa: E402  (scenarios/meal_move.py: how a player eats)
from bridge import BridgeError   # noqa: E402
from companion import Failure    # noqa: E402

from .errors import ActError, GameGone, SetupError   # noqa: E402

ALARMS = ("write-wall VIOLATION", "logic-wall VIOLATION", "STATE ALARM", "state alarm", "GUEST BREAK", "HOST EXCEPTION")


class CoopPort:
    def __init__(self, run, sleep=time.sleep):
        self.run, self.server, self.sleep = run, run.server, sleep
        self.steps = []
        self.follow_target = None
        self.at = 0   # where in the server's log this quest began

    @property
    def me(self):
        return self.run.players[0]

    def _guard(self, act):
        try:
            return act()
        except (BridgeError, OSError, Failure) as e:
            if not (self.server.alive() and self.me.running()):
                raise GameGone(str(e)) from e
            raise SetupError(str(e)) from e

    def _call(self, method, **params):
        return self._guard(lambda: self.server.call(method, **params))

    def _step(self, *step):
        self.steps.append(list(step))

    # -- the quest --

    def quest(self, quest):
        return self._call("quest.get", quest=quest)

    def why(self, quest):
        return self._call("quest.why", quest=quest)

    def start(self, quest):
        self._step("start", quest)
        self._call("quest.start", quest=quest, state=3)

    def met(self, quest):
        self._step("met", quest)
        self._call("quest.met", quest=quest)

    # -- the player --

    def slot(self):
        return self._guard(lambda: self.me.status()["member"])

    def position(self):
        p = self._guard(lambda: self.me.call("pos"))
        return p["x"], p["y"], p["z"]

    def screen(self):
        return self._guard(lambda: self.me.call("ui.screen")["kind"])

    def settle(self):
        """Presses through whatever talk or card comes up. Says whether anything did."""
        self._step("settle")
        try:
            return bool(self._guard(lambda: common.settle(self.me, at_least=3, quiet=3, most=90)))
        except AssertionError as e:
            raise ActError(str(e)) from e

    def press(self, button, frames=6):
        self._step("press", button, frames)
        self._guard(lambda: self.me.press(button, frames))

    def tp(self, x, y, z, yaw=0.0):
        self._step("tp", round(x), round(y), round(z), yaw)
        self._call("tp", slot=self.slot(), x=x, y=y, z=z, yaw=yaw)

        def there():
            px, _, pz = self.position()
            return math.hypot(px - x, pz - z) < 200
        self._wait("the player to be set down there", 10, there)
        self.sleep(1.5)

    def walk(self, x, z, near):
        self._step("walk", round(x), round(z), round(near))
        self._guard(lambda: self.me.walk(x, z, near, 20))

    def count(self, item):
        return self._guard(lambda: common.bag_count(self.run, self.slot(), item))

    def give(self, item, count):
        self._step("give", item, count)
        self._call("bag.give", slot=self.slot(), item=item, count=count)
        self.sleep(3)

    def eat(self, item):
        self._step("eat", item)
        try:
            self._guard(lambda: meal_move.eat(self.run, self.me, self.slot(), item))
        except (AssertionError, StopIteration) as e:
            raise ActError(f"item {item} could not be eaten: {e}") from e

    # -- creatures --

    def _creature(self, chara):
        return next((n for n in self._call("npcs")["npcs"] if n["chara"] == chara), None)

    def has(self, chara):
        return self._creature(chara) is not None

    def where_is(self, chara):
        n = self._creature(chara)
        if not n:
            raise SetupError(f"creature {chara} is not in this area")
        return n["x"], n["y"], n["z"]

    def resident_actor(self, chara, expected=None):
        npc = self._resident(self.server, chara)
        actor = npc.get("actor_id")
        if type(actor) is not int or actor <= 0:
            raise SetupError(f"no live actor for resident {chara}")
        if expected is not None and actor != expected:
            raise SetupError(f"resident {chara} changed actor from {expected} to {actor}")
        return actor

    def targeting(self, chara, expected):
        selected = self._guard(lambda: self.me.call("target")).get("target_actor_id")
        if type(selected) is not int or selected != expected:
            return False
        self.resident_actor(chara, expected)
        self._client_resident(chara, expected)
        return True

    def _resident(self, peer, chara):
        rows = self._guard(lambda: peer.call("npcs")).get("npcs")
        if not isinstance(rows, list):
            raise SetupError("missing NPC list")
        matches = [n for n in rows if isinstance(n, dict) and type(n.get("chara")) is int
                   and n["chara"] == chara]
        if len(matches) != 1:
            raise SetupError(f"expected one resident {chara}, found {len(matches)}")
        return matches[0]

    def _client_resident(self, chara, actor):
        npc = self._resident(self.me, chara)
        if type(npc.get("actor_id")) is not int or npc["actor_id"] != actor:
            raise SetupError(f"client resident {chara} does not match server actor {actor}")
        return npc

    def follow_npc(self, chara):
        """Pin this run to one actor until disabled or explicitly retargeted."""
        if chara == 0:
            self.follow_target = None
            return {"following": False, "setup_only": True}
        actor = self.resident_actor(chara)
        self.follow_target = (chara, actor)
        try:
            self.track_resident(required=True)
        except Exception:
            self.follow_target = None
            raise
        return {"following": True, "chara": chara, "actor_id": actor, "setup_only": True}

    def track_resident(self, *, required=False, stop=None):
        if self.follow_target is None:
            return
        chara, actor = self.follow_target
        if self._follow_ready(required, stop) and not self.targeting(chara, actor):
            self.approach_npc(chara, expected=actor, stop=stop, required=required)

    def _follow_ready(self, required, stop):
        if self.screen() != "none" or self.me.call("pad.state")["active"]:
            if required:
                raise SetupError("follow-npc requires a clear screen and idle controller")
            return False
        return stop is None or not stop.is_set()

    def approach_npc(self, chara, *, expected=None, stop=None, required=False):
        """Place only the player, using the position where the client sees the resident."""
        actor = self.resident_actor(chara, expected)
        for dx, dz, yaw in ((0, 85, math.pi), (0, -85, 0), (85, 0, -math.pi / 2), (-85, 0, math.pi / 2)):
            if stop is not None and stop.is_set():
                return
            npc = self._client_resident(chara, actor)
            xyz = [npc.get(key) for key in ("x", "y", "z")]
            if not all(type(v) in (int, float) and math.isfinite(v) for v in xyz):
                raise SetupError(f"invalid client position for resident {chara}")
            x, y, z = xyz
            self.resident_actor(chara, actor)
            # A previous attempt can trigger a conversation or a card.
            if expected is not None and not self._follow_ready(required, stop):
                return
            self.tp(x + dx, y, z + dz, yaw)
            if self.targeting(chara, actor):
                return {"chara": chara, "actor_id": actor, "setup_only": True}
        raise SetupError(f"client did not target resident {chara} actor {actor} from any of four sides")

    def bring(self, chara):
        """Setup: the server puts the creature in front of the player."""
        self.where_is(chara)
        self._step("bring", chara)
        self._guard(lambda: self.server.console(f"tpnpc {chara} {self.slot()}", "tpnpc"))
        self.sleep(2)

    def talk(self, chara):
        self.bring(chara)
        self.press("A")
        self.sleep(1.5)
        if not self.settle():
            raise ActError(f"A in front of creature {chara} brought up nothing")

    def follow(self, chara):
        self.bring(chara)
        self.press("UP", 45)
        self.sleep(2)

    # -- after a quest --

    def clear(self):
        """Closes what a quest left open, so the next one starts from a free player."""
        try:
            self._guard(lambda: common.settle(self.me, at_least=1, quiet=2, most=30))
        except (AssertionError, SetupError):
            self._guard(lambda: self.server.console("endtalk", "endtalk"))

    def mark(self):
        self.steps = []
        self.at = len(self.server.read_log())
        self.walls = self._walls()

    def _walls(self):
        return self._guard(lambda: self.me.call("wall.violations")).get("total", 0)

    def alarms(self):
        out = [line.strip()[:200] for line in self.server.read_log()[self.at:].splitlines() if any(a in line for a in ALARMS)][:5]
        new = self._walls() - self.walls
        return out + ([f"the player's game reports {new} wall violations"] if new else [])

    def differs(self, mirror):
        """Names of the save bytes where the player differs from the server right now."""
        out = []
        for m in mirror:
            where = {"offset": m["offset"], "count": m["count"]}
            if self._call("save.read", **where)["hex"] != self._guard(lambda: self.me.call("save.read", **where))["hex"]:
                out.append(m["name"])
        return out

    def _wait(self, what, seconds, test):
        end = time.time() + seconds
        while not test():
            if time.time() > end:
                raise SetupError(f"gave up after {seconds} s waiting for {what}")
            self.sleep(0.3)
