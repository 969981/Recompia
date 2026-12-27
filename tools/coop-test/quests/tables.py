# SPDX-License-Identifier: GPL-3.0-or-later
"""What the drivers need to know beside the quest data. Anything private comes from a JSON file of the person's own
(QUEST_TABLES), never from this repository."""
from __future__ import annotations

import json
from dataclasses import dataclass, field


@dataclass
class Tables:
    meals: dict = field(default_factory=lambda: {20: 22})   # move -> the meal's item (scenarios/meal_move.py)
    spots: dict = field(default_factory=dict)                 # placed object kind -> [x, y, z, yaw] in the seed world
    mirror: list = field(default_factory=list)                # [{"name", "offset", "count"}] save bytes a player must be told
    talk_scenes: dict = field(default_factory=dict)           # scene -> creatures that hand it out (from the quest data)
    queued_scenes: set = field(default_factory=set)           # scenes a record starts by itself
    requests: dict = field(default_factory=dict)              # request -> {"kind", "charas", "item", "count"}

    @classmethod
    def load(cls, census, path=None, requests=None):
        t = cls()
        if requests:
            with open(requests, encoding="utf-8") as f:
                t.requests = {int(k): v for k, v in json.load(f).items()}
        if path:
            with open(path, encoding="utf-8") as f:
                data = json.load(f)
            t.meals.update({int(k): v for k, v in data.get("meals", {}).items()})
            t.spots.update({int(k): v for k, v in data.get("spots", {}).items()})
            t.mirror = data.get("mirror", [])
        if census:
            t.talk_scenes, t.queued_scenes = census.scene_sources()
        return t
