#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Without a game: which quests the drivers can open, classified verdicts, and what changed between two result files.

  python tools/coop-test/quests/report.py coverage --census <reader or its output> --rows <file> [--tables file.json]
  python tools/coop-test/quests/report.py compare before/results.json after/results.json [--ids 15,75]
  python tools/coop-test/quests/report.py table results.json [--ids 15,75]
  python tools/coop-test/quests/report.py verdict results.json [--ids 15,75] [--json]"""
from __future__ import annotations

import argparse
from collections import Counter
import json
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))

from quests import census, drivers, journal, runner, trace   # noqa: E402
from quests.tables import Tables                             # noqa: E402

FAILED, UNREACHABLE, TOOL_FAULT, OBSERVED = "failed", "unreachable", "tool_fault", "observed"
SETUP_OPS = frozenset({"start", "met", "settle", "bring", "tp", "give"})
ACTION_OPS = frozenset({"walk", "press", "eat", "talk", "follow"})
KNOWN_OPS = SETUP_OPS | ACTION_OPS
KNOWN_RUNNER_VERDICTS = frozenset({
    runner.FINISHED, runner.DONE, runner.STUCK, runner.NO_DRIVER, runner.STAGING, runner.CRASHED, runner.WAITS,
})
UNREACHABLE_RUNNER_VERDICTS = frozenset({runner.NO_DRIVER, runner.DONE, runner.WAITS, runner.STAGING})
EVIDENCE_OBSERVED = "observed without a picture (uncalibrated)"


def _is_int(value):
    return isinstance(value, int) and not isinstance(value, bool)


def _parse_step_ops(row):
    """Return (ops, error). Validates row['steps'] as a list of [known_op, ...] steps."""
    steps = row.get("steps")
    if not isinstance(steps, list):
        return None, "incomplete quest record: missing or invalid steps"
    ops = []
    for step in steps:
        if not isinstance(step, (list, tuple)) or not step or not isinstance(step[0], str):
            return None, "incomplete quest record: missing or invalid steps"
        if step[0] not in KNOWN_OPS:
            return None, f"unknown step op {step[0]!r} in recorded steps"
        ops.append(step[0])
    return ops, None


def _step_ops(row):
    """Return recorded step op names if row['steps'] is a valid list of [known_op, ...], else None."""
    ops, err = _parse_step_ops(row)
    return ops if err is None else None


def _parse_completed_acts(row, step_ops=None):
    """Return (acts_or_None, error). None with error=None means a legacy row without 'completed_acts'."""
    if "completed_acts" not in row:
        return None, None
    raw = row["completed_acts"]
    if not isinstance(raw, list):
        return None, "incomplete quest record: invalid completed_acts"
    parsed, done_ops = [], []
    for entry in raw:
        if not isinstance(entry, dict):
            return None, "incomplete quest record: invalid completed_acts entry"
        rec, gate, ops, driver = entry.get("record"), entry.get("gate"), entry.get("ops"), entry.get("driver")
        if rec is not None and not _is_int(rec):
            return None, "incomplete quest record: invalid record in completed_acts"
        if gate is not None and not _is_int(gate):
            return None, "incomplete quest record: invalid gate in completed_acts"
        if driver is not None and not isinstance(driver, str):
            return None, "incomplete quest record: invalid driver in completed_acts"
        if not isinstance(ops, list):
            return None, "incomplete quest record: invalid ops in completed_acts"
        for op in ops:
            if not isinstance(op, str):
                return None, "incomplete quest record: non-string op in completed_acts"
            if op not in KNOWN_OPS:
                return None, f"unknown step op {op!r} in completed_acts"
        done_ops.extend(ops)
        parsed.append({"driver": driver, "record": rec, "gate": gate, "ops": ops})
    if step_ops is not None:
        step_counts = Counter(step_ops)
        for op, n in Counter(done_ops).items():
            if n > step_counts.get(op, 0):
                return None, f"inconsistent quest record: completed_acts op {op!r} exceeds recorded steps"
    return parsed, None


def is_bag_only_evidence(row):
    """True when recorded/completed ops contain bag grant(s) and setup ops only, with no player action op."""
    if not isinstance(row, dict):
        return False
    ops, err = _parse_step_ops(row)
    if err is not None:
        return False
    completed, c_err = _parse_completed_acts(row, ops)
    if c_err is not None:
        return False
    used = [op for a in completed for op in a["ops"]] if completed is not None else ops
    return bool(used) and "give" in used and all(op in SETUP_OPS for op in used)


def coop_result(verdict):
    """Map a semantic verdict to run.items[...]['result'] for coop_run.py (only 'observed' exits 0; never 'passed')."""
    return OBSERVED if verdict == OBSERVED else FAILED


def outcome(verdict, why, **extra):
    """Standard structured verdict item for run.items and cases."""
    return {
        "result": coop_result(verdict), "verdict": verdict,
        "evidence": EVIDENCE_OBSERVED if verdict == OBSERVED else None, "why": why, **extra,
    }


def worst_verdict(verdicts):
    """Aggregate verdicts by severity: failed > tool_fault > unreachable > observed."""
    for v in (FAILED, TOOL_FAULT, UNREACHABLE):
        if v in verdicts:
            return v
    return OBSERVED if verdicts else UNREACHABLE


def parse_ids(text):
    """Parse comma-separated quest IDs and ranges ('15,75,330-340') into ordered unique ints."""
    out = []
    for part in (p.strip() for p in str(text).split(",") if p.strip()):
        lo_s, dash, hi_s = part.partition("-")
        lo, hi = int(lo_s.strip()), int(hi_s.strip()) if dash else int(lo_s.strip())
        if lo < 0 or hi < lo:
            raise ValueError(f"invalid quest range {part!r}")
        out.extend(range(lo, hi + 1))
    return list(dict.fromkeys(out))


def classify_quest(row, check_told=True, past_record=None):
    """Classify one quest result dict into (verdict, detail): failed, tool_fault, unreachable, or observed."""
    if not isinstance(row, dict):
        return TOOL_FAULT, "quest result is not a dict"
    if past_record is not None and not _is_int(past_record):
        return TOOL_FAULT, f"invalid past_record {past_record!r}"
    raw, reason = row.get("verdict"), str(row.get("reason") or "")
    if raw not in KNOWN_RUNNER_VERDICTS:
        return TOOL_FAULT, f"unknown or missing verdict {raw!r}"
    alarms, untold = row.get("alarms"), row.get("untold")
    if alarms is not None and not isinstance(alarms, list):
        return TOOL_FAULT, "malformed alarms field"
    if alarms:
        return FAILED, f"alarms: {'; '.join(str(a) for a in alarms[:3])}"
    if raw == runner.CRASHED:
        return FAILED, reason or runner.CRASHED
    if raw == runner.STAGING and "the runner failed:" in reason:
        return TOOL_FAULT, reason
    if untold is not None and not isinstance(untold, list):
        return TOOL_FAULT, "malformed untold field"
    if check_told and untold:
        return FAILED, f"the player was not told: {row.get('untold_at_records', untold)}"
    if past_record is None and raw == runner.STUCK:
        return FAILED, reason or runner.STUCK
    if "; after it:" in reason or not isinstance(alarms, list) or not isinstance(untold, list):
        return TOOL_FAULT, f"incomplete post-quest check: {reason or 'missing or null alarms/untold'}"

    if past_record is not None:
        passed, acted = row.get("passed_records"), row.get("acted_records")
        if not isinstance(passed, list) or not all(_is_int(r) for r in passed):
            return TOOL_FAULT, "incomplete quest record: missing or invalid passed_records"
        if not isinstance(acted, list) or not all(_is_int(r) for r in acted):
            return TOOL_FAULT, "incomplete quest record: missing or invalid acted_records"
        if past_record not in passed and raw not in UNREACHABLE_RUNNER_VERDICTS:
            return FAILED, f"record {past_record} did not run ({raw} at {row.get('record')}, kind {row.get('kind')}: {reason})"
        ops, step_err = _parse_step_ops(row)
        if step_err is not None:
            return TOOL_FAULT, step_err
        completed, comp_err = _parse_completed_acts(row, ops)
        if comp_err is not None:
            return TOOL_FAULT, comp_err
        if past_record not in passed:
            return UNREACHABLE, f"says nothing: {raw}: {reason}"
        if completed is not None:
            rec_acts = [a for a in completed if a["record"] == past_record]
            if not rec_acts:
                return UNREACHABLE, f"says nothing: record {past_record} ran without any completed act for it (the seed may already have what it asks, or its act failed)"
            if past_record not in acted:
                return TOOL_FAULT, f"inconsistent quest record: completed_acts has record {past_record} missing from acted_records"
            rec_ops = [op for a in rec_acts for op in a["ops"]]
            if not any(op in ACTION_OPS for op in rec_ops):
                if "give" in rec_ops:
                    return UNREACHABLE, f"limited bag-condition evidence only: record {past_record} ran via server bag grant and setup without player acts (not played)"
                return UNREACHABLE, f"says nothing: record {past_record} ran with setup ops only (no player acts)"
            return OBSERVED, f"{raw} (observed without a picture)"
        # Legacy row without per-record completed_acts: preserve unreachable classifications, fail closed before observed
        if past_record not in acted:
            return UNREACHABLE, f"says nothing: record {past_record} ran without any act for it (the seed may already have what it asks)"
        if not any(op in ACTION_OPS for op in ops):
            if "give" in ops:
                return UNREACHABLE, f"limited bag-condition evidence only: record {past_record} ran via server bag grant and setup without player acts (not played)"
            return UNREACHABLE, f"says nothing: record {past_record} ran with setup ops only (no player acts)"
        return TOOL_FAULT, f"incomplete quest record: missing completed_acts to verify player acts for record {past_record}"

    if raw in UNREACHABLE_RUNNER_VERDICTS:
        return UNREACHABLE, f"{raw}: {reason}" if reason else raw
    if "by staging alone" in reason:
        return UNREACHABLE, f"says nothing: finished by staging alone (no player acts): {reason}"
    acts = row.get("acts")
    if not isinstance(acts, list):
        return TOOL_FAULT, "incomplete quest record: missing or invalid acts"
    if not acts:
        return UNREACHABLE, "says nothing: finished by staging alone (no player acts)"
    ops, step_err = _parse_step_ops(row)
    if step_err is not None:
        return TOOL_FAULT, step_err
    completed, comp_err = _parse_completed_acts(row, ops)
    if comp_err is not None:
        return TOOL_FAULT, comp_err
    if completed is not None:
        if not completed:
            return UNREACHABLE, "says nothing: no driver act completed (finished without completed player acts)"
        done_ops = [op for a in completed for op in a["ops"]]
        if not any(op in ACTION_OPS for op in done_ops):
            if "give" in done_ops:
                return UNREACHABLE, "limited bag-condition evidence only: server bag grant and setup without player acts (not played)"
            return UNREACHABLE, "says nothing: finished by staging/setup alone (no completed player acts)"
        last_ops = completed[-1]["ops"]
        if "give" in last_ops and not any(op in ACTION_OPS for op in last_ops):
            return UNREACHABLE, "limited bag-condition evidence only: final completed driver used server bag grant and setup without player acts (not played)"
        return OBSERVED, f"{raw} (observed without a picture)"
    # Legacy row without completed_acts: preserve unreachable classifications, fail closed before observed
    if not any(op in ACTION_OPS for op in ops):
        if "give" in ops:
            return UNREACHABLE, "limited bag-condition evidence only: server bag grant and setup without player acts (not played)"
        return UNREACHABLE, "says nothing: finished by staging/setup alone (no player acts)"
    return TOOL_FAULT, "incomplete quest record: missing completed_acts to verify completed player acts"


def summarize_quests(rows, requested=None, played=None, resumed=None, left=0, budget_too_small=False, unknown_ids=None):
    """Summarize a quest run or saved results.json without false greens. Scopes to `requested` when given."""
    req_ids = list(dict.fromkeys(requested)) if requested is not None else None
    unknown = list(dict.fromkeys(unknown_ids or ()))
    bad_rows = not isinstance(rows, list)
    by_id, malformed = {}, 0
    for row in ([] if bad_rows else rows):
        if isinstance(row, dict) and isinstance(row.get("quest"), int) and not isinstance(row.get("quest"), bool):
            by_id[row["quest"]] = row
        else:
            malformed += 1

    if req_ids is not None:
        selected = [by_id[q] for q in req_ids if q in by_id]
        missing = [q for q in req_ids if q not in by_id]
        ignored = len(set(by_id) - set(req_ids))
    else:
        selected, missing, ignored = ([] if bad_rows else [r for r in rows if isinstance(r, dict)]), [], 0

    by_verdict = {FAILED: [], TOOL_FAULT: [], UNREACHABLE: [], OBSERVED: []}
    limited_bag_evidence = []
    issues = []
    for i, row in enumerate(selected):
        qid = row.get("quest", f"row#{i}")
        v, detail = classify_quest(row)
        by_verdict[v].append(qid)
        if v == UNREACHABLE and detail.startswith("limited bag-condition evidence"):
            limited_bag_evidence.append(qid)
        if v != OBSERVED:
            issues.append(f"quest {qid} ({v}): {detail}")

    tool_issues, unreachable_issues = [], []
    if bad_rows:
        tool_issues.append("results must be a list of quest dicts")
    if malformed and req_ids is None:
        tool_issues.append(f"{malformed} malformed result row(s)")
    if unknown:
        tool_issues.append(f"unknown requested quest IDs: {unknown}")
    if req_ids is not None and not req_ids and not unknown:
        tool_issues.append("no requested quest IDs")
    if budget_too_small:
        tool_issues.append("QUEST_BUDGET is smaller than one quest time limit; 0 pending quests could start")

    effective_left = max(int(left or 0), len(missing))
    if missing:
        unreachable_issues.append(f"{len(missing)} requested quest(s) not run: {missing[:10]}")
    elif effective_left > 0:
        unreachable_issues.append(f"{effective_left} requested quest(s) left unplayed by budget")
    if played is not None and len(played) == 0 and req_ids and not missing and not budget_too_small:
        unreachable_issues.append(f"0 requested quests ran in this invocation (all {len(req_ids)} already in journal; use QUEST_FRESH=1 to re-run)")
    if not bad_rows and req_ids is None and not selected and not malformed:
        unreachable_issues.append("results contain 0 quests")

    verdicts = [v for v, qids in by_verdict.items() if qids] + ([TOOL_FAULT] if tool_issues else []) + ([UNREACHABLE] if unreachable_issues else [])
    verdict = worst_verdict(verdicts)
    all_issues = tool_issues + unreachable_issues + issues
    why = (f"{len(selected)} requested quest(s) finished with player acts ({EVIDENCE_OBSERVED})"
           if verdict == OBSERVED else "; ".join(all_issues[:5]) or verdict)
    return outcome(
        verdict, why,
        counts=journal.counts([r for r in selected if "verdict" in r]),
        verdict_counts={k: len(v) for k, v in by_verdict.items() if v},
        by_verdict={k: v for k, v in by_verdict.items() if v},
        limited_bag_evidence=limited_bag_evidence,
        requested=len(req_ids) if req_ids is not None else len(selected),
        played=len(played) if played is not None else None,
        resumed=len(resumed) if resumed is not None else None,
        missing=missing, left=effective_left, ignored_journal=ignored, issues=all_issues,
    )


def summary_text(rows, requested=None):
    """Human-readable classified verdict summary for a saved results.json."""
    s = summarize_quests(rows, requested=requested)
    counts = ", ".join(f"{k}: {v}" for k, v in sorted(s["verdict_counts"].items())) or "none"
    lines = [f"verdict: {s['verdict']} (result: {s['result']})",
             f"classified: {counts} (requested: {s['requested']}, missing: {len(s['missing'])}, ignored_journal: {s['ignored_journal']})"]
    if s["limited_bag_evidence"]:
        lines.append(f"limited bag-condition evidence (not played): {len(s['limited_bag_evidence'])} ({s['limited_bag_evidence'][:10]})")
    lines += [f"why: {s['why']}"] + [f"  - {item}" for item in s["issues"]]
    return "\n".join(lines) + "\n"


def table_text(rows, requested=None):
    """Classified summary header followed by the raw quest table for the selected rows."""
    req = set(requested) if requested is not None else None
    selected = [r for r in rows if req is None or (isinstance(r, dict) and r.get("quest") in req)]
    return summary_text(rows, requested=requested) + "\n" + journal.table(selected)


def options(node, tables):
    """The sets of drivers that would open a condition tree of the data: a list of frozensets, empty when none can.
    What the quest's own records bring about needs none."""
    if isinstance(node, tuple):
        how, children = node
        if how == "or":
            return [o for c in children for o in options(c, tables)]
        out = [frozenset()]
        for c in children:
            out = list({a | b for a in out for b in options(c, tables)})[:32]
        return out
    if node.kind in trace.OWN or node.invert:
        return [frozenset()]
    want = trace.Want(node.kind, node.args)
    return [] if drivers.missing(want, tables) else [frozenset([drivers.name(want)])]


