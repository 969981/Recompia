#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline coverage inventory for tools/coop-test/regressions.md.

Reads regressions.md as the single source of truth and reports catalog counts,
IDs, issue references, script coverage (no script / partial / scripted), visual
verification needs, and remaining gaps as a plain table or JSON.

This tool performs offline catalog inspection only. It never executes tests and
never labels any row as executed or verified.
"""
from __future__ import annotations

import argparse
import json
import re
import sys
from collections.abc import Sequence
from dataclasses import dataclass
from pathlib import Path
from typing import Any

EXPECTED_HEADERS: tuple[str, ...] = (
    "ID",
    "Symptom",
    "Issues",
    "Setup, action, and expected observable",
    "Existing scenario",
    "Gap & required layer",
)

COVERAGE_SCRIPTED = "scripted"
COVERAGE_PARTIAL = "partial"
COVERAGE_NO_SCRIPT = "no_script"

COVERAGE_DISPLAY: dict[str, str] = {
    COVERAGE_SCRIPTED: "scripted",
    COVERAGE_PARTIAL: "partial",
    COVERAGE_NO_SCRIPT: "no script",
}

HEADER_LINE = (
    "Co-op Regression Catalog Coverage - offline catalog inventory "
    "(no tests executed)"
)

_ID_RE = re.compile(r"^[A-Za-z][A-Za-z0-9_-]*$")
_SEPARATOR_CELL_RE = re.compile(r"^:?-{3,}:?$")
_FENCE_RE = re.compile(r"^\s*(`{3,}|~{3,})")
_ISSUE_TOKEN_RE = re.compile(r"(?:\bPR\s+)?#(\d+)\b", re.IGNORECASE)
_BACKTICK_RE = re.compile(r"`([^`]+)`")
_PARTIAL_RE = re.compile(r"\bpartial\b", re.IGNORECASE)
_GAP_RE = re.compile(r"\bgap\b", re.IGNORECASE)
_LAYER_PATTERNS: tuple[tuple[str, re.Pattern[str]], ...] = (
    ("server-side", re.compile(r"\bserver[- ]side\b", re.IGNORECASE)),
    ("real-client", re.compile(r"\breal client\b", re.IGNORECASE)),
    ("visual", re.compile(r"\bvisual\s*\(\s*rendered\s*\)", re.IGNORECASE)),
)
_NONE_SCENARIO_VALUES = frozenset({"none", "-", "—", "–"})


class CatalogError(ValueError):
    """Raised when the catalog or optional fixes file fails validation."""

    def __init__(self, errors: str | Sequence[str]) -> None:
        if isinstance(errors, str):
            items = [errors]
        else:
            items = list(errors)
        self.errors: list[str] = items
        super().__init__("\n".join(items))


@dataclass(frozen=True)
class RegressionRow:
    row_id: str
    line: int
    group: str
    symptom: str
    issues: tuple[str, ...]
    coverage: str
    scripts: tuple[str, ...]
    layers: tuple[str, ...]
    visual_needed: bool
    visual_only: bool
    explicit_gap: bool
    gap: str

    def to_dict(self) -> dict[str, Any]:
        return {
            "id": self.row_id,
            "group": self.group,
            "symptom": self.symptom,
            "issues": list(self.issues),
            "coverage": self.coverage,
            "scripts": list(self.scripts),
            "layers": list(self.layers),
            "visual_needed": self.visual_needed,
            "visual_only": self.visual_only,
            "explicit_gap": self.explicit_gap,
            "gap": self.gap,
        }


def _issue_sort_key(ref: str) -> tuple[int, str]:
    return (int(ref[1:]), ref)


def _extract_issue_refs(text: str) -> list[str]:
    seen: set[str] = set()
    result: list[str] = []
    for match in _ISSUE_TOKEN_RE.finditer(text):
        token = match.group(0)
        if token.lower().startswith("pr"):
            continue
        ref = f"#{match.group(1)}"
        if ref not in seen:
            seen.add(ref)
            result.append(ref)
    return result


def _clean_markdown(text: str) -> str:
    cleaned = text.replace("**", "").replace("__", "").replace("`", "")
    return " ".join(cleaned.split())


def _split_table_row(line: str, lineno: int, label: str) -> list[str]:
    stripped = line.strip()
    if not stripped.startswith("|") or not stripped.endswith("|"):
        raise CatalogError(f"{label} line {lineno}: malformed table row (must start and end with '|')")
    if stripped.endswith("\\|"):
        raise CatalogError(f"{label} line {lineno}: malformed table row (trailing escaped pipe)")

    inner = stripped[1:-1]
    cells: list[str] = []
    buf: list[str] = []
    in_code = False
    i = 0
    while i < len(inner):
        ch = inner[i]
        if ch == "\\" and i + 1 < len(inner) and inner[i + 1] == "|":
            buf.append("|")
            i += 2
            continue
        if ch == "`":
            in_code = not in_code
            buf.append(ch)
            i += 1
            continue
        if ch == "|" and not in_code:
            cells.append("".join(buf).strip())
            buf = []
            i += 1
            continue
        buf.append(ch)
        i += 1

    if in_code:
        raise CatalogError(f"{label} line {lineno}: unclosed backtick in table row")

    cells.append("".join(buf).strip())
    return cells


def _is_separator_row(cells: Sequence[str]) -> bool:
    return bool(cells) and all(_SEPARATOR_CELL_RE.match(cell.strip()) for cell in cells)


def _iter_markdown_tables(
    lines: Sequence[str], label: str
) -> list[tuple[str, int, list[str], list[tuple[int, list[str]]]]]:
    """Parse all markdown tables outside fenced code blocks.

    Returns a list of (heading, header_lineno, headers, [(row_lineno, cells), ...]).
    Raises CatalogError on malformed table syntax, missing/bad separators,
    column count mismatches, or empty tables.
    """
    tables: list[tuple[str, int, list[str], list[tuple[int, list[str]]]]] = []
    errors: list[str] = []
    current_group = ""
    fence_char: str | None = None
    fence_len = 0
    i = 0
    total = len(lines)

    while i < total:
        raw = lines[i]
        stripped = raw.strip()
        lineno = i + 1

        fence_match = _FENCE_RE.match(raw)
        if fence_match:
            marker = fence_match.group(1)
            if fence_char is None:
                fence_char = marker[0]
                fence_len = len(marker)
            elif marker[0] == fence_char and len(marker) >= fence_len:
                fence_char = None
                fence_len = 0
            i += 1
            continue

        if fence_char is not None:
            i += 1
            continue

        if stripped.startswith("## "):
            current_group = stripped[3:].strip()
            i += 1
            continue

        looks_like_table_start = stripped.startswith("|")
        if not looks_like_table_start and "|" in stripped and i + 1 < total:
            next_stripped = lines[i + 1].strip()
            if next_stripped.startswith("|") and "-" in next_stripped:
                looks_like_table_start = True

        if not looks_like_table_start:
            i += 1
            continue

        header_lineno = lineno
        try:
            headers = _split_table_row(raw, header_lineno, label)
        except CatalogError as exc:
            errors.extend(exc.errors)
            i += 1
            while i < total and lines[i].strip().startswith("|"):
                i += 1
            continue

        if i + 1 >= total:
            errors.append(f"{label} line {header_lineno}: table header missing separator row")
            break

        sep_lineno = i + 2
        try:
            sep_cells = _split_table_row(lines[i + 1], sep_lineno, label)
        except CatalogError as exc:
            errors.extend(exc.errors)
            i += 2
            while i < total and lines[i].strip().startswith("|"):
                i += 1
            continue

        if not _is_separator_row(sep_cells) or len(sep_cells) != len(headers):
            errors.append(
                f"{label} line {sep_lineno}: invalid table separator row "
                f"(expected {len(headers)} separator columns)"
            )
            i += 2
            while i < total and lines[i].strip().startswith("|"):
                i += 1
            continue

        data_rows: list[tuple[int, list[str]]] = []
        i += 2
        while i < total:
            row_raw = lines[i]
            row_stripped = row_raw.strip()
            row_lineno = i + 1
            if not row_stripped:
                break
            if row_stripped.startswith("#") or row_stripped == "---" or _FENCE_RE.match(row_raw):
                break
            if not row_stripped.startswith("|"):
                if "|" in row_stripped:
                    errors.append(
                        f"{label} line {row_lineno}: malformed table row (must start and end with '|')"
                    )
                    i += 1
                    continue
                break
            try:
                cells = _split_table_row(row_raw, row_lineno, label)
            except CatalogError as exc:
                errors.extend(exc.errors)
                i += 1
                continue
            if len(cells) != len(headers):
                errors.append(
                    f"{label} line {row_lineno}: expected {len(headers)} columns, got {len(cells)}"
                )
            else:
                data_rows.append((row_lineno, cells))
            i += 1

        if not data_rows:
            errors.append(f"{label} line {header_lineno}: table has no data rows")
        else:
            tables.append((current_group, header_lineno, headers, data_rows))

    if errors:
        raise CatalogError(errors)
    return tables


def _extract_scenario_scripts(scenario_cell: str) -> list[str]:
    scripts: list[str] = []
    seen: set[str] = set()
    for match in _BACKTICK_RE.finditer(scenario_cell):
        token = match.group(1).strip()
        if not token.endswith(".py") or any(ch.isspace() for ch in token):
            continue
        if token not in seen:
            seen.add(token)
            scripts.append(token)
    return scripts


def _validate_script_path(script_ref: str, tools_dir: Path, lineno: int, row_id: str) -> str | None:
    if any(ch in script_ref for ch in ("*", "?", "<", ">", "\\")):
        return f"line {lineno} ({row_id}): invalid script reference '{script_ref}'"
    rel = Path(script_ref)
    if rel.is_absolute() or ".." in rel.parts:
        return f"line {lineno} ({row_id}): script reference must be relative to tools dir: '{script_ref}'"
    target = (tools_dir / rel).resolve()
    try:
        target.relative_to(tools_dir.resolve())
    except ValueError:
        return f"line {lineno} ({row_id}): script reference escapes tools dir: '{script_ref}'"
    if not target.is_file():
        return f"line {lineno} ({row_id}): stale script reference '{script_ref}' (file not found)"
    return None


def _extract_layers(gap_cell: str) -> tuple[str, ...]:
    layers: list[str] = []
    for name, pattern in _LAYER_PATTERNS:
        if pattern.search(gap_cell):
            layers.append(name)
    return tuple(layers)


def parse_catalog(catalog_path: Path, tools_dir: Path | None = None) -> list[RegressionRow]:
    """Parse and validate regressions.md into structured rows."""
    resolved_catalog = Path(catalog_path)
    resolved_tools = Path(tools_dir) if tools_dir is not None else resolved_catalog.parent

    try:
        text = resolved_catalog.read_text(encoding="utf-8")
    except OSError as exc:
        raise CatalogError(f"unable to read catalog: {exc.strerror or exc}") from exc
    except UnicodeError as exc:
        raise CatalogError(f"unable to decode catalog as UTF-8: {exc}") from exc

    tables = _iter_markdown_tables(text.splitlines(), label="catalog")
    if not tables:
        raise CatalogError("catalog contains no regression tables")

    errors: list[str] = []
    rows: list[RegressionRow] = []
    seen_ids: dict[str, int] = {}

    expected_lower = tuple(h.lower() for h in EXPECTED_HEADERS)

    for group, header_lineno, headers, data_rows in tables:
        if tuple(h.lower() for h in headers) != expected_lower:
            errors.append(
                f"catalog line {header_lineno}: unexpected table headers {headers!r}; "
                f"expected {list(EXPECTED_HEADERS)!r}"
            )
            continue

        for lineno, cells in data_rows:
            row_id, symptom, issues_raw, setup_raw, scenario_raw, gap_raw = cells

            if not row_id or not _ID_RE.match(row_id):
                errors.append(f"line {lineno}: invalid or empty regression ID {row_id!r}")
                continue

            id_key = row_id.upper()
            if id_key in seen_ids:
                errors.append(
                    f"line {lineno}: duplicate regression ID '{row_id}' "
                    f"(first seen at line {seen_ids[id_key]})"
                )
                continue
            seen_ids[id_key] = lineno

            if not symptom:
                errors.append(f"line {lineno} ({row_id}): empty Symptom cell")
            if not setup_raw:
                errors.append(f"line {lineno} ({row_id}): empty Setup/action/expect cell")
            if not scenario_raw:
                errors.append(f"line {lineno} ({row_id}): empty Existing scenario cell")
            if not gap_raw:
                errors.append(f"line {lineno} ({row_id}): empty Gap & required layer cell")

            issues = tuple(_extract_issue_refs(issues_raw))

            if scenario_raw.lower() in _NONE_SCENARIO_VALUES:
                coverage = COVERAGE_NO_SCRIPT
                scripts: list[str] = []
            else:
                scripts = _extract_scenario_scripts(scenario_raw)
                if not scripts:
                    errors.append(
                        f"line {lineno} ({row_id}): Existing scenario is not 'None' "
                        "but references no .py script"
                    )
                for script_ref in scripts:
                    script_err = _validate_script_path(script_ref, resolved_tools, lineno, row_id)
                    if script_err:
                        errors.append(script_err)
                coverage = (
                    COVERAGE_PARTIAL
                    if _PARTIAL_RE.search(scenario_raw)
                    else COVERAGE_SCRIPTED
                )

            layers = _extract_layers(gap_raw)
            visual_needed = "visual" in layers
            visual_only = layers == ("visual",)
            explicit_gap = bool(_GAP_RE.search(gap_raw))

            rows.append(
                RegressionRow(
                    row_id=row_id,
                    line=lineno,
                    group=group,
                    symptom=_clean_markdown(symptom),
                    issues=issues,
                    coverage=coverage,
                    scripts=tuple(scripts),
                    layers=layers,
                    visual_needed=visual_needed,
                    visual_only=visual_only,
                    explicit_gap=explicit_gap,
                    gap=_clean_markdown(gap_raw),
                )
            )

    if errors:
        raise CatalogError(errors)
    if not rows:
        raise CatalogError("catalog contains no regression rows")
    return rows


def extract_fixes_issue_refs(fixes_path: Path) -> list[str]:
    """Read an optional local fixes markdown file and return sorted unique #N refs.

    Never includes the file path or file text in return values or error messages.
    """
    try:
        text = Path(fixes_path).read_text(encoding="utf-8")
    except (OSError, UnicodeError) as exc:
        raise CatalogError("--fixes: unable to read file") from exc

    tables = _iter_markdown_tables(text.splitlines(), label="--fixes")
    if not tables:
        raise CatalogError("--fixes: no markdown tables found")

    refs: set[str] = set()
    for _group, _header_lineno, _headers, data_rows in tables:
        for _lineno, cells in data_rows:
            for cell in cells:
                refs.update(_extract_issue_refs(cell))
    return sorted(refs, key=_issue_sort_key)


def build_report(
    rows: Sequence[RegressionRow],
    *,
    catalog_name: str = "regressions.md",
    fixes_issues: Sequence[str] | None = None,
) -> dict[str, Any]:
    """Build structured coverage inventory data from parsed catalog rows."""
    scripted_ids = [r.row_id for r in rows if r.coverage == COVERAGE_SCRIPTED]
    partial_ids = [r.row_id for r in rows if r.coverage == COVERAGE_PARTIAL]
    no_script_ids = [r.row_id for r in rows if r.coverage == COVERAGE_NO_SCRIPT]
    visual_needed_ids = [r.row_id for r in rows if r.visual_needed]
    visual_only_ids = [r.row_id for r in rows if r.visual_only]
    explicit_gap_ids = [r.row_id for r in rows if r.explicit_gap]

    all_issues = sorted({ref for r in rows for ref in r.issues}, key=_issue_sort_key)
    rows_without_issue = [r.row_id for r in rows if not r.issues]
    referenced_scripts = sorted({script for r in rows for script in r.scripts})

    fixes_check: dict[str, Any] | None = None
    if fixes_issues is not None:
        tracked = sorted(set(fixes_issues), key=_issue_sort_key)
        unlisted = sorted(set(tracked) - set(all_issues), key=_issue_sort_key)
        fixes_check = {
            "checked": True,
            "tracked_issue_count": len(tracked),
            "unlisted_issue_count": len(unlisted),
            "unlisted_issues": unlisted,
        }

    return {
        "scope": "offline_catalog_inventory",
        "catalog": catalog_name,
        "summary": {
            "total_rows": len(rows),
            "coverage": {
                COVERAGE_SCRIPTED: len(scripted_ids),
                COVERAGE_PARTIAL: len(partial_ids),
                COVERAGE_NO_SCRIPT: len(no_script_ids),
            },
            "ids": {
                "all": [r.row_id for r in rows],
                COVERAGE_SCRIPTED: scripted_ids,
                COVERAGE_PARTIAL: partial_ids,
                COVERAGE_NO_SCRIPT: no_script_ids,
                "visual_needed": visual_needed_ids,
                "visual_only": visual_only_ids,
                "explicit_gap": explicit_gap_ids,
            },
            "visual_needed_count": len(visual_needed_ids),
            "visual_only_count": len(visual_only_ids),
            "explicit_gap_count": len(explicit_gap_ids),
            "issue_count": len(all_issues),
            "issues": all_issues,
            "rows_without_issue_count": len(rows_without_issue),
            "referenced_scripts": referenced_scripts,
        },
        "fixes_check": fixes_check,
        "rows": [r.to_dict() for r in rows],
    }


def _truncate(text: str, width: int) -> str:
    if len(text) <= width:
        return text
    return text[:width] if width <= 3 else text[: width - 3].rstrip() + "..."


def _fmt_id_list(ids: Sequence[str]) -> str:
    return ", ".join(ids) if ids else "none"


def render_table(report: dict[str, Any]) -> str:
    """Render a plain-text coverage summary and table."""
    summary = report["summary"]
    cov = summary["coverage"]
    ids = summary["ids"]
    rows = report["rows"]

    lines: list[str] = [
        HEADER_LINE,
        (
            f"Total rows: {summary['total_rows']} | "
            f"Scripted: {cov[COVERAGE_SCRIPTED]} | "
            f"Partial: {cov[COVERAGE_PARTIAL]} | "
            f"No script: {cov[COVERAGE_NO_SCRIPT]}"
        ),
        (
            f"Visual needed: {summary['visual_needed_count']} "
            f"(visual-only: {summary['visual_only_count']}) | "
            f"Explicit gaps: {summary['explicit_gap_count']} | "
            f"Unique issues: {summary['issue_count']} "
            f"(rows without issue: {summary['rows_without_issue_count']})"
        ),
        f"IDs (scripted, {len(ids[COVERAGE_SCRIPTED])}): {_fmt_id_list(ids[COVERAGE_SCRIPTED])}",
        f"IDs (partial, {len(ids[COVERAGE_PARTIAL])}): {_fmt_id_list(ids[COVERAGE_PARTIAL])}",
        f"IDs (no script, {len(ids[COVERAGE_NO_SCRIPT])}): {_fmt_id_list(ids[COVERAGE_NO_SCRIPT])}",
        f"IDs (visual needed, {len(ids['visual_needed'])}): {_fmt_id_list(ids['visual_needed'])}",
    ]

    fixes_check = report.get("fixes_check")
    if fixes_check is not None:
        unlisted = fixes_check["unlisted_issues"]
        tracked_count = fixes_check["tracked_issue_count"]
        lines.append(
            f"Unlisted issue refs ({len(unlisted)} of {tracked_count} tracked): "
            f"{_fmt_id_list(unlisted)}"
        )

    lines.append("")

    headers = ("ID", "Coverage", "Visual", "Issues", "Scripts", "Gap / Layer")
    table_rows: list[tuple[str, str, str, str, str, str]] = []
    for row in rows:
        visual_label = (
            "yes (only)"
            if row["visual_only"]
            else ("yes" if row["visual_needed"] else "no")
        )
        issues_str = ", ".join(row["issues"]) if row["issues"] else "-"
        scripts_str = ", ".join(row["scripts"]) if row["scripts"] else "-"
        table_rows.append(
            (
                row["id"],
                COVERAGE_DISPLAY[row["coverage"]],
                visual_label,
                _truncate(issues_str, 18),
                _truncate(scripts_str, 34),
                _truncate(row["gap"], 56),
            )
        )

    widths = [
        max(len(headers[col]), *(len(r[col]) for r in table_rows))
        for col in range(len(headers))
    ]

    def _fmt(cols: Sequence[str]) -> str:
        return " | ".join(cols[idx].ljust(widths[idx]) for idx in range(len(widths)))

    lines.append(_fmt(headers))
    lines.append("-+-".join("-" * w for w in widths))
    for trow in table_rows:
        lines.append(_fmt(trow))

    return "\n".join(lines)


def _default_catalog_path() -> Path:
    return Path(__file__).resolve().parent / "regressions.md"


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description=(
            "Offline coverage inventory for regressions.md. "
            "Reports catalog coverage, visual needs, and gaps without running tests."
        )
    )
    parser.add_argument(
        "--catalog",
        type=Path,
        default=_default_catalog_path(),
        help="Path to regressions.md (default: sibling regressions.md).",
    )
    parser.add_argument(
        "--tools-dir",
        type=Path,
        default=None,
        help="Base directory for validating referenced scripts (default: catalog directory).",
    )
    parser.add_argument(
        "--fixes",
        type=Path,
        default=None,
        help=(
            "Optional local markdown file of tracked fixes; flags issue refs (#N) "
            "missing from the catalog without printing file contents or path."
        ),
    )
    parser.add_argument(
        "--json",
        action="store_true",
        dest="as_json",
        help="Emit machine-readable JSON instead of the plain table.",
    )
    return parser


def main(argv: Sequence[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)

    try:
        rows = parse_catalog(args.catalog, tools_dir=args.tools_dir)
        fixes_issues = (
            extract_fixes_issue_refs(args.fixes) if args.fixes is not None else None
        )
    except CatalogError as exc:
        for err in exc.errors:
            print(f"error: {err}", file=sys.stderr)
        return 1

    report = build_report(
        rows,
        catalog_name=args.catalog.name,
        fixes_issues=fixes_issues,
    )
    if args.as_json:
        print(json.dumps(report, indent=2))
    else:
        print(render_table(report))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
