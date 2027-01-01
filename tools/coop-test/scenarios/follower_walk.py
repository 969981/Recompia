# SPDX-License-Identifier: GPL-3.0-or-later
"""One-player co-op follower walk check: invite via native tpnpc+UP, walk away on pad, confirm same actor follows."""
import math
import os
import re
import time

from common import settle, slot_of
from quests.port import CoopPort
from bot_client import player_pos

_FOLLOWER_RE = re.compile(r"^follower data (\d+) chara (\d+) -> slot (\d+)$")
MIN_PLAYER_MOVE = 450.0
MIN_GAP_GAIN = 300.0
MIN_FOLLOW_CLOSE = 150.0
FOLLOW_TIMEOUT = 15.0


def _player_pos(server, slot):
    q = player_pos(server, slot)
    if q is None:
        raise AssertionError(f"server has no player in slot {slot}")
    return q["x"], q["z"]


def _npc_by_actor(server, chara, actor_id=None):
    for n in server.call("npcs")["npcs"]:
        if n.get("chara") == chara and (actor_id is None or n.get("actor_id") == actor_id):
            return n
    return None


def _pick_resident(server, px, pz):
    npcs = server.call("npcs")["npcs"]
    raw = os.environ.get("COOP_TEST_FOLLOWER", "").strip()
    if raw:
        try:
            want = int(raw)
        except ValueError:
            want = 0
        if want <= 0:
            raise AssertionError(f"COOP_TEST_FOLLOWER must be a positive int, got {raw!r}")
        hit = next((n for n in npcs if n.get("chara") == want), None)
        if hit is None:
            raise AssertionError(f"COOP_TEST_FOLLOWER chara {want} is not reported by server in this area")
        return hit
    cands = [n for n in npcs if isinstance(n.get("chara"), int) and n["chara"] > 0]
    drawn = [n for n in cands if n.get("drawn")]
    pool = drawn or cands
    if not pool:
        raise AssertionError("server reported no residents in this area")
    return min(pool, key=lambda n: math.hypot(n["x"] - px, n["z"] - pz))


def _followers_lines(server):
    return [ln.strip() for ln in server.console("followers", "follower")]


def _match_follower(lines, chara, slot):
    for ln in lines:
        m = _FOLLOWER_RE.match(ln)
        if m and int(m.group(2)) == chara and int(m.group(3)) == slot:
            return ln
    return None


def _wait_npc_settled(server, chara, actor_id, seconds=4.0):
    end = time.monotonic() + seconds
    prev = _npc_by_actor(server, chara, actor_id)
    if prev is None:
        raise AssertionError(f"resident chara {chara} actor_id {actor_id} missing after staging")
    while time.monotonic() < end:
        time.sleep(0.5)
        cur = _npc_by_actor(server, chara, actor_id)
        if cur is None:
            raise AssertionError(f"resident chara {chara} actor_id {actor_id} vanished while settling")
        if math.hypot(cur["x"] - prev["x"], cur["z"] - prev["z"]) < 5.0:
            return cur["x"], cur["z"]
        prev = cur
    raise AssertionError('resident kept moving before the test walk could start')


def _walk_away(server, p, slot, p0, n0, d0):
    try:
        for sx, sy in ((0, 1), (1, 0), (0, -1), (-1, 0)):
            for burst in range(4):
                before = _player_pos(server, slot)
                d_before = math.hypot(before[0] - n0[0], before[1] - n0[1])
                p.call("pad.stick", lx=sx * 32000, ly=sy * 32000, frames=45)
                time.sleep(1.6)
                now = _player_pos(server, slot)
                d_now = math.hypot(now[0] - n0[0], now[1] - n0[1])
                moved = math.hypot(now[0] - p0[0], now[1] - p0[1])
                if moved >= MIN_PLAYER_MOVE and d_now >= d0 + MIN_GAP_GAIN:
                    return now, moved, d_now
                if burst == 0 and d_now - d_before < 100.0:
                    break
    finally:
        p.call("pad.clear")
    p1 = _player_pos(server, slot)
    moved = math.hypot(p1[0] - p0[0], p1[1] - p0[1])
    d1 = math.hypot(p1[0] - n0[0], p1[1] - n0[1])
    raise AssertionError(
        f"player did not move away from settled NPC via pad input "
        f"(moved={moved:.1f}, d0={d0:.1f}, d1={d1:.1f}, screen={p.screen()!r})"
    )


