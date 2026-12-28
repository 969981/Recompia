# SPDX-License-Identifier: GPL-3.0-or-later
import unittest
from unittest.mock import patch

import bot_request

CASE = {
    "kind": "request",
    "area": 1,
    "request": 81,
    "open_quests": [71, 72],
    "choices": [0],
    "settle": 0,
}

CONSOLE_BEFORE = [
    "unique 81: state 2, progress 0, flags 0x00; bound actor 0x111, chara 21",
    "quests begun, not done (id:state, f = flag): 71:3, 72:3",
]
CONSOLE_AFTER = [
    "unique 81: state 3, progress 0, flags 0x00; bound actor 0x111, chara 21",
    "quests begun, not done (id:state, f = flag): 71:3, 72:3",
]

LOG_START = "talks: talk 5 started: slot 1 with creature 21, event 100, scene -1"
LOG_CHANGE = "requests: unique request 81 changed: state 2 -> 3, progress 0 -> 0"
LOG_DONE = (
    "talks: talk 5 of slot 1 with creature 21 over after 1.0 s: "
    "done; 2 answers, 0 by default"
)


class FakeClock:
    def __init__(self, now=100.0):
        self.now = now

    def monotonic(self):
        return self.now

    def sleep(self, dt):
        self.now += dt


class FakeServer:
    def __init__(self, consoles, initial_log="", post_talk_log=None):
        self._consoles = list(consoles)
        self.log_lines = [initial_log] if initial_log else []
        self._post_talk_log = list(post_talk_log or [])
        self.calls = []
        self.quests = {71: 3, 72: 3}

    def call(self, method, **params):
        self.calls.append((method, params))
        if method == "status":
            return {"stage_up": True, "area": 1}
        if method == "quest.get":
            qid = params["quest"]
            if qid is not None:
                return {"id": qid, "state": self.quests.get(qid, 0), "met": False, "list": "open"}
            return {"list": [{"id": k, "state": v} for k, v in self.quests.items()]}
        if method == "quest.start":
            qid = params["quest"]
            self.quests[qid] = 3
            return {"id": qid, "state": 3}
        raise AssertionError(f"unexpected call: {method}")

    def console(self, *cmds):
        self.calls.append(("console", cmds))
        return self._consoles.pop(0) if len(self._consoles) > 1 else self._consoles[0]

    def read_log(self):
        return "\n".join(self.log_lines)

    def emit_post_talk(self):
        self.log_lines.extend(self._post_talk_log)
        self._post_talk_log.clear()


class FakeBot:
    def __init__(self, server):
        self.server = server
        self.sent = []

    def send(self, cmd):
        self.sent.append(cmd)
        if cmd == "talk 21":
            self.server.emit_post_talk()

    def read_log(self):
        return self.server.read_log()


def _run_case(server, bot):
    clock = FakeClock()
    with (
        patch.object(bot_request.time, "monotonic", side_effect=clock.monotonic),
        patch.object(bot_request.time, "sleep", side_effect=clock.sleep),
    ):
        return bot_request.case_request(server, bot, slot=1, case=dict(CASE))


class TestBotRequest(unittest.TestCase):
    def test_rejected_setup_is_a_tool_fault_even_if_talk_succeeds(self):
        class OldBot(FakeBot):
            def send(self, cmd):
                super().send(cmd)
                if cmd == "presentation on":
                    self.server.log_lines.append("unknown command 'presentation'")

        srv = FakeServer([CONSOLE_BEFORE, CONSOLE_BEFORE, CONSOLE_AFTER], post_talk_log=[LOG_START, LOG_CHANGE, LOG_DONE])
        res = _run_case(srv, OldBot(srv))
        self.assertEqual(res["status"], "tool fault")
        self.assertIn("presentation", res["reason"])

    def test_observed_with_all_fresh_signals_and_console_after(self):
        srv = FakeServer([CONSOLE_BEFORE, CONSOLE_BEFORE, CONSOLE_AFTER], post_talk_log=[LOG_START, LOG_CHANGE, LOG_DONE])
        bot = FakeBot(srv)
        res = _run_case(srv, bot)
        self.assertEqual(res["status"], "observed", res)
        self.assertIn("talk 21", bot.sent)

    def test_offer_changed_before_talk(self):
        srv = FakeServer([CONSOLE_BEFORE, CONSOLE_AFTER])
        bot = FakeBot(srv)
        res = _run_case(srv, bot)
        self.assertEqual(res["status"], "not reachable")
        self.assertNotIn("talk 21", bot.sent)

    def test_change_before_matching_talk_is_stale(self):
        srv = FakeServer([CONSOLE_BEFORE], post_talk_log=[LOG_CHANGE, LOG_START, LOG_DONE])
        res = _run_case(srv, FakeBot(srv))
        self.assertEqual(res["status"], "failed")

    def test_unrelated_talk_not_observed(self):
        other_start = "talks: talk 9 started: slot 2 with creature 99, event 100, scene -1"
        other_done = "talks: talk 9 of slot 2 with creature 99 over after 1.0 s: done; 2 answers, 0 by default"
        srv = FakeServer([CONSOLE_BEFORE, CONSOLE_BEFORE, CONSOLE_AFTER], post_talk_log=[other_start, LOG_CHANGE, other_done])
        res = _run_case(srv, FakeBot(srv))
        self.assertNotEqual(res["status"], "observed")

    def test_stale_log_not_observed(self):
        stale = "\n".join([LOG_START, LOG_CHANGE, LOG_DONE])
        srv = FakeServer([CONSOLE_BEFORE, CONSOLE_BEFORE, CONSOLE_AFTER], initial_log=stale, post_talk_log=[])
        res = _run_case(srv, FakeBot(srv))
        self.assertNotEqual(res["status"], "observed")

    def test_no_state_change_not_observed(self):
        srv = FakeServer([CONSOLE_BEFORE, CONSOLE_BEFORE, CONSOLE_BEFORE], post_talk_log=[LOG_START, LOG_DONE])
        res = _run_case(srv, FakeBot(srv))
        self.assertNotEqual(res["status"], "observed")

    def test_defaulted_talk_not_observed(self):
        defaulted = "talks: talk 5 of slot 1 with creature 21 over after 1.0 s: done; 2 answers, 1 by default"
        srv = FakeServer([CONSOLE_BEFORE, CONSOLE_BEFORE, CONSOLE_AFTER], post_talk_log=[LOG_START, LOG_CHANGE, defaulted])
        res = _run_case(srv, FakeBot(srv))
        self.assertNotEqual(res["status"], "observed")

    def test_missing_console_after_not_observed(self):
        srv = FakeServer([CONSOLE_BEFORE, CONSOLE_BEFORE, ["quests begun, not done (id:state, f = flag): 71:3, 72:3"]],
                         post_talk_log=[LOG_START, LOG_CHANGE, LOG_DONE])
        res = _run_case(srv, FakeBot(srv))
        self.assertNotEqual(res["status"], "observed")


if __name__ == "__main__":
    unittest.main()
