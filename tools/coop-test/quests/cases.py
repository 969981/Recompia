# SPDX-License-Identifier: GPL-3.0-or-later
"""Named checks for one fault each: a quest that must get past a record, or hand-written steps and what must be true after.

A case file (JSON): [{"name", "quest"?, "past_record"? (else the quest must finish), "told"? (the player must have the mirror
bytes), "steps"?: [[op, args...]], "expect"?: {"log"} | {"quest", "state"}}]
"quest" plays the quest (a "past_record" counts only when the runner acted for that record; a full quest counts only when
player acts ran); "steps" are the port's own ops, for what no quest record describes (must include a non-setup action op,
and expected state must not already hold before action). Successful observations are reported as 'observed' only."""
from __future__ import annotations

import re
import time

from . import report, runner
from .port import ActError, GameGone, SetupError

OPS = ("tp", "walk", "press", "give", "eat", "bring", "talk", "follow", "settle", "start", "met")
SETUP_OPS = report.SETUP_OPS
ACTION_OPS = report.ACTION_OPS


class _ToolFault(Exception):
    pass


def _is_int(value):
    return isinstance(value, int) and not isinstance(value, bool)


def _alarm_reason(port):
    alarms = port.alarms()
    return f"alarms: {'; '.join(str(a) for a in alarms[:3])}" if alarms else None


def _parse_steps(case):
    steps = case["steps"]
    if not isinstance(steps, list) or not steps:
        raise _ToolFault("case has no steps")
    parsed = []
    for step in steps:
        if not isinstance(step, (list, tuple)) or not step or not isinstance(step[0], str):
            raise _ToolFault(f"invalid step {step!r}")
        if step[0] not in OPS:
            raise _ToolFault(f"unknown step '{step[0]}'")
        parsed.append((step[0], step[1:]))

    want = case.get("expect")
    if not isinstance(want, dict):
        raise _ToolFault("case is missing 'expect' object")
    has_log, has_state = "log" in want, ("quest" in want or "state" in want)
    if has_log == has_state:
        raise _ToolFault("expect must specify either 'log' or ('quest' and 'state')")
    if has_log:
        if not isinstance(want["log"], str) or not want["log"]:
            raise _ToolFault("expect.log must be a non-empty string")
        try:
            return parsed, want, re.compile(want["log"])
        except re.error as e:
            raise _ToolFault(f"invalid expect.log pattern: {e}") from e
    if not (_is_int(want.get("quest")) and _is_int(want.get("state"))):
        raise _ToolFault("expect.quest and expect.state must be ints")
    return parsed, want, None


