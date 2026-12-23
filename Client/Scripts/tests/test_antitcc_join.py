"""Exercise the local join report without a running client or server."""

from pathlib import Path
import runpy
import tempfile
import unittest


report = runpy.run_path(str(Path(__file__).resolve().parents[1] / "test-antitcc-join.py"))
check_session = report["check_session"]
PREFIX = "[2026.12.21-09.10.11:123][  2]LogUE2Net: UE2NetPlay"
JOIN = PREFIX + ": playing on 127.0.0.1:7787 (2 script steps)"


def summary(*, player=1, started=1, error=0, stopped=0, failed=0, spawns=1, final=1):
    return (f"{PREFIX} AntiTCC: playerJoin={player} scriptStarted={started} scriptError={error} "
            f"scriptStopped={stopped} integrityFailure={failed} spawns={spawns} final={final}")


class JoinReport(unittest.TestCase):
    def check_cases(self, expected, cases):
        for case in cases:
            with self.subTest(case=case):
                status, _ = check_session(case)
                self.assertEqual(status, expected)

    def test_clean_player_join(self):
        self.check_cases(0, [
            [JOIN, summary()],
            [JOIN, summary(started=0, spawns=0, final=0), summary()],
            [JOIN, summary(final=0), summary(spawns=2)],
        ])

    def test_observed_failure(self):
        self.check_cases(1, [
            [JOIN, summary(spawns=0)],
            [JOIN, summary(started=0)],
            [JOIN, summary(error=1)],
            [JOIN, summary(stopped=1)],
            [JOIN, summary(failed=1)],
            [JOIN, summary(final=0), summary(failed=1)],
        ])

    def test_script_log_counts_are_local_and_redacted(self):
        script = PREFIX.split("LogUE2Net")[0] + "LogUScript: "
        warning = script + "Warning: ScriptWarning: Private details"
        status, message = check_session([
            warning, JOIN, warning, "Chat: " + warning,
            script + "Error: Private details",
            script + 'Private details: ConsoleCommand "Private details" (ignored)\r\n',
            summary(failed=1, spawns=0), warning,
        ])
        self.assertEqual(status, 1)
        self.assertIn("errors 1, warnings 1, ignored commands 1", message)
        self.assertNotIn("Private", message)
        self.assertEqual(check_session([JOIN, warning, summary()])[0], 0)

    def test_inconclusive_log(self):
        self.check_cases(2, [
            [], [JOIN], [summary()], [JOIN, JOIN, summary()],
            [JOIN.replace("playing", "spectating"), summary()],
            [JOIN, summary(player=0)],
            [JOIN, "LogUScript: " + summary()],
            [JOIN, summary(final=0)],
            [JOIN, summary(final=0), summary(failed=1)[:-5]],
            [JOIN, summary(), summary()],
            [JOIN, summary(), summary(final=0)],
            [JOIN, summary(), summary(failed=1)[:-5]],
            [JOIN, summary(error=1, final=0), summary()],
            [JOIN, summary(failed=1, final=0), summary()],
            [JOIN, summary(spawns=2, final=0), summary()],
            [JOIN, summary(spawns="9" * 5000)],
        ])


class ServerEvidence(unittest.TestCase):
    player = "OpenU1234abcd"
    failure = f"AntiTCC: Insecure Client: {player} failed an integrity check!"

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.log = Path(tmp.name) / "server.log"
        self.log.write_text(self.failure + " (Illegal DLL package: Old)\n")
        self.start = report["server_position"](self.log)

    def observe(self, data, status=0):
        with self.log.open("ab") as stream:
            stream.write(data.encode())
        return report["add_server_evidence"]((status, "Test."), self.log, self.start, self.player)

    def test_fresh_complete_records_only(self):
        event = self.failure + " (Illegal DLL package: PrivateName)"
        status, message = self.observe("Chat: " + event + "\n" + event.replace(self.player, "Other") + "\n"
                                       + event[:-2])
        self.assertEqual(status, 0)
        self.assertNotIn("PrivateName", message)
        self.assertNotIn("Illegal DLL", message)

    def test_server_rejection_overrides_spawn(self):
        events = [self.failure + f" (Illegal DLL package: {name})\r\n"
                  for name in ("First", "FIRST", "Second")]
        status, message = self.observe("".join(events))
        self.assertEqual(status, 1)
        self.assertIn("at least 2 distinct package names", message)
        for text in ("First", "Second", "Old", self.player):
            self.assertNotIn(text, message)

    def test_unknown_reason_kept_private(self):
        status, message = self.observe(self.failure + " (unrecognized reason)\n", status=1)
        self.assertEqual(status, 1)
        self.assertNotIn("unrecognized", message)
        self.assertNotIn("DLL", message)

    def test_inconclusive_session_stays_inconclusive(self):
        self.assertEqual(self.observe(self.failure + "\n", status=2)[0], 2)

    def test_rotated_log_does_not_supply_evidence(self):
        self.log.rename(self.log.with_suffix(".previous"))
        self.assertEqual(self.observe(" " * self.start[2] + self.failure + "\n")[0], 0)

    def test_partial_record_at_launch(self):
        self.log.write_bytes(b"Chat: ")
        self.start = report["server_position"](self.log)
        event = self.failure + " (Illegal DLL package: Partial)\n"
        self.assertEqual(self.observe(event)[0], 0)
        status, message = self.observe(event.replace("Partial", "Complete"))
        self.assertEqual(status, 1)
        self.assertIn("at least 1 distinct package name.", message)

    def test_empty_log_at_launch(self):
        self.log.write_bytes(b"")
        self.start = report["server_position"](self.log)
        self.assertEqual(self.observe(self.failure + "\n")[0], 1)

    def test_large_or_missing_log_keeps_client_result(self):
        with self.log.open("ab") as stream:
            stream.truncate(self.start[2] + report["MAX_SERVER_BYTES"])
        self.assertEqual(self.observe("\n" + self.failure + "\n")[0], 0)
        self.log.unlink()
        result = report["add_server_evidence"]((2, "Test."), self.log, self.start, self.player)
        self.assertEqual(result[0], 2)
