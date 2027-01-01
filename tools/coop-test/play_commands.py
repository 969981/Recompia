#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Run scripted allowlisted player commands against fresh CoopRun sessions."""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
from threading import Event
import json
import os
import re
import sys
import tempfile
import time
from typing import Any

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

from companion import BridgeError, Failure  # noqa: E402
from bot_client import preflight
from companion import BUTTONS
from quests.command_actions import READS, SPECS as ACTIONS
from quests.command_checks import SPECS as CHECKS
from coop_run import CoopRun  # noqa: E402

MIN_FREE_GIB = 12.0
MAX_LINE_REPEAT = 100
MAX_STEPS = 1000
INT_RE = re.compile(r"-?\d+")
DIALOGUE_COMMANDS = frozenset({"talk", "accept", "hand-in", "hand-in-all", "show-item"})

# Allowlisted CLI commands: cli_name -> (PlayerCommands method or None, arg bounds)
SPECS: dict[str, tuple[str | None, tuple[tuple[int, int], ...]]] = {
    "settle": ("settle", ()),
    **ACTIONS,
    **CHECKS,
    "stand": ("stand", ((0, 4095), (0, 511), (0, 4095))),
    "stick": ("stick", ((-32767, 32767), (-32767, 32767), (1, 600))),
    "position": ("position", ()),
    "move-to": ("move_to", ((1, 100), *((-102400, 102400),) * 3, (1, 10000), (0, 1))),
    "follow-npc": ("follow_npc", ((1, 65535),)),
    "approach-npc": ("approach_npc", ((1, 65535),)),
    "move-npc": ("move_npc", ((1, 100), (1, 65535), (1, 10000), (0, 1))),
    "at": ("at", ((-102400, 102400), (-102400, 102400), (-102400, 102400), (0, 10000))),
    "scan": ("scan", ((1, 4),)),
    "clear": ("clear", ((0, 1000),)),
    "stage": ("stage", ((1, 65535),)),
    "setup-item": ("setup_item", ((1, 65535), (1, 99))),
    "break": ("break_block", ((1, 65535), (0, 1000), (1, 50))),
    "pickup": ("pickup", ((1, 65535), (1, 999))),
    "bag": ("bag", ((1, 65535),)),
    "nearby": ("nearby", ((1, 10000),)),
    "choice": ("choice", ((0, 255),)),
    "talk": ("talk", ((1, 65535),)),
    "quest-start": ("quest_start", ((1, 65535),)),
    "quest": ("quest", ((1, 65535),)),
    "accept": ("accept", ((1, 65535),)),
    "hand-in": ("hand_in", ((1, 65535), (1, 65535), (1, 65535), (1, 999))),
    "show-item": ("show_item", ((1, 65535), (1, 65535), (1, 65535))),
    "mark": (None, ((1, 65535),)),
    "gained": (None, ((1, 65535), (0, 999))),
}


def _parse_command(parts: list[str], label: str) -> tuple[str, list[int]]:
    name = parts[0].lower()
    if name not in SPECS:
        raise ValueError(f"{label}: unknown command '{name}'")
    _, bounds = SPECS[name]
    if len(parts) - 1 != len(bounds):
        raise ValueError(f"{label}: '{name}' expects {len(bounds)} arg(s), got {len(parts) - 1}")
    if name == "follow-npc" and parts[1].lower() == "off":
        return name, [0]
    vals: list[int] = []
    for idx, (tok, (lo, hi)) in enumerate(zip(parts[1:], bounds), 1):
        if name == "press" and idx == 1 and tok.upper() in BUTTONS:
            tok = str(BUTTONS.index(tok.upper()))
        if not INT_RE.fullmatch(tok):
            raise ValueError(f"{label}: '{name}' arg {idx} must be an integer, got '{tok}'")
        val = int(tok, 10)
        if not (lo <= val <= hi):
            raise ValueError(f"{label}: '{name}' arg {idx} out of bounds [{lo}, {hi}]: {val}")
        vals.append(val)
    return name, vals


