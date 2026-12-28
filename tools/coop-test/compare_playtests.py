#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline CLI to compare two playtest.py result.json reports (solo vs batched).

Scope: server side only (no picture; "observed" is uncalibrated, not a pass).
Fails closed (exit code 1) on malformed or duplicate reports/cases, unmatched or
mismatched cases, failed/unreachable/tool-fault/unexecuted cases, retries, or run
faults. Never claims setup equivalence from result.json alone and withholds speed
or throughput deltas whenever a comparison is unmatched or inconclusive.
"""
from __future__ import annotations

import argparse
from collections import Counter
from collections.abc import Mapping, Sequence
import json
import math
import os
import sys
from typing import Any

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bot_cases  # noqa: E402
from companion import Failure  # noqa: E402
import playtest  # noqa: E402
import playtest_report  # noqa: E402

SCOPE = playtest.SCOPE
VALID_KINDS = frozenset(playtest_report.VALID_KINDS)
VALID_STATUSES = frozenset(playtest_report.VALID_STATUSES)
REPORT_ROW_META_KEYS = frozenset({"status", "reason", "evidence", "player", "retry"})
MAX_LINE_WIDTH = playtest_report.MAX_LINE_WIDTH
MAX_CASE_WIDTH = 28

HEADER_LINE = (
    'Co-op Playtest Comparison - server side only '
    '(no picture; "observed" is uncalibrated, not a pass)'
)


def _is_int(value: Any) -> bool:
    return isinstance(value, int) and not isinstance(value, bool)


def _is_nonneg_int(value: Any) -> bool:
    return _is_int(value) and value >= 0


def _is_nonneg_num(value: Any) -> bool:
    return (
        isinstance(value, (int, float))
        and not isinstance(value, bool)
        and math.isfinite(float(value))
        and float(value) >= 0.0
    )


def _clean(value: Any, default: str = "") -> str:
    if value is None:
        return default
    return " ".join(str(value).split()) or default


def _truncate(text: str, width: int) -> str:
    if len(text) <= width:
        return text
    return text[:width] if width <= 3 else text[: width - 3].rstrip() + "..."


def _reject_json_constant(token: str) -> Any:
    raise ValueError(f"invalid JSON constant: {token}")


def load_report(path: str) -> tuple[dict[str, Any] | None, str | None]:
    """Read and parse one JSON report file, rejecting non-standard JSON constants."""
    try:
        with open(path, encoding="utf-8") as f:
            parsed = json.load(f, parse_constant=_reject_json_constant)
    except OSError as exc:
        return None, f"cannot read file: {exc}"
    except (ValueError, UnicodeDecodeError) as exc:
        return None, f"malformed JSON: {exc}"
    if not isinstance(parsed, dict):
        return None, f"top-level JSON must be an object, got {type(parsed).__name__}"
    return parsed, None


def _validate_bucket(raw: Any, name: str, issues: list[str]) -> dict[str, Any]:
    out = {"count": None, "cases": None, "elapsed_s": None, "cases_per_hour": None, "server_peak_gib": None}
    if not isinstance(raw, Mapping):
        issues.append(f"malformed metrics.{name} (expected object)")
        return out
    count = raw.get("count")
    if _is_nonneg_int(count):
        out["count"] = count
    else:
        issues.append(f"malformed metrics.{name}.count")
    cases = raw.get("cases")
    if _is_nonneg_int(cases):
        out["cases"] = cases
    else:
        issues.append(f"malformed metrics.{name}.cases")
    elapsed_s = raw.get("elapsed_s")
    if _is_nonneg_num(elapsed_s):
        out["elapsed_s"] = round(float(elapsed_s), 2)
    else:
        issues.append(f"malformed metrics.{name}.elapsed_s")
    cph = raw.get("cases_per_hour")
    if cph is None:
        out["cases_per_hour"] = None
    elif _is_nonneg_num(cph):
        out["cases_per_hour"] = round(float(cph), 1)
    else:
        issues.append(f"malformed metrics.{name}.cases_per_hour")
    peak = raw.get("server_peak_gib")
    if peak is None:
        out["server_peak_gib"] = None
    elif _is_nonneg_num(peak):
        out["server_peak_gib"] = round(float(peak), 2)
    else:
        issues.append(f"malformed metrics.{name}.server_peak_gib")
    return out


def _parse_effective_timing(kind: str, case_settings: dict[str, Any]) -> dict[str, Any]:
    if kind == "world":
        _, settle, observe = bot_cases._parse_world_case(case_settings)
        return {"settle": settle, "observe": observe}
    if kind == "movement":
        _, seconds = bot_cases._parse_movement_case(case_settings)
        return {"seconds": seconds}
    if kind == "quest":
        _, _, settle, why_timeout, tp_timeout, walk_timeout = bot_cases._parse_quest_case(case_settings)
        return {
            "settle": settle,
            "why_timeout": why_timeout,
            "tp_timeout": tp_timeout,
            "walk_timeout": walk_timeout,
        }
    if kind == "trip":
        _, settle_s, target, doll = bot_cases._parse_trip_case(case_settings)
        leg_timeout_s = case_settings.get("leg_timeout_s")
        return {
            "settle_s": 10.0 if settle_s is None else settle_s,
            "leg_timeout_s": 180.0 if leg_timeout_s is None else leg_timeout_s,
            "target": 0 if target is None else target,
            "doll": 0 if doll is None else doll,
        }
    if kind == "request":
        req_id, _, open_quests, choices, settle, story_timeout, offer_timeout, talk_timeout = (
            bot_cases._parse_request_case(case_settings)
        )
        return {
            "request": req_id,
            "open_quests": open_quests,
            "choices": choices,
            "settle": settle,
            "story_timeout": story_timeout,
            "offer_timeout": offer_timeout,
            "talk_timeout": talk_timeout,
        }
    raise Failure(f"unknown case kind: {kind!r}")


def _inspect_row(raw: Any, index: int) -> dict[str, Any]:
    if not isinstance(raw, Mapping):
        return {
            "name": f"(row #{index + 1})",
            "valid": False,
            "kind": None,
            "area": None,
            "quest": None,
            "resources": [],
            "read_only": True,
            "timing": {},
            "player": None,
            "status": "invalid",
            "reason": "",
            "retry_status": None,
            "retry_reason": "",
            "issues": [f"malformed row ({type(raw).__name__})"],
        }

    issues: list[str] = []
    raw_name = raw.get("name")
    name = raw_name.strip() if isinstance(raw_name, str) and raw_name.strip() else ""
    if not name:
        name = f"(unnamed #{index + 1})"
        issues.append("invalid name")

    raw_kind = raw.get("kind")
    kind = raw_kind if isinstance(raw_kind, str) and raw_kind in VALID_KINDS else None
    if kind is None:
        issues.append(f"unknown kind ({_clean(raw_kind, 'missing')})")

    raw_area = raw.get("area")
    area = raw_area if _is_nonneg_int(raw_area) else None
    if area is None:
        issues.append(f"invalid area ({_clean(raw_area, 'missing')})")

    raw_quest = raw.get("quest")
    quest: int | None = None
    if kind == "quest":
        if _is_int(raw_quest) and raw_quest > 0:
            quest = raw_quest
        else:
            issues.append(f"invalid quest ({_clean(raw_quest, 'missing')})")

    timing: dict[str, Any] = {}
    if kind is not None:
        allowed = playtest.ALLOWED_CASE_KEYS.get(kind)
        if allowed is not None:
            unknown = sorted((set(raw) - REPORT_ROW_META_KEYS) - allowed, key=str)
            if unknown:
                issues.append(f"unknown option(s) for {kind!r} case: {', '.join(repr(k) for k in unknown)}")
            case_settings = {k: v for k, v in raw.items() if k in allowed}
            if area is not None and (kind != "quest" or quest is not None):
                try:
                    timing = _parse_effective_timing(kind, case_settings)
                except Failure as exc:
                    issues.append(str(exc))

    raw_resources = raw.get("resources")
    resources: list[str] = []
    if raw_resources is not None:
        if not isinstance(raw_resources, list) or any(
            not isinstance(item, str) or not item.strip() for item in raw_resources
        ):
            issues.append("invalid resources")
        else:
            resources = [item.strip() for item in raw_resources]

    raw_read_only = raw.get("read_only", True)
    if isinstance(raw_read_only, bool):
        read_only = raw_read_only
    else:
        read_only = True
        issues.append("invalid read_only")

    raw_player = raw.get("player")
    player = raw_player if _is_int(raw_player) and 1 <= raw_player <= 4 else None
    if player is None:
        issues.append(f"invalid player ({_clean(raw_player, 'missing')})")

    raw_status = raw.get("status")
    status = raw_status if isinstance(raw_status, str) and raw_status in VALID_STATUSES else "invalid"
    if status == "invalid":
        issues.append(f"unknown status ({_clean(raw_status, 'missing')})")

    raw_reason = raw.get("reason")
    if raw_reason is None:
        reason = ""
    elif isinstance(raw_reason, str):
        reason = _clean(raw_reason)
    else:
        reason = _clean(raw_reason)
        issues.append("invalid reason")

    retry_status: str | None = None
    retry_reason = ""
    raw_retry = raw.get("retry")
    if raw_retry is not None:
        if not isinstance(raw_retry, Mapping):
            retry_status = "invalid"
            issues.append(f"invalid retry ({type(raw_retry).__name__})")
        else:
            r_status = raw_retry.get("status")
            if isinstance(r_status, str) and r_status in VALID_STATUSES:
                retry_status = r_status
            else:
                retry_status = "invalid"
                issues.append(f"unknown retry status ({_clean(r_status, 'missing')})")
            r_reason = raw_retry.get("reason")
            if r_reason is None:
                retry_reason = ""
            elif isinstance(r_reason, str):
                retry_reason = _clean(r_reason)
            else:
                retry_reason = _clean(r_reason)
                issues.append("invalid retry reason")
            if "elapsed_s" in raw_retry and raw_retry["elapsed_s"] is not None and not _is_nonneg_num(raw_retry["elapsed_s"]):
                issues.append("invalid retry elapsed_s")
            if (
                "server_peak_gib" in raw_retry
                and raw_retry["server_peak_gib"] is not None
                and not _is_nonneg_num(raw_retry["server_peak_gib"])
            ):
                issues.append("invalid retry server_peak_gib")

    return {
        "name": name,
        "valid": not issues,
        "kind": kind,
        "area": area,
        "quest": quest,
        "resources": resources,
        "read_only": read_only,
        "timing": timing,
        "player": player,
        "status": status,
        "reason": reason,
        "retry_status": retry_status,
        "retry_reason": retry_reason,
        "issues": issues,
    }


def _inspect_runs(raw_runs: Any, schema_issues: list[str], health_issues: list[str]) -> tuple[list[dict[str, Any]], set[str]]:
    if not isinstance(raw_runs, list):
        schema_issues.append("malformed runs (expected list)")
        return [], set()

    primary_cases: set[str] = set()
    cleaned_runs: list[dict[str, Any]] = []
    for idx, raw in enumerate(raw_runs):
        if not isinstance(raw, Mapping):
            schema_issues.append(f"malformed runs[{idx}] (expected object)")
            continue
        is_retry = raw.get("retry")
        if not isinstance(is_retry, bool):
            schema_issues.append(f"malformed runs[{idx}].retry")
            is_retry = False
        cases = raw.get("cases")
        if not isinstance(cases, list) or any(not isinstance(c, str) or not c.strip() for c in cases):
            schema_issues.append(f"malformed runs[{idx}].cases")
            cases_list: list[str] = []
        else:
            cases_list = [c.strip() for c in cases]
        if not is_retry:
            primary_cases.update(cases_list)

        elapsed_s = raw.get("elapsed_s")
        if not _is_nonneg_num(elapsed_s):
            schema_issues.append(f"malformed runs[{idx}].elapsed_s")

        r_alarms = raw.get("alarms")
        if not isinstance(r_alarms, list):
            schema_issues.append(f"malformed runs[{idx}].alarms")
            r_alarms = []
        elif r_alarms:
            health_issues.append(f"run[{idx}] reported {len(r_alarms)} alarm(s)")

        r_problems = raw.get("problems")
        if not isinstance(r_problems, list):
            schema_issues.append(f"malformed runs[{idx}].problems")
            r_problems = []
        elif r_problems:
            health_issues.append(f"run[{idx}] reported {len(r_problems)} problem(s)")

        r_error = raw.get("error")
        if r_error is not None and not isinstance(r_error, str):
            schema_issues.append(f"malformed runs[{idx}].error")
        elif isinstance(r_error, str) and r_error.strip():
            health_issues.append(f"run[{idx}] error: {_clean(r_error)}")

        exit_codes = raw.get("exit_codes")
        if not isinstance(exit_codes, Mapping):
            schema_issues.append(f"malformed runs[{idx}].exit_codes")
        else:
            srv_exit = exit_codes.get("server")
            if srv_exit is None:
                health_issues.append(f"run[{idx}] lacks a normal server exit (quick stop or missing code)")
            elif not _is_int(srv_exit):
                schema_issues.append(f"malformed runs[{idx}].exit_codes.server")
            elif isinstance(srv_exit, int) and srv_exit != 0:
                health_issues.append(f"run[{idx}] non-zero server exit code ({srv_exit})")

            bots_exit = exit_codes.get("bots")
            if not isinstance(bots_exit, Mapping) or not bots_exit:
                schema_issues.append(f"malformed runs[{idx}].exit_codes.bots")
            else:
                for b_name, b_code in bots_exit.items():
                    if not _is_int(b_code):
                        schema_issues.append(f"malformed runs[{idx}].exit_codes.bots.{b_name}")
                    elif isinstance(b_code, int) and b_code != 0:
                        health_issues.append(f"run[{idx}] non-zero bot exit code ({b_name}={b_code})")

        cleaned_runs.append({"retry": is_retry, "cases": cases_list})
    return cleaned_runs, primary_cases


def inspect_report(
    raw: Any,
    *,
    label: str,
    path: str | None = None,
    load_error: str | None = None,
) -> dict[str, Any]:
    """Validate one playtest.py result.json payload and summarize its health and metrics."""
    base: dict[str, Any] = {
        "label": label,
        "path": path,
        "valid": False,
        "conclusive": False,
        "scope": None,
        "players": None,
        "ok": None,
        "exit_code": None,
        "case_count": 0,
        "executed_cases": None,
        "status_counts": {s: 0 for s in playtest_report.VALID_STATUSES},
        "retry_count": 0,
        "duplicate_cases": [],
        "unexecuted_cases": [],
        "elapsed_s": None,
        "groups_elapsed_s": None,
        "retries_elapsed_s": None,
        "cases_per_hour": None,
        "server_peak_gib": None,
        "avail_phys_gib": None,
        "alarms": [],
        "problems": [],
        "error": load_error,
        "issues": [],
        "_rows": [],
        "_rows_by_name": {},
    }

    if load_error is not None:
        base["issues"].append(f"{label}: {load_error}")
        return base
    if not isinstance(raw, Mapping):
        base["issues"].append(f"{label}: report must be a JSON object, got {type(raw).__name__}")
        return base

    schema_issues: list[str] = []
    health_issues: list[str] = []

    scope = raw.get("scope")
    if isinstance(scope, str) and scope.strip():
        base["scope"] = scope.strip()
        if base["scope"] != SCOPE:
            schema_issues.append(f"unexpected scope ({base['scope']!r})")
    else:
        schema_issues.append("missing or invalid scope")

    ok = raw.get("ok")
    if isinstance(ok, bool):
        base["ok"] = ok
        if not ok:
            health_issues.append("report ok=false")
    else:
        schema_issues.append("missing or invalid ok")

    exit_code = raw.get("exit_code")
    if _is_int(exit_code):
        base["exit_code"] = exit_code
        if exit_code != 0:
            health_issues.append(f"report exit_code={exit_code}")
    else:
        schema_issues.append("missing or invalid exit_code")

    players = raw.get("players")
    if _is_int(players) and 1 <= players <= 4:
        base["players"] = players
    else:
        schema_issues.append("missing or invalid players")

    avail_phys = raw.get("avail_phys_gib")
    if avail_phys is None:
        base["avail_phys_gib"] = None
    elif _is_nonneg_num(avail_phys):
        base["avail_phys_gib"] = round(float(avail_phys), 2)
    else:
        schema_issues.append("malformed avail_phys_gib")

    alarms = raw.get("alarms")
    if isinstance(alarms, list) and all(isinstance(a, str) for a in alarms):
        base["alarms"] = list(alarms)
        if alarms:
            health_issues.append(f"{len(alarms)} alarm(s)")
    else:
        schema_issues.append("missing or malformed alarms")

    problems = raw.get("problems")
    if isinstance(problems, list) and all(isinstance(p, str) for p in problems):
        base["problems"] = list(problems)
        if problems:
            health_issues.append(f"{len(problems)} problem(s)")
    else:
        schema_issues.append("missing or malformed problems")

    err = raw.get("error")
    if err is None:
        base["error"] = None
    elif isinstance(err, str):
        base["error"] = _clean(err) or None
        if base["error"]:
            health_issues.append(f"report error: {base['error']}")
    else:
        schema_issues.append("malformed error field")

    raw_metrics = raw.get("metrics")
    groups_bucket: dict[str, Any] = {}
    retries_bucket: dict[str, Any] = {}
    if not isinstance(raw_metrics, Mapping):
        schema_issues.append("missing or malformed metrics")
    else:
        total_elapsed = raw_metrics.get("total_elapsed_s")
        if _is_nonneg_num(total_elapsed):
            base["elapsed_s"] = round(float(total_elapsed), 2)
        else:
            schema_issues.append("missing or malformed metrics.total_elapsed_s")

        peak = raw_metrics.get("server_peak_gib")
        if peak is None:
            base["server_peak_gib"] = None
        elif _is_nonneg_num(peak):
            base["server_peak_gib"] = round(float(peak), 2)
        else:
            schema_issues.append("malformed metrics.server_peak_gib")

        groups_bucket = _validate_bucket(raw_metrics.get("groups"), "groups", schema_issues)
        retries_bucket = _validate_bucket(raw_metrics.get("retries"), "retries", schema_issues)
        base["executed_cases"] = groups_bucket["cases"]
        base["groups_elapsed_s"] = groups_bucket["elapsed_s"]
        base["retries_elapsed_s"] = retries_bucket["elapsed_s"]
        base["cases_per_hour"] = groups_bucket["cases_per_hour"]

    runs, primary_run_cases = _inspect_runs(raw.get("runs"), schema_issues, health_issues)

    raw_rows = raw.get("rows")
    if not isinstance(raw_rows, list) or not raw_rows:
        schema_issues.append("missing or empty rows")
        inspected_rows: list[dict[str, Any]] = []
    else:
        inspected_rows = [_inspect_row(r, idx) for idx, r in enumerate(raw_rows)]

    base["case_count"] = len(inspected_rows)
    base["_rows"] = inspected_rows

    name_counts = Counter(r["name"] for r in inspected_rows)
    duplicates = sorted(name for name, cnt in name_counts.items() if cnt > 1)
    base["duplicate_cases"] = duplicates
    if duplicates:
        schema_issues.append(f"duplicate case(s): {', '.join(duplicates)}")

    rows_by_name: dict[str, dict[str, Any]] = {}
    status_counts = {s: 0 for s in playtest_report.VALID_STATUSES}
    retry_count = 0
    unexecuted: list[str] = []

    for row in inspected_rows:
        if row["name"] not in rows_by_name:
            rows_by_name[row["name"]] = row
        if not row["valid"]:
            schema_issues.append(f"malformed row {row['name']!r}: {'; '.join(row['issues'])}")
        if row["status"] in status_counts:
            status_counts[row["status"]] += 1
        if row["retry_status"] is not None:
            retry_count += 1
        if row["status"] == "failed":
            health_issues.append(f"case {row['name']!r} failed")
        elif row["status"] == "not reachable":
            health_issues.append(f"case {row['name']!r} not reachable")
        elif row["status"] == "tool fault":
            health_issues.append(f"case {row['name']!r} tool fault")
            if "did not execute" in row["reason"].lower():
                unexecuted.append(row["name"])
        elif row["status"] == "observed" and row["retry_status"] is not None:
            health_issues.append(f"case {row['name']!r} has unexpected retry ({row['retry_status']})")

        if row["valid"] and row["name"] not in primary_run_cases and row["name"] not in unexecuted:
            unexecuted.append(row["name"])

    base["_rows_by_name"] = rows_by_name
    base["status_counts"] = status_counts
    base["retry_count"] = retry_count

    if inspected_rows and not runs:
        health_issues.append("no server runs executed")
        for row in inspected_rows:
            if row["name"] not in unexecuted:
                unexecuted.append(row["name"])

    executed_metric = base["executed_cases"]
    if executed_metric is not None and inspected_rows:
        if executed_metric < len(inspected_rows):
            health_issues.append(f"only {executed_metric}/{len(inspected_rows)} cases executed")
        elif executed_metric > len(inspected_rows):
            schema_issues.append(
                f"metrics.groups.cases ({executed_metric}) exceeds row count ({len(inspected_rows)})"
            )

    if unexecuted:
        base["unexecuted_cases"] = unexecuted
        health_issues.append(f"unexecuted case(s): {', '.join(unexecuted)}")

    base["valid"] = not schema_issues
    all_issues = [f"{label}: {msg}" for msg in (*schema_issues, *health_issues)]
    base["issues"] = all_issues
    base["conclusive"] = base["valid"] and not health_issues
    return base


def _definition_diffs(solo_row: Mapping[str, Any], batched_row: Mapping[str, Any]) -> list[str]:
    diffs: list[str] = []
    if solo_row["kind"] != batched_row["kind"]:
        diffs.append(f"kind {solo_row['kind']}!={batched_row['kind']}")
    if solo_row["area"] != batched_row["area"]:
        diffs.append(f"area {solo_row['area']}!={batched_row['area']}")
    if solo_row["quest"] != batched_row["quest"]:
        diffs.append(f"quest {solo_row['quest']}!={batched_row['quest']}")
    if sorted(solo_row["resources"]) != sorted(batched_row["resources"]):
        diffs.append(f"resources {solo_row['resources']}!={batched_row['resources']}")
    if solo_row["read_only"] != batched_row["read_only"]:
        diffs.append(f"read_only {solo_row['read_only']}!={batched_row['read_only']}")
    if solo_row["kind"] == batched_row["kind"]:
        s_timing = solo_row["timing"]
        b_timing = batched_row["timing"]
        for key in sorted(set(s_timing) | set(b_timing)):
            s_val = s_timing.get(key)
            b_val = b_timing.get(key)
            if s_val != b_val:
                s_txt = f"{s_val:g}" if isinstance(s_val, (int, float)) and not isinstance(s_val, bool) else repr(s_val)
                b_txt = f"{b_val:g}" if isinstance(b_val, (int, float)) and not isinstance(b_val, bool) else repr(b_val)
                diffs.append(f"{key} {s_txt}!={b_txt}")
    return diffs


def _public_row(row: Mapping[str, Any] | None) -> dict[str, Any] | None:
    if row is None:
        return None
    return {
        "status": row["status"],
        "retry_status": row["retry_status"],
        "kind": row["kind"],
        "area": row["area"],
        "quest": row["quest"],
        "player": row["player"],
        "reason": row["reason"],
        "retry_reason": row["retry_reason"],
    }


def _public_report(rep: Mapping[str, Any]) -> dict[str, Any]:
    return {k: v for k, v in rep.items() if not k.startswith("_")}


def compare_reports(
    solo_raw: Any,
    batched_raw: Any,
    *,
    solo_label: str = "solo",
    batched_label: str = "batched",
    solo_path: str | None = None,
    batched_path: str | None = None,
    solo_load_error: str | None = None,
    batched_load_error: str | None = None,
) -> dict[str, Any]:
    """Compare two playtest.py result.json payloads and return structured results."""
    solo = inspect_report(solo_raw, label=solo_label, path=solo_path, load_error=solo_load_error)
    batched = inspect_report(batched_raw, label=batched_label, path=batched_path, load_error=batched_load_error)

    solo_dups = set(solo["duplicate_cases"])
    batched_dups = set(batched["duplicate_cases"])
    solo_map: dict[str, dict[str, Any]] = solo["_rows_by_name"]
    batched_map: dict[str, dict[str, Any]] = batched["_rows_by_name"]

    ordered_names: list[str] = []
    seen: set[str] = set()
    for row in (*solo["_rows"], *batched["_rows"]):
        if row["name"] not in seen:
            seen.add(row["name"])
            ordered_names.append(row["name"])

    missing_in_batched: list[str] = []
    missing_in_solo: list[str] = []
    mismatched_cases: list[str] = []
    case_entries: list[dict[str, Any]] = []
    matched_count = 0
    outcome_changes = 0

    for name in ordered_names:
        s_row = solo_map.get(name)
        b_row = batched_map.get(name)
        entry_issues: list[str] = []
        is_dup = name in solo_dups or name in batched_dups

        if is_dup:
            if name in solo_dups:
                entry_issues.append(f"duplicate in {solo_label}")
            if name in batched_dups:
                entry_issues.append(f"duplicate in {batched_label}")
            change = "duplicate"
            matched = False
            outcome_changed = True
        elif s_row is None:
            missing_in_solo.append(name)
            entry_issues.append(f"missing in {solo_label}")
            change = f"missing in {solo_label}"
            matched = False
            outcome_changed = True
        elif b_row is None:
            missing_in_batched.append(name)
            entry_issues.append(f"missing in {batched_label}")
            change = f"missing in {batched_label}"
            matched = False
            outcome_changed = True
        elif not s_row["valid"] or not b_row["valid"]:
            if not s_row["valid"]:
                entry_issues.append(f"{solo_label}: {'; '.join(s_row['issues'])}")
            if not b_row["valid"]:
                entry_issues.append(f"{batched_label}: {'; '.join(b_row['issues'])}")
            change = "invalid"
            matched = False
            outcome_changed = True
        else:
            diffs = _definition_diffs(s_row, b_row)
            if diffs:
                mismatched_cases.append(name)
                entry_issues.append("definition mismatch: " + ", ".join(diffs))
                change = "mismatch"
                matched = False
                outcome_changed = True
            else:
                matched = True
                matched_count += 1
                outcome_changed = (
                    s_row["status"] != b_row["status"]
                    or s_row["retry_status"] != b_row["retry_status"]
                )
                if outcome_changed:
                    outcome_changes += 1
                change = "changed" if outcome_changed else "same"

        case_entries.append({
            "name": name,
            "change": change,
            "matched": matched,
            "outcome_changed": outcome_changed,
            "solo": _public_row(s_row),
            "batched": _public_row(b_row),
            "issues": entry_issues,
        })

    reasons: list[str] = [*solo["issues"], *batched["issues"]]
    if missing_in_batched:
        reasons.append(f"missing in {batched_label}: {', '.join(missing_in_batched)}")
    if missing_in_solo:
        reasons.append(f"missing in {solo_label}: {', '.join(missing_in_solo)}")
    if mismatched_cases:
        reasons.append(f"case definition mismatch: {', '.join(mismatched_cases)}")
    if outcome_changes:
        reasons.append(f"{outcome_changes} case outcome(s) changed")

    conclusive = (
        solo["conclusive"]
        and batched["conclusive"]
        and not missing_in_batched
        and not missing_in_solo
        and not mismatched_cases
        and outcome_changes == 0
        and matched_count > 0
    )

    elapsed_delta_s: float | None = None
    elapsed_ratio: float | None = None
    throughput_delta_cph: float | None = None
    throughput_ratio: float | None = None
    server_peak_gib_delta: float | None = None

    if conclusive:
        s_el, b_el = solo["elapsed_s"], batched["elapsed_s"]
        if s_el is not None and b_el is not None:
            elapsed_delta_s = round(b_el - s_el, 2)
            if s_el > 0.0 and b_el > 0.0:
                elapsed_ratio = round(s_el / b_el, 2)

        s_cph, b_cph = solo["cases_per_hour"], batched["cases_per_hour"]
        if s_cph is not None and b_cph is not None:
            throughput_delta_cph = round(b_cph - s_cph, 1)
            if s_cph > 0.0 and b_cph > 0.0:
                throughput_ratio = round(b_cph / s_cph, 2)

        s_peak, b_peak = solo["server_peak_gib"], batched["server_peak_gib"]
        if s_peak is not None and b_peak is not None:
            server_peak_gib_delta = round(b_peak - s_peak, 2)

    return {
        "scope": SCOPE,
        "ok": conclusive,
        "exit_code": 0 if conclusive else 1,
        "conclusive": conclusive,
        "setup_equivalence_claimed": False,
        "speed_gain_claimed": False,
        "reasons": reasons,
        "solo": _public_report(solo),
        "batched": _public_report(batched),
        "comparison": {
            "matched_cases": matched_count,
            "missing_in_batched": missing_in_batched,
            "missing_in_solo": missing_in_solo,
            "mismatched_cases": mismatched_cases,
            "outcome_changes": outcome_changes,
            "elapsed_delta_s": elapsed_delta_s,
            "elapsed_ratio": elapsed_ratio,
            "throughput_delta_cph": throughput_delta_cph,
            "throughput_ratio": throughput_ratio,
            "server_peak_gib_delta": server_peak_gib_delta,
        },
        "cases": case_entries,
    }


def _fmt_status_cell(row: Mapping[str, Any] | None, *, is_dup: bool) -> str:
    if is_dup:
        return "duplicate"
    if row is None:
        return "missing"
    status = str(row["status"])
    retry = row.get("retry_status")
    return f"{status} (retry: {retry})" if retry is not None else status


def _fmt_opt(value: float | None, fmt: str, unit: str) -> str:
    return f"{value:{fmt}}{unit}" if value is not None else "not measured"


def _fmt_report_lines(rep: Mapping[str, Any]) -> list[str]:
    label = str(rep["label"])
    players = f"{rep['players']}p" if rep["players"] is not None else "?p"
    executed = "?" if rep["executed_cases"] is None else str(rep["executed_cases"])
    total = str(rep["case_count"])
    sc = rep["status_counts"]
    line1 = (
        f"{label} ({players}): exec {executed}/{total}, "
        f"obs {sc['observed']}, fail {sc['failed']}, "
        f"unreach {sc['not reachable']}, fault {sc['tool fault']}, "
        f"retries {rep['retry_count']}"
    )
    elapsed = _fmt_opt(rep["elapsed_s"], ".2f", "s")
    if rep["retries_elapsed_s"] and rep["retries_elapsed_s"] > 0:
        elapsed += f" (groups {_fmt_opt(rep['groups_elapsed_s'], '.2f', 's')}, retries {rep['retries_elapsed_s']:.2f}s)"
    cph = _fmt_opt(rep["cases_per_hour"], ".1f", " cases/h")
    peak = _fmt_opt(rep["server_peak_gib"], ".2f", " GiB")
    line2 = f"  elapsed: {elapsed} | throughput: {cph} | peak mem: {peak}"
    return [_truncate(line1, MAX_LINE_WIDTH), _truncate(line2, MAX_LINE_WIDTH)]


def _format_table(headers: list[str], rows: list[list[str]]) -> list[str]:
    last = len(headers) - 1
    widths = [max(len(headers[i]), *(len(r[i]) for r in rows)) for i in range(last)]
    budget = max(len(headers[last]), MAX_LINE_WIDTH - (sum(widths) + 3 * last))
    clamped = [[*r[:last], _truncate(r[last], budget)] for r in rows]
    widths.append(max(len(headers[last]), *(len(r[last]) for r in clamped)))

    def fmt(cells: list[str]) -> str:
        return " | ".join(cells[i] if i == last else cells[i].ljust(widths[i]) for i in range(len(headers)))

    return [fmt(headers), "-+-".join("-" * w for w in widths), *(fmt(r) for r in clamped)]


def _case_note(entry: Mapping[str, Any], solo_label: str, batched_label: str) -> str:
    notes: list[str] = list(entry["issues"])
    for lbl, side in ((solo_label, entry["solo"]), (batched_label, entry["batched"])):
        if side is None:
            continue
        if side["reason"]:
            notes.append(f"{lbl}: {side['reason']}")
        if side["retry_reason"]:
            notes.append(f"{lbl} retry: {side['retry_reason']}")
    return "; ".join(notes) or "-"


def render(result: Mapping[str, Any]) -> str:
    """Render a compact <=120-column plain-readable comparison report."""
    conclusive = bool(result["conclusive"])
    solo = result["solo"]
    batched = result["batched"]
    comp = result["comparison"]
    solo_label = str(solo["label"])
    batched_label = str(batched["label"])

    lines = [HEADER_LINE]
    if conclusive:
        lines.append(
            "Verdict: conclusive (all matched cases observed; "
            "setup equivalence is not proven by result.json alone)"
        )
    else:
        lines.append("Verdict: inconclusive (fail closed; no claim of setup equivalence or speed gain)")

    if result["reasons"]:
        lines.append(_truncate("Issues: " + "; ".join(result["reasons"]), MAX_LINE_WIDTH))

    lines.extend(_fmt_report_lines(solo))
    lines.extend(_fmt_report_lines(batched))

    if conclusive:
        el_delta = "n/a" if comp["elapsed_delta_s"] is None else f"{comp['elapsed_delta_s']:+.2f}s"
        el_ratio = "" if comp["elapsed_ratio"] is None else f" ({comp['elapsed_ratio']:.2f}x)"
        tp_delta = "n/a" if comp["throughput_delta_cph"] is None else f"{comp['throughput_delta_cph']:+.1f} cases/h"
        tp_ratio = "" if comp["throughput_ratio"] is None else f" ({comp['throughput_ratio']:.2f}x)"
        pk_delta = (
            "not measured"
            if comp["server_peak_gib_delta"] is None
            else f"{comp['server_peak_gib_delta']:+.2f} GiB"
        )
        lines.append(
            _truncate(
                f"Deltas ({batched_label} vs {solo_label}): "
                f"elapsed {el_delta}{el_ratio} | throughput {tp_delta}{tp_ratio} | peak mem {pk_delta}",
                MAX_LINE_WIDTH,
            )
        )
        lines.append(
            "Note: measured from these reports only; setup equivalence is not proven by result.json alone."
        )
    else:
        lines.append("Deltas: withheld (inconclusive; no claim of setup equivalence or speed gain)")

    cases = result["cases"]
    if not cases:
        lines.append("")
        lines.append("Cases: none")
        return "\n".join(lines)

    solo_dups = set(solo["duplicate_cases"])
    batched_dups = set(batched["duplicate_cases"])
    headers = ["Case", solo_label.capitalize(), batched_label.capitalize(), "Change", "Note"]
    table_rows = [
        [
            _truncate(str(c["name"]), MAX_CASE_WIDTH),
            _fmt_status_cell(c["solo"], is_dup=c["name"] in solo_dups),
            _fmt_status_cell(c["batched"], is_dup=c["name"] in batched_dups),
            str(c["change"]),
            _case_note(c, solo_label, batched_label),
        ]
        for c in cases
    ]
    lines.append("")
    lines.extend(_format_table(headers, table_rows))
    return "\n".join(lines)


def compare_files(
    solo_path: str,
    batched_path: str,
    *,
    solo_label: str = "solo",
    batched_label: str = "batched",
) -> tuple[dict[str, Any], str, int]:
    """Load and compare two result.json files, returning (machine_json, text, exit_code)."""
    solo_raw, solo_err = load_report(solo_path)
    batched_raw, batched_err = load_report(batched_path)
    result = compare_reports(
        solo_raw,
        batched_raw,
        solo_label=solo_label,
        batched_label=batched_label,
        solo_path=solo_path,
        batched_path=batched_path,
        solo_load_error=solo_err,
        batched_load_error=batched_err,
    )
    return result, render(result), int(result["exit_code"])


def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(
        description=(
            "Offline comparison of two playtest.py result.json reports (solo vs batched; "
            "server side only, fail closed)."
        )
    )
    ap.add_argument("solo", help="path to solo playtest.py result.json")
    ap.add_argument("batched", help="path to batched playtest.py result.json")
    ap.add_argument("--solo-label", default="solo", help="display label for the first report (default: solo)")
    ap.add_argument("--batched-label", default="batched", help="display label for the second report (default: batched)")
    ap.add_argument("--json", action="store_true", help="print only machine JSON to stdout")
    return ap


def main(argv: Sequence[str] | None = None) -> int:
    ap = build_parser()
    args = ap.parse_args(argv)
    result, text, code = compare_files(
        args.solo,
        args.batched,
        solo_label=args.solo_label,
        batched_label=args.batched_label,
    )
    if args.json:
        print(json.dumps(result, indent=1), flush=True)
    else:
        print(text, flush=True)
    return code


if __name__ == "__main__":
    sys.exit(main())
