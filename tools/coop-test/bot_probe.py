#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Server-side bot probe CLI and single-run lifecycle (server side only, uncalibrated evidence)."""
from __future__ import annotations

import argparse
import json
import os
import shutil
import sys
import tempfile
import time  # noqa: F401 - re-exported for unit-test clock patching
import traceback
from typing import Any

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bot_cases import (  # noqa: E402
    FAILED,
    MAX_TIMEOUT_S,
    NOT_REACHABLE,
    OBSERVED,
    TOOL_FAULT,
    VALID_STATUSES,
    finite,
    is_int,
    parse_duration,
    run_case,
    validate_area,
    validate_case_args,
)
from bot_client import MIN_PHYS_GIB, BotProcess, find_bot, preflight  # noqa: E402
from companion import BridgeError, Failure  # noqa: E402
from coop_run import CoopRun, _copy_exclusive, _is_link, _reserve_out_dir, local_endpoint  # noqa: E402

SCOPE = "server side only, uncalibrated evidence"
MAX_RUN_SECONDS = 3600


def _save_outputs(target: str, run_out: str | None, result: dict[str, Any]) -> str:
    if _is_link(target) or not os.path.isdir(target):
        raise Failure(f"output folder '{target}' is not a usable folder")
    if run_out and not _is_link(run_out) and os.path.isdir(run_out):
        for name in sorted(os.listdir(run_out)):
            src = os.path.join(run_out, name)
            if not _is_link(src) and os.path.isfile(src):
                _copy_exclusive(src, os.path.join(target, name))
    saved_result = {**result, "saved": target}
    with open(os.path.join(target, "result.json"), "x", encoding="utf-8") as f:
        json.dump(saved_result, f, indent=1)
    result["saved"] = target
    return target


def _try_save_outputs(target: str, run_out: str | None, result: dict[str, Any]) -> None:
    try:
        _save_outputs(target, run_out, result)
    except (Failure, OSError) as exc:
        msg = f"saving outputs failed: {exc}"
        result["problems"].append(msg)
        if result["status"] == OBSERVED:
            result["status"] = TOOL_FAULT
        result["reason"] = f"{result['reason']}; {msg}" if result["reason"] else msg


def _case_from_args(args: argparse.Namespace) -> dict[str, Any]:
    if args.quest is not None:
        case: dict[str, Any] = {
            "kind": "quest", "quest": args.quest, "area": args.area,
            "walk_timeout": args.walk_timeout, "why_timeout": args.why_timeout,
        }
        if args.settle is not None:
            case["settle"] = args.settle
        return case
    if args.movement:
        return {"kind": "movement", "area": args.area, "seconds": args.movement_seconds}
    return {"kind": "world", "area": args.area, "settle": 10.0 if args.settle is None else args.settle, "observe": args.observe}


def _validate_probe_args(args: argparse.Namespace, case: dict[str, Any]) -> None:
    validate_area(args.area)
    parse_duration(args.join_timeout, "join_timeout", allow_zero=False)
    if not is_int(args.max_seconds) or not (0 < args.max_seconds <= MAX_RUN_SECONDS):
        raise Failure(f"invalid max_seconds: {args.max_seconds!r} (expected int in (0, {MAX_RUN_SECONDS}])")
    for name, val in (("min_phys_gib", args.min_phys_gib), ("radius", args.radius), ("speed", args.speed)):
        if not finite(val) or float(val) <= 0.0:
            raise Failure(f"invalid {name}: {val!r}")
    validate_case_args(case)


def format_summary(result: dict[str, Any]) -> str:
    case = result.get("case") or {}
    kind = case.get("kind", "unknown")
    details = []
    if case.get("quest") is not None:
        details.append(f"quest={case['quest']}")
    if case.get("area"):
        details.append(f"area={case['area']}")
    if kind == "movement" and "seconds" in case:
        details.append(f"seconds={case['seconds']}")
    kind_str = f"{kind} ({', '.join(details)})" if details else str(kind)
    exits = result.get("exit_codes") or {}
    tail = (
        f"exits: server={exits.get('server')} bot={exits.get('bot')} | "
        f"alarms={len(result.get('alarms') or [])} problems={len(result.get('problems') or [])}"
    )
    if result.get("saved"):
        tail += f" | saved={result['saved']}"
    return "\n".join((
        f"status: {result.get('status')} | kind: {kind_str} | scope: {result.get('scope', SCOPE)}",
        f"reason: {result.get('reason', '')}",
        tail,
    ))


def _finalize_result(
    result: dict[str, Any], case_res: dict[str, Any] | None, bot_code: int | None, harness_error: str | None
) -> None:
    if case_res is None:
        result["status"], result["reason"] = TOOL_FAULT, harness_error or "case did not execute"
        return
    status, reason = case_res["status"], case_res["reason"]
    result["evidence"] = case_res["evidence"]
    server_bad = result["exit_codes"]["server"] not in (0, None)
    bot_bad = bot_code not in (0, None)
    notes: list[str] = []
    if result["alarms"]:
        notes.append(f"{len(result['alarms'])} log alarm(s)")
    if server_bad:
        notes.append(f"server exit code {result['exit_codes']['server']}")
    if bot_bad:
        notes.append(f"bot exit code {bot_code}")
    if result["problems"]:
        notes.append("; ".join(result["problems"]))
    elif harness_error:
        notes.append(harness_error)
    if result["alarms"] or server_bad:
        if status in (OBSERVED, NOT_REACHABLE):
            status = FAILED
    elif (bot_bad or result["problems"] or harness_error) and status == OBSERVED:
        status = TOOL_FAULT
    if notes:
        reason = f"{reason}; {'; '.join(notes)}" if reason else "; ".join(notes)
    result["status"], result["reason"] = status, reason


