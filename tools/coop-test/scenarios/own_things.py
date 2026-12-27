"""Two players: each keeps its own camera style (#1608), and what a meal gave stays with its player over a restart, also from an
older points file."""
import os
import re
import time

from common import check, settle, slot_of, wait

KEY = "strafe_camera=1"
MEAL_BYTES, MEAL_ON = 0x3d0, 0x2dc   # the meal block as the server keeps it, and where its "stronger" flags start


def points_file(world):
    return os.path.join(world, "world-server", "player-data.txt")


def rows(world):
    with open(points_file(world), encoding="utf-8") as f:
        head, *lines = f.read().splitlines()
    return head, [x.split("\t") for x in lines if x]


def meal(p):
    return bytes.fromhex(p.call("own")["meal"])


def run(run):
    first, second = run.players
    check(run, "talks at join", lambda: [settle(p) for p in run.players])

    def camera():
        assert not first.call("own")["strafe"] and not second.call("own")["strafe"], "a player started with the strafe camera"
        first.leave()
        with open(os.path.join(first.home, "world_identity.ini"), "a", encoding="utf-8", newline="\n") as f:
            f.write(KEY + "\n")   # this player's own choice, as the client keeps it
        run.rejoin(0)
        settle(first, at_least=8)
        time.sleep(3)
        got = {"first": first.call("own")["strafe"], "second": second.call("own")["strafe"], "server": run.server.call("own")["strafe"]}
        assert got == {"first": True, "second": False, "server": False}, got
        return got
    check(run, "33: each player's own strafe camera", camera)

    uid = {}

    def older_file():
        uid["first"] = run._starts[0].uid
        points = {}

        def two_columns(world):
            head, lines = rows(world)
            assert lines, "the server saved no player"
            points.update({x[0]: x[1] for x in lines})
            with open(points_file(world), "w", encoding="utf-8", newline="\n") as f:
                f.write("recompia-world-player-data 2\n" + "".join(f"{x[0]}\t{x[1]}\n" for x in lines))
        run.restart(two_columns)
        run.rejoin(0)
        settle(first, at_least=8)
        run.rejoin(1)
        settle(second, at_least=8)
        log = run.server.read_log()
        line = re.search(r"player data: \d+ players from .*", log)
        assert line and "skipped" not in line.group(0), line and line.group(0)
        for p in run.players:
            server = str(run.server.call("player", slot=slot_of(p))["pp"])
            assert server in points.values(), f"points {server} are not in the file ({points})"
            assert not any(meal(p)), "a player who never ate has a meal"
        assert "gets its meal's strength back" not in log, "a meal was sent to a player who never ate"
        return {"read": line.group(0).split("player-data.txt")[-1].strip(" ,"), "points": points}
    check(run, "63: older two-column file, players who never ate", older_file)

    def kept_meal():
        stored = bytearray(MEAL_BYTES)
        stored[MEAL_ON] = 1   # staged: what eating would have left; eating itself is not part of this check

        def with_meal(world):
            head, lines = rows(world)
            with open(points_file(world), "w", encoding="utf-8", newline="\n") as f:
                f.write("recompia-world-player-data 2\n")
                for x in lines:
                    f.write(f"{x[0]}\t{x[1]}" + (f"\t{stored.hex()}" if x[0] == uid["first"] else "") + "\n")
        run.restart(with_meal)
        run.rejoin(0)
        settle(first, at_least=8)
        run.rejoin(1)
        settle(second, at_least=8)
        wait("the meal in the first player's game", 15, lambda: meal(first)[MEAL_ON] == 1)
        assert not any(meal(second)), "the second player got the first player's meal"
        run.restart()
        run.rejoin(0)
        settle(first, at_least=8)
        wait("the meal after one more restart", 15, lambda: meal(first)[MEAL_ON] == 1)
        head, lines = rows(os.path.join(run.folder, "world"))
        row = next(x for x in lines if x[0] == uid["first"])
        assert len(row) > 2 and bytes.fromhex(row[2])[MEAL_ON] == 1, "the file lost the meal"
        return {"first player meal flag": meal(first)[MEAL_ON], "file columns": len(row),
                "client": "own meal strength restored" in first.read_log()}
    check(run, "63: a stored meal comes back to its player only", kept_meal)
    return {}