def parse_line(raw: str, loc: str | int) -> tuple[int, tuple[str, list[int]]] | None:
    label = f"line {loc}" if isinstance(loc, int) else loc
    text = raw.split("#", 1)[0].strip()
    if not text:
        return None
    if text.startswith("/"):
        text = text[1:]
    parts = text.split()
    if not parts:
        raise ValueError(f"{label}: empty command")
    if parts[0].lower() == "repeat":
        if len(parts) < 3:
            raise ValueError(f"{label}: 'repeat' expects '<count> <command> [args...]'")
        tok = parts[1]
        if not INT_RE.fullmatch(tok):
            raise ValueError(f"{label}: 'repeat' count must be an integer, got '{tok}'")
        count = int(tok, 10)
        if not (1 <= count <= MAX_LINE_REPEAT):
            raise ValueError(
                f"{label}: 'repeat' count out of bounds [1, {MAX_LINE_REPEAT}]: {count}"
            )
        cmd_parts = parts[2:]
        if cmd_parts[0].startswith("/"):
            cmd_parts[0] = cmd_parts[0][1:]
            if not cmd_parts[0]:
                raise ValueError(f"{label}: empty command after 'repeat'")
        if cmd_parts[0].lower() == "repeat":
            raise ValueError(f"{label}: nested 'repeat' is not allowed")
        return count, _parse_command(cmd_parts, label)
    return 1, _parse_command(parts, label)


def load_commands(
    sources: list[tuple[str, str]],
    *,
    allow_trailing_choices: bool = False,
) -> list[tuple[str, list[int]]]:
    steps: list[tuple[str, list[int]]] = []
    do_idx = 0
    for kind, value in sources:
        if kind == "file":
            label = value
            with open(value, encoding="utf-8") as f:
                lines = f.read().splitlines()
        elif kind == "do":
            do_idx += 1
            label = f"--do #{do_idx}"
            lines = value.splitlines()
        else:
            raise ValueError(f"unknown source kind '{kind}'")
        for lineno, raw in enumerate(lines, 1):
            parsed = parse_line(raw, f"{label}:{lineno}")
            if parsed is None:
                continue
            count, cmd = parsed
            if len(steps) + count > MAX_STEPS:
                raise ValueError(
                    f"{label}:{lineno}: expanded command count exceeds limit ({MAX_STEPS})"
                )
            steps.extend((cmd[0], list(cmd[1])) for _ in range(count))
    if not steps:
        raise ValueError("no commands to run")
    marked: set[int] = set()
    pending_choices: list[int] = []
    for i, (op, args) in enumerate(steps, 1):
        if op == "mark":
            marked.add(args[0])
        if op == "gained" and args[0] not in marked:
            raise ValueError(f"step {i}: mark item {args[0]} before checking its gain")
        if op == "choice":
            pending_choices.append(args[0])
        elif op in DIALOGUE_COMMANDS:
            pending_choices.clear()
    if pending_choices and not allow_trailing_choices:
        raise ValueError(
            f"unused dialogue choice(s) with no following dialogue command: {pending_choices}"
        )
    return steps


def emit(record: dict[str, Any]) -> None:
    print(json.dumps(record, default=str), flush=True)


def parse_choice_reply(raw: str, count: int) -> int:
    """Parse a 0-based index or `/choice N` reply for a dialogue prompt."""
    text = raw.split("#", 1)[0].strip()
    if not text:
        raise ValueError(f"enter a choice index 0..{count - 1} or /choice N")
    parts = text.split()
    if len(parts) == 1 and INT_RE.fullmatch(parts[0]):
        idx = int(parts[0], 10)
    elif len(parts) == 2:
        head = parts[0][1:] if parts[0].startswith("/") else parts[0]
        if head.lower() != "choice" or not INT_RE.fullmatch(parts[1]):
            raise ValueError(f"invalid choice '{text}': expected 0..{count - 1} or /choice N")
        idx = int(parts[1], 10)
    else:
        raise ValueError(f"invalid choice '{text}': expected 0..{count - 1} or /choice N")
    if not (0 <= idx < count):
        raise ValueError(f"choice index {idx} out of range [0, {count - 1}]")
    return idx


def unexpected_choice(prompt: dict[str, Any]) -> int:
    raise ValueError(f"unexpected dialogue choice during replay: {prompt}")


def ask_dialogue_choice(prompt: dict[str, Any]) -> int:
    """Emit flushed choice options JSON and read a validated pick synchronously from stdin."""
    count = int(prompt["count"])
    if count <= 0:
        raise ValueError(f"dialogue prompt has no selectable options (count={count})")
    emit({"choice_prompt": True, **prompt})
    while True:
        raw = sys.stdin.readline()
        if not raw:
            raise EOFError(
                f"EOF waiting for dialogue choice (talk {prompt.get('talk_id')} "
                f"choices {prompt.get('seq')})"
            )
        try:
            return parse_choice_reply(raw, count)
        except ValueError as exc:
            emit({"rejected": str(exc)})


