# SPDX-License-Identifier: GPL-3.0-or-later
"""Controller and inventory operations available to a scripted visitor."""
from __future__ import annotations

from companion import BUTTONS
from .errors import ActError, SetupError

_ITEM = (1, 65535)
READS = {
    "target": "target", "pad": "pad.state",
    "bag-list": "bag", "box": "box", "dialog": "talk.text",
}
SPECS = {
    **{name: (None, ()) for name in READS},
    "press": ("press", ((0, len(BUTTONS)-1), (1, 600))),
    "open-bag": ("open_bag", ()), "close-bag": ("close_bag", ()),
    "open-box": ("open_box", ()), "close": ("close", ()),
    "take": ("take", ((0, 19),)), "put": ("put", ((0, 29),)),
    "select-item": ("select_item", (_ITEM,)),
    "find-item": ("find_item", (_ITEM,)),
    "eat": ("eat", (_ITEM,)), "choose": ("choose", ((0, 1000),)),
    "use": ("use", ((0, 1000), (1, 600))),
    "travel": ("travel", ((1, 5),)),
    "hand-in-all": ("hand_in_all", (_ITEM, _ITEM, _ITEM)),
    "break-at": ("break_at", ((0, 4095), (0, 511), (1, 4095), _ITEM, (0, 1000), (1, 50))),
}


class PlayerActions:
    def press(self, button, frames):
        if self.player.call("pad.state")["active"]:
            raise SetupError("another controller action is active")
        try:
            self.player.press(BUTTONS[button], frames)
        finally:
            self.player.call("pad.clear")
        return {"button": BUTTONS[button], "frames": frames}

    def open_bag(self):
        return self.player.bag(True)

    def close_bag(self):
        return self.player.bag(False)

    def open_box(self):
        return self.player.open_box()

    def close(self):
        return self.player.close()

    def take(self, slot):
        return self.player.take(slot)

    def put(self, slot):
        return self.player.put(slot)

    def select_item(self, item):
        return self.player.select_bag_item(item)

    def find_item(self, item):
        slots = self.server.call("player", slot=self._slot())["slots"]
        matches = [s for s in slots if s.get("item") == item and s["count"] > 0]
        return {"item": item, "count": sum(s["count"] for s in matches), "stacks": matches}

    def hand_in_all(self, request, chara, item):
        """Require that the native conversation consumes the entire matching quantity."""
        count = self.find_item(item)["count"]
        if not count:
            raise SetupError(f"no item {item} in bag")
        return self.hand_in(request, chara, item, count)

    def eat(self, item):
        import meal_move
        before = self.bag(item)["count"]
        if before < 1:
            raise SetupError(f"no item {item} in bag")
        meal_move.eat_from_bag(self.run, self.player, self._slot(), item)
        after = self.bag(item)["count"]
        if before - after != 1:
            raise ActError(f"expected to consume one item {item}, observed {before - after}")
        return {"item": item, "before": before, "after": after}

    def choose(self, ability):
        self._choose(ability)
        return {"selected": ability}

    def use(self, ability, frames):
        self._choose(ability)
        return self.press(BUTTONS.index("ZR"), frames)

    def travel(self, area):
        import common
        common.trip(self.run, self.player, area)
        return {"area": area}

    def break_at(self, x, y, z, block, ability, hits):
        """Setup at a known approach cell, then use the real wheel and trigger."""
        self.stand(x, y, z - 1)
        return self.break_block(block, ability, hits)
