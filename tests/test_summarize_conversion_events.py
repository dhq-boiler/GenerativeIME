import hashlib
import json
from pathlib import Path
import tempfile
from profile_corrections import verify_live
import unittest
from summarize_conversion_events import summarize


class ConversionEventsTest(unittest.TestCase):
    def test_screen_and_event_must_match_even_with_identical_counts(self):
        text = "に戻すと"
        reading = "にもどすと"
        digest = hashlib.sha256(text.encode()).hexdigest().upper()
        row = dict(Case=1, Initial=True, InitialHash=digest, FinalHash=digest, Cycles=0,
                   Retry=False, Matched=True)
        start = dict(event="begin", conversion_id="a", previous_cancelled_id="", reading=reading)
        end = dict(event="commit", conversion_id="a", reading=reading, initial_proposal=text,
                   final_text=text, edit_session_succeeded=True, explicit_edit=False)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "events"
            def check(begin, finish, observation):
                path.write_text(json.dumps(begin) + "\n" + json.dumps(finish), encoding="utf8")
                return verify_live([(text, reading, "nimodosuto")], [json.dumps(observation)], path)
            self.assertEqual(check(start, end, row)["initial_accepts"], 1)
            with self.assertRaisesRegex(ValueError, "reading"):
                check(dict(start, reading=reading[1:]), dict(end, reading=reading[1:],
                      initial_proposal=text[1:], final_text=text[1:]), row)
            with self.assertRaisesRegex(ValueError, "first display"):
                check(start, dict(end, initial_proposal=text[1:]), row)
            with self.assertRaisesRegex(ValueError, "commit"):
                check(start, dict(end, final_text=text[1:]), row)
            with self.assertRaisesRegex(ValueError, "final result"):
                check(start, end, dict(row, Matched=False))

    def test_successful_commits_have_disjoint_outcomes(self):
        def event(key, kind, reading="かな", **fields):
            return json.dumps(dict(conversion_id=key, event=kind, reading=reading, **fields))

        commit = dict(initial_proposal="仮名", final_text="仮名", explicit_edit=False,
                      edit_session_succeeded=True)
        results = summarize([
            event("a", "commit_requested", **commit),
            event("a", "commit", **commit),
            event("b", "action", action="candidate_select"),
            event("b", "commit", **dict(commit, explicit_edit=True, final_text="かな")),
            event("c", "cancel", edit_session_succeeded=True),
            event("d", "begin", previous_cancelled_id="c"),
            event("d", "commit", **commit),
            event("e", "cancel", edit_session_succeeded=True),
            event("f", "begin", "べつ", previous_cancelled_id="e"),
            event("f", "commit", "べつ", **commit),
            event("g", "commit", **dict(commit, edit_session_succeeded=False)),
            event("h", "commit", **dict(commit, initial_proposal="")),
            b"{",
        ])
        self.assertEqual(dict(results), dict(commits=4, initial_accepts=2, candidate_actions=1,
                         reselected=1, same_reading_retries=1, cancels=2, failed_edits=1, malformed=1))


if __name__ == "__main__":
    unittest.main()
