# SPDX-License-Identifier: GPL-3.0-or-later
"""A stand-in for the server's bridge and one joined player, with invented quests, so the runner is tested without a game.

It answers in the shapes of the bridge (pkp_test_bridge_quests.cpp, pkp_world_why.cpp). A record runs when its conditions
hold; a quest ends when no record is left and its row condition holds. It refuses `quest.state`, which writes the save."""
from __future__ import annotations

import json

from bridge import BridgeError

AND, OR = 99998, 99999


class Clock:
    def __init__(self):
        self.now = 1000.0

    def time(self):
        self.now += 0.01
        return self.now

    def sleep(self, seconds):
        self.now += seconds


def leaf(kind, *args, invert=0):
    return {"kind": kind, "args": list(args), "invert": invert}


def group(kind, *children):
    return {"kind": kind, "children": list(children)}


class World:
    def __init__(self, quests, creatures=(), talks=None, learns=None, area_quests=None):
        """quests: {id: {"state", "list", "records": {id: tree}, "close": (type, arg)}}; talks: creature -> scene it plays;
        learns: item -> move the server learns when it is eaten."""
        self.quests, self.creatures = quests, set(creatures)
        self.talks, self.learns, self.area = talks or {}, learns or {}, area_quests
        for q in quests.values():
            q.setdefault("state", 1)
            q.setdefault("list", "")
            q.setdefault("records", {})
            q.setdefault("ran", set())
            q.setdefault("close", (0, 0))
        self.scenes, self.moves, self.bag, self.pos = set(), set(), {}, [0.0, 0.0, 0.0]
        self.front, self.open, self.log, self.calls, self.save, self.dead = None, "none", "", [], {}, False
        self.flags = {}   # offset -> scene while which the server's byte is set and the player is not told

    # -- the story --

    def value(self, node):
        if "children" in node:
            values = [self.value(c) for c in node["children"]]
            return all(values) if node["kind"] == AND else any(values)
        kind, a = node["kind"], node["args"]
        held = (kind in (1020, 1030) and a[0] in self.scenes or kind == 2200 and a[0] in self.moves or
                kind == 1 and a[0] in self.ran or kind == 2020 and self.bag.get(a[0], 0) >= a[1] or
                kind == 3000 and a[0] <= (self.pos[0] + 102400) // 100 < a[3])
        return bool(held) != bool(node["invert"])

    def tick(self):
        for q in self.quests.values():
            if q["state"] != 3:
                continue
            self.ran = q["ran"]
            for rid, tree in q["records"].items():
                if rid not in q["ran"] and self.value(tree):
                    q["ran"].add(rid)
            kind, arg = q["close"]
            if set(q["records"]) <= q["ran"] and (not kind or kind == 2 and arg in self.scenes):
                q["state"], q["list"] = 4, ""

    def trace(self, node):
        out = dict(node, value=int(self.value(node)), acting=0)
        if "children" in node:
            out["children"] = [self.trace(c) for c in node["children"]]
        return out

    # -- the server --

    def alive(self):
        return not self.dead

    def read_log(self):
        return self.log

    def console(self, command, answer="", seconds=10):
        self.calls.append(command)
        if command.startswith("tpnpc"):
            self.front = int(command.split()[1])
        return [command]

    def call(self, method, **p):
        self.calls.append(method)
        if self.dead:
            raise BridgeError("server: bridge closed")
        self.tick()
        if method == "quest.state":
            raise AssertionError("quest.state writes the save; the runner must never send it")
        if method in ("quest.get", "quest.start", "quest.met", "quest.why"):
            q = self.quests.get(p["quest"])
            if q is None:
                raise BridgeError(f"server: {method} refused: no such quest")
            if method == "quest.start":
                q["state"], q["list"] = 3, "to_end"
            if method == "quest.met":
                q["state"], q["list"] = 3, "to_end"
            if method == "quest.why":
                return self.why(p["quest"], q)
            return {"id": p["quest"], "state": q["state"], "met": False, "list": q["list"]}
        if method == "npcs":
            return {"npcs": [{"chara": c, "x": 500.0, "y": 0.0, "z": 500.0} for c in self.creatures]}
        if method == "tp":
            self.pos = [p["x"], p["y"], p["z"]]
            return {}
        if method == "bag.give":
            self.bag[p["item"]] = self.bag.get(p["item"], 0) + p["count"]
            return {}
        if method == "player":
            return {"slots": [{"item": i, "count": n} for i, n in self.bag.items() if n]}
        if method == "save.read":
            scene = self.flags.get(p["offset"])
            unset = scene is None or scene in self.scenes or not any(q["state"] == 3 for q in self.quests.values())
            return {"hex": self.save.get(p["offset"], "00") if unset else "10"}
        raise BridgeError(f"server: unknown method '{method}'")

    def why(self, quest, q):
        row = {"quest": quest, "state": q["state"], "flag": 0, "gates": []}
        if q["state"] != 3:
            return row
        if self.area is not None and quest not in self.area:
            return dict(row, reason="content unavailable or not loaded", steps=None)
        self.ran = q["ran"]
        kind, arg = q["close"]
        if kind:
            row["gates"] = [{"start": False, "type": kind, "raw16": [arg, 0, 0, 0, 0, 0, 0]}]
        row["steps"] = [{"record": r, "state": 0, "phase": 0, "runs": 0, "condition": self.trace(t)}
                        for r, t in q["records"].items() if r not in q["ran"]]
        return row


class Player:
    """The joined player's side of the bridge."""

    def __init__(self, world):
        self.w, self.cursor = world, 0

    def running(self):
        return not self.w.dead

    def status(self):
        return {"member": 1}

    def press(self, button, frames=6, settle=0.0):
        w = self.w
        if button == "A" and w.open == "talk":
            w.open = "none"
        elif button == "A" and w.open == "bag":
            item = next(i for i, n in w.bag.items() if n)
            if item in w.learns:
                w.moves.add(w.learns[item])
            w.bag[item] -= 1
            w.open = "none"
        elif button == "A" and w.front in w.talks:
            w.scenes.add(w.talks[w.front])
            w.open = "talk"
        w.tick()

    def bag(self, up):
        self.w.open = "bag" if up else "none"

    def walk(self, x, z, near, seconds):
        self.w.pos = [x, self.w.pos[1], z]
        self.w.tick()

    def call(self, method, **p):
        if method == "ui.screen":
            return {"kind": self.w.open}
        if method == "pos":
            return {"x": self.w.pos[0], "y": self.w.pos[1], "z": self.w.pos[2]}
        if method == "wall.violations":
            return {"total": 0}
        if method == "bag":
            return {"slots": [{"id": i, "slot": 0} for i, n in self.w.bag.items() if n], "selected_slot": 0}
        if method == "save.read":
            return {"hex": "00"}
        raise BridgeError(f"player: unknown method '{method}'")


class Run:
    def __init__(self, world):
        self.server, self.players, self.items = world, [Player(world)], {}


def census_text(records, quests, widths="1:1 1020:1 2020:3 2200:1 3000:6"):
    """The reader's output for invented data. records: (file, record, words, commands)."""
    lines = ["conditions native id:argument_count (excluding id and condition inversion)", widths]
    lines += [f"{f} {r} condition tree {tuple(w)} commands {json.loads(json.dumps(c)) and [tuple(x) for x in c]}" for f, r, w, c in records]
    lines += ["quest,content,file,records"] + [f"{q},{q},{f},1" for q, f in quests.items()]
    return "\n".join(lines) + "\n"