def coverage(data, tables):
    """Per quest: the cheapest set of drivers for all its records and its closing condition, or None; and the drivers it touches."""
    need, touch = {}, {}
    for quest in sorted(data.quests):
        parts = [r.condition for r in data.of(quest)]
        kind, args = data.gates.get(quest, {}).get("close", (0, []))
        total, used = frozenset(), set()
        for part in parts:
            found = options(part, tables)
            total = None if total is None or not found else total | min(found, key=len)
            used |= set().union(*found) if found else set()
        if kind:
            want = trace.Want(None, args, gate=kind)
            if drivers.missing(want, tables):
                # a closing condition without a driver may still close through the records (a request they carry)
                total = None
            else:
                used.add(drivers.name(want))
                total = None if total is None else total | {drivers.name(want)}
        need[quest], touch[quest] = total, used
    return need, touch


def coverage_text(data, tables):
    need, touch = coverage(data, tables)
    lines = [f"{len(need)} quests, {sum(1 for q in data.quests if not data.of(q))} without records",
             f"{sum(1 for s in need.values() if s is not None and not s)} need no act of a player",
             "", "driver, quests that use it, quests whose records and closing condition all have a driver (with those above it)"]
    have = set()
    left = sorted({d for s in touch.values() for d in s})

    def open_with(s):
        return sum(1 for n in need.values() if n is not None and n <= s)
    while left:
        best = max(left, key=lambda d: (open_with(have | {d}), sum(1 for t in touch.values() if d in t)))
        left.remove(best)
        have.add(best)
        lines.append(f"{best}, {sum(1 for t in touch.values() if best in t)}, {open_with(have)}")
    blocked = {}
    for quest, total in need.items():
        if total is not None:
            continue
        reasons = set()
        kind, args = data.gates.get(quest, {}).get("close", (0, []))
        if kind and drivers.missing(trace.Want(None, args, gate=kind), tables):
            reasons.add(f"row {kind}")
        stack = [r.condition for r in data.of(quest)]
        while stack:
            node = stack.pop()
            if isinstance(node, tuple):
                stack += node[1]
            elif node.kind not in trace.OWN and not node.invert and drivers.missing(trace.Want(node.kind, node.args), tables):
                reasons.add(str(node.kind))
        for r in reasons:
            blocked[r] = blocked.get(r, 0) + 1
    lines += ["", "what keeps quests closed (condition or row type: quests)",
              ", ".join(f"{k}: {v}" for k, v in sorted(blocked.items(), key=lambda kv: -kv[1])[:20])]
    return "\n".join(lines)


