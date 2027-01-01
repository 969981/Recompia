"""A player eats the meal that teaches the stronger Leafage (#1605): the world learns the move and keeps it over a rejoin.
The test world must not have the move yet. Two rules of the game itself come first: with full points nothing can be eaten, and a salad only
restores points until the story has opened its strength (STRENGTH)."""
import time

from common import bag_count, check, choose, open_quest, settle, slot_of, stand, wait
from companion import Failure, is_world_screen
from quest_trace import LEARNING, leaves

MEAL, MOVE = 22, 20   # the simple salad (2645 is the number of its name)
LEARNED_MOVE_KIND = 2200
STRENGTH = 71         # the story's unlock that lets a salad make Leafage stronger
OPEN_GROUND, WATER_GUN, SPRAYS = (1013, 37, 1132), 3, 8
_TARGET_BLOCKERS = ("talk_ready", "pickup", "carry", "object", "drop")


def _is_int(v):
    return isinstance(v, int) and not isinstance(v, bool)


def moves(run):
    since = len(run.server.read_log())
    run.server.console("abilities show")
    line = run.server.wait_log(r"moves learned:", 8, since)
    return [int(n) for n in line.split("moves learned:", 1)[1].split(";")[0].split() if n.isdigit()]


def _confirm_world_hand(p, item, picked, seconds=2.5):
    """Confirm bag closed to world screen, live item_out holds the picked/selected nonempty bag slot for `item`, and clear world A target."""
    try:
        held = p.confirm_held_item(item, picked, close_timeout=6, hold_timeout=seconds)
    except Failure as e:
        raise AssertionError(str(e)) from None

    tgt = p.call("target")
    if not isinstance(tgt, dict):
        raise AssertionError(f"missing target state before eating item {item} (picked={picked}, state={held}, target={tgt!r})")
    missing_tgt = [k for k in _TARGET_BLOCKERS if k not in tgt]
    if missing_tgt:
        raise AssertionError(
            f"missing target fields {missing_tgt} before eating item {item} (picked={picked}, state={held}, target={tgt})"
        )
    blockers = {k: tgt[k] for k in _TARGET_BLOCKERS if tgt[k]}
    if blockers:
        raise AssertionError(
            f"world A is blocked by target {blockers} before eating item {item} (picked={picked}, state={held}, target={tgt})"
        )
    ui_now = p.call("ui.screen")
    if not is_world_screen(ui_now):
        raise AssertionError(
            f"left world screen before pressing world A for item {item} (picked={picked}, ui={ui_now}, state={held}, target={tgt})"
        )
    return {
        **held,
        "ui": ui_now,
        "target": tgt,
    }


def spend_points(run, p, slot):
    """Sprays into the open until the server knows of fewer points: eating is refused at full points."""
    stand(run, slot, OPEN_GROUND)
    choose(p, WATER_GUN)
    full = run.server.call("player", slot=slot)["pp"]
    for _ in range(SPRAYS):
        p.press("ZR", 10)
        time.sleep(1.2)
    return wait("points spent", 10, lambda: run.server.call("player", slot=slot)["pp"] < full)


def eat(run, p, slot, item):
    """As a player does it: select the food in the bag, take it into hand, then press A once in the world."""
    run.server.call("bag.give", slot=slot, item=item, count=2)
    return eat_from_bag(run, p, slot, item)


def eat_from_bag(run, p, slot, item):
    """Consume an existing item without changing what is available to the player."""
    wait(
        f"item {item} in the own bag",
        10,
        lambda: any(
            isinstance(x, dict) and x.get("id") == item and _is_int(x.get("count")) and x["count"] > 0
            for x in (p.call("bag").get("slots") or [])
        ),
    )
    before = bag_count(run, slot, item)
    if before <= 0:
        raise AssertionError(f"server bag count for item {item} is {before} before eating")

    p.bag(True)
    picked = p.select_bag_item(item)
    p.press("A")
    world_state = _confirm_world_hand(p, item, picked)

    still = bag_count(run, slot, item)
    if still != before:
        raise AssertionError(
            f"server bag count for item {item} changed from {before} to {still} before world A "
            f"(picked={picked}, world={world_state})"
        )

    time.sleep(1.5)   # the item is out before the player can eat
    p.press("A")
    try:
        wait(f"server consumption of item {item}", 12, lambda: bag_count(run, slot, item) < before)
    except AssertionError:
        after = bag_count(run, slot, item)
        after_ui = p.call("ui.screen")
        after_st = p.call("status")
        after_bag = p.call("bag")
        after_tgt = p.call("target")
        raise AssertionError(
            f"item {item} was not consumed on the server after world A "
            f"(before={before}, after={after}, picked={picked}, before_world_a={world_state}, "
            f"after_ui={after_ui}, after_status={after_st}, "
            f"after_selected_slot={after_bag.get('selected_slot') if isinstance(after_bag, dict) else None}, "
            f"after_target={after_tgt})"
        ) from None
    after = bag_count(run, slot, item)
    if after >= before:
        raise AssertionError(
            f"server bag count for item {item} did not decrease after world A "
            f"(before={before}, after={after}, picked={picked}, before_world_a={world_state})"
        )
    return {
        "item": item,
        "picked": picked,
        "before": before,
        "after": after,
        "world": world_state,
    }


def _matching_leaves(step):
    """Yield matching learned-move leaves from a step's native condition tree."""
    cond = step.get("condition") if isinstance(step, dict) else None
    if not isinstance(cond, dict):
        return
    for leaf in leaves(cond):
        if (isinstance(leaf, dict) and leaf.get("kind") == LEARNED_MOVE_KIND
                and leaf.get("invert") == 0 and leaf.get("args") == [MOVE]):
            yield leaf