def format_command(name: str, vals: list[int]) -> str:
    if name == "follow-npc" and vals == [0]:
        return "follow-npc off"
    if name == "press":
        return f"press {BUTTONS[vals[0]]} {vals[1]}"
    return f"{name} {' '.join(str(v) for v in vals)}" if vals else name


def _cell_of(data: Any) -> list[int] | None:
    if isinstance(data, dict) and isinstance(data.get("cell"), (list, tuple)):
        return [int(v) for v in data["cell"]]
    return None


def stable_observation(name: str, res: Any) -> Any:
    if not isinstance(res, dict):
        return res
    if name == "settle":
        return {"settled": bool(res.get("settled", True))}
    if name in ("at", "move-to", "move-npc", "expect-near"):
        return {"within_tolerance": True}
    if name == "follow-npc":
        return {"following": res["following"], "chara": res.get("chara")}
    if name == "approach-npc":
        return {"chara": res["chara"], "setup_only": True}
    if name == "npc-location":
        return {"chara": res["chara"], "cell": res["cell"]}
    if name in ("request", "expect-request"):
        return {key: value for key, value in res.items() if key != "actor"}
    if name == "position":
        return {"cell": _cell_of(res)}
    if name == "stick":
        return {
            "frames": res.get("frames"),
            "before_cell": _cell_of(res.get("before")),
            "after_cell": _cell_of(res.get("after")),
        }
    if name == "stand":
        return {"target": res.get("target"), "cell": _cell_of(res), "ahead": res.get("ahead")}
    if name == "nearby":
        npcs = sorted(
            int(n["chara"])
            for n in res.get("npcs", [])
            if isinstance(n, dict) and "chara" in n
        )
        return {"radius": res.get("radius"), "npcs": npcs}
    if name == "scan":
        return {k: res.get(k) for k in ("origin", "ahead", "radius", "cells")}
    if name == "clear":
        return {k: res.get(k) for k in ("target", "ability", "before", "after", "hits", "credits", "cleared")}
    if name == "stage":
        return {k: res.get(k) for k in ("target", "before", "block", "staged")}
    if name == "setup-item":
        return {k: res.get(k) for k in ("item", "count", "before", "after", "delta", "setup_only")}
    if name in ("break", "break-at"):
        return {k: res.get(k) for k in ("target", "block", "ability", "before", "after", "hits", "credits", "steps")}
    if name == "pickup":
        return {k: res.get(k) for k in ("item", "before", "after", "gained")}
    if name == "bag":
        return {k: res.get(k) for k in ("item", "count")}
    if name == "choice":
        return {k: res.get(k) for k in ("choice", "queued")}
    if name == "talk":
        return {k: res.get(k) for k in ("chara", "event", "scene", "end", "answers", "by_default", "choices")}
    if name == "quest-start":
        return {k: res.get(k) for k in ("quest", "before", "after", "list", "met", "started")}
    if name == "quest":
        return {k: res.get(k) for k in ("quest", "state", "list", "met")}
    if name == "accept":
        return {
            k: res.get(k)
            for k in (
                "request", "resident", "event", "scene", "end",
                "answers", "by_default", "choices", "before", "after",
            )
        }
    if name in ("hand-in", "hand-in-all", "show-item"):
        return {
            k: res.get(k)
            for k in (
                "request", "chara", "item", "count", "consume",
                "bag_before", "bag_after", "lost",
                "before", "after",
                "event", "scene", "end", "answers", "by_default", "choices",
            )
        }
    if name == "mark":
        return {k: res.get(k) for k in ("item", "count")}
    if name == "gained":
        return {k: res.get(k) for k in ("item", "before", "after", "delta")}
    return res


def compare_observations(
    baseline: list[dict[str, Any]],
    current: list[dict[str, Any]],
    baseline_run: int,
) -> dict[str, Any] | None:
    for exp, obs in zip(baseline, current):
        if exp["obs"] != obs["obs"]:
            return {
                "baseline_run": baseline_run,
                "step": obs["step"],
                "cmd": obs["cmd"],
                "args": obs["args"],
                "command": format_command(obs["cmd"], obs["args"]),
                "expected": exp["obs"],
                "observed": obs["obs"],
            }
    if len(baseline) != len(current):
        idx = min(len(baseline), len(current))
        ref = baseline[idx] if idx < len(baseline) else current[idx]
        return {
            "baseline_run": baseline_run,
            "step": ref["step"],
            "cmd": ref["cmd"],
            "args": ref["args"],
            "command": format_command(ref["cmd"], ref["args"]),
            "expected": baseline[idx]["obs"] if idx < len(baseline) else None,
            "observed": current[idx]["obs"] if idx < len(current) else None,
        }
    return None


