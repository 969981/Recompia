#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Pure in-order wave scheduler and case validator for multi-bot co-op playtest cases."""
from __future__ import annotations

from collections.abc import Collection, Iterable
from typing import Any

PARALLEL_KINDS = frozenset({"world", "movement"})
KNOWN_KINDS = frozenset({"world", "movement", "quest", "trip", "request"})
RESERVED_CASE_FIELDS = frozenset({"status", "reason", "evidence", "player", "retry"})
DEFAULT_MAX_PLAYERS = 3
MAX_OPT_IN_PLAYERS = 4


def _is_nonneg_int(value: Any) -> bool:
    return isinstance(value, int) and not isinstance(value, bool) and value >= 0


def validate_players(players: Any, *, allow_four: bool = False) -> int:
    """Validate concurrent player count (1..3 by default; 4 requires explicit allow_four=True)."""
    if not isinstance(allow_four, bool):
        raise ValueError("allow_four must be a bool")
    if not isinstance(players, int) or isinstance(players, bool) or players < 1:
        raise ValueError("players must be an int >= 1")
    if players == MAX_OPT_IN_PLAYERS and not allow_four:
        raise ValueError("4 players requires explicit opt-in (allow_four=True)")
    if players > MAX_OPT_IN_PLAYERS:
        raise ValueError(f"players must be between 1 and {MAX_OPT_IN_PLAYERS}")
    return players


def validate_case(
    case: Any,
    index: int = 0,
    *,
    allowed_kinds: Collection[str] | None = None,
    copy: bool = False,
) -> dict[str, Any]:
    """Validate one playtest case dict.

    Rejects reserved result fields that could forge status, reason, evidence, player, or retry.
    When copy=False (default), returns the original dict unmodified to preserve identity.
    When copy=True, returns a shallow normalized copy.
    """
    if not isinstance(case, dict):
        raise ValueError(f"case[{index}] must be a dict")

    forged = sorted(RESERVED_CASE_FIELDS.intersection(case))
    if forged:
        raise ValueError(
            f"case[{index}]: reserved result field(s) not allowed in case input: {', '.join(forged)}"
        )

    name = case.get("name")
    if not isinstance(name, str) or not name.strip():
        raise ValueError(f"case[{index}].name must be a non-empty string")

    kind = case.get("kind")
    if not isinstance(kind, str) or not kind.strip():
        raise ValueError(f"case[{index}] ({name!r}): kind must be a non-empty string")
    if allowed_kinds is not None and kind not in allowed_kinds:
        raise ValueError(f"case[{index}] ({name!r}): kind must be one of {sorted(allowed_kinds)}")

    area = case.get("area")
    if not _is_nonneg_int(area):
        raise ValueError(f"case[{index}] ({name!r}): area must be a non-negative int")

    quest = case.get("quest")
    if kind == "quest":
        if not _is_nonneg_int(quest):
            raise ValueError(f"case[{index}] ({name!r}): quest case requires a non-negative int 'quest'")
    elif quest is not None:
        raise ValueError(f"case[{index}] ({name!r}): only 'quest' cases may set 'quest'")

    raw_resources = case.get("resources")
    resources: list[str] = []
    if raw_resources is not None:
        if not isinstance(raw_resources, (list, tuple)):
            raise ValueError(f"case[{index}] ({name!r}): resources must be a list of non-empty strings")
        for r_idx, item in enumerate(raw_resources):
            if not isinstance(item, str) or not item.strip():
                raise ValueError(f"case[{index}] ({name!r}): resources[{r_idx}] must be a non-empty string")
            resources.append(item)

    read_only = case.get("read_only", True)
    if not isinstance(read_only, bool):
        raise ValueError(f"case[{index}] ({name!r}): read_only must be a bool")

    if not copy:
        return case

    normalized = dict(case)
    normalized["name"] = name.strip()
    normalized["kind"] = kind
    normalized["area"] = area
    normalized["resources"] = resources
    if kind == "quest":
        normalized["quest"] = quest
    else:
        normalized.pop("quest", None)
    return normalized


def validate_cases(
    cases: Any,
    *,
    allowed_kinds: Collection[str] | None = None,
    copy: bool = False,
    allow_empty: bool = True,
) -> list[dict[str, Any]]:
    """Validate an iterable of playtest case dicts."""
    if isinstance(cases, (str, bytes, bytearray, dict)) or not isinstance(cases, Iterable):
        raise ValueError("cases must be an iterable of case dicts")

    validated = [
        validate_case(case, idx, allowed_kinds=allowed_kinds, copy=copy)
        for idx, case in enumerate(cases)
    ]
    if not allow_empty and not validated:
        raise ValueError("cases must not be empty")
    return validated


def waves(
    cases: Iterable[dict[str, Any]],
    players: int,
    *,
    allow_four: bool = False,
) -> list[list[dict[str, Any]]]:
    """Group playtest cases into ordered waves assigned to bots by index.

    Rules:
    - Preserves original case order and returns the original case dicts unmodified.
    - Supports 1..3 players by default; 4 players requires explicit allow_four=True.
    - Never mixes areas within a wave.
    - Always runs 'quest', unknown kinds, and shared world changes (read_only=False) alone.
    - Allows read-only 'world' (clock/positions) and 'movement' (NPC) cases in parallel
      when they share the same area and have disjoint exclusive resources.
    """
    validate_players(players, allow_four=allow_four)
    case_list = validate_cases(cases, copy=False, allow_empty=True)

    result: list[list[dict[str, Any]]] = []
    current_wave: list[dict[str, Any]] = []
    current_area: int | None = None
    used_resources: set[str] = set()

    for case in case_list:
        area = case["area"]
        resources = frozenset(case.get("resources") or ())
        can_parallel = case["kind"] in PARALLEL_KINDS and case.get("read_only", True)
        if not can_parallel:
            if current_wave:
                result.append(current_wave)
                current_wave = []
                current_area = None
                used_resources.clear()
            result.append([case])
            continue

        if (
            current_wave
            and len(current_wave) < players
            and area == current_area
            and resources.isdisjoint(used_resources)
        ):
            current_wave.append(case)
            used_resources.update(resources)
        else:
            if current_wave:
                result.append(current_wave)
            current_wave = [case]
            current_area = area
            used_resources = set(resources)

    if current_wave:
        result.append(current_wave)

    return result
