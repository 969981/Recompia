# SPDX-License-Identifier: GPL-3.0-or-later
"""Leave what a daily find gives to the server.

When a player takes a daily find, the game gives what is in it (a recipe, a set of recipes or an item) in its own save and then tells
the host that the find is gone. In co-op recipes and bags are kept on the server, so there this function runs on the server for the
player. The client tells it which find was taken and then waits, as a visitor always does, until the host says that the find is gone.
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lift_edit import Lift          # noqa: E402

lift = Lift(__file__, sys.argv[1], [
    (0x2f70a0, 0x2f70a0, 0x2cb584),
    (0xa59e50, 0xa59e50, 0x98f3f0),
])
entry = "void f_7100a59e50(Ctx *__restrict c) {"
# The whole function goes, with its message to the host: nothing of it runs in this game.
lift.once(0xa59e50, "f_71002f70a0(c);")
lift.set(0xa59e50, lift.t(entry) + "\n  pkp_client_find_taken(c->x[0]);  // The server gives what is in it.")
# The runtime links this definition, so a client lift without the change cannot be linked and give the find in this game only.
lift.before(0xa59e50, """extern "C" bool pkp_daily_find_lift() { return true; }
extern "C" void pkp_client_find_taken(uint64_t find);
""")
lift.save()