def run_step(run: CoopRun, cmds: Any, common: Any, marks: dict[int, int], name: str, vals: list[int]) -> Any:
    if name == "mark":
        item = vals[0]
        count = common.bag_count(run, common.slot_of(run.players[0]), item)
        marks[item] = count
        return {"item": item, "count": count}
    if name == "gained":
        item, expected = vals
        if item not in marks:
            raise Failure(f"gained {item}: call mark {item} first")
        after = common.bag_count(run, common.slot_of(run.players[0]), item)
        delta = after - marks[item]
        if delta != expected:
            raise Failure(f"item {item}: expected delta {expected}, got {delta} ({marks[item]} -> {after})")
        return {"item": item, "before": marks[item], "after": after, "delta": delta}
    if name in READS:
        return cmds.player.call(READS[name])
    method = SPECS[name][0]
    assert method is not None
    res = getattr(cmds, method)(*vals)
    if name == "setup-item" and vals[0] in marks:
        marks[vals[0]] += int(res["delta"])
    return res


def read_command(port):
    """Give the bridge to one worker only while the main thread waits on stdin."""
    if port is None or port.follow_target is None:
        return sys.stdin.readline()
    stop = Event()

    def maintain():
        try:
            while not stop.wait(0.5):
                port.track_resident(stop=stop)
        except Exception as exc:
            emit({"follow_error": str(exc), "action": "send /quit or EOF"})
            raise

    with ThreadPoolExecutor(max_workers=1) as worker:
        pending = worker.submit(maintain)
        try:
            line = sys.stdin.readline()
        finally:
            stop.set()
        pending.result()
        return line


def iter_commands(preset, interactive, marks, port=None):
    """Read one more action only after the previous result has been flushed."""
    yield from preset
    if not interactive:
        return
    emitted = len(preset)
    while True:
        emit({"ready": True, "step": emitted + 1})
        raw = read_command(port)
        if not raw or raw.strip().lower() == "/quit":
            if not emitted:
                raise Failure("no commands executed")
            return
        try:
            parsed = parse_line(raw, "stdin")
            if not parsed:
                continue
            count, (name, vals) = parsed
            if emitted + count > MAX_STEPS:
                raise ValueError(f"limit of {MAX_STEPS} commands per session")
            if name == "gained" and vals[0] not in marks:
                raise ValueError("mark this item before checking its gain")
        except ValueError as exc:
            emit({"rejected": str(exc)})
            continue
        for _ in range(count):
            emitted += 1
            yield name, vals


def recorded_lines(observations: list[dict[str, Any]]) -> list[str]:
    """Format a successful run's commands, recording actual dialogue choices made."""
    lines: list[str] = []
    for row in observations:
        cmd = row["cmd"]
        if cmd == "choice":
            continue
        if cmd in DIALOGUE_COMMANDS:
            obs = row.get("obs")
            choices = obs.get("choices") if isinstance(obs, dict) else None
            if isinstance(choices, list):
                for pick in choices:
                    lines.append(format_command("choice", [int(pick)]))
        lines.append(format_command(cmd, row["args"]))
    return lines


