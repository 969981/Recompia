#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compact server-side-only co-op playtest report table and exit code helper.

Scope: server side only (no picture). "observed" is uncalibrated and not a pass.
Detailed evidence stays in caller JSON; rendered lines stay within 120 columns.
"""
from __future__ import annotations

from collections import Counter
from collections.abc import Iterable, Mapping
from dataclasses import dataclass
from typing import Any

VALID_KINDS: tuple[str, ...] = ("world", "quest", "movement", "trip", "request")
VALID_STATUSES: tuple[str, ...] = ("observed", "failed", "not reachable", "tool fault")
REACHED_STATUSES: frozenset[str] = frozenset({"observed", "failed"})

MAX_LINE_WIDTH = 120
MAX_NAME_WIDTH = 28
MAX_AREA_WIDTH = 12

HEADER_LINE = (
    'Co-op Playtest Report - server side only '
    '(no picture; "observed" is uncalibrated, not a pass)'
)


@dataclass(frozen=True)
class _Row:
    name: str
    kind: str
    area: str
    player: str
    status: str
    retry: str | None
    note: str
    valid: bool
    retry_ok: bool


def _clean(value: Any, default: str = "") -> str:
    if value is None:
        return default
    return " ".join(str(value).split()) or default


def _truncate(text: str, width: int) -> str:
    if len(text) <= width:
        return text
    return text[:width] if width <= 3 else text[: width - 3].rstrip() + "..."


def _is_int(value: Any) -> bool:
    return isinstance(value, int) and not isinstance(value, bool)


def _inspect_row(raw: Any, index: int) -> _Row:
    if not isinstance(raw, Mapping):
        issue = f"invalid row ({type(raw).__name__})"
        return _Row(f"row {index + 1}", "unknown", "?", "?", "unknown", None, issue, False, True)

    issues: list[str] = []

    raw_name = raw.get("name")
    name = _clean(raw_name) if isinstance(raw_name, str) else ""
    if not name:
        name = f"(unnamed #{index + 1})"
        issues.append("invalid name")

    raw_kind = raw.get("kind")
    kind = raw_kind if isinstance(raw_kind, str) and raw_kind in VALID_KINDS else "unknown"
    if kind == "unknown":
        issues.append(f"unknown kind ({_clean(raw_kind, 'missing')})")

    raw_area = raw.get("area")
    area = str(raw_area) if _is_int(raw_area) and raw_area >= 0 else "?"
    if area == "?":
        issues.append(f"invalid area ({_clean(raw_area, 'missing')})")

    raw_player = raw.get("player")
    player = str(raw_player) if _is_int(raw_player) and 1 <= raw_player <= 4 else "?"
    if player == "?":
        issues.append(f"invalid player ({_clean(raw_player, 'missing')})")

    raw_status = raw.get("status")
    status = raw_status if isinstance(raw_status, str) and raw_status in VALID_STATUSES else "unknown"
    if status == "unknown":
        issues.append(f"unknown status ({_clean(raw_status, 'missing')})")

    notes: list[str] = []
    reason = _clean(raw.get("reason"))
    if reason:
        notes.append(reason)

    retry_status: str | None = None
    retry_ok = True
    raw_retry = raw.get("retry")
    if raw_retry is not None:
        if not isinstance(raw_retry, Mapping):
            retry_status, retry_ok = "unknown", False
            issues.append(f"invalid retry ({type(raw_retry).__name__})")
        else:
            r_status = raw_retry.get("status")
            if isinstance(r_status, str) and r_status in VALID_STATUSES:
                retry_status, retry_ok = r_status, r_status == "observed"
            else:
                retry_status, retry_ok = "unknown", False
                issues.append(f"unknown retry status ({_clean(r_status, 'missing')})")
            r_reason = _clean(raw_retry.get("reason"))
            if r_reason:
                notes.append(f"retry: {r_reason}")

    notes.extend(issues)
    return _Row(name, kind, area, player, status, retry_status, "; ".join(notes) or "-", not issues, retry_ok)


def _normalize(rows: Any) -> tuple[list[_Row], bool]:
    if rows is None or isinstance(rows, (str, bytes, bytearray, Mapping)) or not isinstance(rows, Iterable):
        return [], False
    return [_inspect_row(raw, idx) for idx, raw in enumerate(rows)], True


def _format_table(headers: list[str], rows: list[list[str]]) -> list[str]:
    last = len(headers) - 1
    widths = [max(len(headers[i]), *(len(r[i]) for r in rows)) for i in range(last)]
    budget = max(len(headers[last]), MAX_LINE_WIDTH - (sum(widths) + 3 * last))
    clamped = [[*r[:last], _truncate(r[last], budget)] for r in rows]
    widths.append(max(len(headers[last]), *(len(r[last]) for r in clamped)))

    def fmt(cells: list[str]) -> str:
        return " | ".join(cells[i] if i == last else cells[i].ljust(widths[i]) for i in range(len(headers)))

    return [fmt(headers), "-+-".join("-" * w for w in widths), *(fmt(r) for r in clamped)]


def exit_code(rows: Iterable[Mapping[str, Any]] | None) -> int:
    """Return 0 only for a non-empty, valid set of all-observed server-side rows."""
    inspected, valid = _normalize(rows)
    if not valid or not inspected:
        return 1
    return 0 if all(r.valid and r.status == "observed" and r.retry_ok for r in inspected) else 1


def render(rows: Iterable[Mapping[str, Any]] | None) -> str:
    """Render a compact <=120-column server-side-only report table and summary."""
    inspected, valid = _normalize(rows)
    if not valid:
        return f"{HEADER_LINE}\nSummary: invalid input (expected list of rows)"

    total = len(inspected)
    counts = Counter(r.status for r in inspected if r.valid)
    reached = sum(counts[s] for s in REACHED_STATUSES)
    invalid = sum(1 for r in inspected if not r.valid)

    summary_parts = [
        f"reached {reached}/{total}",
        *(f"{s} {counts[s]}/{total}" for s in VALID_STATUSES),
    ]
    if invalid:
        summary_parts.append(f"invalid {invalid}/{total}")

    summary = "Summary: " + ", ".join(summary_parts)
    if total == 0:
        return f"{HEADER_LINE}\n{summary} (no rows)"

    lines = [HEADER_LINE, summary]
    retries = [r.retry for r in inspected if r.retry is not None]
    if retries:
        rc = Counter(retries)
        other = len(retries) - rc["observed"] - rc["failed"]
        bits = [f"{n} {lbl}" for n, lbl in ((rc["observed"], "observed"), (rc["failed"], "failed"), (other, "other")) if n]
        lines.append(f"Retries: {len(retries)} ({', '.join(bits)}; original status kept)")

    show_retry = bool(retries)
    headers = ["Name", "Kind", "Area", "Player", "Status", *(["Retry"] if show_retry else []), "Reason"]
    table_rows = [
        [
            _truncate(r.name, MAX_NAME_WIDTH),
            r.kind,
            _truncate(r.area, MAX_AREA_WIDTH),
            r.player,
            r.status,
            *([r.retry or "-"] if show_retry else []),
            r.note,
        ]
        for r in inspected
    ]

    lines.append("")
    lines.extend(_format_table(headers, table_rows))
    return "\n".join(lines)
