# SPDX-License-Identifier: GPL-3.0-or-later
"""Offline unit tests for Windows toolhelp preflight in bot_client.py:
  python -B -m unittest tools/coop-test/test_bot_preflight.py"""
from __future__ import annotations

import ctypes
import os
import sys
import unittest
from ctypes import wintypes as W
from typing import Any
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bot_client as bc  # noqa: E402
from companion import Failure  # noqa: E402

HIGH_64_HANDLE = 0x0000_0123_4567_89AB


def _make_win_toolhelp_stub(
    *,
    snap_handle: int | None = HIGH_64_HANDLE,
    snap_err: int = 0,
    entries: list[tuple[int, str]] | None = None,
    first_err: int | None = None,
    next_err: int = bc.ERROR_NO_MORE_FILES,
) -> tuple[Any, dict[str, list[Any]]]:
    """Build a ctypes WINFUNCTYPE-backed kernel32 stub using bot_client.K32's exact prototypes.

    Using WINFUNCTYPE with the real K32 argtypes/restype verifies that 64-bit HANDLE values
    marshal cleanly without 32-bit truncation or ctypes OverflowError.
    """
    assert bc.K32 is not None
    log: dict[str, list[Any]] = {
        "snapshot": [],
        "first": [],
        "next": [],
        "close": [],
        "dw_sizes": [],
    }
    rows = list(entries or [])
    idx = {"pos": 0}

    snap_proto = ctypes.WINFUNCTYPE(
        bc.K32.CreateToolhelp32Snapshot.restype,
        *bc.K32.CreateToolhelp32Snapshot.argtypes,
    )
    first_proto = ctypes.WINFUNCTYPE(
        bc.K32.Process32FirstW.restype,
        *bc.K32.Process32FirstW.argtypes,
    )
    next_proto = ctypes.WINFUNCTYPE(
        bc.K32.Process32NextW.restype,
        *bc.K32.Process32NextW.argtypes,
    )
    close_proto = ctypes.WINFUNCTYPE(
        bc.K32.CloseHandle.restype,
        *bc.K32.CloseHandle.argtypes,
    )

    def _fill(entry_ptr: Any, pid: int, name: str) -> None:
        entry = entry_ptr.contents
        log["dw_sizes"].append(entry.dwSize)
        entry.th32ProcessID = pid
        entry.szExeFile = name

    @snap_proto
    def _create_snap(flags: int, pid: int) -> int:
        log["snapshot"].append((flags, pid))
        if snap_err:
            ctypes.set_last_error(snap_err)
        return 0 if snap_handle is None else snap_handle

    @first_proto
    def _first(handle: int, entry_ptr: Any) -> int:
        log["first"].append(handle)
        if first_err is not None:
            ctypes.set_last_error(first_err)
            return 0
        if not rows:
            ctypes.set_last_error(bc.ERROR_NO_MORE_FILES)
            return 0
        pid, name = rows[0]
        idx["pos"] = 1
        _fill(entry_ptr, pid, name)
        return 1

    @next_proto
    def _next(handle: int, entry_ptr: Any) -> int:
        log["next"].append(handle)
        if idx["pos"] < len(rows):
            pid, name = rows[idx["pos"]]
            idx["pos"] += 1
            _fill(entry_ptr, pid, name)
            return 1
        ctypes.set_last_error(next_err)
        return 0

    @close_proto
    def _close(handle: int) -> int:
        log["close"].append(handle)
        return 1

    class _StubK32:
        CreateToolhelp32Snapshot = _create_snap
        Process32FirstW = _first
        Process32NextW = _next
        CloseHandle = _close

    return _StubK32(), log