def run_once(idx: int, args: argparse.Namespace, steps: list[tuple[str, list[int]]]) -> dict[str, Any]:
    from quests.commands import PlayerCommands
    import common

    with tempfile.TemporaryDirectory(prefix="play-commands-") as tmpdir:
        run = CoopRun(args.game, args.seed, players=1, out=tmpdir, area=args.area)
        marks: dict[int, int] = {}
        observations: list[dict[str, Any]] = []
        error: str | None = None
        failed_step: int | None = None
        failed_cmd: str | None = None
        step_error: str | None = None
        try:
            with run:
                picker = ask_dialogue_choice if args.ask_choices else None
                if not (args.ask_choices or args.record or args.interactive) and any(
                    kind == "file" for kind, _ in args.sources
                ):
                    picker = unexpected_choice
                cmds = PlayerCommands(run, choice_picker=picker)
                commands = iter_commands(steps, args.interactive, marks, cmds.port)
                for step_no, (name, vals) in enumerate(commands, 1):
                    t0 = time.monotonic()
                    try:
                        if name != "follow-npc":
                            cmds.port.track_resident()
                        res = run_step(run, cmds, common, marks, name, vals)
                        observations.append({
                            "step": step_no,
                            "cmd": name,
                            "args": vals,
                            "obs": stable_observation(name, res),
                        })
                        emit({"run": idx, "step": step_no, "cmd": name, "args": vals, "ok": True,
                              "result": res, "seconds": round(time.monotonic() - t0, 2)})
                    except Exception as e:
                        failed_step = step_no
                        failed_cmd = format_command(name, vals)
                        step_error = str(e) or type(e).__name__
                        emit({"run": idx, "step": step_no, "cmd": name, "args": vals, "ok": False,
                              "error": step_error, "seconds": round(time.monotonic() - t0, 2)})
                        break
                if failed_step is None:
                    unused = cmds.pending_choices()
                    if unused:
                        failed_step = len(observations)
                        failed_cmd = "choice"
                        step_error = f"unused dialogue choice(s): {unused}"
                        emit({"run": idx, "step": failed_step, "cmd": "choice", "args": unused,
                              "ok": False, "error": step_error, "seconds": 0.0})
        except (Failure, BridgeError, OSError) as e:
            error = str(e)
        except Exception as e:
            error = f"{type(e).__name__}: {e}"
        alarms = run.alarms()
        problems = list(run.problems)
        bad_exit = {k: v for k, v in run.exit_codes.items() if v != 0}
        ok = not (failed_step or error or alarms or problems or bad_exit)
        return {"run": idx, "ok": ok, "error": error, "failed_step": failed_step,
                "failed_cmd": failed_cmd, "step_error": step_error,
                "observations": observations, "diff": None,
                "alarms": alarms, "problems": problems, "bad_exit": bad_exit}


class _AddSource(argparse.Action):
    def __init__(self, option_strings: list[str], dest: str, kind: str, **kwargs: Any) -> None:
        self._kind = kind
        super().__init__(option_strings, dest, **kwargs)

    def __call__(
        self,
        parser: argparse.ArgumentParser,
        namespace: argparse.Namespace,
        values: Any,
        option_string: str | None = None,
    ) -> None:
        items = list(getattr(namespace, self.dest, None) or [])
        items.append((self._kind, str(values)))
        setattr(namespace, self.dest, items)


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    ap = argparse.ArgumentParser(description="Run scripted player commands against CoopRun.")
    ap.add_argument(
        "--file",
        dest="sources",
        action=_AddSource,
        kind="file",
        default=[],
        metavar="PATH",
        help="script file with one command per line (repeatable, runs in CLI order)",
    )
    ap.add_argument(
        "--do",
        dest="sources",
        action=_AddSource,
        kind="do",
        default=[],
        metavar="CMD",
        help="inline command (repeatable, runs in CLI order)",
    )
    ap.add_argument("--repeat", type=int, default=1, help="fresh seed runs (1-100)")
    ap.add_argument("--plan", action="store_true", help="validate and print plan without launching")
    ap.add_argument("--area", type=int, default=0, help="starting area (0-5)")
    ap.add_argument("--game", default=os.environ.get("COOP_TEST_GAME"), help="game folder (or COOP_TEST_GAME)")
    ap.add_argument("--seed", default=os.environ.get("COOP_TEST_SEED"), help="seed world folder (or COOP_TEST_SEED)")
    ap.add_argument("--interactive", action="store_true", help="read more commands until /quit or EOF")
    ap.add_argument(
        "--ask-choices",
        action="store_true",
        help=(
            "prompt on stdout/stdin for unqueued dialogue choices (0-based index or /choice N; "
            "fails on EOF; game talk timeout still applies while waiting)"
        ),
    )
    ap.add_argument("--record", help="save commands from a successful single run to a new script")
    ap.add_argument("--list", action="store_true", help="print commands and allowed argument ranges")
    a = ap.parse_args(argv)
    if a.list:
        for name, (_, bounds) in sorted(SPECS.items()):
            if name == "follow-npc":
                print(name, "1..65535 or off")
                continue
            print(name, *("BUTTON" if name == "press" and i == 0 else f"{lo}..{hi}"
                          for i, (lo, hi) in enumerate(bounds)))
        ap.exit()
    if (a.interactive or a.record or a.ask_choices) and (a.repeat != 1 or a.plan):
        ap.error("--interactive, --record, and --ask-choices require a single live run")
    if not (1 <= a.repeat <= 100):
        ap.error("--repeat must be between 1 and 100")
    if not (0 <= a.area <= 5):
        ap.error("--area must be between 0 and 5")
    if not a.sources and not a.interactive:
        ap.error("provide --file or --do")
    if not a.plan and (not a.game or not a.seed):
        ap.error("--game and --seed are needed unless --plan is set")
    return a