def evaluate_case(port, case, tables, limits, clock=None):
    """Evaluate one named case and return a structured verdict dict (failed, unreachable, tool_fault, or observed)."""
    clock = clock or time.time
    try:
        if not isinstance(case, dict):
            raise _ToolFault("case must be a JSON object")
        raw_told = case.get("told", False)
        if not isinstance(raw_told, bool):
            raise _ToolFault("'told' must be a boolean")
        if raw_told and not tables.mirror:
            raise _ToolFault("case sets 'told' but no mirror table is configured")
        if ("quest" in case) == ("steps" in case):
            raise _ToolFault("case must specify exactly one of 'quest' or 'steps'")

        if "quest" in case:
            quest_id, past = case["quest"], case.get("past_record")
            if not _is_int(quest_id) or (past is not None and not _is_int(past)):
                raise _ToolFault(f"invalid quest/past_record ({quest_id!r}, {past!r})")
            verdict, detail = report.classify_quest(
                runner.play(port, quest_id, tables, limits, clock), check_told=raw_told, past_record=past,
            )
            return report.outcome(verdict, f"tool fault: {detail}" if verdict == report.TOOL_FAULT else detail)

        parsed, want, pattern = _parse_steps(case)
        first_act = next((i for i, (op, _) in enumerate(parsed) if op in ACTION_OPS), None)
        if first_act is None:
            return report.outcome(report.UNREACHABLE, "says nothing: steps contain only setup ops (no player acts)")
        qid = None if pattern is not None else want["quest"]
        target_state = None if pattern is not None else want["state"]
        cur_state = None if pattern is not None else port.quest(qid)["state"]
        if pattern is None and cur_state == target_state:
            return report.outcome(report.UNREACHABLE, f"says nothing: quest {qid} is already at state {target_state}")

        port.mark()
        action_segments, cur_segment = [], None
        last_kind, last_op = None, None
        reached_by = None

        for i, (op, args) in enumerate(parsed):
            if i == first_act and pattern is None and first_act > 0 and cur_state == target_state:
                alarm = _alarm_reason(port)
                if alarm:
                    return report.outcome(report.FAILED, alarm)
                return report.outcome(report.UNREACHABLE, f"says nothing: quest {qid} already reached state {target_state} before player action")
            if op in ACTION_OPS:
                step_kind, step_op = "action", op
                last_kind, last_op = step_kind, step_op
            elif op == "settle":
                step_kind, step_op = (last_kind or "setup"), (last_op or "settle")
            else:
                step_kind, step_op = "setup", op
                last_kind, last_op = step_kind, step_op
                if cur_segment is not None:
                    action_segments.append("".join(cur_segment))
                    cur_segment = None

            log_before = len(port.server.read_log()) if pattern is not None else 0
            getattr(port, op)(*args)

            if pattern is not None:
                if step_kind == "action":
                    chunk = port.server.read_log()[log_before:]
                    if cur_segment is None:
                        cur_segment = [chunk]
                    else:
                        cur_segment.append(chunk)
            else:
                cur_state = port.quest(qid)["state"]
                if cur_state != target_state:
                    reached_by = None
                elif reached_by is None:
                    reached_by = (step_kind, step_op)

        pause_log_before = len(port.server.read_log()) if pattern is not None else 0
        port.sleep(limits.pause)
        if pattern is not None and last_kind == "action":
            chunk = port.server.read_log()[pause_log_before:]
            if cur_segment is None:
                cur_segment = [chunk]
            else:
                cur_segment.append(chunk)
        if cur_segment is not None:
            action_segments.append("".join(cur_segment))

        alarm = _alarm_reason(port)
        if alarm:
            return report.outcome(report.FAILED, alarm)
        if raw_told:
            diff = port.differs(tables.mirror)
            if diff:
                return report.outcome(report.FAILED, f"the player was not told: {diff}")
        if pattern is not None:
            if not any(pattern.search(seg) for seg in action_segments):
                return report.outcome(report.FAILED, f"no '{want['log']}' in the server's log from player action")
            return report.outcome(report.OBSERVED, "the server's log has it (observed without a picture)")

        cur_state = port.quest(qid)["state"]
        if cur_state != target_state:
            return report.outcome(report.FAILED, f"quest {qid} is at {cur_state}")
        if reached_by is None:
            reached_by = (last_kind or "setup", last_op or "setup")
        if reached_by[0] != "action":
            cause = reached_by[1]
            return report.outcome(
                report.UNREACHABLE,
                f"says nothing: quest {qid} reached state {target_state} via setup op '{cause}' without qualifying player action",
            )
        return report.outcome(report.OBSERVED, f"quest {qid} is at {cur_state} (observed without a picture)")
    except GameGone:
        raise
    except _ToolFault as e:
        return report.outcome(report.TOOL_FAULT, f"tool fault: {e}")
    except SetupError as e:
        return report.outcome(report.UNREACHABLE, str(e))
    except ActError as e:
        return report.outcome(report.FAILED, str(e))
    except Exception as e:
        return report.outcome(report.TOOL_FAULT, f"tool fault: {type(e).__name__}: {e}")


def run_case(port, case, tables, limits, clock=None):
    """(observed, why). True only for observed outcomes; False for failed, unreachable, and tool_fault."""
    ev = evaluate_case(port, case, tables, limits, clock)
    return ev["verdict"] == report.OBSERVED, ev["why"]
