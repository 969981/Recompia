#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Puts the checkout's edits of the game's code (recomp/games/pkp/server_*.py, client_*.py, visitor_*.py) into the two co-op programs of an
installation, with the installation's own builder: tools/coop-test/README.md. Only what changed is compiled (the builder's object
cache). The lifted sources stay in the installation's build folder, so the next run does not translate the game's code again.

  python tools/coop-test/coop_programs.py --game <game folder>          (--drop-lift: give the space of the lifted sources back)
"""
from __future__ import annotations

import argparse
import filecmp
import json
import os
import shutil
import subprocess
import sys
import time

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
EDIT_DIR = os.path.join("games", "pkp")


def is_edit(path: str) -> bool:
    folder, name = os.path.split(os.path.normpath(path))
    return folder == EDIT_DIR and name.endswith(".py") and name.startswith(("server_", "client_", "visitor_", "coop_", "lift_edit"))


def same(a: str, b: str) -> bool:
    if not os.path.isfile(b):
        return False
    if filecmp.cmp(a, b, shallow=False):
        return True
    with open(a, "rb") as x, open(b, "rb") as y:   # a checkout may have other line endings
        return x.read().replace(b"\r\n", b"\n") == y.read().replace(b"\r\n", b"\n")


def copy(source: str, there: str) -> None:
    """With \\n, as a package has it: the builder's stamps are of the bytes."""
    with open(source, "rb") as f:
        text = f.read().replace(b"\r\n", b"\n")
    with open(there, "wb") as f:
        f.write(text)
    print(f"copied {os.path.basename(there)}", flush=True)


def bring_edits(tools: str) -> None:
    """The edits and their list. Anything else of the lifter also changes pkp.exe, which takes a whole set up."""
    ours, theirs = os.path.join(REPO, "recomp"), os.path.join(tools, "recomp")
    with open(os.path.join(tools, "recomp.files"), encoding="utf-8") as f:
        shipped = [line.strip() for line in f if line.strip() and not line.startswith("#")]
    other = [p for p in shipped if not is_edit(p) and os.path.isfile(os.path.join(ours, p)) and not same(os.path.join(ours, p), os.path.join(theirs, p))]
    if other:
        sys.exit("these differ from the checkout too and change more than the co-op programs; set the installation up again first: " + ", ".join(other))
    for name in sorted(os.listdir(os.path.join(ours, EDIT_DIR))):
        p = os.path.join(EDIT_DIR, name)
        if is_edit(p) and not same(os.path.join(ours, p), os.path.join(theirs, p)):
            copy(os.path.join(ours, p), os.path.join(theirs, p))
    builder = os.path.join(REPO, "game-build", "release_b", "pkp_coop.py")
    if not same(builder, os.path.join(tools, "pkp_coop.py")):
        copy(builder, os.path.join(tools, "pkp_coop.py"))


def bring_import_libraries(runtimes: str, tools: str) -> None:
    """What the programs may call in the runtime DLLs: another list when an edit calls a new function (src/recompia_*_rt.exports)."""
    for name in ("recompia_server_rt.lib", "recompia_world_rt.lib"):
        new, there = os.path.join(runtimes, name), os.path.join(tools, "sdk", name)
        if not filecmp.cmp(new, there, shallow=False):
            shutil.copyfile(new, there)
            print(f"copied {name}", flush=True)


def read(path: str) -> dict:
    try:
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def keep_lift(build: str) -> None:
    """The builder looks for a lift of pkp.exe's own code in build/lift and checks it against build/state.json."""
    work, lift = os.path.join(build, "coop"), os.path.join(build, "lift")
    of_pkp = read(os.path.join(build, "lib", "modules.json")).get("main")
    plain = read(os.path.join(build, "coop.json")).get("modules", {}).get("main")
    fresh = os.path.join(work, "lift" if of_pkp == plain else "lift-hooks")   # with the hook points of mods, when there are any
    if of_pkp and read(os.path.join(build, "state.json")).get("modules", {}).get("main") == of_pkp and not os.path.exists(lift) \
            and os.path.isfile(os.path.join(fresh, "main", ".lifted")):
        os.replace(fresh, lift)
    shutil.rmtree(work, ignore_errors=True)


def main() -> None:
    ap = argparse.ArgumentParser(description="Build an installation's co-op programs with the checkout's edits.")
    ap.add_argument("--game", default=os.environ.get("COOP_TEST_GAME"), help="the installed game folder (or COOP_TEST_GAME)")
    ap.add_argument("--runtimes", help="build folder of the runtime DLLs: takes their import libraries, for an edit that calls a new function")
    ap.add_argument("--drop-lift", action="store_true", help="only delete the kept lifted sources")
    a = ap.parse_args()
    if not a.game:
        ap.error("--game is needed")
    game = os.path.abspath(a.game)
    tools, build = os.path.join(game, "tools", "build"), os.path.join(game, "build")
    if a.drop_lift:
        shutil.rmtree(os.path.join(build, "lift"), ignore_errors=True)
        return
    t = time.time()
    bring_edits(tools)
    if a.runtimes:
        bring_import_libraries(a.runtimes, tools)
    code = subprocess.run([os.path.join(game, "tools", "python", "python.exe"), "-I", os.path.join(tools, "pkp_build.py"), "--coop", "--keep",
                           "--exefs", os.path.join("nup_dump", "base", "exefs"), "--game", "."], cwd=game).returncode
    if code == 0:
        keep_lift(build)
    print(f"{'built' if code == 0 else 'FAILED'} in {time.time() - t:.0f} s", flush=True)
    sys.exit(code)


if __name__ == "__main__":
    main()