def print_summary(results: list[dict[str, Any]], total: int, unsafe: str | None) -> None:
    passed = sum(1 for r in results if r["ok"])
    setup_item_used = any(
        obs.get("cmd") == "setup-item"
        for r in results
        for obs in r.get("observations", [])
        if isinstance(obs, dict)
    )
    note = " (setup-only item grants used; not acquisition proof)" if setup_item_used else ""
    print(f"SUMMARY: {passed}/{total} run(s) passed without a picture{note}", flush=True)
    for r in results:
        if r["ok"]:
            continue
        diff = r.get("diff")
        if diff:
            exp = json.dumps(diff["expected"], sort_keys=True, default=str)
            obs = json.dumps(diff["observed"], sort_keys=True, default=str)
            print(
                f"  run {r['run']}: DIFF vs run {diff['baseline_run']} at step {diff['step']} "
                f"({diff['command']}): expected={exp}, observed={obs}",
                flush=True,
            )
            continue
        step_note = ""
        if r.get("failed_step"):
            cmd = f" ({r['failed_cmd']})" if r.get("failed_cmd") else ""
            reason = f": {r['step_error']}" if r.get("step_error") else ""
            step_note = f"step {r['failed_step']}{cmd}{reason}"
        notes = [x for x in (
            step_note,
            f"error={r['error']}" if r.get("error") else "",
            f"alarms={len(r['alarms'])}: {r['alarms'][0]}" if r.get("alarms") else "",
            f"problems={len(r['problems'])}: {r['problems'][0]}" if r.get("problems") else "",
            f"bad_exit={r['bad_exit']}" if r.get("bad_exit") else "",
        ) if x]
        print(f"  run {r['run']}: FAIL ({', '.join(notes)})", flush=True)
    if unsafe:
        print(f"  STOPPED: {unsafe}", flush=True)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    try:
        steps = (
            load_commands(args.sources, allow_trailing_choices=args.interactive)
            if args.sources
            else []
        )
        if args.record and os.path.lexists(args.record):
            raise ValueError("recording needs a new file")
    except (OSError, ValueError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 2
    if args.plan:
        for step_no, (name, vals) in enumerate(steps, 1):
            emit({"plan": True, "step": step_no, "cmd": name, "args": vals})
        setup_note = "; setup-only item grants" if any(name == "setup-item" for name, _ in steps) else ""
        print(
            f"PLAN: {len(steps)} step(s), repeat={args.repeat}, area={args.area} (no launch{setup_note})",
            flush=True,
        )
        return 0
    results: list[dict[str, Any]] = []
    unsafe: str | None = None
    baseline_run: int | None = None
    baseline_obs: list[dict[str, Any]] | None = None
    for idx in range(1, args.repeat + 1):
        try:
            preflight(MIN_FREE_GIB)
        except (Failure, OSError) as exc:
            unsafe = str(exc)
            break
        result = run_once(idx, args, steps)
        if result["ok"]:
            if baseline_obs is None:
                baseline_run = idx
                baseline_obs = result["observations"]
            else:
                assert baseline_run is not None
                diff = compare_observations(baseline_obs, result["observations"], baseline_run)
                if diff is not None:
                    result["ok"] = False
                    result["diff"] = diff
                    emit({"run": idx, "ok": False, "diff": diff})
        results.append(result)
        if result["alarms"] or result["bad_exit"] or result["problems"] or result["error"]:
            unsafe = f"run {idx} did not close cleanly"
            break
    print_summary(results, args.repeat, unsafe)
    if args.record and results and results[0]["ok"]:
        try:
            with open(args.record, "x", encoding="utf-8") as output:
                for line in recorded_lines(results[0]["observations"]):
                    print(line, file=output)
        except OSError as exc:
            print(f"recording failed: {exc}", file=sys.stderr)
            return 2
    return 0 if not unsafe and len(results) == args.repeat and all(r["ok"] for r in results) else 1


if __name__ == "__main__":
    sys.exit(main())