@unittest.skipUnless(os.name == "nt", "Windows toolhelp tests require os.name == 'nt'")
class ToolhelpPreflightTests(unittest.TestCase):
    def test_kernel32_toolhelp_argtypes_and_restypes_configured_for_64bit_handle(self) -> None:
        assert bc.K32 is not None
        self.assertEqual(list(bc.K32.CreateToolhelp32Snapshot.argtypes), [W.DWORD, W.DWORD])
        self.assertIs(bc.K32.CreateToolhelp32Snapshot.restype, W.HANDLE)

        expected_entry_ptr = ctypes.POINTER(bc.PROCESSENTRY32W)
        self.assertEqual(list(bc.K32.Process32FirstW.argtypes), [W.HANDLE, expected_entry_ptr])
        self.assertIs(bc.K32.Process32FirstW.restype, W.BOOL)

        self.assertEqual(list(bc.K32.Process32NextW.argtypes), [W.HANDLE, expected_entry_ptr])
        self.assertIs(bc.K32.Process32NextW.restype, W.BOOL)

        self.assertEqual(list(bc.K32.CloseHandle.argtypes), [W.HANDLE])
        self.assertIs(bc.K32.CloseHandle.restype, W.BOOL)

    def test_64bit_handle_marshals_and_filters_game_exes_ending_on_no_more_files(self) -> None:
        my_pid = os.getpid()
        stub, log = _make_win_toolhelp_stub(
            snap_handle=HIGH_64_HANDLE,
            entries=[
                (100, "explorer.exe"),
                (my_pid, "recompia-server.exe"),  # own PID must be ignored
                (200, "PKP.EXE"),
                (201, "recompia-server.exe"),
                (202, "pkp.exe"),  # duplicate must deduplicate
            ],
            next_err=bc.ERROR_NO_MORE_FILES,
        )
        with mock.patch.object(bc, "K32", stub):
            found = bc.running_game_exes()

        self.assertEqual(found, ["pkp.exe", "recompia-server.exe"])
        self.assertEqual(log["snapshot"], [(bc.TH32CS_SNAPPROCESS, 0)])
        self.assertEqual(log["first"], [HIGH_64_HANDLE])
        self.assertEqual(log["next"], [HIGH_64_HANDLE] * 5)
        self.assertEqual(log["close"], [HIGH_64_HANDLE])
        self.assertTrue(all(sz == ctypes.sizeof(bc.PROCESSENTRY32W) for sz in log["dw_sizes"]))

    def test_empty_snapshot_with_error_no_more_files_is_clean_end_of_list(self) -> None:
        stub, log = _make_win_toolhelp_stub(
            snap_handle=HIGH_64_HANDLE,
            entries=[],
            first_err=bc.ERROR_NO_MORE_FILES,
        )
        with mock.patch.object(bc, "K32", stub):
            self.assertEqual(bc.running_game_exes(), [])
        self.assertEqual(log["close"], [HIGH_64_HANDLE])

    def test_snapshot_invalid_handle_fails_closed_without_closing(self) -> None:
        for bad_handle, err_code in (
            (bc.INVALID_HANDLE_VALUE, 5),   # ERROR_ACCESS_DENIED
            (None, 8),                      # ERROR_NOT_ENOUGH_MEMORY
            (bc.INVALID_HANDLE_VALUE, 0),   # no error code set
        ):
            stub, log = _make_win_toolhelp_stub(snap_handle=bad_handle, snap_err=err_code)
            with mock.patch.object(bc, "K32", stub):
                with self.assertRaises(Failure) as ctx:
                    bc.running_game_exes()
            msg = str(ctx.exception)
            self.assertIn("CreateToolhelp32Snapshot", msg)
            self.assertIn(f"Win32 error {err_code}", msg)
            self.assertEqual(log["close"], [], f"CloseHandle must not run for handle={bad_handle!r}")

    def test_process32first_non_eol_error_fails_closed_and_closes_handle(self) -> None:
        for err_code in (24, 0):  # ERROR_BAD_LENGTH, and unexpected 0
            stub, log = _make_win_toolhelp_stub(
                snap_handle=HIGH_64_HANDLE,
                first_err=err_code,
            )
            ctypes.set_last_error(bc.ERROR_NO_MORE_FILES)  # stale EOL must not mask failure
            with mock.patch.object(bc, "K32", stub):
                with self.assertRaises(Failure) as ctx:
                    bc.running_game_exes()
            msg = str(ctx.exception)
            self.assertIn("Process32FirstW", msg)
            self.assertIn(f"Win32 error {err_code}", msg)
            self.assertEqual(log["close"], [HIGH_64_HANDLE])

    def test_process32next_non_eol_error_fails_closed_and_closes_handle(self) -> None:
        for err_code in (6, 0):  # ERROR_INVALID_HANDLE, and unexpected 0
            stub, log = _make_win_toolhelp_stub(
                snap_handle=HIGH_64_HANDLE,
                entries=[(100, "explorer.exe")],
                next_err=err_code,
            )
            ctypes.set_last_error(bc.ERROR_NO_MORE_FILES)  # stale EOL must not mask failure
            with mock.patch.object(bc, "K32", stub):
                with self.assertRaises(Failure) as ctx:
                    bc.running_game_exes()
            msg = str(ctx.exception)
            self.assertIn("Process32NextW", msg)
            self.assertIn(f"Win32 error {err_code}", msg)
            self.assertEqual(log["close"], [HIGH_64_HANDLE])

    def test_preflight_propagates_toolhelp_failure_before_ram_check(self) -> None:
        stub, _ = _make_win_toolhelp_stub(snap_handle=bc.INVALID_HANDLE_VALUE, snap_err=5)
        with mock.patch.object(bc, "K32", stub), \
             mock.patch.object(bc, "avail_phys_gib", side_effect=AssertionError("RAM check must not run")):
            with self.assertRaises(Failure) as ctx:
                bc.preflight()
        self.assertIn("CreateToolhelp32Snapshot", str(ctx.exception))

    def test_preflight_blocks_running_game_and_allows_clean_host(self) -> None:
        stub_busy, _ = _make_win_toolhelp_stub(entries=[(321, "recompia-world.exe")])
        with mock.patch.object(bc, "K32", stub_busy), \
             mock.patch.object(bc, "avail_phys_gib", side_effect=AssertionError("RAM check must not run")):
            with self.assertRaises(Failure) as ctx:
                bc.preflight()
        self.assertIn("recompia-world.exe", str(ctx.exception))

        stub_clean, _ = _make_win_toolhelp_stub(entries=[(321, "explorer.exe")])
        with mock.patch.object(bc, "K32", stub_clean), \
             mock.patch.object(bc, "avail_phys_gib", return_value=16.5):
            self.assertEqual(bc.preflight(8.0), 16.5)

        with mock.patch.object(bc, "K32", stub_clean), \
             mock.patch.object(bc, "avail_phys_gib", return_value=4.0):
            with self.assertRaises(Failure) as ctx:
                bc.preflight(8.0)
        self.assertIn("physical RAM guard", str(ctx.exception))


if __name__ == "__main__":
    unittest.main()