def compare_verdicts(before, after, requested=None):
    """Compare two result lists by both raw journal keys and classified verdicts (failed/tool_fault/unreachable/observed)."""
    req = set(requested) if requested is not None else None
    old = {r["quest"]: r for r in before if isinstance(r, dict) and "quest" in r and (req is None or r["quest"] in req)}
    new = {r["quest"]: r for r in after if isinstance(r, dict) and "quest" in r and (req is None or r["quest"] in req)}

    def say(r, v):
        out = f"{v} [{r.get('verdict')}]"
        if r.get("record") is not None or r.get("kind") is not None:
            out += f" (record {r.get('record')}, kind {r.get('kind')})"
        if r.get("untold"):
            out += f", player not told: {r['untold']}"
        if r.get("alarms"):
            out += f", {len(r['alarms'])} alarm(s)"
        return out

    lines = []
    for q in sorted(old.keys() & new.keys()):
        o, n = old[q], new[q]
        ov, nv = classify_quest(o)[0], classify_quest(n)[0]
        if ov != nv or any(o.get(k) != n.get(k) for k in journal.KEYS) or bool(o.get("alarms")) != bool(n.get("alarms")):
            lines.append(f"quest {q}: {say(o, ov)} -> {say(n, nv)}")
    alone = len(old.keys() ^ new.keys())
    return lines + ([f"({alone} quests are in one of the two only)"] if alone else [])