def run(run):
    if len(run.players) != 1:
        raise AssertionError("follower_walk requires one joined client")
    server, p = run.server, run.players[0]
    settle(p)
    slot = slot_of(p)
    px, pz = _player_pos(server, slot)
    npc = _pick_resident(server, px, pz)
    chara, actor_id = npc["chara"], npc["actor_id"]

    pre_lines = _followers_lines(server)
    pre_hit = _match_follower(pre_lines, chara, slot)
    if pre_hit is not None:
        raise AssertionError(f"follower entry already present before invite: {pre_hit!r}")

    try:
        CoopPort(run).follow(chara)
    except Exception as e:
        raise AssertionError(f"native tpnpc+UP invite failed for chara {chara}: {e}") from None
    settle(p, at_least=2, quiet=2, most=30)

    exact, last_lines, deadline = None, [], time.monotonic() + 10.0
    while time.monotonic() < deadline:
        last_lines = _followers_lines(server)
        exact = _match_follower(last_lines, chara, slot)
        if exact is not None:
            break
        time.sleep(0.4)
    if exact is None:
        raise AssertionError(
            f"console('followers') missing 'follower data N chara {chara} -> slot {slot}' before walk (got={last_lines})"
        )

    n0 = _wait_npc_settled(server, chara, actor_id)
    p0 = _player_pos(server, slot)
    d0 = math.hypot(p0[0] - n0[0], p0[1] - n0[1])
    p1, player_moved, gap_after_walk = _walk_away(server, p, slot, p0, n0, d0)

    end_at = time.monotonic() + FOLLOW_TIMEOUT
    n_cur, p_cur, npc_moved, gap_before, gap_now, closed = n0, p1, 0.0, gap_after_walk, gap_after_walk, 0.0
    while True:
        cur = _npc_by_actor(server, chara, actor_id)
        if cur is None:
            raise AssertionError(f"follower chara {chara} actor_id {actor_id} disappeared during walk")
        n_cur, p_cur = (cur["x"], cur["z"]), _player_pos(server, slot)
        npc_moved = math.hypot(n_cur[0] - n0[0], n_cur[1] - n0[1])
        gap_before = math.hypot(p_cur[0] - n0[0], p_cur[1] - n0[1])
        gap_now = math.hypot(p_cur[0] - n_cur[0], p_cur[1] - n_cur[1])
        closed = gap_before - gap_now
        if npc_moved >= MIN_FOLLOW_CLOSE and closed >= MIN_FOLLOW_CLOSE:
            break
        if time.monotonic() >= end_at:
            raise AssertionError(
                f"follower chara {chara} actor_id {actor_id} did not close distance after pad walk "
                f"(npc_moved={npc_moved:.1f}, gap_from_n0={gap_before:.1f}, gap_now={gap_now:.1f}, closed={closed:.1f})"
            )
        time.sleep(0.4)

    post_lines = _followers_lines(server)
    if exact not in post_lines:
        raise AssertionError(f"console('followers') lost {exact!r} after movement (got={post_lines})")
    return {
        "chara": chara, "actor_id": actor_id, "slot": slot, "follower": exact,
        "player_moved": round(player_moved, 1), "npc_moved": round(npc_moved, 1),
        "gap_before": round(gap_before, 1), "gap_now": round(gap_now, 1), "closed": round(closed, 1),
    }
