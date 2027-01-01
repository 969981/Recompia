# SPDX-License-Identifier: GPL-3.0-or-later
"""A scene has ended: talk to the creature the quest data hands it to, or press through it when a record starts it."""
KINDS, GATES = (1020, 1030), (2,)


def missing(leaf, tables):
    scene = leaf.args[0]
    if scene in tables.talk_scenes or scene in tables.queued_scenes:
        return None
    return f"no record starts scene {scene} or hands it to a creature"


def act(port, leaf, tables):
    scene = leaf.args[0]
    for creature in sorted(tables.talk_scenes.get(scene, ())):
        if port.has(creature):
            port.talk(creature)
            return
    if scene in tables.talk_scenes and scene not in tables.queued_scenes:
        port.talk(sorted(tables.talk_scenes[scene])[0])   # reports that it is not here
    port.settle()