def _find_pending_move_test(why_data):
    """Return the initial pending move-learned observation (value == 0) and record ID from `steps`."""
    if not isinstance(why_data, dict):
        return None
    for step in why_data.get("steps") or []:
        if not isinstance(step, dict) or not _is_int(step.get("record")):
            continue
        for leaf in _matching_leaves(step):
            if _is_int(leaf.get("value")) and leaf["value"] == 0 and _is_int(leaf.get("ms")):
                return {
                    "source": "steps",
                    "record": step["record"],
                    "phase": step.get("phase"),
                    "runs": step.get("runs"),
                    "value": leaf["value"],
                    "ms": leaf["ms"],
                }
    return None


def _find_learned_observation(why_data, initial):
    """Return a fresh native value == 1 observation for the same record ID in `steps` or `ran_steps`."""
    if not isinstance(why_data, dict):
        return None
    for source in ("steps", "ran_steps"):
        for step in why_data.get(source) or []:
            if not isinstance(step, dict) or step.get("record") != initial["record"]:
                continue
            for leaf in _matching_leaves(step):
                if _is_int(leaf.get("value")) and leaf["value"] == 1 and _is_int(leaf.get("ms")) and leaf["ms"] > initial["ms"]:
                    return {
                        "source": source,
                        "record": step["record"],
                        "phase": step.get("phase"),
                        "runs": step.get("runs"),
                        "value": leaf["value"],
                        "ms": leaf["ms"],
                    }
    return None


def _compact_leaf(leaf):
    if not isinstance(leaf, dict):
        return None
    return {k: leaf[k] for k in ("kind", "args", "value", "raw", "ms", "reason") if k in leaf}


def _quest_evidence(run, initial=None):
    try:
        final_why = run.server.call("quest.why", quest=LEARNING)
    except Exception as e:
        final_why = f"<quest.why error: {e}>"
    try:
        final_quest = run.server.call("quest.get", quest=LEARNING)
    except Exception as e:
        final_quest = f"<quest.get error: {e}>"
    evidence = {
        "quest": LEARNING,
        "move": MOVE,
        "initial": initial,
        "quest_get": final_quest,
    }
    if not isinstance(final_why, dict):
        evidence["why"] = final_why
        return evidence

    evidence["why_state"] = final_why.get("state")
    evidence["why_ms"] = final_why.get("ms")
    if "reason" in final_why:
        evidence["why_reason"] = final_why["reason"]

    target_rec = initial["record"] if isinstance(initial, dict) else None
    step_recs = []
    ran_recs = []
    matches = []
    for source in ("steps", "ran_steps"):
        for step in final_why.get(source) or []:
            if not isinstance(step, dict):
                continue
            rec = step.get("record")
            if source == "steps":
                step_recs.append(rec)
            else:
                ran_recs.append({"record": rec, "runs": step.get("runs"), "phase": step.get("phase")})
            matched_leaves = [_compact_leaf(leaf) for leaf in _matching_leaves(step)]
            if (target_rec is not None and rec == target_rec) or (target_rec is None and matched_leaves):
                matches.append({
                    "source": source,
                    "record": rec,
                    "phase": step.get("phase"),
                    "runs": step.get("runs"),
                    "leaves": matched_leaves,
                })
    evidence["step_records"] = step_recs
    evidence["ran_records"] = ran_recs
    evidence["matches"] = matches
    return evidence


def run(run):
    p = run.players[0]
    check(run, "talks at join", lambda: settle(p))
    slot = slot_of(p)
    if MOVE in moves(run):
        raise AssertionError("the test world already has the move")
    open_quest(run, LEARNING)
    run.server.console(f"abilities set {STRENGTH}")
    try:
        initial = wait(
            f"pending move-learned condition for quest {LEARNING}",
            10,
            lambda: _find_pending_move_test(run.server.call("quest.why", quest=LEARNING)),
        )
    except AssertionError as e:
        raise AssertionError(f"{e} (evidence={_quest_evidence(run)})") from None

    def learned():
        spend_points(run, p, slot)
        eat(run, p, slot, MEAL)
        run.server.wait_log(rf"learned move {MOVE} from a meal", 40)
        wait("the learned move", 40, lambda: MOVE in moves(run))
        settle(p, at_least=8)   # the scene that shows the new move: the story waits for its end
        return {"moves": moves(run)}

    if check(run, "10: eating the meal teaches the world", learned):
        def quest_condition():
            try:
                match = wait(
                    f"fresh true move-learned observation for quest {LEARNING} record {initial['record']}",
                    15,
                    lambda: _find_learned_observation(run.server.call("quest.why", quest=LEARNING), initial),
                )
            except AssertionError as e:
                raise AssertionError(f"{e} (evidence={_quest_evidence(run, initial)})") from None
            return {
                "quest": LEARNING,
                "move": MOVE,
                "record": initial["record"],
                "before": {"value": initial["value"], "ms": initial["ms"]},
                "after": {
                    "source": match["source"],
                    "value": match["value"],
                    "ms": match["ms"],
                    "phase": match["phase"],
                    "runs": match["runs"],
                },
            }

        check(run, f"10: quest {LEARNING} reads move learned condition", quest_condition)

        def rejoin():
            p.leave()
            run.rejoin()
            settle(p, at_least=8)
            if MOVE not in moves(run):
                raise AssertionError(f"learned move {MOVE} was not kept over rejoin")
            return {"moves": moves(run)}

        check(run, "10: kept over a rejoin", rejoin)
    return {}