def run_probe(args: argparse.Namespace) -> dict[str, Any]:
    case = _case_from_args(args)
    result: dict[str, Any] = {
        "status": TOOL_FAULT, "reason": "", "scope": SCOPE, "case": case, "evidence": {},
        "exit_codes": {"server": None, "bot": None}, "alarms": [], "problems": [],
    }
    reserved_out: str | None = None
    try:
        _validate_probe_args(args, case)
        if args.out:
            reserved_out = _reserve_out_dir(os.path.abspath(args.out))
        result["avail_phys_gib"] = round(preflight(args.min_phys_gib), 2)
        bot_exe = find_bot(args.bot, args.game)
    except (Failure, OSError) as exc:
        result["reason"] = str(exc)
        if reserved_out is not None:
            _try_save_outputs(reserved_out, None, result)
        return result

    with tempfile.TemporaryDirectory(prefix="bot-probe-") as tmp:
        run_out, bot_dir = os.path.join(tmp, "run"), os.path.join(tmp, "bot")
        run = CoopRun(args.game, args.seed, players=0, out=run_out, runtimes=None,
                      max_seconds=args.max_seconds, join=False, keep=False, quick=args.quick, area=args.area)
        case_res: dict[str, Any] | None = None
        harness_error: str | None = None
        bot_code: int | None = None
        try:
            with run:
                srv = run.server
                assert srv is not None
                qm = case["kind"] == "quest"
                bot = BotProcess(bot_exe, local_endpoint(srv.port), srv.log, bot_dir, args.name,
                                 "line" if qm else args.path, 300.0 if qm else args.radius,
                                 150.0 if qm else args.speed, ("still",) if qm else ())
                try:
                    slot, _ = bot.wait_ready(srv, args.join_timeout)
                    case_res = run_case(srv, bot, slot, case)
                finally:
                    bot_code = bot.stop()
        except (Failure, BridgeError, OSError) as exc:
            harness_error = str(exc)
        except Exception:
            harness_error = "unexpected harness error"
            result["evidence"] = {"traceback": traceback.format_exc()}

        bot_log = os.path.join(bot_dir, "bot.log")
        if os.path.isdir(run_out) and os.path.isfile(bot_log):
            shutil.copyfile(bot_log, os.path.join(run_out, "bot.log"))
        if os.path.isdir(run_out):
            result["alarms"] = run.alarms()
        result["problems"] = list(run.problems)
        result["exit_codes"] = {"server": run.exit_codes.get("server"), "bot": bot_code}
        _finalize_result(result, case_res, bot_code, harness_error)
        if reserved_out is not None:
            _try_save_outputs(reserved_out, run_out if os.path.isdir(run_out) else None, result)
    return result


def main() -> None:
    ap = argparse.ArgumentParser(description="Server-side bot probe and case runner (server side only).")
    ap.add_argument("--game", default=os.environ.get("COOP_TEST_GAME"), help="installed game folder (or COOP_TEST_GAME)")
    ap.add_argument("--seed", default=os.environ.get("COOP_TEST_SEED"), help="seed world folder to copy (or COOP_TEST_SEED)")
    ap.add_argument("--bot", default=os.environ.get("COOP_TEST_BOT"), help="path to pkp_world_bot.exe")
    ap.add_argument("--area", type=int, default=0, help="area to travel to before the bot joins")
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument("--quest", type=int, help="box-quest ID to stage and cross (e.g. --quest 214 --area 2)")
    mode.add_argument("--movement", action="store_true", help="observe movement via bot_walk.observe(server, seconds=45)")
    ap.add_argument("--movement-seconds", type=float, default=45, help="seconds to pass to bot_walk.observe (default 45)")
    ap.add_argument("--out", help="optional folder to save logs and result.json (fresh subfolder; never overwrites)")
    ap.add_argument("--json", action="store_true", help="output raw JSON only without the short human summary")
    ap.add_argument("--name", default="ProbeBot")
    ap.add_argument("--path", choices=("circle", "line"), default="circle")
    ap.add_argument("--radius", type=float, default=200.0)
    ap.add_argument("--speed", type=float, default=300.0)
    ap.add_argument("--settle", type=float, default=None, help="settle seconds (default 10 for world, 12 for quest)")
    ap.add_argument("--observe", type=float, default=10.0, help="observation window for world probe")
    ap.add_argument("--join-timeout", type=float, default=45.0)
    ap.add_argument("--why-timeout", type=float, default=15.0, help="timeout waiting for quest.why state=3 and gate")
    ap.add_argument("--walk-timeout", type=float, default=20.0)
    ap.add_argument("--max-seconds", type=int, default=600)
    ap.add_argument("--min-phys-gib", type=float, default=MIN_PHYS_GIB)
    ap.add_argument("--quick", action="store_true")
    args = ap.parse_args()
    if not args.game or not args.seed:
        ap.error("--game and --seed are needed (or set COOP_TEST_GAME and COOP_TEST_SEED)")
    result = run_probe(args)
    print(json.dumps(result, indent=1), flush=True)
    if not args.json:
        print("\n" + format_summary(result), flush=True)
    sys.exit(0 if result["status"] == OBSERVED else 1)


if __name__ == "__main__":
    main()