def main(argv=None):
    ap = argparse.ArgumentParser(description="The quest runner's reports that need no game.")
    sub = ap.add_subparsers(dest="command", required=True)
    c = sub.add_parser("coverage")
    c.add_argument("--census", default=os.environ.get("QUEST_CENSUS"), required=not os.environ.get("QUEST_CENSUS"))
    c.add_argument("--rows", default=os.environ.get("QUEST_ROWS"))
    c.add_argument("--tables", default=os.environ.get("QUEST_TABLES"))
    c.add_argument("--requests", default=os.environ.get("QUEST_REQUESTS"))
    for name in ("compare", "table", "verdict"):
        p = sub.add_parser(name)
        if name == "compare":
            p.add_argument("before"); p.add_argument("after")
        else:
            p.add_argument("results")
        p.add_argument("--ids")
        if name == "verdict":
            p.add_argument("--json", action="store_true", dest="as_json")
    a = ap.parse_args(argv)

    def read(path):
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    if a.command == "coverage":
        data = census.load(a.census, a.rows)
        print(coverage_text(data, Tables.load(data, a.tables, a.requests)))
        return 0
    req = parse_ids(a.ids) if a.ids else None
    if a.command == "compare":
        print("\n".join(compare_verdicts(read(a.before), read(a.after), requested=req)) or "no changes")
    elif a.command == "table":
        print(table_text(read(a.results), requested=req), end="")
    else:
        rows = read(a.results)
        summary = summarize_quests(rows, requested=req)
        print(json.dumps(summary, indent=1) if a.as_json else summary_text(rows, requested=req), end="\n" if a.as_json else "")
        return 0 if summary["verdict"] == OBSERVED else 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
